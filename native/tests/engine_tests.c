/* Unit tests for the C-onversor engine (CSV, inference, YAML, encodings, options, naming). */
#include "engine.h"
#include "data_internal.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int g_fail, g_total;
#define CHECK(c) do { g_total++; if (!(c)) { g_fail++; printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #c); } } while (0)
#define CHECK_STR(a, b) do { const char *a_ = (a), *b_ = (b); g_total++; if (!a_ || strcmp(a_, b_)) { g_fail++; printf("FAIL %s:%d: got [%s] want [%s]\n", __FILE__, __LINE__, a_ ? a_ : "(null)", b_); } } while (0)

static char g_dir[1100];
static int g_n;

static void put_file(const char *path, const void *data, size_t n) {
    wchar_t *w = cv_wpath(path); cv_error e;
    cv_write_file_w(w, data, n, &e);
    free(w);
}

/* Convert `content` (written as input.<ext>) to `target`; returns output text (malloc) and fills code/warnings. */
static char *run(const char *ext, const void *content, size_t n, cv_target target, const char *opts_json, cv_code *code, cv_warnings *warn) {
    char in[1200], out[1200]; cv_job job; cv_outspec os; cv_ctx ctx; cv_error err; char *output = NULL; int skipped = 0; const char *inputs[1];
    cv_options o; char *res = NULL; uint8_t *buf; size_t bn;
    _snprintf(in, sizeof in - 1, "%s\\in%d.%s", g_dir, ++g_n, ext);
    _snprintf(out, sizeof out - 1, "%s\\out%d", g_dir, g_n);
    put_file(in, content, n);
    cv_options_defaults(&o);
    if (opts_json) {
        yyjson_doc *d = yyjson_read(opts_json, strlen(opts_json), 0);
        cv_code rc = cv_options_apply_json(&o, yyjson_doc_get_root(d), &err);
        yyjson_doc_free(d);
        if (rc != CV_OK) { *code = rc; return NULL; }
    }
    memset(&os, 0, sizeof os); os.mode = 1; strcpy(os.folder, out); os.conflict = 1;
    memset(&ctx, 0, sizeof ctx);
    inputs[0] = in; job.inputs = inputs; job.n_inputs = 1; job.target = target; job.opts = o;
    cv_error_clear(&err);
    *code = cv_run_job(&job, &os, &ctx, &output, &skipped, &err);
    if (warn) *warn = ctx.warn;
    if (*code == CV_OK && output) {
        if (cv_read_file(output, 1 << 28, &buf, &bn, &err) == CV_OK) { res = (char *)buf; }
    }
    free(output);
    return res;
}

static char *run_s(const char *ext, const char *content, cv_target t, const char *opts, cv_code *code, cv_warnings *w) {
    return run(ext, content, strlen(content), t, opts, code, w);
}

/* compact JSON of a JSON text, for easy comparison */
static char *compact(const char *json) {
    yyjson_doc *d = yyjson_read(json, strlen(json), 0); char *s;
    if (!d) return _strdup("<invalid>");
    s = yyjson_write(d, 0, NULL);
    yyjson_doc_free(d);
    return s;
}

static void expect_json(const char *ext, const char *in, const char *opts, const char *want) {
    cv_code c; char *o = run_s(ext, in, CV_T_JSON, opts, &c, NULL); char *cp;
    CHECK(c == CV_OK);
    cp = o ? compact(o) : _strdup("<none>");
    CHECK_STR(cp, want);
    free(cp); free(o);
}

static int has_warn(const cv_warnings *w, const char *id) { int i; for (i = 0; i < w->n; i++) if (!strcmp(w->ids[i], id)) return 1; return 0; }

