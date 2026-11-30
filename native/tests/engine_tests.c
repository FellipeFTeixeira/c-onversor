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


/* ====================================================================== PDF tools */
#include "pdf_internal.h"
#include <math.h>

static char g_samples[1100];

static const char *sample(const char *name) {
    static char b[8][1200]; static int k;
    char *p = b[k++ & 7];
    _snprintf(p, 1199, "%s\\%s", g_samples, name);
    return p;
}

static void init_samples(void) {
    char t[1100]; char *s; size_t n;
    strncpy(t, __FILE__, sizeof t - 1); t[sizeof t - 1] = 0;
    for (s = t; *s; s++) if (*s == '/') *s = '\\';
    s = strrchr(t, '\\'); if (s) *s = 0;                    /* native\tests */
    n = strlen(t);
    _snprintf(t + n, sizeof t - n - 1, "\\..\\..\\samples\\pdf");
    { char *np = cv_norm_path(t); if (np) { strncpy(g_samples, np, sizeof g_samples - 1); free(np); } }
}

static char *json_path(const char *p) {           /* JSON-safe copy (forward slashes) */
    char *r = _strdup(p), *s;
    for (s = r; *s; s++) if (*s == '\\') *s = '/';
    return r;
}

typedef struct { volatile LONG cancel; int cancel_after_process; } pdf_cb;
static void pdf_progress(void *user, double p, const char *stage) {
    pdf_cb *c = (pdf_cb *)user; (void)p;
    if (c->cancel_after_process && stage && !strcmp(stage, "process")) c->cancel = 1;
}

/* Runs an op JSON; outputs freed by the caller with cv_pdf_outputs_free. */
static cv_code pdf_do(const char *json, const char *outdir, int conflict, const cv_pdf_services *svc, cv_ctx *ctx,
                      cv_pdf_outputs *outs, int *skipped, cv_error *err) {
    yyjson_doc *d = yyjson_read(json, strlen(json), 0); cv_pdf_op *op = NULL; cv_outspec os; cv_code rc; cv_ctx local;
    cv_error_clear(err);
    memset(outs, 0, sizeof *outs);
    if (!d) { cv_fail(err, CV_E_INVALID_REQUEST, "bad json"); return CV_E_INVALID_REQUEST; }
    rc = cv_pdf_op_from_json(yyjson_doc_get_root(d), &op, err);
    yyjson_doc_free(d);
    if (rc != CV_OK) return rc;
    memset(&os, 0, sizeof os); os.mode = 1; os.conflict = conflict; strncpy(os.folder, outdir, sizeof os.folder - 1);
    if (!ctx) { memset(&local, 0, sizeof local); ctx = &local; }
    *skipped = 0;
    rc = cv_pdf_run(op, &os, svc, ctx, outs, skipped, err);
    cv_pdf_op_free(op);
    return rc;
}

static int pdf_pages(const char *path) {
    cv_pdf_info i; cv_error e; int n;
    if (cv_pdf_get_info(path, &i, &e) != CV_OK) return -1;
    n = i.page_count; cv_pdf_info_free(&i);
    return n;
}

/* Decoded content of page `idx` (malloc, NUL terminated). */
static char *page_content(const char *path, int idx) {
    qpdf_data q = qpdf_init(); unsigned char *buf = NULL; size_t n = 0; char *r = NULL; qpdf_oh pg;
    qpdf_silence_errors(q);
    qpdf_read(q, path, "");
    pg = qpdf_get_page_n(q, (size_t)idx);
    if (!(qpdf_oh_get_page_content_data(q, pg, &buf, &n) & QPDF_ERRORS) && buf) {
        r = (char *)malloc(n + 1); memcpy(r, buf, n); r[n] = 0;
        qpdf_oh_free_buffer(&buf);
    }
    qpdf_cleanup(&q);
    return r;
}

/* The k-th page of `path` carries "P\341gina <n>" -> returns n, else -1 (also works on edited pages). */
static int page_marker(const char *path, int idx) {
    char *c = page_content(path, idx); const char *p; int n = -1;
    if (c && (p = strstr(c, "(P\xE1gina ")) != NULL) n = atoi(p + 8);
    free(c);
    return n;
}

static int page_rot(const char *path, int idx) {
    cv_pdf_info i; cv_error e; int r = -1;
    if (cv_pdf_get_info(path, &i, &e) == CV_OK) { r = i.pages[idx].rotation; cv_pdf_info_free(&i); }
    return r;
}

/* key box of page idx as numbers */
static int page_box(const char *path, int idx, const char *key, double b[4]) {
    qpdf_data q = qpdf_init(); qpdf_oh pg; int ok;
    qpdf_silence_errors(q);
    qpdf_read(q, path, "");
    pg = qpdf_get_page_n(q, (size_t)idx);
    ok = pdf_read_box(q, pg, key, b);
    qpdf_cleanup(&q);
    return ok;
}

static int dir_count(const char *dir, const char *pat) {
    WIN32_FIND_DATAW fd; char p[1300]; wchar_t *w; HANDLE h; int n = 0;
    _snprintf(p, sizeof p - 1, "%s\\%s", dir, pat);
    w = cv_wpath(p);
    h = FindFirstFileW(w, &fd);
    free(w);
    if (h == INVALID_HANDLE_VALUE) return 0;
    do { if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY)) n++; } while (FindNextFileW(h, &fd));
    FindClose(h);
    return n;
}

static int approx(double a, double b) { return fabs(a - b) < 0.01; }

static char g_pdfout[1100];
static const char *outdir(const char *name) {
    static char b[8][1200]; static int k;
    char *p = b[k++ & 7];
    _snprintf(p, 1199, "%s\\pdf-%s", g_dir, name);
    (void)g_pdfout;
    return p;
}

