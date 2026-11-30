/* PDF tools - engine-private declarations shared by pdf_*.c (and visible to the unit tests).
 * Semantics: docs/pdf-tools.md. Pure C17 on top of qpdf's C API. */
#ifndef CV_PDF_INTERNAL_H
#define CV_PDF_INTERNAL_H

#include "cv_pdf.h"
#include <qpdf/qpdf-c.h>
#include <stdarg.h>

/* ------------------------------------------------------------ byte buffer */
typedef struct { char *p; size_t len, cap; int oom; } pdf_buf;
void pdf_buf_init(pdf_buf *b);
void pdf_buf_free(pdf_buf *b);
int pdf_buf_put(pdf_buf *b, const void *data, size_t n);
int pdf_buf_puts(pdf_buf *b, const char *s);
/* Appends a number with at most 4 decimals, trailing zeros trimmed, locale independent. */
int pdf_buf_num(pdf_buf *b, double v);
/* Appends numbers separated by spaces, followed by `op` (e.g. "m", "re"). `n` doubles in v. */
int pdf_buf_nums_op(pdf_buf *b, const double *v, int n, const char *op);
/* Appends a PDF literal string "(...)" with escapes for bytes that are not printable ASCII. */
int pdf_buf_pdfstr(pdf_buf *b, const uint8_t *s, size_t n);
/* zlib deflate (malloc'd output). */
int pdf_deflate(const void *in, size_t n, uint8_t **out, size_t *outn);

/* -------------------------------------------------------------- geometry */
/* Visible box (CropBox clipped to MediaBox) and effective /Rotate of a page. */
typedef struct { double llx, lly, urx, ury; int rot; } pdf_vbox;
/* Displayed size in points (rotation applied). */
void pdf_vbox_display_size(const pdf_vbox *b, double *w, double *h);
/* Display space (origin top-left, y down) -> PDF user space (docs/pdf-tools.md section 7). */
void pdf_display_to_user(const pdf_vbox *b, double x, double y, double *X, double *Y);
/* The same mapping as a `cm` matrix: X = a*x + c*y + e, Y = b*x + d*y + f. m = {a,b,c,d,e,f}. */
void pdf_display_matrix(const pdf_vbox *b, double m[6]);

/* ---------------------------------------------------------------- text */
#define PDF_FONT_HELVETICA 0
#define PDF_FONT_TIMES     1
#define PDF_FONT_COURIER   2
/* Helvetica advance width (1/1000 em) of a Windows-1252 byte; 0 for undefined bytes. */
int pdf_helv_width(uint8_t c);
double pdf_helv_text_width(const uint8_t *s, size_t n, double size);
/* UTF-8 -> Windows-1252 (WinAnsi). Unmappable characters become '?' and *replaced is set.
 * Control characters become spaces. Returns malloc'd bytes (no terminator needed), *outn = length. */
uint8_t *pdf_utf8_to_cp1252(const char *utf8, size_t n, size_t *outn, int *replaced);
/* Baseline of text line `i` (docs/pdf-tools.md "Text metrics"). */
double pdf_text_baseline(int family, double y, double size, int i);
double pdf_font_ascent(int family);
double pdf_font_descent(int family);

/* Arrow geometry (docs/pdf-tools.md "Arrow"). Returns 0 when from == to (nothing to draw). */
typedef struct {
    int has_shaft;
    double shaft[4];        /* x0,y0,x1,y1 */
    double head[6];         /* tip, base corner 1, base corner 2 */
    double head_len;
} pdf_arrow;
int pdf_arrow_geometry(double fx, double fy, double tx, double ty, double stroke_w, pdf_arrow *out);

/* ------------------------------------------------------------- documents */
typedef struct {
    qpdf_data q;
    int npages;
    char *path;             /* UTF-8, normalised */
    uint64_t size;
    int repaired;           /* qpdf reported damage and recovered */
    int has_structure;      /* /Outlines or /AcroForm present (lost when pages are copied to a new file) */
} pdf_doc;

/* Opens `path` (recovery on, inherited page attributes pushed down to the pages). */
cv_code pdf_doc_open(const char *path, pdf_doc *d, cv_error *err);
void pdf_doc_close(pdf_doc *d);
/* Consumes the pending qpdf error (if any) into `err` with `fallback` as code; returns the code. */
cv_code pdf_qpdf_fail(qpdf_data q, cv_error *err, cv_code fallback, const char *what);
/* Discards pending qpdf warnings; returns 1 when one of them reports a damaged file. */
int pdf_drain_warnings(qpdf_data q);
/* Geometry of one page (never fails: broken boxes fall back to sane defaults). */
void pdf_page_geom(qpdf_data q, qpdf_oh page, pdf_vbox *vb, int *has_text);
/* Reads a normalised [llx lly urx ury] box from page key `key`; 0 when missing or invalid. */
int pdf_read_box(qpdf_data q, qpdf_oh page, const char *key, double b[4]);
/* Collects the keys of dictionary `dict` (strdup'd, up to `max`). Returns count. Free with pdf_keys_free. */
int pdf_dict_keys(qpdf_data q, qpdf_oh dict, char ***keys, int max);
void pdf_keys_free(char **keys, int n);
/* Reads a number object; returns 0 when `oh` is not a number. */
int pdf_get_num(qpdf_data q, qpdf_oh oh, double *v);
/* Builds a number object (real or integer). */
qpdf_oh pdf_new_num(qpdf_data q, double v);

