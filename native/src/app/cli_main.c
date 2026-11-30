/* c-onversor-cli: headless front end for the engine (tests and review). */
#include "engine.h"
#include "cv_pdf.h"
#include "cv_winrt.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

static void usage(void) {
    fputs("usage:\n  c-onversor-cli caps\n  c-onversor-cli inspect [--purpose convert|pdf] <path>...\n"
          "  c-onversor-cli convert --to <target> [--out <dir>] [--conflict rename|overwrite|skip]\n"
          "                         [--options '<ConvertOptions JSON>'] [--combine] <input>...\n"
          "  c-onversor-cli pdf-info <path>\n"
          "  c-onversor-cli pdf-run (--op '<PdfOperation JSON>' | --op-file <file.json>) [--out <dir>]\n"
          "                         [--conflict rename|overwrite|skip]\n"
          "  c-onversor-cli pdf-render <path> <page> <width> <out.png>\n", stderr);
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

static int print_error_json(const cv_error *e) {
    yyjson_mut_doc *d = yyjson_mut_doc_new(NULL); yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_val(d, o, "error", cv_error_json(d, e));
    print_doc(d); yyjson_mut_doc_free(d);
    return 1;
}

static int cmd_pdf_info(int argc, char **argv) {
    cv_pdf_info info; cv_error err; uint64_t size = 0; yyjson_mut_doc *d; char *np;
    if (argc < 3) { usage(); return 2; }
    cv_error_clear(&err);
    if (cv_pdf_get_info(argv[2], &info, &err) != CV_OK) return print_error_json(&err);
    cv_file_size(argv[2], &size, &err);
    np = cv_norm_path(argv[2]);
    d = yyjson_mut_doc_new(NULL);
    yyjson_mut_doc_set_root(d, cv_pdf_info_json(d, np ? np : argv[2], size, &info));
    print_doc(d); yyjson_mut_doc_free(d);
    free(np); cv_pdf_info_free(&info);
    return 0;
}

static int cmd_pdf_render(int argc, char **argv) {
    cv_error err; yyjson_mut_doc *d; yyjson_mut_val *o;
    if (argc < 6) { usage(); return 2; }
    cv_error_clear(&err);
    if (cv_winrt_render_png_file(argv[2], atoi(argv[3]), atoi(argv[4]), argv[5], &err) != CV_OK) return print_error_json(&err);
    d = yyjson_mut_doc_new(NULL); o = yyjson_mut_obj(d);
    yyjson_mut_doc_set_root(d, o);
    yyjson_mut_obj_add_strcpy(d, o, "output", argv[5]);
    print_doc(d); yyjson_mut_doc_free(d);
    return 0;
}

static int cmd_pdf_run(int argc, char **argv) {
    const char *op_json = NULL, *op_file = NULL; cv_outspec out; int i; yyjson_doc *jd = NULL; cv_pdf_op *op = NULL;
    cv_error err; cv_ctx ctx; cv_pdf_outputs outs; int skipped = 0; cv_code rc; cv_jobupdate u; char *js; uint8_t *fbuf = NULL; size_t fn = 0;
    const char *const *inputs = NULL; int ninputs; cv_warnings none;
    memset(&out, 0, sizeof out); memset(&ctx, 0, sizeof ctx); memset(&none, 0, sizeof none);
    for (i = 2; i < argc; i++) {
        if (!strcmp(argv[i], "--op") && i + 1 < argc) op_json = argv[++i];
        else if (!strcmp(argv[i], "--op-file") && i + 1 < argc) op_file = argv[++i];
        else if (!strcmp(argv[i], "--out") && i + 1 < argc) { out.mode = 1; strncpy(out.folder, argv[++i], sizeof out.folder - 1); }
        else if (!strcmp(argv[i], "--conflict") && i + 1 < argc) {
            const char *c = argv[++i];
            if (!strcmp(c, "rename")) out.conflict = 0; else if (!strcmp(c, "overwrite")) out.conflict = 1; else if (!strcmp(c, "skip")) out.conflict = 2;
            else { usage(); return 2; }
        } else { usage(); return 2; }
    }
    if ((!op_json && !op_file) || (op_json && op_file)) { usage(); return 2; }
    cv_error_clear(&err);
    if (op_file) {
        if (cv_read_file(op_file, (size_t)64 << 20, &fbuf, &fn, &err) != CV_OK) { fprintf(stderr, "cannot read --op-file: %s\n", err.message); return 2; }
        jd = yyjson_read((const char *)fbuf, fn, 0);
    } else jd = yyjson_read(op_json, strlen(op_json), 0);
    if (!jd) { fprintf(stderr, "invalid operation JSON\n"); free(fbuf); return 2; }
    rc = cv_pdf_op_from_json(yyjson_doc_get_root(jd), &op, &err);
    yyjson_doc_free(jd); free(fbuf);
    if (rc != CV_OK) { fprintf(stderr, "invalid operation: %s (field %s)\n", err.message, err.field); return 2; }
    ninputs = cv_pdf_op_inputs(op, &inputs);
    memset(&outs, 0, sizeof outs);
    rc = cv_pdf_run(op, &out, cv_winrt_services(), &ctx, &outs, &skipped, &err);
    memset(&u, 0, sizeof u);
    u.batch_id = "b_1"; u.job_id = "j_1"; u.inputs = inputs; u.n_inputs = ninputs; u.target = CV_T_PDF;
    u.state = rc == CV_OK ? (skipped ? "skipped" : "done") : (rc == CV_E_CANCELLED ? "cancelled" : "failed");
    u.progress = rc == CV_OK ? 1.0 : 0.0; u.stage = "done"; u.output = outs.primary; u.err = rc == CV_OK ? NULL : &err; u.warn = &ctx.warn;
    u.tool = cv_pdf_op_tool(op);
    if (outs.n_files > 1 || (outs.n_files == 1 && outs.primary && !cv_path_equal(outs.primary, outs.files[0]))) {
        u.outputs = (const char *const *)outs.files; u.n_outputs = outs.n_files;   /* multi-file results only */
    }
    js = cv_jobupdate_to_json(&u);
    if (js) { fputs(js, stdout); fputc('\n', stdout); free(js); }
    cv_pdf_outputs_free(&outs);
    cv_pdf_op_free(op);
    cv_winrt_shutdown();
    return rc == CV_OK ? 0 : 1;
}

static int cli_main(int argc, wchar_t **wargv) {
    char **argv = utf8_args(argc, wargv); const char *cmd;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    if (argc < 2) { usage(); return 2; }
    cmd = argv[1];
    if (!strcmp(cmd, "caps")) {
        yyjson_mut_doc *d = yyjson_mut_doc_new(NULL);
        yyjson_mut_val *root = cv_capabilities_json(d, NULL, 0);
        yyjson_mut_doc_set_root(d, root);
        yyjson_mut_obj_add_val(d, root, "ocr", cv_winrt_ocr_caps_json(d));
        print_doc(d); yyjson_mut_doc_free(d);
        return 0;
    }
    if (!strcmp(cmd, "pdf-info")) return cmd_pdf_info(argc, argv);
    if (!strcmp(cmd, "pdf-run")) return cmd_pdf_run(argc, argv);
    if (!strcmp(cmd, "pdf-render")) return cmd_pdf_render(argc, argv);
    if (!strcmp(cmd, "inspect")) {
        cv_inspect_result r; yyjson_mut_doc *d;
        int first = 2, pdf_only = 0;
        if (argc >= 4 && !strcmp(argv[2], "--purpose")) {
            if (!strcmp(argv[3], "pdf")) pdf_only = 1; else if (strcmp(argv[3], "convert")) { usage(); return 2; }
            first = 4;
        }
        if (argc <= first) { usage(); return 2; }
        cv_inspect_paths_purpose((const char *const *)(argv + first), (size_t)(argc - first), 1, pdf_only, NULL, &r);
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

/* Exit through the WinRT bridge: skips DLL detach, where Direct2D (Windows.Data.Pdf) can fault on some GPU drivers. */
int wmain(int argc, wchar_t **wargv) {
    cv_winrt_exit_process(cli_main(argc, wargv));
    return 0;
}
