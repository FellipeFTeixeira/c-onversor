/* Job queue, worker pool, cancellation and job.update / batch.done events. */
#include "app.h"
#include "cv_pdf.h"
#include "cv_winrt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

enum { S_QUEUED, S_RUNNING, S_DONE, S_FAILED, S_CANCELLED, S_SKIPPED };
static const char *k_state[] = {"queued", "running", "done", "failed", "cancelled", "skipped"};

typedef struct batch_s {
    struct batch_s *next;
    char id[16];
    int total, done, failed, cancelled, skipped, finished;
    ULONGLONG start;
} batch_t;

typedef struct job_s {
    struct job_s *next;       /* queue link */
    struct job_s *anext;      /* active list link */
    char id[16], batch_id[16];
    char **inputs; int n_inputs;
    cv_target target;
    cv_options opts;
    cv_outspec out;
    char *lo_path, *watch_rule;
    int state;
    double progress; char stage[24];
    char *output; cv_error err; cv_warnings warn;
    volatile LONG cancel;
    ULONGLONG last_emit;
    batch_t *batch;
    int cancelled_before_run;
    cv_pdf_op *op;            /* pdf.run jobs (NULL for converter jobs); owns the op */
    cv_pdf_outputs pout;      /* pdf.run results; `output` aliases pout.primary */
} job_t;

static CRITICAL_SECTION g_cs;
static CONDITION_VARIABLE g_cv;
static job_t *g_qhead, *g_qtail, *g_active;
static batch_t *g_batches;
static int g_running, g_max_parallel = 2, g_stop, g_init;
static HANDLE g_threads[4];
static volatile LONG g_batch_seq, g_job_seq;
static char **g_outputs; static size_t g_nout, g_capout;

void jobs_free_request(job_request *r) {
    int i;
    for (i = 0; i < r->n_inputs; i++) free(r->inputs[i]);
    free(r->inputs);
    memset(r, 0, sizeof *r);
}

/* ------------------------------------------------------------------ outputs */
void jobs_note_output(const char *path) {
    char *n = cv_norm_path(path);
    if (!n) return;
    EnterCriticalSection(&g_cs);
    if (g_nout == g_capout) {
        size_t nc = g_capout ? g_capout * 2 : 64; char **p = (char **)realloc(g_outputs, nc * sizeof(char *));
        if (!p) { LeaveCriticalSection(&g_cs); free(n); return; }
        g_outputs = p; g_capout = nc;
    }
    g_outputs[g_nout++] = n;
    LeaveCriticalSection(&g_cs);
}

int jobs_is_output(const char *path) {
    size_t i; int found = 0; char *n = cv_norm_path(path);
    if (!n) return 0;
    EnterCriticalSection(&g_cs);
    for (i = 0; i < g_nout && !found; i++) if (!_stricmp(g_outputs[i], n)) found = 1;
    LeaveCriticalSection(&g_cs);
    free(n);
    return found;
}

/* ------------------------------------------------------------------- events */
/* pdf.run jobs: tool + every output file (the caller holds j->pout stable: it is only set before the final update). */
static void fill_pdf_fields(job_t *j, cv_jobupdate *u) {
    if (!j->op) return;
    u->tool = cv_pdf_op_tool(j->op);
    /* `outputs` only for multi-file results (output = their folder), per contract.ts */
    if (j->pout.n_files > 1 || (j->pout.n_files == 1 && j->pout.primary && !cv_path_equal(j->pout.primary, j->pout.files[0]))) {
        u->outputs = (const char *const *)j->pout.files; u->n_outputs = j->pout.n_files;
    }
}

static void emit_update(job_t *j) {
    cv_jobupdate u; yyjson_mut_doc *d; char *s;
    memset(&u, 0, sizeof u);
    u.batch_id = j->batch_id; u.watch_rule_id = j->watch_rule; u.job_id = j->id; u.inputs = (const char *const *)j->inputs; u.n_inputs = j->n_inputs; u.target = j->target;
    u.state = k_state[j->state]; u.progress = j->progress; u.stage = j->stage; u.output = j->output;
    u.err = j->state == S_FAILED ? &j->err : NULL;
    u.warn = &j->warn;
    fill_pdf_fields(j, &u);
    d = yyjson_mut_doc_new(NULL);
    yyjson_mut_doc_set_root(d, cv_jobupdate_json(d, &u));
    s = cv_json_dup(d);
    yyjson_mut_doc_free(d);
    if (s) { events_emit("job.update", s); free(s); }
}