static void test_pdf_detect(void) {
    cv_inspect_result r; cv_fileinfo fi; cv_error e; const char *paths[2]; yyjson_mut_doc *d; yyjson_mut_val *o; const char *k;
    const char *f, *kind; unsigned t;
    CHECK(cv_detect_buffer((const uint8_t *)"\n\n%PDF-1.7\n", 11, "bin", &f, &kind, &t) && !strcmp(f, "pdf") && !strcmp(kind, "pdf") && t == 0);
    CHECK(cv_inspect_one(sample("text-3p.pdf"), &fi, &e) == CV_OK);
    CHECK_STR(fi.format, "pdf"); CHECK_STR(fi.kind, "pdf"); CHECK(fi.targets == 0);
    d = yyjson_mut_doc_new(NULL); o = cv_fileinfo_json(d, &fi); yyjson_mut_doc_set_root(d, o);
    k = yyjson_mut_get_str(yyjson_mut_obj_get(o, "kind")); CHECK_STR(k, "pdf");
    yyjson_mut_doc_free(d); cv_fileinfo_free(&fi);
    paths[0] = sample("text-3p.pdf"); paths[1] = "samples\\sample.png";
    cv_inspect_paths(paths, 1, 1, NULL, &r);
    CHECK(r.nfiles == 0 && r.nskipped == 1 && r.skipped[0].reason == CV_E_UNSUPPORTED_FORMAT);
    cv_inspect_result_free(&r);
    cv_inspect_paths_purpose(paths, 1, 1, 1, NULL, &r);
    CHECK(r.nfiles == 1 && r.nskipped == 0 && !strcmp(r.files[0].kind, "pdf"));
    cv_inspect_result_free(&r);
    {
        char png[1200]; const char *pp[1];
        _snprintf(png, sizeof png - 1, "%s\\..\\sample.png", g_samples);
        pp[0] = png;
        cv_inspect_paths_purpose(pp, 1, 1, 1, NULL, &r);
        CHECK(r.nfiles == 0 && r.nskipped == 1 && r.skipped[0].reason == CV_E_UNSUPPORTED_FORMAT);
        cv_inspect_result_free(&r);
        cv_inspect_paths(pp, 1, 1, NULL, &r);
        CHECK(r.nfiles == 1);
        cv_inspect_result_free(&r);
    }
}

static void test_pdf_info(void) {
    cv_pdf_info i; cv_error e;
    CHECK(cv_pdf_get_info(sample("text-3p.pdf"), &i, &e) == CV_OK && i.page_count == 3 && approx(i.pages[0].width, 595) && approx(i.pages[0].height, 842) && i.pages[0].has_text && i.pages[0].rotation == 0);
    cv_pdf_info_free(&i);
    CHECK(cv_pdf_get_info(sample("rotated.pdf"), &i, &e) == CV_OK && i.page_count == 4);
    if (i.page_count == 4) {
        CHECK(i.pages[0].rotation == 0 && i.pages[1].rotation == 90 && i.pages[2].rotation == 180 && i.pages[3].rotation == 270);  /* page 3 inherited */
        CHECK(approx(i.pages[1].width, 842) && approx(i.pages[1].height, 595) && approx(i.pages[2].width, 595));
    }
    cv_pdf_info_free(&i);
    CHECK(cv_pdf_get_info(sample("cropbox.pdf"), &i, &e) == CV_OK && i.page_count == 1 && approx(i.pages[0].width, 350) && approx(i.pages[0].height, 550));
    cv_pdf_info_free(&i);
    CHECK(cv_pdf_get_info(sample("scan-ptbr.pdf"), &i, &e) == CV_OK && i.page_count == 1 && !i.pages[0].has_text && approx(i.pages[0].width, 595.28));
    cv_pdf_info_free(&i);
    CHECK(cv_pdf_get_info(sample("landscape-mixed.pdf"), &i, &e) == CV_OK && i.page_count == 2 && i.pages[0].width < i.pages[0].height && i.pages[1].width > i.pages[1].height);
    cv_pdf_info_free(&i);
    CHECK(cv_pdf_get_info(sample("encrypted-user.pdf"), &i, &e) == CV_E_PDF_PASSWORD_REQUIRED);
    {
        cv_code c = cv_pdf_get_info(sample("broken.pdf"), &i, &e);
        CHECK(c == CV_OK || c == CV_E_DECODE_FAILED);
        if (c == CV_OK) cv_pdf_info_free(&i);
    }
    CHECK(cv_pdf_get_info(sample("nope.pdf"), &i, &e) == CV_E_NOT_FOUND);
    CHECK(cv_pdf_get_info("samples\\sample.png", &i, &e) != CV_OK);
    {
        char p[1200]; cv_code c; _snprintf(p, sizeof p - 1, "%s\\..\\sample.png", g_samples);
        c = cv_pdf_get_info(p, &i, &e); CHECK(c == CV_E_UNSUPPORTED_FORMAT);
    }
    /* freshly encrypted copy (AES-256) made with the qpdf C API */
    {
        char out[1200]; qpdf_data q = qpdf_init();
        _snprintf(out, sizeof out - 1, "%s\\enc-r6.pdf", g_dir);
        qpdf_silence_errors(q);
        qpdf_read(q, sample("text-3p.pdf"), "");
        qpdf_init_write(q, out);
        qpdf_set_r6_encryption_parameters2(q, "user", "owner", QPDF_TRUE, QPDF_TRUE, QPDF_TRUE, QPDF_TRUE, QPDF_TRUE, QPDF_TRUE, qpdf_r3p_full, QPDF_TRUE);
        qpdf_write(q);
        qpdf_cleanup(&q);
        CHECK(cv_pdf_get_info(out, &i, &e) == CV_E_PDF_PASSWORD_REQUIRED);
    }
}

static int op_bad(const char *json, const char *field) {
    yyjson_doc *d = yyjson_read(json, strlen(json), 0); cv_pdf_op *op = NULL; cv_error e; cv_code rc;
    cv_error_clear(&e);
    rc = cv_pdf_op_from_json(yyjson_doc_get_root(d), &op, &e);
    yyjson_doc_free(d);
    if (rc == CV_OK) { cv_pdf_op_free(op); printf("  (expected failure for %s)\n", json); return 0; }
    if (field && strcmp(e.field, field)) { printf("  field=[%s] want [%s] for %s\n", e.field, field, json); return 0; }
    return 1;
}
static int op_ok(const char *json, const char *tool) {
    yyjson_doc *d = yyjson_read(json, strlen(json), 0); cv_pdf_op *op = NULL; cv_error e; cv_code rc;
    cv_error_clear(&e);
    rc = cv_pdf_op_from_json(yyjson_doc_get_root(d), &op, &e);
    yyjson_doc_free(d);
    if (rc != CV_OK) { printf("  unexpected failure [%s] %s: %s\n", e.field, json, e.message); return 0; }
    rc = !strcmp(cv_pdf_op_tool(op), tool);
    cv_pdf_op_free(op);
    return (int)rc;
}