static void test_csv(void) {
    expect_json("csv", "a,b\n1,2\n", NULL, "[{\"a\":1,\"b\":2}]");
    expect_json("csv", "a,b\r\n\"x,y\",\"he said \"\"hi\"\"\"\r\n", NULL, "[{\"a\":\"x,y\",\"b\":\"he said \\\"hi\\\"\"}]");
    expect_json("csv", "a,b\n\"l1\nl2\",z", NULL, "[{\"a\":\"l1\\nl2\",\"b\":\"z\"}]");
    expect_json("csv", "\xEF\xBB\xBF" "a;b\n1;2\n", NULL, "[{\"a\":1,\"b\":2}]");          /* BOM + auto semicolon */
    expect_json("csv", "a,b,c\n1,2\n", NULL, "[{\"a\":1,\"b\":2,\"c\":null}]");             /* ragged: padded */
    expect_json("csv", "a,,a\n1,2,3\n", NULL, "[{\"a\":1,\"col_2\":2,\"col_3\":3}]");        /* empty / duplicate header */
    expect_json("csv", "a\tb\n1\t2\n", NULL, "[{\"a\":1,\"b\":2}]");                         /* tab auto */
    expect_json("csv", "a|b\n1|2\n", NULL, "[{\"a\":1,\"b\":2}]");                           /* pipe auto */
    expect_json("csv", "a,b\n1,2\n", "{\"data\":{\"csvHeader\":false}}", "[[\"a\",\"b\"],[1,2]]");
    expect_json("csv", "a,b\n\n1,2\n\n", NULL, "[{\"a\":1,\"b\":2}]");                       /* blank lines skipped */
    expect_json("csv", "", NULL, "[]");
    expect_json("csv", "a,b\n1,\"\"\n", NULL, "[{\"a\":1,\"b\":null}]");
    expect_json("csv", "a;b\n1,5;2\n", NULL, "[{\"a\":\"1,5\",\"b\":2}]");                   /* decimal comma stays string */
    expect_json("csv", "n\n007\n", "{\"data\":{\"inferTypes\":false}}", "[{\"n\":\"007\"}]");
    { /* invalid UTF-8 (cp1252) falls back with a warning */
        cv_code c; cv_warnings w; char *o = run("csv", "n\nJo\xE3o\n", 7, CV_T_JSON, NULL, &c, &w);
        CHECK(c == CV_OK); CHECK(has_warn(&w, "encoding_fallback"));
        CHECK(o && strstr(o, "Jo\xC3\xA3o") != NULL);
        free(o);
    }
}

static void test_infer(void) {
    double d; int64_t i; int isint;
    CHECK(cv_infer_number("0", &d, &i, &isint) && isint && i == 0);
    CHECK(cv_infer_number("-7", &d, &i, &isint) && isint && i == -7);
    CHECK(cv_infer_number("1234.5", &d, &i, &isint) && !isint && d == 1234.5);
    CHECK(cv_infer_number("1e3", &d, &i, &isint) && !isint && d == 1000.0);
    CHECK(cv_infer_number("-0.5E-2", &d, &i, &isint));
    CHECK(cv_infer_number("123456789012345", &d, &i, &isint));       /* 15 digits */
    CHECK(!cv_infer_number("1234567890123456", &d, &i, &isint));     /* 16 digits */
    CHECK(!cv_infer_number("007", &d, &i, &isint));
    CHECK(!cv_infer_number("01310-100", &d, &i, &isint));
    CHECK(!cv_infer_number("12,50", &d, &i, &isint));
    CHECK(!cv_infer_number("+5", &d, &i, &isint));
    CHECK(!cv_infer_number(".5", &d, &i, &isint));
    CHECK(!cv_infer_number("5.", &d, &i, &isint));
    CHECK(!cv_infer_number("1e", &d, &i, &isint));
    CHECK(!cv_infer_number("", &d, &i, &isint));
    CHECK(!cv_infer_number("0x10", &d, &i, &isint));
    expect_json("csv", "v\ntrue\nfalse\nTrue\n\n", NULL, "[{\"v\":true},{\"v\":false},{\"v\":\"True\"}]");
}