static void emit_batch_done(const batch_t *b) {
    char s[256];
    _snprintf(s, sizeof s - 1, "{\"batchId\":\"%s\",\"total\":%d,\"done\":%d,\"failed\":%d,\"cancelled\":%d,\"skipped\":%d,\"durationMs\":%llu}",
              b->id, b->total, b->done, b->failed, b->cancelled, b->skipped, (unsigned long long)(GetTickCount64() - b->start));
    s[sizeof s - 1] = 0;
    events_emit("batch.done", s);
}

static void job_free(job_t *j) {
    int i;
    for (i = 0; i < j->n_inputs; i++) free(j->inputs[i]);
    free(j->inputs); free(j->lo_path); free(j->watch_rule);
    if (j->op) { cv_pdf_outputs_free(&j->pout); cv_pdf_op_free(j->op); }   /* pout.primary == output */
    else free(j->output);
    free(j);
}

/* mark final; must be called WITHOUT g_cs held. The final update and batch.done are emitted under g_cs so
   every job's last update precedes batch.done and nothing touches the batch after it is freed. */
static void finalize(job_t *j, int state) {
    batch_t *b = j->batch; int batch_complete = 0;
    if (state == S_DONE && j->output) jobs_note_output(j->output);
    if (state == S_DONE && j->op) { int i; for (i = 0; i < j->pout.n_files; i++) jobs_note_output(j->pout.files[i]); }
    EnterCriticalSection(&g_cs);
    j->state = state;
    j->progress = state == S_DONE ? 1.0 : 0.0;
    _snprintf(j->stage, sizeof j->stage - 1, "%s", "done");
    {
        job_t **pp = &g_active;
        while (*pp && *pp != j) pp = &(*pp)->anext;
        if (*pp) *pp = j->anext;
    }
    if (state == S_DONE) b->done++; else if (state == S_FAILED) b->failed++; else if (state == S_CANCELLED) b->cancelled++; else b->skipped++;
    emit_update(j);
    if (!b->finished && b->done + b->failed + b->cancelled + b->skipped == b->total) { b->finished = 1; batch_complete = 1; }
    if (batch_complete) {
        emit_batch_done(b);
        { batch_t **pp = &g_batches; while (*pp && *pp != b) pp = &(*pp)->next; if (*pp) *pp = b->next; }
        free(b);
    }
    LeaveCriticalSection(&g_cs);
    if (j->watch_rule) watch_job_final(j->watch_rule, state == S_DONE || state == S_SKIPPED, j->inputs[0], j->output, state == S_FAILED ? &j->err : NULL);
    job_free(j);
}

static void on_progress(void *user, double p, const char *stage) {
    job_t *j = (job_t *)user; ULONGLONG now = GetTickCount64(); int changed;
    EnterCriticalSection(&g_cs);
    changed = strcmp(j->stage, stage) != 0;
    j->progress = p; _snprintf(j->stage, sizeof j->stage - 1, "%s", stage);
    if (j->state == S_RUNNING && (now - j->last_emit >= 100 || (changed && now - j->last_emit >= 100))) {
        j->last_emit = now;
        LeaveCriticalSection(&g_cs);
        emit_update(j);
        return;
    }
    LeaveCriticalSection(&g_cs);
}

static void run_pdf_job(job_t *j) {
    cv_ctx ctx; int skipped = 0; cv_code rc; cv_pdf_outputs po;
    EnterCriticalSection(&g_cs);
    if (j->cancel) { LeaveCriticalSection(&g_cs); j->err.code = CV_OK; finalize(j, S_CANCELLED); return; }
    j->state = S_RUNNING; j->progress = 0.0; _snprintf(j->stage, sizeof j->stage - 1, "%s", "read"); j->last_emit = GetTickCount64();
    LeaveCriticalSection(&g_cs);
    emit_update(j);

    memset(&ctx, 0, sizeof ctx);
    ctx.cancel = &j->cancel; ctx.on_progress = on_progress; ctx.user = j;
    cv_error_clear(&j->err);
    memset(&po, 0, sizeof po);
    rc = cv_pdf_run(j->op, &j->out, cv_winrt_services(), &ctx, &po, &skipped, &j->err);
    EnterCriticalSection(&g_cs);   /* jobs_active_json reads these fields */
    j->warn = ctx.warn;
    j->pout = po;
    j->output = po.primary;
    LeaveCriticalSection(&g_cs);
    if (rc == CV_OK) finalize(j, skipped ? S_SKIPPED : S_DONE);
    else if (rc == CV_E_CANCELLED) finalize(j, S_CANCELLED);
    else finalize(j, S_FAILED);
}

