/* c-onversor-cli: headless front end for the engine (tests and review). */
#include "engine.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static void usage(void) {
    fputs("usage:\n  c-onversor-cli caps\n  c-onversor-cli inspect <path>...\n"
          "  c-onversor-cli convert --to <target> [--out <dir>] [--conflict rename|overwrite|skip]\n"
          "                         [--options '<ConvertOptions JSON>'] [--combine] <input>...\n", stderr);
}

static void print_doc(yyjson_mut_doc *d) {
    char *s = cv_json_dup(d);
    if (s) { fputs(s, stdout); fputc('\n', stdout); free(s); }
}

static char **utf8_args(int argc, wchar_t **argv) {
    char **a = (char **)calloc((size_t)argc + 1, sizeof(char *)); int i;
    for (i = 0; i < argc; i++) a[i] = cv_w_to_utf8(argv[i]);
    return a;
}

int wmain(int argc, wchar_t **wargv) {
    char **argv = utf8_args(argc, wargv); const char *cmd;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (argc < 2) { usage(); return 2; }
    cmd = argv[1];
    if (!strcmp(cmd, "caps")) {
        yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
        yyjson_mut_doc_set_root(d, cv_capabilities_json(d, NULL, 0));
        print_doc(d); yyjson_mut_doc_free(d);
        return 0;
    }
    if (!strcmp(cmd, "inspect")) {
        cv_inspect_result r; yyjson_mut_doc *d;
        if (argc < 3) { usage(); return 2; }
        cv_inspect_paths((const char *const *)(argv + 2), (size_t)(argc - 2), 1, NULL, &r);
        d = yyjson_mut_doc_new(NULL);
        yyjson_mut_doc_set_root(d, cv_inspect_json(d, &r));
        print_doc(d); yyjson_mut_doc_free(d); cv_inspect_result_free(&r);
        return 0;
    }
    if (!strcmp(cmd, "convert")) {
        cv_target target = CV_T_PNG; int have_target = 0, combine = 0, i, ninputs = 0, failed = 0;
        cv_outspec out; cv_options opts; const char **inputs = (const char **)calloc((size_t)argc, sizeof(char *));
        const char *options_json = NULL;
        memset(&out, 0, sizeof out);
        cv_options_defaults(&opts);
        for (i = 2; i < argc; i++) {
            if (!strcmp(argv[i], "--to") && i + 1 < argc) { if (!cv_target_parse(argv[++i], &target)) { fprintf(stderr, "unknown target: %s\n", argv[i]); return 2; } have_target = 1; }
            else if (!strcmp(argv[i], "--out") && i + 1 < argc) { out.mode = 1; strncpy(out.folder, argv[++i], sizeof out.folder - 1); }
            else if (!strcmp(argv[i], "--conflict") && i + 1 < argc) {
                const char *c = argv[++i];
                if (!strcmp(c, "rename")) out.conflict = 0; else if (!strcmp(c, "overwrite")) out.conflict = 1; else if (!strcmp(c, "skip")) out.conflict = 2;
                else { usage(); return 2; }
            }
            else if (!strcmp(argv[i], "--options") && i + 1 < argc) options_json = argv[++i];
            else if (!strcmp(argv[i], "--combine")) combine = 1;
            else if (argv[i][0] == '-' && argv[i][1] == '-') { usage(); return 2; }
            else inputs[ninputs++] = argv[i];
        }
        if (!have_target || ninputs == 0) { usage(); return 2; }
        if (options_json) {
            yyjson_doc *od = yyjson_read(options_json, strlen(options_json), 0); cv_error e;
            cv_error_clear(&e);
            if (!od || cv_options_apply_json(&opts, yyjson_doc_get_root(od), &e) != CV_OK) { fprintf(stderr, "invalid --options: %s\n", od ? e.message : "bad JSON"); return 2; }
            yyjson_doc_free(od);
        }
        {
            int njobs = combine ? 1 : ninputs;
            for (i = 0; i < njobs; i++) {
                cv_job job; cv_ctx ctx; cv_error err; char *output = NULL; int skipped = 0; cv_code rc; char jid[32];
                const char *single[1]; cv_jobupdate u; char *js;
                memset(&ctx, 0, sizeof ctx); cv_error_clear(&err);
                job.opts = opts; job.target = target;
                if (combine) { job.inputs = inputs; job.n_inputs = ninputs; } else { single[0] = inputs[i]; job.inputs = single; job.n_inputs = 1; }
                rc = cv_run_job(&job, &out, &ctx, &output, &skipped, &err);
                _snprintf(jid, sizeof jid, "j_%d", i + 1);
                memset(&u, 0, sizeof u);
                u.batch_id = "b_1"; u.job_id = jid; u.inputs = job.inputs; u.n_inputs = job.n_inputs; u.target = target;
                u.state = rc == CV_OK ? (skipped ? "skipped" : "done") : (rc == CV_E_CANCELLED ? "cancelled" : "failed");
                u.progress = rc == CV_OK ? 1.0 : 0.0; u.stage = "done"; u.output = output; u.err = rc == CV_OK ? NULL : &err; u.warn = &ctx.warn;
                js = cv_jobupdate_to_json(&u);
                if (js) { fputs(js, stdout); fputc('\n', stdout); free(js); }
                if (rc != CV_OK) failed = 1;
                free(output);
            }
        }
        return failed ? 1 : 0;
    }
    usage();
    return 2;
}