static void test_yaml(void) {
    expect_json("yaml", "a: yes\nb: ~\nc: null\nd: 8080\ne: \"1.0\"\nf: 1.5\ng: 0x1F\nh: 0o17\ni: .inf\nj: true\nk: 'true'\n", NULL,
                "{\"a\":\"yes\",\"b\":null,\"c\":null,\"d\":8080,\"e\":\"1.0\",\"f\":1.5,\"g\":31,\"h\":15,\"i\":\".inf\",\"j\":true,\"k\":\"true\"}");
    expect_json("yaml", "a: 1\nb:\n", NULL, "{\"a\":1,\"b\":null}");
    expect_json("yaml", "base: &b\n  x: 1\n  y: 2\nd:\n  <<: *b\n  y: 3\n", NULL, "{\"base\":{\"x\":1,\"y\":2},\"d\":{\"y\":3,\"x\":1}}");
    expect_json("yaml", "m1: &a {p: 1}\nm2: &b {q: 2}\nd:\n  <<: [*a, *b]\n  r: 3\n", NULL, "{\"m1\":{\"p\":1},\"m2\":{\"q\":2},\"d\":{\"r\":3,\"p\":1,\"q\":2}}");
    expect_json("yaml", "- 1\n- [a, b]\n- {k: v}\n", NULL, "[1,[\"a\",\"b\"],{\"k\":\"v\"}]");
    expect_json("yaml", "1: one\ntrue: t\n", NULL, "{\"1\":\"one\",\"true\":\"t\"}");               /* non-string keys */
    expect_json("yaml", "s: |\n  line1\n  line2\n", NULL, "{\"s\":\"line1\\nline2\\n\"}");
    expect_json("yaml", "a: !!str 123\n", NULL, "{\"a\":\"123\"}");
    { cv_code c; cv_warnings w; char *o = run_s("yaml", "a: 1\n---\nb: 2\n", CV_T_JSON, NULL, &c, &w);
      CHECK(c == CV_OK); CHECK(has_warn(&w, "multi_document")); { char *cp = compact(o); CHECK_STR(cp, "[{\"a\":1},{\"b\":2}]"); free(cp); } free(o); }
    { /* billion laughs: must be refused, not expanded */
        cv_code c; char *o = run_s("yaml",
            "a: &a [x,x,x,x,x,x,x,x,x]\nb: &b [*a,*a,*a,*a,*a,*a,*a,*a,*a]\nc: &c [*b,*b,*b,*b,*b,*b,*b,*b,*b]\n"
            "d: &d [*c,*c,*c,*c,*c,*c,*c,*c,*c]\ne: &e [*d,*d,*d,*d,*d,*d,*d,*d,*d]\nf: &f [*e,*e,*e,*e,*e,*e,*e,*e,*e]\n"
            "g: &g [*f,*f,*f,*f,*f,*f,*f,*f,*f]\n", CV_T_JSON, NULL, &c, NULL);
        CHECK(c == CV_E_LIMIT_EXCEEDED); free(o);
    }
    { /* nesting limit */
        char *deep = (char *)malloc(2000); cv_code c; char *o; int i;
        for (i = 0; i < 600; i++) deep[i] = '[';
        deep[600] = 0; strcat(deep, "]");
        o = run_s("yaml", deep, CV_T_JSON, NULL, &c, NULL);
        CHECK(c == CV_E_LIMIT_EXCEEDED || c == CV_E_DECODE_FAILED); free(o); free(deep);
    }
    { cv_code c; char *o = run_s("yaml", "a: [1, 2\n", CV_T_JSON, NULL, &c, NULL); CHECK(c == CV_E_DECODE_FAILED); free(o); }
}

static void test_json(void) {
    cv_code c; char *o;
    { char *deep = (char *)malloc(1500); int i; for (i = 0; i < 600; i++) deep[i] = '['; for (i = 0; i < 600; i++) deep[600 + i] = ']'; deep[1200] = 0;
      o = run_s("json", deep, CV_T_YAML, NULL, &c, NULL); CHECK(c == CV_E_LIMIT_EXCEEDED); free(o); free(deep); }
    o = run_s("json", "{\"a\":1}", CV_T_CSV, NULL, &c, NULL); CHECK(c == CV_E_UNSUPPORTED_STRUCTURE); free(o);
    o = run_s("json", "[1,2]", CV_T_CSV, NULL, &c, NULL); CHECK(c == CV_E_UNSUPPORTED_STRUCTURE); free(o);
    o = run_s("json", "[{\"a\":1},[2]]", CV_T_CSV, NULL, &c, NULL); CHECK(c == CV_E_UNSUPPORTED_STRUCTURE); free(o);
    o = run_s("json", "[1,", CV_T_CSV, NULL, &c, NULL); CHECK(c == CV_E_DECODE_FAILED); free(o);
    o = run_s("json", "[{\"a\":1,\"b\":\"x,y\"},{\"c\":null,\"a\":true}]", CV_T_CSV, NULL, &c, NULL);
    CHECK(c == CV_OK); CHECK_STR(o, "a,b,c\r\n1,\"x,y\",\r\ntrue,,\r\n"); free(o);
    o = run_s("json", "[[1,\"a;b\"],[2,3]]", CV_T_CSV, "{\"data\":{\"csvOutputDelimiter\":\";\",\"csvOutputBom\":true}}", &c, NULL);
    CHECK(c == CV_OK); CHECK_STR(o, "\xEF\xBB\xBF" "1;\"a;b\"\r\n2;3\r\n"); free(o);
    o = run_s("json", "[{\"a\":1}]", CV_T_XLSX, NULL, &c, NULL); CHECK(c == CV_OK && o && o[0] == 'P' && o[1] == 'K'); free(o);
}