static void test_pdf_validation(void) {
    const char *itm = "\"page\":0,\"opacity\":1";
    char b[2048];
    CHECK(op_ok("{\"tool\":\"merge\",\"inputs\":[\"a.pdf\",\"b.pdf\"],\"outputName\":\"x\"}", "merge"));
    CHECK(op_bad("{\"tool\":\"merge\",\"inputs\":[\"a.pdf\"]}", "op.inputs"));
    CHECK(op_bad("{\"tool\":\"merge\",\"inputs\":[\"a.pdf\",5]}", "op.inputs[1]"));
    CHECK(op_ok("{\"tool\":\"split\",\"input\":\"a.pdf\",\"mode\":\"every_n\",\"n\":2}", "split"));
    CHECK(op_ok("{\"tool\":\"split\",\"input\":\"a.pdf\",\"mode\":\"ranges\",\"ranges\":[[0,1],[1,3]]}", "split"));
    CHECK(op_bad("{\"tool\":\"split\",\"input\":\"a.pdf\",\"mode\":\"every_n\",\"n\":0}", "op.n"));
    CHECK(op_bad("{\"tool\":\"split\",\"input\":\"a.pdf\",\"mode\":\"ranges\",\"ranges\":[[3,1]]}", "op.ranges[0]"));
    CHECK(op_bad("{\"tool\":\"split\",\"input\":\"a.pdf\",\"mode\":\"bogus\"}", "op.mode"));
    CHECK(op_ok("{\"tool\":\"remove\",\"input\":\"a.pdf\",\"pages\":[0,2]}", "remove"));
    CHECK(op_bad("{\"tool\":\"remove\",\"input\":\"a.pdf\",\"pages\":[0,-2]}", "op.pages[1]"));
    CHECK(op_ok("{\"tool\":\"extract\",\"input\":\"a.pdf\",\"pages\":[2,0],\"separate\":true}", "extract"));
    CHECK(op_bad("{\"tool\":\"extract\",\"input\":\"a.pdf\",\"pages\":[],\"separate\":true}", "op.pages"));
    CHECK(op_ok("{\"tool\":\"organize\",\"inputs\":[\"a.pdf\"],\"pages\":[{\"file\":0,\"page\":1,\"rotate\":90}]}", "organize"));
    CHECK(op_bad("{\"tool\":\"organize\",\"inputs\":[\"a.pdf\"],\"pages\":[{\"file\":1,\"page\":1}]}", "op.pages[0].file"));
    CHECK(op_bad("{\"tool\":\"organize\",\"inputs\":[\"a.pdf\"],\"pages\":[{\"file\":0,\"page\":1,\"rotate\":45}]}", "op.pages[0].rotate"));
    CHECK(op_ok("{\"tool\":\"rotate\",\"input\":\"a.pdf\",\"rotations\":[{\"page\":0,\"angle\":90}]}", "rotate"));
    CHECK(op_bad("{\"tool\":\"rotate\",\"input\":\"a.pdf\",\"rotations\":[{\"page\":0,\"angle\":45}]}", "op.rotations[0].angle"));
    CHECK(op_ok("{\"tool\":\"pageNumbers\",\"input\":\"a.pdf\",\"startAt\":1,\"format\":\"{n} / {total}\",\"position\":\"top-right\",\"marginPt\":20,\"size\":12,\"color\":\"#000000\"}", "pageNumbers"));
    CHECK(op_bad("{\"tool\":\"pageNumbers\",\"input\":\"a.pdf\",\"startAt\":1,\"format\":\"{n}\",\"position\":\"middle\",\"marginPt\":20,\"size\":12,\"color\":\"#000000\"}", "op.position"));
    CHECK(op_bad("{\"tool\":\"pageNumbers\",\"input\":\"a.pdf\",\"startAt\":1,\"format\":\"{n}\",\"position\":\"top-left\",\"marginPt\":20,\"size\":12,\"color\":\"red\"}", "op.color"));
    CHECK(op_bad("{\"tool\":\"pageNumbers\",\"input\":\"a.pdf\",\"pages\":[2,1],\"startAt\":1,\"format\":\"{n}\",\"position\":\"top-left\",\"marginPt\":20,\"size\":12,\"color\":\"#000000\"}", "op.pages[1]"));
    CHECK(op_ok("{\"tool\":\"crop\",\"input\":\"a.pdf\",\"box\":{\"x\":0.1,\"y\":0.1,\"width\":0.5,\"height\":0.5}}", "crop"));
    CHECK(op_bad("{\"tool\":\"crop\",\"input\":\"a.pdf\",\"box\":{\"x\":0.6,\"y\":0.1,\"width\":0.5,\"height\":0.5}}", "op.box.width"));
    CHECK(op_ok("{\"tool\":\"ocr\",\"input\":\"a.pdf\",\"language\":\"pt-BR\",\"skipPagesWithText\":true}", "ocr"));
    CHECK(op_bad("{\"tool\":\"ocr\",\"input\":\"a.pdf\",\"language\":\"\",\"skipPagesWithText\":true}", "op.language"));
    CHECK(op_bad("{\"tool\":\"nope\"}", "op.tool"));
    CHECK(op_bad("[1]", "op"));
    /* edit: one valid + one invalid per item type */
    _snprintf(b, sizeof b - 1, "{\"tool\":\"edit\",\"input\":\"a.pdf\",\"items\":[{\"type\":\"text\",%s,\"x\":1,\"y\":2,\"lines\":[{\"text\":\"a\",\"dx\":0}],\"font\":\"times\",\"bold\":false,\"italic\":true,\"size\":12,\"color\":\"#00ff00\"}]}", itm);
    CHECK(op_ok(b, "edit"));
    _snprintf(b, sizeof b - 1, "{\"tool\":\"edit\",\"input\":\"a.pdf\",\"items\":[{\"type\":\"text\",%s,\"x\":1,\"y\":2,\"lines\":[{\"text\":\"a\",\"dx\":0}],\"font\":\"times\",\"bold\":false,\"italic\":true,\"size\":2,\"color\":\"#00ff00\"}]}", itm);
    CHECK(op_bad(b, "op.items[0].size"));
    _snprintf(b, sizeof b - 1, "{\"tool\":\"edit\",\"input\":\"a.pdf\",\"items\":[{\"type\":\"image\",%s,\"x\":1,\"y\":2,\"width\":10,\"height\":10,\"path\":\"a.png\"}]}", itm);
    CHECK(op_ok(b, "edit"));
    _snprintf(b, sizeof b - 1, "{\"tool\":\"edit\",\"input\":\"a.pdf\",\"items\":[{\"type\":\"image\",%s,\"x\":1,\"y\":2,\"width\":10,\"height\":10}]}", itm);
    CHECK(op_bad(b, "op.items[0].path"));
    _snprintf(b, sizeof b - 1, "{\"tool\":\"edit\",\"input\":\"a.pdf\",\"items\":[{\"type\":\"ink\",%s,\"points\":[{\"x\":1,\"y\":2}],\"strokeWidth\":2,\"color\":\"#000000\"}]}", itm);
    CHECK(op_ok(b, "edit"));
    _snprintf(b, sizeof b - 1, "{\"tool\":\"edit\",\"input\":\"a.pdf\",\"items\":[{\"type\":\"ink\",%s,\"points\":[{\"x\":1,\"y\":2}],\"strokeWidth\":12,\"color\":\"#000000\"},{\"type\":\"ink\",%s,\"points\":[{\"x\":1,\"y\":2}],\"strokeWidth\":200,\"color\":\"#000000\"}]}", itm, itm);
    CHECK(op_bad(b, "op.items[1].strokeWidth"));
    _snprintf(b, sizeof b - 1, "{\"tool\":\"edit\",\"input\":\"a.pdf\",\"items\":[{\"type\":\"rect\",%s,\"x\":1,\"y\":2,\"width\":10,\"height\":10,\"rotation\":15,\"strokeColor\":null,\"strokeWidth\":1,\"fillColor\":\"#ff0000\"}]}", itm);
    CHECK(op_ok(b, "edit"));
    _snprintf(b, sizeof b - 1, "{\"tool\":\"edit\",\"input\":\"a.pdf\",\"items\":[{\"type\":\"ellipse\",%s,\"x\":1,\"y\":2,\"width\":10,\"height\":10,\"strokeColor\":\"#000\",\"strokeWidth\":1,\"fillColor\":null}]}", itm);
    CHECK(op_bad(b, "op.items[0].strokeColor"));
    _snprintf(b, sizeof b - 1, "{\"tool\":\"edit\",\"input\":\"a.pdf\",\"items\":[{\"type\":\"line\",%s,\"from\":{\"x\":0,\"y\":0},\"to\":{\"x\":5,\"y\":5},\"strokeColor\":\"#000000\",\"strokeWidth\":1,\"fillColor\":null},{\"type\":\"arrow\",%s,\"from\":{\"x\":0,\"y\":0},\"to\":{\"x\":5,\"y\":5},\"strokeColor\":null,\"strokeWidth\":1,\"fillColor\":null}]}", itm, itm);
    CHECK(op_bad(b, "op.items[1].strokeColor"));
    _snprintf(b, sizeof b - 1, "{\"tool\":\"edit\",\"input\":\"a.pdf\",\"items\":[{\"type\":\"arrow\",%s,\"from\":{\"x\":0,\"y\":0},\"to\":{\"x\":5},\"strokeColor\":\"#000000\",\"strokeWidth\":1,\"fillColor\":null}]}", itm);
    CHECK(op_bad(b, "op.items[0].to"));
    _snprintf(b, sizeof b - 1, "{\"tool\":\"edit\",\"input\":\"a.pdf\",\"items\":[{\"type\":\"polygon\",%s,\"points\":[{\"x\":0,\"y\":0},{\"x\":5,\"y\":5},{\"x\":9,\"y\":1}],\"closed\":true,\"strokeColor\":\"#000000\",\"strokeWidth\":1,\"fillColor\":\"#00ff00\"}]}", itm);
    CHECK(op_ok(b, "edit"));
    _snprintf(b, sizeof b - 1, "{\"tool\":\"edit\",\"input\":\"a.pdf\",\"items\":[{\"type\":\"polygon\",%s,\"points\":[{\"x\":0,\"y\":0}],\"closed\":true,\"strokeColor\":\"#000000\",\"strokeWidth\":1,\"fillColor\":null}]}", itm);
    CHECK(op_bad(b, "op.items[0].points"));
    CHECK(op_bad("{\"tool\":\"edit\",\"input\":\"a.pdf\",\"items\":[]}", "op.items"));
    CHECK(op_bad("{\"tool\":\"edit\",\"input\":\"a.pdf\",\"items\":[{\"type\":\"star\",\"page\":0,\"opacity\":1}]}", "op.items[0].type"));
}