static void run_job(job_t *j) {
    cv_job cj; cv_ctx ctx; char *output = NULL; int skipped = 0; cv_code rc;
    if (j->op) { run_pdf_job(j); return; }
    EnterCriticalSection(&g_cs);
    if (j->cancel) { LeaveCriticalSection(&g_cs); j->err.code = CV_OK; finalize(j, S_CANCELLED); return; }
    j->state = S_RUNNING; j->progress = 0.0; _snprintf(j->stage, sizeof j->stage - 1, "%s", "decode"); j->last_emit = GetTickCount64();
    LeaveCriticalSection(&g_cs);
    emit_update(j);

    memset(&ctx, 0, sizeof ctx);
    ctx.cancel = &j->cancel; ctx.on_progress = on_progress; ctx.user = j; ctx.lo_path = j->lo_path;
    cj.inputs = (const char *const *)j->inputs; cj.n_inputs = j->n_inputs; cj.target = j->target; cj.opts = j->opts;
    cv_error_clear(&j->err);
    rc = cv_run_job(&cj, &j->out, &ctx, &output, &skipped, &j->err);
    j->warn = ctx.warn;
    j->output = output;
    if (rc == CV_OK) finalize(j, skipped ? S_SKIPPED : S_DONE);
    else if (rc == CV_E_CANCELLED) finalize(j, S_CANCELLED);
    else finalize(j, S_FAILED);
}

static DWORD WINAPI worker(LPVOID p) {
    (void)p;
    cv_wic_init_thread();
    EnterCriticalSection(&g_cs);
    for (;;) {
        job_t *j;
        while (!g_stop && (!g_qhead || g_running >= g_max_parallel)) SleepConditionVariableCS(&g_cv, &g_cs, INFINITE);
        if (g_stop) break;
        j = g_qhead; g_qhead = j->next; if (!g_qhead) g_qtail = NULL; j->next = NULL;
        g_running++;
        LeaveCriticalSection(&g_cs);
        run_job(j);
        EnterCriticalSection(&g_cs);
        g_running--;
        WakeAllConditionVariable(&g_cv);
    }
    LeaveCriticalSection(&g_cs);
    return 0;
}

void jobs_init(void) {
    int i;
    if (g_init) return;
    InitializeCriticalSection(&g_cs);
    InitializeConditionVariable(&g_cv);
    g_init = 1;
    cv_reserve_hook = jobs_note_output;
    for (i = 0; i < 4; i++) g_threads[i] = CreateThread(NULL, 0, worker, NULL, 0, NULL);
}

void jobs_set_parallel(int n) {
    if (n < 1) n = 1;
    if (n > 4) n = 4;
    EnterCriticalSection(&g_cs);
    g_max_parallel = n;
    WakeAllConditionVariable(&g_cv);
    LeaveCriticalSection(&g_cs);
}

void jobs_submit(const job_request *reqs, int n, const cv_outspec *out, const char *lo_path, const char *watch_rule_id, char *batch_id, char (*job_ids)[16]) {
    batch_t *b = (batch_t *)calloc(1, sizeof *b); job_t **made = (job_t **)calloc((size_t)n, sizeof(job_t *)); int i, k;
    _snprintf(b->id, sizeof b->id - 1, "b_%ld", InterlockedIncrement(&g_batch_seq));
    b->total = n; b->start = GetTickCount64();
    strcpy(batch_id, b->id);
    for (i = 0; i < n; i++) {
        job_t *j = (job_t *)calloc(1, sizeof *j);
        j->n_inputs = reqs[i].n_inputs;
        j->inputs = (char **)calloc((size_t)j->n_inputs, sizeof(char *));
        for (k = 0; k < j->n_inputs; k++) { j->inputs[k] = cv_norm_path(reqs[i].inputs[k]); if (!j->inputs[k]) j->inputs[k] = _strdup(reqs[i].inputs[k]); }
        j->target = reqs[i].target; j->opts = reqs[i].opts; j->out = *out;
        j->lo_path = lo_path && *lo_path ? _strdup(lo_path) : NULL;
        j->watch_rule = watch_rule_id ? _strdup(watch_rule_id) : NULL;
        j->state = S_QUEUED; j->progress = 0.0; strcpy(j->stage, "queued");
        j->batch = b; strcpy(j->batch_id, b->id);
        _snprintf(j->id, sizeof j->id - 1, "j_%ld", InterlockedIncrement(&g_job_seq));
        strcpy(job_ids[i], j->id);
        made[i] = j;
    }
    for (i = 0; i < n; i++) emit_update(made[i]);   /* not yet visible to any other thread */
    EnterCriticalSection(&g_cs);
    b->next = g_batches; g_batches = b;
    for (i = 0; i < n; i++) {
        job_t *j = made[i];
        j->anext = g_active; g_active = j;
        if (g_qtail) g_qtail->next = j; else g_qhead = j;
        g_qtail = j;
    }
    WakeAllConditionVariable(&g_cv);
    LeaveCriticalSection(&g_cs);
    free(made);
}

