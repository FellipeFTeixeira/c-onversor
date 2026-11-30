/* C-onversor conversion engine - public API (pure C17, no UI dependencies). */
#ifndef CV_ENGINE_H
#define CV_ENGINE_H

#include <windows.h>
#include <objbase.h>
#include <stddef.h>
#include <stdint.h>
#include "yyjson.h"
#include "cv_limits.h"

/* C linkage when included from C++ (the WinRT bridge); purely additive. */
#ifdef __cplusplus
extern "C" {
#endif

#define CV_APP_VERSION "0.2.0"

/* ------------------------------------------------------------------ errors */
typedef enum {
    CV_OK = 0,
    CV_E_INVALID_REQUEST, CV_E_UNKNOWN_COMMAND, CV_E_PROTOCOL_MISMATCH, CV_E_NOT_FOUND,
    CV_E_ACCESS_DENIED, CV_E_UNSUPPORTED_FORMAT, CV_E_UNSUPPORTED_CONVERSION,
    CV_E_UNSUPPORTED_STRUCTURE, CV_E_DECODE_FAILED, CV_E_ENCODE_FAILED, CV_E_TOO_LARGE,
    CV_E_LIMIT_EXCEEDED, CV_E_LIBREOFFICE_MISSING, CV_E_LIBREOFFICE_FAILED, CV_E_TIMEOUT,
    CV_E_CANCELLED, CV_E_IO_ERROR, CV_E_BUSY, CV_E_INTERNAL,
    CV_E_PDF_PASSWORD_REQUIRED, CV_E_OCR_UNAVAILABLE,
    CV_E__COUNT
} cv_code;

typedef struct {
    cv_code code;
    char message[256];
    char path[1024];     /* UTF-8, may be empty */
    char field[64];      /* details.field for invalid_request */
    int  job_index;      /* details.jobIndex, -1 = none */
    DWORD win32;         /* 0 = none */
    long  hresult;       /* 0 = none */
    int   exit_code;     /* -1 = none */
    char  log[2100];     /* last bytes of child output */
} cv_error;

const char *cv_code_name(cv_code c);
void cv_error_clear(cv_error *e);
/* Sets the error and returns the code (so callers can `return cv_fail(...)`). */
cv_code cv_fail(cv_error *e, cv_code c, const char *fmt, ...);
cv_code cv_fail_win32(cv_error *e, cv_code c, DWORD win32, const char *path, const char *what);
cv_code cv_code_from_win32(DWORD w);

/* --------------------------------------------------------------- warnings */
typedef struct { const char *ids[16]; int n; } cv_warnings;
void cv_warn(cv_warnings *w, const char *id);

/* ----------------------------------------------------------------- formats */
typedef enum {
    CV_T_PNG = 0, CV_T_JPG, CV_T_WEBP, CV_T_BMP, CV_T_GIF, CV_T_TIFF, CV_T_ICO,
    CV_T_PDF, CV_T_CSV, CV_T_JSON, CV_T_XLSX, CV_T_YAML, CV_T_TEXT,
    CV_T__COUNT
} cv_target;
#define CV_TBIT(t) (1u << (t))
const char *cv_target_name(cv_target t);
int cv_target_parse(const char *s, cv_target *t);
const char *cv_target_ext(cv_target t); /* extension without dot ("text" -> NULL) */

typedef struct {
    char *path;            /* UTF-8, absolute, backslashes (malloc) */
    char *name;
    char ext[16];
    uint64_t size;
    const char *kind;      /* "image" | "document" | "spreadsheet" | "data" | "text" | "unknown" */
    const char *format;    /* detectedFormat or NULL */
    unsigned targets;      /* bitmask of CV_TBIT */
} cv_fileinfo;

typedef struct { char *path; cv_code reason; } cv_skipped;

typedef struct {
    cv_fileinfo *files; size_t nfiles, capfiles;
    cv_skipped *skipped; size_t nskipped, capskipped;
} cv_inspect_result;

void cv_fileinfo_free(cv_fileinfo *f);
void cv_inspect_result_free(cv_inspect_result *r);
/* Image decoders available (WIC probing). Safe to call from any thread. */
void cv_probe_decoders(int *heic, int *avif);
cv_code cv_inspect_one(const char *path, cv_fileinfo *out, cv_error *err);
/* Expand files/folders. `cancel` may be NULL. */
void cv_inspect_paths(const char *const *paths, size_t n, int recursive, volatile LONG *cancel,
                      cv_inspect_result *out);
/* Same as cv_inspect_paths; pdf_only != 0 = FilePurpose "pdf": keep only files whose format is "pdf",
 * everything else goes to skipped as unsupported_format (docs/pdf-tools.md §3). Worker A implements it. */
void cv_inspect_paths_purpose(const char *const *paths, size_t n, int recursive, int pdf_only, volatile LONG *cancel,
                              cv_inspect_result *out);
int cv_detect_buffer(const uint8_t *head, size_t n, const char *ext, const char **format, const char **kind,
                     unsigned *targets);

/* -------------------------------------------------------------------- opts */
typedef struct {
    int mode;              /* 0 none, 1 fit, 2 exact, 3 percent */
    int width, height, percent;
    int allow_upscale;
} cv_resize;

typedef struct {
    int quality, lossless, strip_metadata;
    uint32_t background;   /* 0xRRGGBB */
    cv_resize resize;
    int ico_sizes[8]; int n_ico;
} cv_image_opts;

typedef struct {
    int page_size;         /* 0 image, 1 a4, 2 letter */
    int orientation;       /* 0 auto, 1 portrait, 2 landscape */
    double margin_mm;
    char output_name[256];
} cv_pdf_opts;

typedef struct {
    int csv_delimiter;     /* 0 = auto, else the character */
    int csv_out_delimiter;
    int csv_out_bom, header, json_indent, infer_types;
    int sheet_index;       /* >= 0: index; -1: use sheet_name */
    char sheet_name[128];
} cv_data_opts;

typedef enum { CV_ENC_UTF8 = 0, CV_ENC_UTF8_BOM, CV_ENC_UTF16LE, CV_ENC_UTF16BE, CV_ENC_CP1252, CV_ENC_LATIN1, CV_ENC_AUTO = -1 } cv_enc;
typedef enum { CV_EOL_KEEP = 0, CV_EOL_LF, CV_EOL_CRLF, CV_EOL_CR } cv_eol;
typedef struct { int encoding, source_encoding, eol; } cv_text_opts;

typedef struct { cv_image_opts image; cv_pdf_opts pdf; cv_data_opts data; cv_text_opts text; } cv_options;

void cv_options_defaults(cv_options *o);
/* Overlay the ConvertOptions JSON object `obj` onto `o`. Unknown fields ignored. */
cv_code cv_options_apply_json(cv_options *o, yyjson_val *obj, cv_error *err);
/* Settings.defaults -> {image,pdf,data,text} object appended to `parent`. */
yyjson_mut_val *cv_options_to_json(yyjson_mut_doc *doc, const cv_options *o);
cv_code cv_text_enc_parse(const char *s, int *out);
const char *cv_text_enc_name(int e);

/* --------------------------------------------------------------- job model */
typedef struct {
    int mode;              /* 0 same_folder, 1 folder */
    char folder[1024];
    int conflict;          /* 0 rename, 1 overwrite, 2 skip */
} cv_outspec;

typedef struct cv_ctx {
    volatile LONG *cancel;                 /* non-zero => cancel requested */
    void (*on_progress)(void *user, double progress /* <0 = indeterminate */, const char *stage);
    void *user;
    cv_warnings warn;
    const char *lo_path;                   /* configured soffice path or NULL (auto) */
} cv_ctx;

static __inline int cv_cancelled(const cv_ctx *c) { return c && c->cancel && *c->cancel; }
void cv_progress(cv_ctx *c, double p, const char *stage);

typedef struct {
    const char *const *inputs; int n_inputs;
    cv_target target;
    cv_options opts;
} cv_job;

/* Run one job. On success returns CV_OK and sets *output (malloc'd) or *skipped=1. */
cv_code cv_run_job(const cv_job *job, const cv_outspec *out, cv_ctx *ctx, char **output, int *skipped,
                   cv_error *err);
/* Validate that `target` is allowed for the given inputs (used by convert.start). */
cv_code cv_validate_job(const cv_job *job, cv_error *err);

/* ------------------------------------------------------------------ fsutil */
wchar_t *cv_utf8_to_w(const char *s);                 /* malloc'd */
char *cv_w_to_utf8(const wchar_t *s);                 /* malloc'd */
wchar_t *cv_wpath(const char *utf8);                  /* absolute, normalized, \\?\ if long; malloc'd */
char *cv_norm_path(const char *utf8);                 /* absolute, backslashes, no \\?\; malloc'd */
int cv_path_equal(const char *a, const char *b);      /* case-insensitive, normalized */
cv_code cv_read_file(const char *path, size_t maxsize, uint8_t **buf, size_t *n, cv_error *err);
cv_code cv_read_file_w(const wchar_t *wpath, const char *dispname, size_t maxsize, uint8_t **buf, size_t *n,
                       cv_error *err);
cv_code cv_write_file_w(const wchar_t *wpath, const void *data, size_t n, cv_error *err);
cv_code cv_file_size(const char *path, uint64_t *size, cv_error *err);
cv_code cv_ensure_dir(const char *utf8dir, cv_error *err);
char *cv_dirname(const char *path);                   /* malloc'd */
char *cv_stem(const char *path);                      /* malloc'd, no dir, no ext */
const char *cv_basename(const char *path);
void cv_ext_lower(const char *path, char *out, size_t cap);
char *cv_appdata_dir(int local);                      /* %LOCALAPPDATA%\C-onversor or %APPDATA%\C-onversor */
char *cv_make_tmpdir(cv_error *err);                  /* unique dir under local tmp (UTF-8) */
void cv_remove_tree(const wchar_t *wdir);
void cv_purge_tmp(void);

typedef struct {
    wchar_t *final_w, *tmp_w;
    char *final_utf8;
    int placeholder;                                   /* we created an empty file at final_w */
    int committed;
} cv_outfile;
/* Returns CV_OK; *skip=1 when conflict==skip and the target exists. */
cv_code cv_outfile_begin(cv_outfile *of, const char *dir, const char *stem, const char *ext, int conflict,
                         const char *const *inputs, int n_inputs, int *skip, cv_error *err);
cv_code cv_outfile_commit(cv_outfile *of, cv_error *err);
void cv_outfile_abort(cv_outfile *of);
void cv_outfile_free(cv_outfile *of);
/* Build UTF-8 sibling names with " (n)" suffix. */

/* Called with the final path whenever an output name is reserved (used to ignore our own files in watchers). */
extern void (*cv_reserve_hook)(const char *final_path);

/* --------------------------------------------------------------- text/enc */
/* Decode to UTF-8 (BOM stripped). `src_enc` may be CV_ENC_AUTO. */
cv_code cv_decode_text(const uint8_t *buf, size_t n, int src_enc, char **utf8, size_t *utf8_len,
                       cv_warnings *w, cv_error *err);
/* Re-encode UTF-8 -> bytes with eol normalization. */
cv_code cv_encode_text(const char *utf8, size_t n, int enc, int eol, uint8_t **out, size_t *outn,
                       cv_warnings *w, cv_error *err);
void cv_normalize_eol_utf8(const char *in, size_t n, int eol, char **out, size_t *outn);

/* ------------------------------------------------------------------ images */
typedef struct {
    uint32_t w, h;
    uint8_t *bgra;          /* straight alpha, w*h*4 */
    int has_alpha;          /* any pixel with alpha != 255 */
    double dpi;             /* from file, 96 if unknown */
} cv_bitmap;
void cv_bitmap_free(cv_bitmap *b);
cv_code cv_image_load(const char *path, const cv_image_opts *o, int apply_resize, cv_bitmap *out, cv_ctx *ctx,
                      cv_error *err);
cv_code cv_image_save(const cv_bitmap *b, cv_target target, const cv_image_opts *o, const wchar_t *tmp_w,
                      cv_ctx *ctx, cv_error *err);
/* WIC helpers */
cv_code cv_wic_init_thread(void);
/* Cheap header probe (no pixel decode): size, EXIF orientation, dpi. */
cv_code cv_image_probe(const char *path, uint32_t *w, uint32_t *h, int *orientation, double *dpi, cv_error *err);

cv_code cv_webp_load(const uint8_t *buf, size_t n, cv_bitmap *out, cv_warnings *w, cv_error *err);
cv_code cv_webp_save(const cv_bitmap *b, const cv_image_opts *o, const wchar_t *tmp_w, cv_error *err);

/* PDF */
cv_code cv_images_to_pdf(const char *const *inputs, int n, const cv_options *o, const wchar_t *tmp_w, cv_ctx *ctx,
                         cv_error *err);

/* Office */
cv_code cv_office_to_pdf(const char *input, const char *lo_path, const wchar_t *tmp_w, cv_ctx *ctx, cv_error *err);
typedef struct { int available; char path[1024]; char version[64]; } cv_lo_info;
void cv_lo_probe(const char *configured, cv_lo_info *info);

/* Data */
cv_code cv_data_convert(const char *input, const char *in_format, cv_target target,
                        const cv_options *o, const wchar_t *tmp_w, cv_ctx *ctx, cv_error *err);
cv_code cv_text_convert(const char *input, const cv_options *o, const wchar_t *tmp_w, cv_ctx *ctx, cv_error *err);

/* --------------------------------------------------------------- wire JSON */
char *cv_json_dup(yyjson_mut_doc *doc);
yyjson_mut_val *cv_fileinfo_json(yyjson_mut_doc *doc, const cv_fileinfo *f);
yyjson_mut_val *cv_error_json(yyjson_mut_doc *doc, const cv_error *e);
yyjson_mut_val *cv_capabilities_json(yyjson_mut_doc *doc, const char *lo_configured, int ctx_registered);
yyjson_mut_val *cv_inspect_json(yyjson_mut_doc *doc, const cv_inspect_result *r);
/* Build a JobUpdate JSON string. */
typedef struct {
    const char *batch_id, *job_id, *watch_rule_id; const char *const *inputs; int n_inputs; cv_target target;
    const char *state; double progress; const char *stage; const char *output;
    const cv_error *err; const cv_warnings *warn;
    const char *tool;                          /* pdf.run jobs: PdfTool name, else NULL */
    const char *const *outputs; int n_outputs; /* pdf.run multi-file results, else NULL/0 */
} cv_jobupdate;
char *cv_jobupdate_to_json(const cv_jobupdate *u);
yyjson_mut_val *cv_jobupdate_json(yyjson_mut_doc *doc, const cv_jobupdate *u);

#ifdef __cplusplus
}
#endif

#endif