static void test_pdf_geometry(void) {
    pdf_vbox b = {10, 20, 110, 220, 0}; double X, Y, w, h; pdf_arrow a;
    pdf_display_to_user(&b, 0, 0, &X, &Y); CHECK(approx(X, 10) && approx(Y, 220));          /* R=0 top-left */
    pdf_display_to_user(&b, 5, 7, &X, &Y); CHECK(approx(X, 15) && approx(Y, 213));
    b.rot = 90; pdf_display_to_user(&b, 0, 0, &X, &Y); CHECK(approx(X, 10) && approx(Y, 20));    /* bottom-left */
    pdf_display_to_user(&b, 5, 7, &X, &Y); CHECK(approx(X, 17) && approx(Y, 25));
    pdf_vbox_display_size(&b, &w, &h); CHECK(approx(w, 200) && approx(h, 100));
    b.rot = 180; pdf_display_to_user(&b, 0, 0, &X, &Y); CHECK(approx(X, 110) && approx(Y, 20));  /* bottom-right */
    pdf_display_to_user(&b, 5, 7, &X, &Y); CHECK(approx(X, 105) && approx(Y, 27));
    b.rot = 270; pdf_display_to_user(&b, 0, 0, &X, &Y); CHECK(approx(X, 110) && approx(Y, 220)); /* top-right */
    pdf_display_to_user(&b, 5, 7, &X, &Y); CHECK(approx(X, 103) && approx(Y, 215));
    /* Helvetica AFM widths */
    CHECK(pdf_helv_width('0') == 556 && pdf_helv_width(' ') == 278 && pdf_helv_width('i') == 222 && pdf_helv_width('m') == 833 && pdf_helv_width('W') == 944);
    CHECK(approx(pdf_helv_text_width((const uint8_t *)"mi", 2, 10), 10.55));
    /* baseline: (1.2 - 1.117)/2 + 0.905 = 0.9465 */
    CHECK(approx(pdf_text_baseline(PDF_FONT_HELVETICA, 100, 10, 0), 109.465));
    CHECK(approx(pdf_text_baseline(PDF_FONT_HELVETICA, 100, 10, 2), 133.465));
    CHECK(approx(pdf_text_baseline(PDF_FONT_COURIER, 0, 100, 0), ((1.2 - 1.133) / 2 + 0.833) * 100));
    /* arrow: tip at `to`, head length max(8, 4 sw) */
    CHECK(pdf_arrow_geometry(0, 0, 100, 0, 2, &a) && a.has_shaft && approx(a.head[0], 100) && approx(a.head[1], 0) && approx(a.shaft[2], 92) && approx(a.head[2], 92) && approx(fabs(a.head[3]), 4) && approx(a.head[3], -a.head[5]));
    CHECK(pdf_arrow_geometry(0, 0, 100, 0, 5, &a) && approx(a.shaft[2], 80) && approx(fabs(a.head[3]), 10));
    CHECK(pdf_arrow_geometry(0, 0, 5, 0, 2, &a) && !a.has_shaft && approx(a.head_len, 5));
    CHECK(!pdf_arrow_geometry(3, 3, 3, 3, 2, &a));
    /* cp1252 */
    { size_t n; int rep = 0; uint8_t *c = pdf_utf8_to_cp1252("a\xC3\xA7\xC3\xA3o \xE2\x82\xAC \xE4\xB8\xAD", 14, &n, &rep);
      CHECK(rep == 1 && n == 8 && c[1] == 0xE7 && c[2] == 0xE3 && c[5] == 0x80 && c[7] == '?'); free(c); }
}

