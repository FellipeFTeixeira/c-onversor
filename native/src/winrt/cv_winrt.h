/* C-onversor Windows Runtime bridge: PDF page rendering (Windows.Data.Pdf) and OCR
 * (Windows.Media.Ocr). Built-in Windows components only, nothing is downloaded, nothing leaves
 * the machine.
 *
 * OWNERSHIP: declared by the lead (contract). Worker B implements it in native/src/winrt/*.cpp
 * (C++/WinRT, C++20). This header is plain C: no exceptions or STL types cross it, every
 * function catches everything and reports through cv_error. Semantics: docs/pdf-tools.md. */
#ifndef CV_WINRT_H
#define CV_WINRT_H

#include "cv_pdf.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Services table for cv_pdf_run (render_bgra + ocr). Static storage, never NULL, thread safe. */
const cv_pdf_services *cv_winrt_services(void);

/* Renders one page (0-based) as displayed, white background, encoded as JPEG (quality 1..100)
 * and returned as a "data:image/jpeg;base64,..." URL (malloc). width_px: 16..4096.
 * Errors: not_found, unsupported_format, pdf_password_required, invalid_request (page out of
 * range, details.field = "page"), decode_failed, internal. Thread safe; may be called from any
 * thread (initialises the apartment itself). Keeps a small cache of opened documents keyed by
 * path + size + last-write time. */
cv_code cv_winrt_render_data_url(const char *path, int page, int width_px, int quality,
                                 char **data_url, int *out_w, int *out_h, cv_error *err);

/* Same rendering, written as a PNG file (used by the CLI and by tests). */
cv_code cv_winrt_render_png_file(const char *path, int page, int width_px, const char *out_png,
                                 cv_error *err);

/* Capabilities.ocr object: {"available":bool,"languages":[{"tag":"pt-BR","name":"Português (Brasil)"}]}
 * plus "default": the tag OcrEngine would pick from the user profile languages, or null. */
yyjson_mut_val *cv_winrt_ocr_caps_json(yyjson_mut_doc *d);

/* Runs cv_winrt_shutdown, flushes stdio and ends the process with `code` WITHOUT running DLL detach.
 * Every executable that rendered a page must exit through this: on some GPU drivers Direct2D (used by
 * Windows.Data.Pdf) faults during DLL detach at process exit (seen with AMD atidxx64.dll). Never returns. */
void cv_winrt_exit_process(int code);

/* Drops cached documents (call on shutdown, or before deleting/overwriting a file the cache may hold). */
void cv_winrt_shutdown(void);

#ifdef __cplusplus
}
#endif

#endif