/* ------------------------------------------------------------ operations */
enum { PDF_T_MERGE = 0, PDF_T_SPLIT, PDF_T_REMOVE, PDF_T_EXTRACT, PDF_T_ORGANIZE, PDF_T_ROTATE,
       PDF_T_PAGENUMBERS, PDF_T_CROP, PDF_T_EDIT, PDF_T_OCR, PDF_T__COUNT };
extern const char *const pdf_tool_names[PDF_T__COUNT];
enum { PDF_SPLIT_EVERY_PAGE = 0, PDF_SPLIT_EVERY_N, PDF_SPLIT_RANGES };
enum { PDF_POS_TL = 0, PDF_POS_TC, PDF_POS_TR, PDF_POS_BL, PDF_POS_BC, PDF_POS_BR };
enum { PI_TEXT = 0, PI_IMAGE, PI_INK, PI_RECT, PI_ELLIPSE, PI_LINE, PI_ARROW, PI_POLYGON };

typedef struct { double x, y; } pdf_pt;
typedef struct { char *text; double dx; } pdf_line;

typedef struct {
    int type, page;
    double opacity;
    double x, y, w, h, rotation;
    pdf_pt from, to;
    pdf_pt *pts; int npts; int closed;
    double stroke_w;
    long stroke_color, fill_color;      /* -1 = none, else 0xRRGGBB */
    pdf_line *lines; int nlines;
    int font, bold, italic;
    double size;
    long color;
    char *path;
} pdf_item;

typedef struct { int file, page, rotate; } pdf_orgpage;
typedef struct { int page, angle; } pdf_rot;

struct cv_pdf_op {
    int tool;
    char **inputs; int n_inputs;
    const char **input_ptrs;
    char *output_name;
    int split_mode, split_n;
    int (*ranges)[2]; int n_ranges;
    int *pages; int n_pages; int has_pages;
    int separate;
    pdf_orgpage *org; int n_org;
    pdf_rot *rots; int n_rots;
    int start_at; char *format; int position; double margin, size; long color;
    double box[4];
    pdf_item *items; int n_items;
    char *language; int skip_text;
};

/* --------------------------------------------------------------- overlay */
typedef struct { int key; qpdf_oh obj; } pdf_gs_ent;
typedef struct { char *path; qpdf_oh obj; } pdf_img_ent;
typedef struct { int key; int name; } pdf_pgs_ent;
typedef struct { qpdf_oh obj; int name; } pdf_pim_ent;

/* Document-level cache of the objects shared by every overlay (fonts, ExtGStates, images). */
typedef struct {
    qpdf_data q;
    cv_warnings *warn;
    cv_ctx *ctx;
    qpdf_oh q_stream, cap_q_stream;
    qpdf_oh font_obj[12];
    pdf_gs_ent *gs; int n_gs;
    pdf_img_ent *imgs; int n_imgs;
    int used_transparency;
} pdf_edit_doc;

void pdf_edit_doc_init(pdf_edit_doc *e, qpdf_data q, cv_warnings *w, cv_ctx *ctx);
void pdf_edit_doc_free(pdf_edit_doc *e);

typedef struct {
    pdf_edit_doc *doc;
    qpdf_oh page;
    pdf_vbox vb;
    double disp_w, disp_h;
    pdf_buf buf;
    qpdf_oh res, fonts, xobjs, gss;
    int font_name[12];
    int next_font, next_im, next_gs;
    pdf_pgs_ent *gs; int n_gs;
    pdf_pim_ent *ims; int n_ims;
} pdf_page_edit;

cv_code pdf_page_begin(pdf_page_edit *pe, pdf_edit_doc *d, qpdf_oh page, cv_error *err);
void pdf_page_abort(pdf_page_edit *pe);
cv_code pdf_page_add_item(pdf_page_edit *pe, const pdf_item *it, cv_error *err);
/* Draws raw Windows-1252 text (display space; baseline position). */
cv_code pdf_page_add_text(pdf_page_edit *pe, int family, int bold, int italic, double size, long color,
                          double opacity, double x, double baseline, const uint8_t *s, size_t n, cv_error *err);
/* OCR: one invisible text line (words are UTF-8; positions in display space points). */
typedef struct { double x, y, w, h; const char *text; } pdf_ocr_box;
cv_code pdf_page_add_ocr_line(pdf_page_edit *pe, const pdf_ocr_box *words, int n, cv_error *err);
/* Writes the overlay stream and rewires /Contents. Frees the per-page state. */
cv_code pdf_page_finish(pdf_page_edit *pe, cv_error *err);

#endif