static void test_pdf_assembly(void) {
    cv_pdf_outputs o; cv_error e; int sk; cv_code c; char js[4096]; char *t3 = json_path(sample("text-3p.pdf")), *rt = json_path(sample("rotated.pdf"));
    char *cb = json_path(sample("cropbox.pdf")), *lm = json_path(sample("landscape-mixed.pdf"));
    const char *od = outdir("asm"); char p[1300];

    _snprintf(js, sizeof js - 1, "{\"tool\":\"merge\",\"inputs\":[\"%s\",\"%s\",\"%s\"]}", t3, rt, lm);
    c = pdf_do(js, od, 0, NULL, NULL, &o, &sk, &e);
    CHECK(c == CV_OK && o.n_files == 1 && pdf_pages(o.primary) == 3 + 4 + 2);
    if (c == CV_OK) {
        CHECK(strstr(o.primary, "(unido).pdf") != NULL);
        CHECK(page_marker(o.primary, 0) == 1 && page_marker(o.primary, 2) == 3);
        CHECK(page_rot(o.primary, 4) == 90 && page_rot(o.primary, 5) == 180 && page_rot(o.primary, 6) == 270);
    }
    cv_pdf_outputs_free(&o);
    _snprintf(js, sizeof js - 1, "{\"tool\":\"merge\",\"inputs\":[\"%s\",\"%s\"],\"outputName\":\"jun:to\\\\ok.pdf\"}", t3, t3);
    c = pdf_do(js, od, 0, NULL, NULL, &o, &sk, &e);
    CHECK(c == CV_OK && pdf_pages(o.primary) == 6 && strstr(o.primary, "jun_to_ok.pdf"));
    cv_pdf_outputs_free(&o);

    /* split */
    _snprintf(js, sizeof js - 1, "{\"tool\":\"split\",\"input\":\"%s\",\"mode\":\"every_page\"}", t3);
    c = pdf_do(js, od, 0, NULL, NULL, &o, &sk, &e);
    CHECK(c == CV_OK && o.n_files == 3 && strstr(o.files[0], "text-3p (dividido)\\text-3p - p\xC3\xA1gina 1.pdf") && pdf_pages(o.files[2]) == 1 && page_marker(o.files[2], 0) == 3);
    cv_pdf_outputs_free(&o);
    _snprintf(js, sizeof js - 1, "{\"tool\":\"split\",\"input\":\"%s\",\"mode\":\"every_n\",\"n\":2}", t3);
    c = pdf_do(js, od, 0, NULL, NULL, &o, &sk, &e);
    CHECK(c == CV_OK && o.n_files == 2 && pdf_pages(o.files[0]) == 2 && pdf_pages(o.files[1]) == 1 && strstr(o.files[1], "parte 2.pdf") && strstr(o.primary, "(dividido) (1)"));   /* folder renamed */
    cv_pdf_outputs_free(&o);
    _snprintf(js, sizeof js - 1, "{\"tool\":\"split\",\"input\":\"%s\",\"mode\":\"ranges\",\"ranges\":[[0,1],[1,2],[2,2]]}", t3);
    c = pdf_do(js, od, 1, NULL, NULL, &o, &sk, &e);       /* overwrite: merges into the existing folder */
    CHECK(c == CV_OK && o.n_files == 3 && pdf_pages(o.files[0]) == 2 && pdf_pages(o.files[1]) == 2 && pdf_pages(o.files[2]) == 1 && page_marker(o.files[1], 0) == 2 && page_marker(o.files[1], 1) == 3);
    cv_pdf_outputs_free(&o);
    c = pdf_do(js, od, 2, NULL, NULL, &o, &sk, &e);       /* skip */
    CHECK(c == CV_OK && sk == 1 && o.n_files == 0);
    cv_pdf_outputs_free(&o);
    _snprintf(js, sizeof js - 1, "{\"tool\":\"split\",\"input\":\"%s\",\"mode\":\"ranges\",\"ranges\":[[0,7]]}", t3);
    c = pdf_do(js, od, 0, NULL, NULL, &o, &sk, &e);
    CHECK(c == CV_E_INVALID_REQUEST && !strcmp(e.field, "op.ranges[0]"));

    /* remove / extract / organize */
    _snprintf(js, sizeof js - 1, "{\"tool\":\"remove\",\"input\":\"%s\",\"pages\":[1,1]}", t3);
    c = pdf_do(js, od, 0, NULL, NULL, &o, &sk, &e);
    CHECK(c == CV_OK && pdf_pages(o.primary) == 2 && page_marker(o.primary, 0) == 1 && page_marker(o.primary, 1) == 3);
    cv_pdf_outputs_free(&o);
    _snprintf(js, sizeof js - 1, "{\"tool\":\"remove\",\"input\":\"%s\",\"pages\":[0,1,2]}", t3);
    c = pdf_do(js, od, 0, NULL, NULL, &o, &sk, &e);
    CHECK(c == CV_E_INVALID_REQUEST && !strcmp(e.field, "op.pages"));
    _snprintf(js, sizeof js - 1, "{\"tool\":\"remove\",\"input\":\"%s\",\"pages\":[5]}", t3);
    c = pdf_do(js, od, 0, NULL, NULL, &o, &sk, &e);
    CHECK(c == CV_E_INVALID_REQUEST && !strcmp(e.field, "op.pages[0]"));
    _snprintf(js, sizeof js - 1, "{\"tool\":\"extract\",\"input\":\"%s\",\"pages\":[2,0,2],\"separate\":false}", t3);
    c = pdf_do(js, od, 0, NULL, NULL, &o, &sk, &e);
    CHECK(c == CV_OK && pdf_pages(o.primary) == 3 && page_marker(o.primary, 0) == 3 && page_marker(o.primary, 1) == 1 && page_marker(o.primary, 2) == 3);
    cv_pdf_outputs_free(&o);
    _snprintf(js, sizeof js - 1, "{\"tool\":\"extract\",\"input\":\"%s\",\"pages\":[2,0],\"separate\":true}", t3);
    c = pdf_do(js, od, 0, NULL, NULL, &o, &sk, &e);
    CHECK(c == CV_OK && o.n_files == 2 && strstr(o.files[0], "p\xC3\xA1gina 3.pdf") && strstr(o.files[1], "p\xC3\xA1gina 1.pdf") && strstr(o.primary, "extra\xC3\xAD" "das)"));
    cv_pdf_outputs_free(&o);
    _snprintf(js, sizeof js - 1, "{\"tool\":\"organize\",\"inputs\":[\"%s\",\"%s\"],\"pages\":[{\"file\":1,\"page\":1},{\"file\":0,\"page\":2,\"rotate\":90},{\"file\":0,\"page\":2},{\"file\":1,\"page\":3,\"rotate\":90}],\"outputName\":\"org\"}", t3, rt);
    c = pdf_do(js, od, 0, NULL, NULL, &o, &sk, &e);
    CHECK(c == CV_OK && pdf_pages(o.primary) == 4);
    if (c == CV_OK) {
        CHECK(page_rot(o.primary, 0) == 90 && page_marker(o.primary, 1) == 3 && page_rot(o.primary, 1) == 90 && page_marker(o.primary, 2) == 3 && page_rot(o.primary, 2) == 0);
        CHECK(page_rot(o.primary, 3) == (270 + 90) % 360);     /* rotated.pdf page 4 has /Rotate 270, +90 */
    }
    cv_pdf_outputs_free(&o);

    /* rotate adds to the (inherited) rotation */
    _snprintf(js, sizeof js - 1, "{\"tool\":\"rotate\",\"input\":\"%s\",\"rotations\":[{\"page\":0,\"angle\":90},{\"page\":2,\"angle\":90},{\"page\":3,\"angle\":180}]}", rt);
    c = pdf_do(js, od, 0, NULL, NULL, &o, &sk, &e);
    CHECK(c == CV_OK && page_rot(o.primary, 0) == 90 && page_rot(o.primary, 1) == 90 && page_rot(o.primary, 2) == 270 && page_rot(o.primary, 3) == 90);
    CHECK(strstr(o.primary, "(girado).pdf") != NULL);
    cv_pdf_outputs_free(&o);

    /* crop: /Rotate 90 page, and the non-zero origin CropBox */
    _snprintf(js, sizeof js - 1, "{\"tool\":\"crop\",\"input\":\"%s\",\"box\":{\"x\":0.25,\"y\":0.1,\"width\":0.5,\"height\":0.4},\"pages\":[1]}", rt);
    c = pdf_do(js, od, 0, NULL, NULL, &o, &sk, &e);
    if (c == CV_OK) {
        double b[4];
        CHECK(page_box(o.primary, 1, "/CropBox", b) && approx(b[0], 59.5) && approx(b[1], 210.5) && approx(b[2], 297.5) && approx(b[3], 631.5));
        CHECK(!page_box(o.primary, 0, "/CropBox", b));
    } else CHECK(c == CV_OK);
    cv_pdf_outputs_free(&o);
    _snprintf(js, sizeof js - 1, "{\"tool\":\"crop\",\"input\":\"%s\",\"box\":{\"x\":0,\"y\":0,\"width\":0.5,\"height\":0.5}}", cb);
    c = pdf_do(js, od, 0, NULL, NULL, &o, &sk, &e);
    if (c == CV_OK) {
        double b[4];
        CHECK(page_box(o.primary, 0, "/CropBox", b) && approx(b[0], 50) && approx(b[1], 325) && approx(b[2], 225) && approx(b[3], 600));
    } else CHECK(c == CV_OK);
    cv_pdf_outputs_free(&o);
    (void)p; (void)lm;
    free(t3); free(rt); free(cb); free(lm);
}