/* Single-job batch for a pdf.run operation. Takes ownership of `op`. */
void jobs_submit_pdf(cv_pdf_op *op, const cv_outspec *out, char *batch_id, char *job_id) {
    batch_t *b = (batch_t *)calloc(1, sizeof *b); job_t *j = (job_t *)calloc(1, sizeof *j);
    const char *const *ins = NULL; int i, n = cv_pdf_op_inputs(op, &ins);
    _snprintf(b->id, sizeof b->id - 1, "b_%ld", InterlockedIncrement(&g_batch_seq));
    b->total = 1; b->start = GetTickCount64();
    strcpy(batch_id, b->id);
    j->op = op; j->n_inputs = n;
    j->inputs = (char **)calloc(n > 0 ? (size_t)n : 1, sizeof(char *));
    for (i = 0; i < n; i++) { j->inputs[i] = cv_norm_path(ins[i]); if (!j->inputs[i]) j->inputs[i] = _strdup(ins[i]); }
    j->target = CV_T_PDF; j->out = *out;
    j->state = S_QUEUED; j->progress = 0.0; strcpy(j->stage, "queued");
    j->batch = b; strcpy(j->batch_id, b->id);
    _snprintf(j->id, sizeof j->id - 1, "j_%ld", InterlockedIncrement(&g_job_seq));
    strcpy(job_id, j->id);
    emit_update(j);   /* not yet visible to any other thread */
    EnterCriticalSection(&g_cs);
    b->next = g_batches; g_batches = b;
    j->anext = g_active; g_active = j;
    if (g_qtail) g_qtail->next = j; else g_qhead = j;
    g_qtail = j;
    WakeAllConditionVariable(&g_cv);
    LeaveCriticalSection(&g_cs);
}

int jobs_cancel(const char *batch_id, const char *job_id) {
    job_t *j, *cancel_now[1024]; int n_now = 0, count = 0, i;
    EnterCriticalSection(&g_cs);
    for (j = g_active; j; j = j->anext) {
        int match = (job_id && !strcmp(j->id, job_id)) || (batch_id && !strcmp(j->batch->id, batch_id));
        if (!match) continue;
        count++;
        if (j->state == S_QUEUED && n_now < 1024) {
            /* remove from queue */
            job_t **pp = &g_qhead, *prev = NULL;
            while (*pp && *pp != j) { prev = *pp; pp = &(*pp)->next; }
            if (*pp) { *pp = j->next; if (g_qtail == j) g_qtail = prev; j->next = NULL; cancel_now[n_now++] = j; }
            else InterlockedExchange(&j->cancel, 1);
        } else InterlockedExchange(&j->cancel, 1);
    }
    LeaveCriticalSection(&g_cs);
    for (i = 0; i < n_now; i++) { cv_error_clear(&cancel_now[i]->err); finalize(cancel_now[i], S_CANCELLED); }
    return count;
}

yyjson_mut_val *jobs_active_json(yyjson_mut_doc *d) {
    yyjson_mut_val *arr = yyjson_mut_arr(d); job_t *j;
    EnterCriticalSection(&g_cs);
    for (j = g_active; j; j = j->anext) {
        cv_jobupdate u;
        memset(&u, 0, sizeof u);
        u.batch_id = j->batch_id; u.watch_rule_id = j->watch_rule; u.job_id = j->id; u.inputs = (const char *const *)j->inputs; u.n_inputs = j->n_inputs; u.target = j->target;
        u.state = k_state[j->state]; u.progress = j->progress; u.stage = j->stage; u.warn = &j->warn;
        fill_pdf_fields(j, &u);
        yyjson_mut_arr_add_val(arr, cv_jobupdate_json(d, &u));
    }
    LeaveCriticalSection(&g_cs);
    return arr;
}

void jobs_shutdown(void) {
    job_t *j; int i; DWORD t0;
    if (!g_init) return;
    EnterCriticalSection(&g_cs);
    g_stop = 1;
    for (j = g_active; j; j = j->anext) InterlockedExchange(&j->cancel, 1);
    WakeAllConditionVariable(&g_cv);
    LeaveCriticalSection(&g_cs);
    t0 = GetTickCount();
    for (i = 0; i < 4; i++) {
        DWORD left = GetTickCount() - t0 >= 3000 ? 0 : 3000 - (GetTickCount() - t0);
        if (g_threads[i]) { WaitForSingleObject(g_threads[i], left); CloseHandle(g_threads[i]); g_threads[i] = NULL; }
    }
}
