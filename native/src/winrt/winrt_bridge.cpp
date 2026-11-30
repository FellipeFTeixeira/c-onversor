// Windows Runtime bridge - STUB written by the lead so the tree builds before Worker B lands the
// real implementation (C++/WinRT: Windows.Data.Pdf + Windows.Media.Ocr). Worker B replaces this file.
#include "cv_winrt.h"

static cv_code stub_render(void *, const char *, int, int, uint8_t **bgra, int *w, int *h, cv_error *err) {
    *bgra = nullptr; *w = *h = 0;
    return cv_fail(err, CV_E_INTERNAL, "winrt bridge not implemented");
}
static cv_code stub_ocr(void *, const uint8_t *, int, int, const char *, cv_ocr_result *out, cv_error *err) {
    out->words = nullptr; out->n = 0;
    return cv_fail(err, CV_E_OCR_UNAVAILABLE, "winrt bridge not implemented");
}
static const cv_pdf_services k_services = {nullptr, stub_render, stub_ocr};

extern "C" const cv_pdf_services *cv_winrt_services(void) { return &k_services; }
extern "C" cv_code cv_winrt_render_data_url(const char *, int, int, int, char **data_url, int *out_w, int *out_h, cv_error *err) {
    *data_url = nullptr; *out_w = *out_h = 0;
    return cv_fail(err, CV_E_INTERNAL, "winrt bridge not implemented");
}
extern "C" cv_code cv_winrt_render_png_file(const char *, int, int, const char *, cv_error *err) {
    return cv_fail(err, CV_E_INTERNAL, "winrt bridge not implemented");
}
extern "C" yyjson_mut_val *cv_winrt_ocr_caps_json(yyjson_mut_doc *d) {
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_obj_add_bool(d, o, "available", false);
    yyjson_mut_obj_add_val(d, o, "languages", yyjson_mut_arr(d));
    yyjson_mut_obj_add_null(d, o, "default");
    return o;
}
extern "C" void cv_winrt_shutdown(void) {}