static void test_pdf_overlay(void) {
    cv_pdf_outputs o; cv_error e; int sk; cv_code c; char js[4096]; char *t3 = json_path(sample("text-3p.pdf")), *rt = json_path(sample("rotated.pdf"));
    char *png = json_path(sample("..\\sample.png")); const char *od = outdir("ovl"); cv_ctx ctx;
    memset(&ctx, 0, sizeof ctx);
    _snprintf(js, sizeof js - 1, "{\"tool\":\"pageNumbers\",\"input\":\"%s\",\"startAt\":5,\"format\":\"P\xC3\xA1g {n}/{total}\",\"position\":\"bottom-center\",\"marginPt\":24,\"size\":14,\"color\":\"#222222\"}", t3);
    c = pdf_do(js, od, 0, NULL, &ctx, &o, &sk, &e);
    CHECK(c == CV_OK && pdf_pages(o.primary) == 3);
    if (c == CV_OK) {
        char *t = page_content(o.primary, 1);
        CHECK(t && strstr(t, "(P\\341g 6/7)") && strstr(t, "(P\xE1gina 2)"));   /* original kept, overlay after it */
        CHECK(t && strstr(t, "Q\nq\n1 0 0 -1 0 842 cm") != NULL);
        free(t);
    }
    cv_pdf_outputs_free(&o);
    _snprintf(js, sizeof js - 1, "{\"tool\":\"edit\",\"input\":\"%s\",\"items\":["
        "{\"type\":\"text\",\"page\":1,\"x\":10,\"y\":20,\"lines\":[{\"text\":\"A\xE4\xB8\xAD\",\"dx\":0},{\"text\":\"B\",\"dx\":5}],\"font\":\"courier\",\"bold\":true,\"italic\":false,\"size\":10,\"color\":\"#ff0000\",\"opacity\":0.5},"
        "{\"type\":\"image\",\"page\":1,\"x\":10,\"y\":40,\"width\":50,\"height\":50,\"path\":\"%s\",\"opacity\":1},"
        "{\"type\":\"image\",\"page\":2,\"x\":10,\"y\":40,\"width\":50,\"height\":50,\"path\":\"%s\",\"opacity\":1},"
        "{\"type\":\"rect\",\"page\":0,\"x\":36,\"y\":36,\"width\":100,\"height\":50,\"strokeColor\":\"#000000\",\"strokeWidth\":1,\"fillColor\":null,\"opacity\":1}]}", t3, png, png);
    c = pdf_do(js, od, 0, NULL, &ctx, &o, &sk, &e);
    CHECK(c == CV_OK);
    if (c == CV_OK) {
        char *t = page_content(o.primary, 1);
        CHECK(t && strstr(t, "/CvF1 10 Tf") && strstr(t, "(A?) Tj") && strstr(t, "/CvIm1 Do") && strstr(t, "1 0 0 -1 10 "));
        free(t);
        t = page_content(o.primary, 0);
        CHECK(t && strstr(t, "36 36 100 50 re"));
        free(t);
    }
    {   int i, rep = 0; for (i = 0; i < ctx.warn.n; i++) if (!strcmp(ctx.warn.ids[i], "pdf_text_replaced")) rep = 1; CHECK(rep); }
    cv_pdf_outputs_free(&o);
    /* edit over inherited resources / existing names: run the tool twice on its own output */
    if (c == CV_OK) {
        char first[1300], js2[4096]; char *fj;
        _snprintf(js, sizeof js - 1, "{\"tool\":\"edit\",\"input\":\"%s\",\"items\":[{\"type\":\"text\",\"page\":2,\"x\":10,\"y\":20,\"lines\":[{\"text\":\"X\",\"dx\":0}],\"font\":\"helvetica\",\"bold\":false,\"italic\":false,\"size\":10,\"color\":\"#000000\",\"opacity\":1}]}", rt);
        c = pdf_do(js, od, 0, NULL, NULL, &o, &sk, &e);          /* page 3 inherits /Rotate and nothing else */
        CHECK(c == CV_OK && page_rot(o.primary, 2) == 180);
        _snprintf(first, sizeof first - 1, "%s", o.primary); cv_pdf_outputs_free(&o);
        fj = json_path(first);
        _snprintf(js2, sizeof js2 - 1, "{\"tool\":\"edit\",\"input\":\"%s\",\"items\":[{\"type\":\"text\",\"page\":2,\"x\":10,\"y\":20,\"lines\":[{\"text\":\"Y\",\"dx\":0}],\"font\":\"helvetica\",\"bold\":true,\"italic\":false,\"size\":10,\"color\":\"#000000\",\"opacity\":1}]}", fj);
        c = pdf_do(js2, od, 0, NULL, NULL, &o, &sk, &e);
        CHECK(c == CV_OK);
        if (c == CV_OK) {
            char *t = page_content(o.primary, 2);
            CHECK(t && strstr(t, "/CvF1 10 Tf") && strstr(t, "/CvF2 10 Tf"));   /* no name collision */
            free(t);
        }
        cv_pdf_outputs_free(&o); free(fj);
    }
    free(t3); free(rt); free(png);
}