static void test_yaml_quoting(void) {
    static const char *tricky[] = {"true", "false", "no", "yes", "null", "~", "123", "1.5", "", " lead", "trail ", "a: b", "x #y", "-dash", "0x1F", ".inf",
                                   "line1\nline2", "tab\there", "quote\"inside", "back\\slash", "plain text", "Olá Mundo", "2024-01-01", "- item", "[x]", "{y}", "*a", "&b", "!t", "%p", "@a", "`b", "'s'", "key:", "on", "Off", "y", "N"};
    size_t i;
    for (i = 0; i < sizeof tricky / sizeof tricky[0]; i++) {
        yyjson_mut_doc *d = yyjson_mut_doc_new(NULL); yyjson_mut_val *arr = yyjson_mut_arr(d), *obj = yyjson_mut_obj(d);
        char *json, *back, *want; cv_code c; char *y;
        yyjson_mut_arr_add_strcpy(d, arr, tricky[i]);
        yyjson_mut_obj_add_strcpy(d, obj, tricky[i], tricky[i]);
        yyjson_mut_arr_add_val(arr, obj);
        yyjson_mut_doc_set_root(d, arr);
        json = yyjson_mut_write(d, 0, NULL);
        want = compact(json);
        y = run_s("json", json, CV_T_YAML, NULL, &c, NULL);
        CHECK(c == CV_OK);
        if (y) {
            cv_code c2; char *j2 = run_s("yaml", y, CV_T_JSON, NULL, &c2, NULL);
            CHECK(c2 == CV_OK);
            back = j2 ? compact(j2) : _strdup("<none>");
            if (strcmp(back, want)) printf("  round trip mismatch for [%s]\n  yaml:\n%s\n", tricky[i], y);
            CHECK_STR(back, want);
            free(back); free(j2);
        }
        free(y); free(json); free(want); yyjson_mut_doc_free(d);
    }
}

static void test_text(void) {
    { /* cp1252 -> utf-8 with LF */
        cv_code c; cv_warnings w; char *o = run("txt", "Ol\xE1, \x80 \x97 x\r\ny\r\n", 14, CV_T_TEXT, "{\"text\":{\"encoding\":\"utf-8\",\"eol\":\"lf\"}}", &c, &w);
        CHECK(c == CV_OK); CHECK(has_warn(&w, "encoding_fallback"));
        CHECK_STR(o, "Ol\xC3\xA1, \xE2\x82\xAC \xE2\x80\x94 x\ny\n"); free(o);
    }
    { /* utf-16le BOM -> cp1252 */
        static const uint8_t src[] = {0xFF, 0xFE, 'O', 0, 'l', 0, 0xE1, 0, ' ', 0, 0xAC, 0x20, 0x0D, 0, 0x0A, 0};
        cv_code c; char *o = run("txt", src, sizeof src, CV_T_TEXT, "{\"text\":{\"encoding\":\"windows-1252\",\"eol\":\"keep\"}}", &c, NULL);
        CHECK(c == CV_OK); CHECK(o && !memcmp(o, "Ol\xE1 \x80\r\n", 7)); free(o);
    }
    { /* lossy: euro to iso-8859-1 becomes ? */
        cv_code c; cv_warnings w; char *o = run_s("txt", "a\xE2\x82\xAC" "b", CV_T_TEXT, "{\"text\":{\"encoding\":\"iso-8859-1\"}}", &c, &w);
        CHECK(c == CV_OK); CHECK(has_warn(&w, "lossy_encoding")); CHECK_STR(o, "a?b"); free(o);
    }
    { cv_code c; char *o = run_s("txt", "a\r\nb\rc\nd", CV_T_TEXT, "{\"text\":{\"eol\":\"crlf\"}}", &c, NULL); CHECK_STR(o, "a\r\nb\r\nc\r\nd"); free(o); }
    { cv_code c; char *o = run_s("txt", "a\r\nb\rc\nd", CV_T_TEXT, "{\"text\":{\"eol\":\"cr\"}}", &c, NULL); CHECK_STR(o, "a\rb\rc\rd"); free(o); }
    { cv_code c; char *o = run_s("txt", "x", CV_T_TEXT, "{\"text\":{\"encoding\":\"utf-8-bom\"}}", &c, NULL); CHECK_STR(o, "\xEF\xBB\xBF" "x"); free(o); }
    { /* utf-16be output has BOM */
        cv_code c; char *o = run_s("txt", "A", CV_T_TEXT, "{\"text\":{\"encoding\":\"utf-16be\"}}", &c, NULL);
        CHECK(c == CV_OK && o && (uint8_t)o[0] == 0xFE && (uint8_t)o[1] == 0xFF && o[2] == 0 && o[3] == 'A'); free(o);
    }
    { /* csv as text keeps its extension */
        cv_code c; char *o = run_s("csv", "a;b\n", CV_T_TEXT, "{\"text\":{\"eol\":\"crlf\"}}", &c, NULL); CHECK_STR(o, "a;b\r\n"); free(o);
    }
}

