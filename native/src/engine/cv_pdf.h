/* C-onversor PDF tools - engine API (pure C17 on top of qpdf's C API).
 *
 * OWNERSHIP: declared by the lead (contract). Worker A implements it in native/src/engine/pdf_*.c.
 * Worker B consumes it from the app layer (ipc.c / jobs.c). Do not change signatures without
 * telling the lead; semantics live in docs/pdf-tools.md.
 *
 * Coordinates: every geometric value that crosses this API (edit items, crop box, OCR words after
 * conversion) is in "display space": PDF points, origin at the top-left corner of the page AS
 * DISPLAYED (visible box = CropBox clipped to MediaBox, with /Rotate applied), x to the right,
 * y downwards. The engine converts to PDF user space itself. */
#ifndef CV_PDF_H
#define CV_PDF_H

#include "engine.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ------------------------------------------------------------------ info */
typedef struct {
    double width, height;   /* displayed size in points (after /Rotate, visible box) */
    int rotation;           /* effective /Rotate normalised to 0, 90, 180, 270 */
    int has_text;           /* page (or a form XObject one level deep) has a non-empty /Font resource */
} cv_pdf_page;

typedef struct {
    int page_count;
    cv_pdf_page *pages;     /* page_count entries (malloc) */
} cv_pdf_info;

/* Opens the file with qpdf (recovery mode on). Errors: not_found, access_denied, unsupported_format
 * (not a PDF), pdf_password_required (needs a user password), decode_failed (unrecoverable),
 * too_large (> CV_PDF_MAX_FILE or > CV_PDF_MAX_PAGES pages). */
cv_code cv_pdf_get_info(const char *path, cv_pdf_info *out, cv_error *err);
void cv_pdf_info_free(cv_pdf_info *info);
/* PdfInfo JSON (see ui/src/ipc/contract.ts): {path,name,size,pageCount,pages:[{width,height,rotation,hasText}]} */
yyjson_mut_val *cv_pdf_info_json(yyjson_mut_doc *d, const char *path, uint64_t size, const cv_pdf_info *info);

#define CV_PDF_MAX_FILE   ((uint64_t)1024 * 1024 * 1024)  /* 1 GiB per input */
#define CV_PDF_MAX_PAGES  10000                           /* per input document and per output */
#define CV_PDF_MAX_ITEMS  5000                            /* edit items per operation */
#define CV_PDF_MAX_POINTS 500000                          /* ink + polygon points per operation */
#define CV_PDF_MAX_INPUTS 200                             /* merge / organize inputs */

/* -------------------------------------------------------------- services */
/* Provided by the caller (the GUI and the CLI pass cv_winrt_services(); tests may pass NULL).
 * Rendering and OCR are Windows Runtime features that live outside the engine. */
typedef struct {
    float x, y, w, h;       /* word bounding box in PIXELS of the bitmap given to ocr() */
    char *text;             /* UTF-8, malloc */
    int line;               /* 0-based line index within the page, words of a line are consecutive */
} cv_ocr_word;

typedef struct { cv_ocr_word *words; size_t n; } cv_ocr_result;
void cv_ocr_result_free(cv_ocr_result *r);   /* implemented in the engine (frees words[i].text and words) */

typedef struct cv_pdf_services {
    void *user;
    /* Renders page `page` (0-based) of `path` as displayed (visible box, /Rotate applied) onto an
     * opaque white background. Output: top-down BGRA, 4 bytes per pixel, stride w*4, malloc'd.
     * `width_px` is the requested width; height keeps the displayed aspect ratio. */
    cv_code (*render_bgra)(void *user, const char *path, int page, int width_px,
                           uint8_t **bgra, int *w, int *h, cv_error *err);
    /* Runs OCR on a BGRA bitmap. `lang` is a BCP-47 tag from Capabilities.ocr.languages.
     * Errors: ocr_unavailable (language not installed / engine missing), cancelled, internal. */
    cv_code (*ocr)(void *user, const uint8_t *bgra, int w, int h, const char *lang,
                   cv_ocr_result *out, cv_error *err);
} cv_pdf_services;

/* ------------------------------------------------------------ operations */
typedef struct cv_pdf_op cv_pdf_op;     /* opaque, parsed and validated PdfOperation */

/* Parses and validates a PdfOperation JSON object (shape, types, ranges, limits; no file
 * access). On failure returns invalid_request with err->field set (e.g. "op.items[3].points"). */
cv_code cv_pdf_op_from_json(yyjson_val *op, cv_pdf_op **out, cv_error *err);
void cv_pdf_op_free(cv_pdf_op *op);
/* "merge" | "split" | "remove" | "extract" | "organize" | "rotate" | "pageNumbers" | "crop" | "edit" | "ocr" */
const char *cv_pdf_op_tool(const cv_pdf_op *op);
/* Input PDFs referenced by the op, in order (borrowed pointers, valid until cv_pdf_op_free). */
int cv_pdf_op_inputs(const cv_pdf_op *op, const char *const **inputs);

typedef struct {
    char *primary;          /* JobUpdate.output: the output file, or the output folder for multi-file results */
    char **files;           /* every file written (JobUpdate.outputs), malloc'd */
    int n_files;
} cv_pdf_outputs;
void cv_pdf_outputs_free(cv_pdf_outputs *o);

/* Runs the operation. Uses the cv_outfile_* helpers (temp file + atomic move, conflict policy,
 * inputs never overwritten). Progress via cv_progress(ctx, 0..1, stage) with stages
 * "read" | "process" | "render" | "ocr" | "write". Honours ctx->cancel between pages.
 * `svc` may be NULL except for tool "ocr" (then: ocr_unavailable).
 * *skipped = 1 when the conflict policy is "skip" and the output exists (nothing written). */
cv_code cv_pdf_run(const cv_pdf_op *op, const cv_outspec *out, const cv_pdf_services *svc, cv_ctx *ctx,
                   cv_pdf_outputs *outputs, int *skipped, cv_error *err);

#ifdef __cplusplus
}
#endif

#endif