/* ---- OCR with a fake services table ---- */
static cv_code fake_render(void *user, const char *path, int page, int width_px, uint8_t **bgra, int *w, int *h, cv_error *err) {
    int *calls = (int *)user; size_t n; (void)path; (void)err;
    (*calls)++;
    *w = width_px; *h = width_px * 14 / 10;
    n = (size_t)*w * (size_t)*h * 4;
    *bgra = (uint8_t *)malloc(n);
    memset(*bgra, 255, n);
    (void)page;
    return CV_OK;
}
static cv_code fake_ocr(void *user, const uint8_t *bgra, int w, int h, const char *lang, cv_ocr_result *out, cv_error *err) {
    (void)user; (void)bgra; (void)h; (void)err;
    if (strcmp(lang, "pt-BR")) return cv_fail(err, CV_E_OCR_UNAVAILABLE, "language not installed");
    out->words = (cv_ocr_word *)calloc(2, sizeof(cv_ocr_word));
    out->n = 2;
    out->words[0].x = (float)w / 10; out->words[0].y = 100; out->words[0].w = (float)w / 5; out->words[0].h = 40; out->words[0].text = _strdup("a\xC3\xA7\xC3\xA3o"); out->words[0].line = 0;
    out->words[1].x = (float)w / 2; out->words[1].y = 100; out->words[1].w = (float)w / 5; out->words[1].h = 40; out->words[1].text = _strdup("conclu\xC3\xAD" "da"); out->words[1].line = 0;
    return CV_OK;
}

static void test_pdf_ocr(void) {
    cv_pdf_outputs o; cv_error e; int sk, calls = 0; cv_code c; char js[2048]; char *sc = json_path(sample("scan-ptbr.pdf")), *t3 = json_path(sample("text-3p.pdf"));
    cv_pdf_services svc; cv_ctx ctx; const char *od = outdir("ocr");
    memset(&svc, 0, sizeof svc); svc.user = &calls; svc.render_bgra = fake_render; svc.ocr = fake_ocr;
    memset(&ctx, 0, sizeof ctx);
    _snprintf(js, sizeof js - 1, "{\"tool\":\"ocr\",\"input\":\"%s\",\"language\":\"pt-BR\",\"skipPagesWithText\":true}", sc);
    c = pdf_do(js, od, 0, &svc, &ctx, &o, &sk, &e);
    CHECK(c == CV_OK && calls == 1);
    if (c == CV_OK) {
        char *t = page_content(o.primary, 0);
        CHECK(t && strstr(t, "3 Tr") && strstr(t, "(a\\347\\343o ) Tj") && strstr(t, "(conclu\\355da) Tj") && strstr(t, " Tz"));
        free(t);
        CHECK(strstr(o.primary, "(OCR).pdf") != NULL);
    }
    cv_pdf_outputs_free(&o);
    _snprintf(js, sizeof js - 1, "{\"tool\":\"ocr\",\"input\":\"%s\",\"language\":\"pt-BR\",\"skipPagesWithText\":true}", t3);
    memset(&ctx, 0, sizeof ctx); calls = 0;
    c = pdf_do(js, od, 0, &svc, &ctx, &o, &sk, &e);
    { int i, w = 0; for (i = 0; i < ctx.warn.n; i++) if (!strcmp(ctx.warn.ids[i], "ocr_nothing_to_do")) w = 1;
      CHECK(c == CV_OK && calls == 0 && w && pdf_pages(o.primary) == 3); }
    cv_pdf_outputs_free(&o);
    _snprintf(js, sizeof js - 1, "{\"tool\":\"ocr\",\"input\":\"%s\",\"language\":\"xx-XX\",\"skipPagesWithText\":true}", sc);
    c = pdf_do(js, od, 0, &svc, NULL, &o, &sk, &e);
    CHECK(c == CV_E_OCR_UNAVAILABLE);
    CHECK(dir_count(od, "scan-ptbr (OCR)*.pdf") == 1);          /* the failed runs left nothing behind */
    c = pdf_do(js, od, 0, NULL, NULL, &o, &sk, &e);
    CHECK(c == CV_E_OCR_UNAVAILABLE);
    free(sc); free(t3);
}