static void test_options(void) {
    cv_options o; cv_error e; yyjson_doc *d; cv_code rc;
    cv_options_defaults(&o);
    d = yyjson_read("{\"image\":{\"quality\":0}}", 23, 0); rc = cv_options_apply_json(&o, yyjson_doc_get_root(d), &e); yyjson_doc_free(d);
    CHECK(rc == CV_E_INVALID_REQUEST); CHECK_STR(e.field, "options.image.quality");
    d = yyjson_read("{\"image\":{\"background\":\"red\"}}", 30, 0); rc = cv_options_apply_json(&o, yyjson_doc_get_root(d), &e); yyjson_doc_free(d);
    CHECK(rc == CV_E_INVALID_REQUEST);
    d = yyjson_read("{\"image\":{\"resize\":{\"mode\":\"fit\"}}}", 35, 0); rc = cv_options_apply_json(&o, yyjson_doc_get_root(d), &e); yyjson_doc_free(d);
    CHECK(rc == CV_E_INVALID_REQUEST);
    d = yyjson_read("{\"pdf\":{\"outputName\":\"a/b\"}}", 28, 0); rc = cv_options_apply_json(&o, yyjson_doc_get_root(d), &e); yyjson_doc_free(d);
    CHECK(rc == CV_E_INVALID_REQUEST);
    d = yyjson_read("{\"unknown\":1,\"image\":{\"quality\":50,\"x\":2}}", 42, 0); rc = cv_options_apply_json(&o, yyjson_doc_get_root(d), &e); yyjson_doc_free(d);
    CHECK(rc == CV_OK && o.image.quality == 50);
}

static void test_naming(void) {
    char a[1200]; cv_outfile of; int skip = 0; cv_error e; const char *in[1]; const char *p;
    _snprintf(a, sizeof a - 1, "%s\\name", g_dir);
    {
        char f[1200]; _snprintf(f, sizeof f - 1, "%s\\doc.json", a); cv_ensure_dir(a, &e); put_file(f, "[]", 2);
        in[0] = f;
        /* rename: existing doc.json -> doc (1).json */
        CHECK(cv_outfile_begin(&of, a, "doc", "yaml", 0, in, 1, &skip, &e) == CV_OK && !skip);
        p = strrchr(of.final_utf8, '\\'); CHECK_STR(p + 1, "doc.yaml"); cv_outfile_abort(&of); cv_outfile_free(&of);
        /* same extension as the input: input is never overwritten even with overwrite policy */
        CHECK(cv_outfile_begin(&of, a, "doc", "json", 1, in, 1, &skip, &e) == CV_OK);
        p = strrchr(of.final_utf8, '\\'); CHECK_STR(p + 1, "doc (1).json");
        cv_outfile_abort(&of); cv_outfile_free(&of);
        CHECK(cv_outfile_begin(&of, a, "doc", "json", 0, in, 1, &skip, &e) == CV_OK);
        p = strrchr(of.final_utf8, '\\'); CHECK_STR(p + 1, "doc (1).json");
        /* second reservation sees the placeholder */
        { cv_outfile of2; CHECK(cv_outfile_begin(&of2, a, "doc", "json", 0, in, 1, &skip, &e) == CV_OK); p = strrchr(of2.final_utf8, '\\'); CHECK_STR(p + 1, "doc (2).json"); cv_outfile_abort(&of2); cv_outfile_free(&of2); }
        cv_outfile_abort(&of); cv_outfile_free(&of);
        /* skip policy on an existing file */
        CHECK(cv_outfile_begin(&of, a, "doc", "json", 2, in, 1, &skip, &e) == CV_OK);
        cv_outfile_free(&of);
    }
}

