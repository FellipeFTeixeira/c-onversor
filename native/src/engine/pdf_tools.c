/* PDF tools - STUB written by the lead so the tree builds before Worker A lands the real
 * implementation (qpdf). Worker A replaces this file (and may split it into pdf_*.c). */
#include "cv_pdf.h"
#include <stdlib.h>

struct cv_pdf_op { int unused; };

void cv_ocr_result_free(cv_ocr_result *r) {
    size_t i;
    if (!r) return;
    for (i = 0; i < r->n; i++) free(r->words[i].text);
    free(r->words);
    r->words = NULL; r->n = 0;
}

cv_code cv_pdf_get_info(const char *path, cv_pdf_info *out, cv_error *err) {
    (void)path; out->page_count = 0; out->pages = NULL;
    return cv_fail(err, CV_E_INTERNAL, "pdf tools not implemented");
}
void cv_pdf_info_free(cv_pdf_info *info) { if (info) { free(info->pages); info->pages = NULL; info->page_count = 0; } }
yyjson_mut_val *cv_pdf_info_json(yyjson_mut_doc *d, const char *path, uint64_t size, const cv_pdf_info *info) {
    (void)path; (void)size; (void)info; return yyjson_mut_obj(d);
}
cv_code cv_pdf_op_from_json(yyjson_val *op, cv_pdf_op **out, cv_error *err) {
    (void)op; *out = NULL; return cv_fail(err, CV_E_INTERNAL, "pdf tools not implemented");
}
void cv_pdf_op_free(cv_pdf_op *op) { free(op); }
const char *cv_pdf_op_tool(const cv_pdf_op *op) { (void)op; return ""; }
int cv_pdf_op_inputs(const cv_pdf_op *op, const char *const **inputs) { (void)op; *inputs = NULL; return 0; }
void cv_pdf_outputs_free(cv_pdf_outputs *o) {
    int i;
    if (!o) return;
    for (i = 0; i < o->n_files; i++) free(o->files[i]);
    free(o->files); free(o->primary);
    o->files = NULL; o->primary = NULL; o->n_files = 0;
}
cv_code cv_pdf_run(const cv_pdf_op *op, const cv_outspec *out, const cv_pdf_services *svc, cv_ctx *ctx,
                   cv_pdf_outputs *outputs, int *skipped, cv_error *err) {
    (void)op; (void)out; (void)svc; (void)ctx; (void)outputs; *skipped = 0;
    return cv_fail(err, CV_E_INTERNAL, "pdf tools not implemented");
}

/* STUB: ignores pdf_only. Worker A implements the real one next to cv_inspect_paths and deletes this. */
void cv_inspect_paths_purpose(const char *const *paths, size_t n, int recursive, int pdf_only, volatile LONG *cancel,
                              cv_inspect_result *out) {
    (void)pdf_only;
    cv_inspect_paths(paths, n, recursive, cancel, out);
}