static void test_pdf_errors(void) {
    cv_pdf_outputs o; cv_error e; int sk; cv_code c; char js[2048]; pdf_cb cb; cv_ctx ctx; const char *od = outdir("err"); char p[1300];
    char *t3 = json_path(sample("text-3p.pdf")), *en = json_path(sample("encrypted-user.pdf")), *br = json_path(sample("broken.pdf"));
    _snprintf(js, sizeof js - 1, "{\"tool\":\"extract\",\"input\":\"%s\",\"pages\":[0],\"separate\":false}", en);
    c = pdf_do(js, od, 0, NULL, NULL, &o, &sk, &e);
    CHECK(c == CV_E_PDF_PASSWORD_REQUIRED);
    _snprintf(js, sizeof js - 1, "{\"tool\":\"extract\",\"input\":\"%s\",\"pages\":[0],\"separate\":false}", br);
    c = pdf_do(js, od, 0, NULL, NULL, &o, &sk, &e);
    CHECK(c == CV_E_DECODE_FAILED || c == CV_OK);
    if (c == CV_OK) cv_pdf_outputs_free(&o);
    /* cancel in the middle of a merge: nothing is left behind */
    memset(&cb, 0, sizeof cb); cb.cancel_after_process = 1;
    memset(&ctx, 0, sizeof ctx); ctx.cancel = &cb.cancel; ctx.on_progress = pdf_progress; ctx.user = &cb;
    _snprintf(js, sizeof js - 1, "{\"tool\":\"merge\",\"inputs\":[\"%s\",\"%s\"],\"outputName\":\"cancelme\"}", t3, t3);
    c = pdf_do(js, od, 0, NULL, &ctx, &o, &sk, &e);
    CHECK(c == CV_E_CANCELLED && o.n_files == 0 && !o.primary);
    CHECK(dir_count(od, "cancelme*") == 0);
    cb.cancel = 0;
    _snprintf(js, sizeof js - 1, "{\"tool\":\"split\",\"input\":\"%s\",\"mode\":\"every_page\"}", t3);
    c = pdf_do(js, outdir("cancel2"), 0, NULL, &ctx, &o, &sk, &e);
    CHECK(c == CV_E_CANCELLED);
    { char q[1300]; _snprintf(q, sizeof q - 1, "%s\\*", outdir("cancel2")); CHECK(dir_count(outdir("cancel2"), "*") == 0); (void)q; }
    /* fuzz: hostile inputs never crash and return an error code (or recover) */
    {
        static const uint8_t junk[] = "%PDF-1.4\n1 0 obj\n<< /Type /Catalog /Pages 2 0 R >>\nendobj\n2 0 obj\n<< /Type /Pages /Kids [2 0 R] /Count 1 >>\nendobj\ntrailer\n<< /Root 1 0 R >>\n%%EOF\n";
        uint8_t rnd[4096]; size_t i; cv_pdf_info inf; unsigned s = 12345; uint8_t *buf; size_t bn;
        const char *names[4]; cv_code cc[4];
        names[0] = "fz0.pdf"; names[1] = "fzloop.pdf"; names[2] = "fzrand.pdf"; names[3] = "fzhalf.pdf";
        _snprintf(p, sizeof p - 1, "%s\\fz0.pdf", g_dir); put_file(p, "", 0);
        _snprintf(p, sizeof p - 1, "%s\\fzloop.pdf", g_dir); put_file(p, junk, sizeof junk - 1);
        memcpy(rnd, "%PDF-1.7\n", 9);
        for (i = 9; i < sizeof rnd; i++) { s = s * 1103515245u + 12345u; rnd[i] = (uint8_t)(s >> 16); }
        _snprintf(p, sizeof p - 1, "%s\\fzrand.pdf", g_dir); put_file(p, rnd, sizeof rnd);
        if (cv_read_file(sample("text-3p.pdf"), 1 << 20, &buf, &bn, &e) == CV_OK) {
            _snprintf(p, sizeof p - 1, "%s\\fzhalf.pdf", g_dir); put_file(p, buf, bn / 2); free(buf);
        }
        for (i = 0; i < 4; i++) {
            _snprintf(p, sizeof p - 1, "%s\\%s", g_dir, names[i]);
            cc[i] = cv_pdf_get_info(p, &inf, &e);
            if (cc[i] == CV_OK) cv_pdf_info_free(&inf);
        }
        CHECK(cc[0] == CV_E_UNSUPPORTED_FORMAT);
        CHECK(cc[1] != CV_OK);                  /* page tree loop */
        CHECK(cc[2] == CV_E_DECODE_FAILED);
        CHECK(cc[3] == CV_OK || cc[3] == CV_E_DECODE_FAILED);
    }
    free(t3); free(en); free(br);
}

static void test_pdf_unicode_dir(void) {
    cv_pdf_outputs o; cv_error e; int sk; cv_code c; char js[2048], od[1300]; char *t3 = json_path(sample("text-3p.pdf"));
    _snprintf(od, sizeof od - 1, "%s\\sa\xC3\xAD" "da \xC3\xA7\xC3\xA3o", g_dir);
    _snprintf(js, sizeof js - 1, "{\"tool\":\"extract\",\"input\":\"%s\",\"pages\":[1],\"separate\":false}", t3);
    c = pdf_do(js, od, 0, NULL, NULL, &o, &sk, &e);
    CHECK(c == CV_OK && pdf_pages(o.primary) == 1 && page_marker(o.primary, 0) == 2);
    cv_pdf_outputs_free(&o);
    free(t3);
}

static void test_pdf(void) {
    init_samples();
    test_pdf_detect(); test_pdf_info(); test_pdf_validation(); test_pdf_geometry(); test_pdf_assembly(); test_pdf_overlay();
    test_pdf_ocr(); test_pdf_errors(); test_pdf_unicode_dir();
}

int main(void) {
    cv_error e; char *d;
    CoInitializeEx(NULL, COINIT_MULTITHREADED);
    d = cv_make_tmpdir(&e);
    if (!d) { printf("cannot create temp dir\n"); return 2; }
    strncpy(g_dir, d, sizeof g_dir - 1); free(d);
    test_detect(); test_csv(); test_infer(); test_yaml(); test_json(); test_yaml_quoting(); test_text(); test_options(); test_naming(); test_longpath_xlsx(); test_pdf();
    { wchar_t *w = cv_wpath(g_dir); cv_remove_tree(w); free(w); }
    printf("%d checks, %d failed\n", g_total, g_fail);
    return g_fail ? 1 : 0;
}