static void test_detect(void) {
    const char *f, *k; unsigned t;
    CHECK(cv_detect_buffer((const uint8_t *)"\x89PNG\r\n\x1a\n....", 12, "txt", &f, &k, &t) && !strcmp(f, "png"));
    CHECK(cv_detect_buffer((const uint8_t *)"\xFF\xD8\xFF\xE0", 4, "png", &f, &k, &t) && !strcmp(f, "jpg"));  /* content wins */
    CHECK(cv_detect_buffer((const uint8_t *)"PK\3\4....", 8, "docx", &f, &k, &t) && !strcmp(f, "docx") && !strcmp(k, "document"));
    CHECK(!cv_detect_buffer((const uint8_t *)"PK\3\4....", 8, "zip", &f, &k, &t));
    CHECK(cv_detect_buffer((const uint8_t *)"a,b", 3, "csv", &f, &k, &t) && !strcmp(f, "csv") && (t & CV_TBIT(CV_T_JSON)));
    CHECK(!cv_detect_buffer((const uint8_t *)"a\0b", 3, "txt", &f, &k, &t));
    CHECK(cv_detect_buffer((const uint8_t *)"\xFF\xFE" "a\0", 4, "txt", &f, &k, &t));
    CHECK(cv_detect_buffer((const uint8_t *)"x", 1, "yml", &f, &k, &t) && !strcmp(f, "yaml"));
}

static void test_longpath_xlsx(void) {
    char deep[1500]; int i; cv_error e; char in[1600], *out1 = NULL, *out2 = NULL; int sk = 0; cv_job job; cv_outspec os; cv_ctx ctx; const char *inp[1];
    size_t n = strlen(g_dir);
    memcpy(deep, g_dir, n); deep[n] = 0;
    for (i = 0; i < 8; i++) { strcat(deep, "\\"); strcat(deep, "long_folder_name_to_exceed_the_max_path_limit_0123456789"); }
    CHECK(strlen(deep) > 401 - 1 + 0 || strlen(deep) > 400);
    CHECK(cv_ensure_dir(deep, &e) == CV_OK);
    _snprintf(in, sizeof in - 1, "%s\\data.csv", deep); in[sizeof in - 1] = 0;
    put_file(in, "a,b\n1,x\n", 8);
    memset(&os, 0, sizeof os); os.mode = 0; memset(&ctx, 0, sizeof ctx);
    cv_options_defaults(&job.opts); inp[0] = in; job.inputs = inp; job.n_inputs = 1; job.target = CV_T_XLSX;
    CHECK(cv_run_job(&job, &os, &ctx, &out1, &sk, &e) == CV_OK && out1);
    if (out1) {
        char *o3 = NULL; uint8_t *b; size_t bn;
        inp[0] = out1; job.target = CV_T_CSV;
        CHECK(cv_run_job(&job, &os, &ctx, &out2, &sk, &e) == CV_OK && out2);
        if (out2 && cv_read_file(out2, 1 << 20, &b, &bn, &e) == CV_OK) { CHECK(strstr((char *)b, "1,x") != NULL); free(b); }
        free(o3);
    }
    free(out1); free(out2);
}

int main(void) {
    cv_error e; char *d;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    d = cv_make_tmpdir(&e);
    if (!d) { printf("cannot create temp dir\n"); return 2; }
    strncpy(g_dir, d, sizeof g_dir - 1); free(d);
    test_detect(); test_csv(); test_infer(); test_yaml(); test_json(); test_yaml_quoting(); test_text(); test_options(); test_naming(); test_longpath_xlsx();
    { wchar_t *w = cv_wpath(g_dir); cv_remove_tree(w); free(w); }
    printf("%d checks, %d failed\n", g_total, g_fail);
    return g_fail ? 1 : 0;
}
