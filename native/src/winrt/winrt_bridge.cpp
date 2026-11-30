// Windows Runtime bridge: PDF page rendering (Windows.Data.Pdf) and OCR (Windows.Media.Ocr).
// Built-in Windows components only; nothing is downloaded and nothing leaves the machine.
// The exported API is plain C (cv_winrt.h): every entry point catches everything and reports
// through cv_fail. Semantics: docs/pdf-tools.md sections 4 and 9.
//
// Threading: every entry point may be called from any worker thread. Each thread joins the
// multi-threaded apartment on first use (an already initialised thread is left as it is) and
// blocks on async operations with .get(), so none of this may run on a UI (STA) thread.
// Renders go through a FIFO gate that admits at most two concurrent renders. Opened documents
// are cached (4 entries, keyed by path + size + last-write time) behind a mutex.
#include <windows.h>
#include <unknwn.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Data.Pdf.h>
#include <winrt/Windows.Globalization.h>
#include <winrt/Windows.Graphics.Imaging.h>
#include <winrt/Windows.Media.Ocr.h>
#include <winrt/Windows.Storage.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/Windows.UI.h>

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

// The engine headers are plain C without linkage guards; windows.h and yyjson are not re-entered.
#include "yyjson.h"
extern "C" {
#include "cv_winrt.h"
}

using namespace winrt;
namespace wf = winrt::Windows::Foundation;
namespace wdp = winrt::Windows::Data::Pdf;
namespace wgi = winrt::Windows::Graphics::Imaging;
namespace wmo = winrt::Windows::Media::Ocr;
namespace wst = winrt::Windows::Storage;
namespace wss = winrt::Windows::Storage::Streams;

namespace {

constexpr int kMaxRenderWidth = 10000;            // OcrEngine.MaxImageDimension on current Windows
constexpr uint64_t kMaxBitmapBytes = 600ull << 20; // refuse to allocate more than this for one bitmap
constexpr size_t kCacheMax = 4;

// ---------------------------------------------------------------- apartment
struct ThreadApartment {
    bool joined = false;
    ThreadApartment() {
        try { winrt::init_apartment(winrt::apartment_type::multi_threaded); joined = true; }
        catch (...) { /* thread already initialised with another model: keep it */ }
    }
    void leave() { if (joined) { joined = false; winrt::uninit_apartment(); } }
    ~ThreadApartment() { try { leave(); } catch (...) {} }   // balance our init when the thread ends
};
ThreadApartment &thread_apartment() { thread_local ThreadApartment a; return a; }
// Windows.Data.Pdf renders through Direct2D/Direct3D. Some GPU drivers (seen: AMD atidxx64.dll
// 30.0.13044, reached from d2d1.dll/d3d11.dll) fault while the process is shutting down
// (DLL_PROCESS_DETACH), which turns a clean exit into exit code 0xC0000005. Mitigations:
//  1. cv_winrt_shutdown() releases everything and unloads the WinRT servers while the driver is alive;
//  2. cv_winrt_exit_process() ends the process without running DLL detach (what the apps use);
//  3. this filter: once the CRT is exiting (atexit handlers run before DLL detach) an access violation can
//     only come from that teardown, so it ends the process silently (no crash dialog).
std::atomic<bool> g_exiting{false};
LPTOP_LEVEL_EXCEPTION_FILTER g_prev_filter = nullptr;

LONG WINAPI exit_guard_filter(EXCEPTION_POINTERS *ep) {
    if (g_exiting.load() && ep && ep->ExceptionRecord && ep->ExceptionRecord->ExceptionCode == EXCEPTION_ACCESS_VIOLATION)
        return EXCEPTION_EXECUTE_HANDLER;
    return g_prev_filter ? g_prev_filter(ep) : EXCEPTION_CONTINUE_SEARCH;
}
void install_exit_guard() {
    static std::once_flag once;
    std::call_once(once, [] {
        g_prev_filter = SetUnhandledExceptionFilter(exit_guard_filter);
        atexit([] { g_exiting.store(true); });
    });
}

void ensure_apartment() {
    install_exit_guard();
    thread_apartment();
}

// ------------------------------------------------------------- error mapping
struct BridgeError {
    cv_code code;
    std::string msg;
    std::string field;
    long hr = 0;
};

[[noreturn]] void raise(cv_code c, std::string m, std::string field = std::string(), long hr = 0) {
    throw BridgeError{c, std::move(m), std::move(field), hr};
}

std::string to_utf8(winrt::hstring const &h) {
    int n = WideCharToMultiByte(CP_UTF8, 0, h.c_str(), (int)h.size(), nullptr, 0, nullptr, nullptr);
    std::string s((size_t)(n > 0 ? n : 0), '\0');
    if (n > 0) WideCharToMultiByte(CP_UTF8, 0, h.c_str(), (int)h.size(), &s[0], n, nullptr, nullptr);
    return s;
}

cv_code fill_error(cv_error *err, BridgeError const &e) {
    cv_code rc = cv_fail(err, e.code, "%s", e.msg.c_str());
    if (err && !e.field.empty()) strncpy_s(err->field, sizeof err->field, e.field.c_str(), _TRUNCATE);
    if (err && e.hr) err->hresult = e.hr;
    return rc;
}

cv_code fill_hresult(cv_error *err, winrt::hresult_error const &he, char const *what) {
    int32_t hr = he.code();
    cv_code c = CV_E_INTERNAL;
    if (hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || hr == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND)) c = CV_E_NOT_FOUND;
    else if (hr == HRESULT_FROM_WIN32(ERROR_INVALID_PASSWORD) || hr == HRESULT_FROM_WIN32(ERROR_WRONG_PASSWORD)) c = CV_E_PDF_PASSWORD_REQUIRED;
    else if (hr == E_ACCESSDENIED) c = CV_E_ACCESS_DENIED;
    else if (hr == E_OUTOFMEMORY) c = CV_E_TOO_LARGE;
    else if (hr == E_FAIL || hr == WINCODEC_ERR_BADIMAGE || hr == WINCODEC_ERR_UNKNOWNIMAGEFORMAT ||
             hr == WINCODEC_ERR_COMPONENTNOTFOUND) c = CV_E_DECODE_FAILED;
    cv_code rc = cv_fail(err, c, "%s failed (0x%08X)", what, (unsigned)hr);
    if (err) err->hresult = (long)hr;
    return rc;
}

// Runs `body`, converting every exception into a cv_error.
template <class F> cv_code guarded(cv_error *err, char const *what, F &&body) {
    try {
        ensure_apartment();
        return body();
    } catch (BridgeError const &e) {
        return fill_error(err, e);
    } catch (winrt::hresult_error const &he) {
        return fill_hresult(err, he, what);
    } catch (std::bad_alloc const &) {
        return cv_fail(err, CV_E_TOO_LARGE, "%s: out of memory", what);
    } catch (...) {
        return cv_fail(err, CV_E_INTERNAL, "%s: unexpected error", what);
    }
}

// ------------------------------------------------------------- render gate
// FIFO admission, at most `kSlots` renders at a time.
class RenderGate {
public:
    void acquire() {
        std::unique_lock<std::mutex> lk(m_);
        uint64_t my = ticket_++;
        cv_.wait(lk, [&] { return active_ < kSlots && my == head_; });
        ++head_; ++active_;
        cv_.notify_all();
    }
    void release() {
        std::lock_guard<std::mutex> lk(m_);
        --active_;
        cv_.notify_all();
    }
private:
    static constexpr int kSlots = 2;
    std::mutex m_;
    std::condition_variable cv_;
    uint64_t ticket_ = 0, head_ = 0;
    int active_ = 0;
};
RenderGate g_gate;
struct GateLock {
    GateLock() { g_gate.acquire(); }
    ~GateLock() { g_gate.release(); }
};

// ------------------------------------------------------------ document cache
struct CacheEntry {
    std::wstring path;      // normalised, lower case
    uint64_t size = 0;
    uint64_t mtime = 0;
    uint64_t stamp = 0;     // LRU
    wdp::PdfDocument doc{nullptr};
};
std::mutex g_cache_mx;
std::vector<std::shared_ptr<CacheEntry>> g_cache;
uint64_t g_stamp = 0;

std::wstring widen(char const *utf8) {
    int n = MultiByteToWideChar(CP_UTF8, 0, utf8, -1, nullptr, 0);
    if (n <= 1) return std::wstring();
    std::wstring w((size_t)n - 1, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, utf8, -1, &w[0], n);
    return w;
}

// Absolute path without the \\?\ prefix (StorageFile does not accept it).
std::wstring absolute_path(char const *utf8) {
    std::wstring w = widen(utf8);
    if (w.empty()) raise(CV_E_INVALID_REQUEST, "invalid path", "path");
    wchar_t buf[MAX_PATH * 4];
    DWORD n = GetFullPathNameW(w.c_str(), (DWORD)(sizeof buf / sizeof buf[0]), buf, nullptr);
    if (n == 0 || n >= sizeof buf / sizeof buf[0]) raise(CV_E_INVALID_REQUEST, "invalid path", "path");
    std::wstring r(buf, n);
    if (r.compare(0, 4, L"\\\\?\\") == 0) r.erase(0, 4);
    return r;
}

std::wstring lower(std::wstring s) {
    for (auto &c : s) c = (wchar_t)towlower(c);
    return s;
}

// Throws not_found / access_denied / unsupported_format. Fills size + mtime.
void stat_and_sniff(std::wstring const &wpath, char const *utf8, uint64_t &size, uint64_t &mtime) {
    WIN32_FILE_ATTRIBUTE_DATA fa;
    std::wstring longp = L"\\\\?\\" + wpath;
    if (wpath.compare(0, 2, L"\\\\") == 0) longp = L"\\\\?\\UNC\\" + wpath.substr(2);
    if (!GetFileAttributesExW(longp.c_str(), GetFileExInfoStandard, &fa)) {
        DWORD e = GetLastError();
        if (e == ERROR_FILE_NOT_FOUND || e == ERROR_PATH_NOT_FOUND) raise(CV_E_NOT_FOUND, std::string("file not found: ") + utf8);
        if (e == ERROR_ACCESS_DENIED) raise(CV_E_ACCESS_DENIED, std::string("access denied: ") + utf8);
        raise(CV_E_IO_ERROR, std::string("cannot read file: ") + utf8);
    }
    if (fa.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) raise(CV_E_UNSUPPORTED_FORMAT, "not a file", "path");
    size = ((uint64_t)fa.nFileSizeHigh << 32) | fa.nFileSizeLow;
    mtime = ((uint64_t)fa.ftLastWriteTime.dwHighDateTime << 32) | fa.ftLastWriteTime.dwLowDateTime;
    HANDLE h = CreateFileW(longp.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
        DWORD e = GetLastError();
        if (e == ERROR_ACCESS_DENIED || e == ERROR_SHARING_VIOLATION) raise(CV_E_ACCESS_DENIED, std::string("access denied: ") + utf8);
        raise(CV_E_IO_ERROR, std::string("cannot open file: ") + utf8);
    }
    char head[1024]; DWORD got = 0;
    ReadFile(h, head, sizeof head, &got, nullptr);
    CloseHandle(h);
    bool pdf = false;
    for (DWORD i = 0; i + 5 <= got; i++) if (!memcmp(head + i, "%PDF-", 5)) { pdf = true; break; }
    if (!pdf) raise(CV_E_UNSUPPORTED_FORMAT, "not a PDF file");
}

// A short probe: does the file mention /Encrypt (needs a password if loading failed with access denied)?
bool looks_encrypted(std::wstring const &wpath) {
    std::wstring longp = L"\\\\?\\" + wpath;
    HANDLE h = CreateFileW(longp.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, 0, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    LARGE_INTEGER sz{};
    GetFileSizeEx(h, &sz);
    bool found = false;
    std::string buf(64 * 1024, '\0');
    for (int part = 0; part < 2 && !found; part++) {
        LARGE_INTEGER pos{};
        if (part == 1) { pos.QuadPart = sz.QuadPart > (LONGLONG)buf.size() ? sz.QuadPart - (LONGLONG)buf.size() : 0; if (pos.QuadPart == 0) break; }
        SetFilePointerEx(h, pos, nullptr, FILE_BEGIN);
        DWORD got = 0;
        if (!ReadFile(h, &buf[0], (DWORD)buf.size(), &got, nullptr)) break;
        if (std::string_view(buf.data(), got).find("/Encrypt") != std::string_view::npos) found = true;
    }
    CloseHandle(h);
    return found;
}

wdp::PdfDocument open_document(char const *utf8) {
    std::wstring wpath = absolute_path(utf8);
    uint64_t size = 0, mtime = 0;
    stat_and_sniff(wpath, utf8, size, mtime);
    std::wstring key = lower(wpath);
    {
        std::lock_guard<std::mutex> lk(g_cache_mx);
        for (auto &e : g_cache)
            if (e->size == size && e->mtime == mtime && e->path == key) { e->stamp = ++g_stamp; return e->doc; }
    }
    wdp::PdfDocument doc{nullptr};
    try {
        wst::StorageFile f = wst::StorageFile::GetFileFromPathAsync(winrt::hstring(wpath)).get();
        doc = wdp::PdfDocument::LoadFromFileAsync(f).get();
    } catch (winrt::hresult_error const &he) {
        int32_t hr = he.code();
        if (hr == HRESULT_FROM_WIN32(ERROR_INVALID_PASSWORD) || hr == HRESULT_FROM_WIN32(ERROR_WRONG_PASSWORD)) raise(CV_E_PDF_PASSWORD_REQUIRED, "the PDF needs a password");
        if (hr == E_ACCESSDENIED && looks_encrypted(wpath)) raise(CV_E_PDF_PASSWORD_REQUIRED, "the PDF needs a password");
        if (hr == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) || hr == HRESULT_FROM_WIN32(ERROR_PATH_NOT_FOUND))
            raise(CV_E_NOT_FOUND, std::string("file not found: ") + utf8);
        if (hr == E_ACCESSDENIED) raise(CV_E_ACCESS_DENIED, std::string("access denied: ") + utf8);
        raise(CV_E_DECODE_FAILED, "cannot open the PDF for rendering", std::string(), (long)hr);
    }
    if (doc.IsPasswordProtected()) raise(CV_E_PDF_PASSWORD_REQUIRED, "the PDF needs a password");
    {
        std::lock_guard<std::mutex> lk(g_cache_mx);
        auto e = std::make_shared<CacheEntry>();
        e->path = key; e->size = size; e->mtime = mtime; e->stamp = ++g_stamp; e->doc = doc;
        for (size_t i = 0; i < g_cache.size(); i++)
            if (g_cache[i]->path == key) { g_cache.erase(g_cache.begin() + (long)i); break; }
        if (g_cache.size() >= kCacheMax) {
            size_t oldest = 0;
            for (size_t i = 1; i < g_cache.size(); i++) if (g_cache[i]->stamp < g_cache[oldest]->stamp) oldest = i;
            g_cache.erase(g_cache.begin() + (long)oldest);
        }
        g_cache.push_back(std::move(e));
    }
    return doc;
}

// ------------------------------------------------------------------ rendering
std::vector<uint8_t> read_all(wss::IRandomAccessStream const &s) {
    uint64_t size = s.Size();
    if (size > 0x7fffffffull) raise(CV_E_TOO_LARGE, "rendered image too large");
    std::vector<uint8_t> out((size_t)size);
    if (size == 0) return out;
    wss::DataReader rd(s.GetInputStreamAt(0));
    rd.LoadAsync((uint32_t)size).get();
    rd.ReadBytes(winrt::array_view<uint8_t>(out.data(), out.data() + out.size()));
    return out;
}

// One RenderToStreamAsync call: the page as displayed, `width_px` wide (before any DPI scaling), white background.
wss::InMemoryRandomAccessStream render_once(wdp::PdfPage const &pg, int width_px, winrt::guid const &encoder) {
    wf::Size sz = pg.Size();
    if (!(sz.Width > 0.f) || !(sz.Height > 0.f)) raise(CV_E_DECODE_FAILED, "page has no visible area");
    double ratio = (double)sz.Height / (double)sz.Width;
    uint32_t h = (uint32_t)(width_px * ratio + 0.5);
    if (h < 1) h = 1;
    if ((uint64_t)width_px * h * 4 > kMaxBitmapBytes) raise(CV_E_TOO_LARGE, "requested render is too large");
    wdp::PdfPageRenderOptions opt;
    opt.DestinationWidth((uint32_t)width_px);
    opt.DestinationHeight(h);
    opt.BackgroundColor(winrt::Windows::UI::Color{255, 255, 255, 255});
    opt.BitmapEncoderId(encoder);
    wss::InMemoryRandomAccessStream ms;
    pg.RenderToStreamAsync(ms, opt).get();
    return ms;
}

// In a DPI-aware process Windows.Data.Pdf multiplies the destination size by the display scale (125 % ->
// a 300 px request came back 375 px wide). The factor is learned from the first render and compensated, so
// the caller always gets the width it asked for (+-1 px) and the page's displayed aspect ratio.
double initial_render_scale() {
    // First guess (corrected by measurement below): the system DPI scale when the process is DPI aware.
    if (GetAwarenessFromDpiAwarenessContext(GetThreadDpiAwarenessContext()) == DPI_AWARENESS_UNAWARE) return 1.0;
    UINT dpi = GetDpiForSystem();
    return dpi >= 96 ? (double)dpi / 96.0 : 1.0;
}
std::atomic<double> g_render_scale{initial_render_scale()};

uint32_t stream_pixel_width(wss::InMemoryRandomAccessStream const &ms) {
    ms.Seek(0);
    wgi::BitmapDecoder dec = wgi::BitmapDecoder::CreateAsync(ms).get();
    uint32_t w = dec.PixelWidth();
    ms.Seek(0);
    return w;
}

// Renders the page into an in-memory stream with the given encoder (PNG or BMP).
wss::InMemoryRandomAccessStream render_to_stream(char const *path, int page, int width_px, winrt::guid const &encoder) {
    if (page < 0) raise(CV_E_INVALID_REQUEST, "page out of range", "page");
    if (width_px < 16 || width_px > kMaxRenderWidth) raise(CV_E_INVALID_REQUEST, "width must be between 16 and 10000", "width");
    wdp::PdfDocument doc = open_document(path);
    if ((uint32_t)page >= doc.PageCount()) raise(CV_E_INVALID_REQUEST, "page out of range", "page");
    wdp::PdfPage pg = doc.GetPage((uint32_t)page);
    for (int attempt = 0;; attempt++) {
        double k = g_render_scale.load();
        int tw = (int)((double)width_px / k + 0.5);
        if (tw < 1) tw = 1;
        wss::InMemoryRandomAccessStream ms = render_once(pg, tw, encoder);
        int aw = (int)stream_pixel_width(ms);
        int diff = aw > width_px ? aw - width_px : width_px - aw;
        if (diff == 0 || (attempt >= 1 && diff <= 1) || (attempt >= 2 && diff <= 2)) return ms;
        if (attempt >= 2) raise(CV_E_INTERNAL, "rendered width does not match the request");
        g_render_scale.store((double)aw / (double)tw);
    }
}

struct Bgra {
    std::vector<uint8_t> px;
    int w = 0, h = 0;
};

Bgra render_bgra_impl(char const *path, int page, int width_px) {
    GateLock gate;
    wss::InMemoryRandomAccessStream ms = render_to_stream(path, page, width_px, wgi::BitmapEncoder::BmpEncoderId());
    ms.Seek(0);
    wgi::BitmapDecoder dec = wgi::BitmapDecoder::CreateAsync(ms).get();
    wgi::SoftwareBitmap sb = dec.GetSoftwareBitmapAsync(wgi::BitmapPixelFormat::Bgra8, wgi::BitmapAlphaMode::Ignore).get();
    Bgra r;
    r.w = sb.PixelWidth(); r.h = sb.PixelHeight();
    size_t n = (size_t)r.w * (size_t)r.h * 4;
    r.px.resize(n);
    wss::Buffer buf((uint32_t)n);
    sb.CopyToBuffer(buf);
    if (buf.Length() < n) raise(CV_E_INTERNAL, "short bitmap buffer");
    memcpy(r.px.data(), buf.data(), n);
    for (size_t i = 3; i < n; i += 4) r.px[i] = 0xFF;   // opaque white page: force straight alpha 255
    return r;
}

wss::IBuffer buffer_from(uint8_t const *src, size_t n) {
    wss::Buffer buf((uint32_t)n);
    memcpy(buf.data(), src, n);
    buf.Length((uint32_t)n);
    return buf;
}

std::string base64(std::vector<uint8_t> const &in) {
    static char const *t = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve((in.size() + 2) / 3 * 4);
    size_t i = 0;
    for (; i + 2 < in.size(); i += 3) {
        uint32_t v = ((uint32_t)in[i] << 16) | ((uint32_t)in[i + 1] << 8) | in[i + 2];
        out += t[v >> 18]; out += t[(v >> 12) & 63]; out += t[(v >> 6) & 63]; out += t[v & 63];
    }
    if (i + 1 == in.size()) {
        uint32_t v = (uint32_t)in[i] << 16;
        out += t[v >> 18]; out += t[(v >> 12) & 63]; out += "==";
    } else if (i + 2 == in.size()) {
        uint32_t v = ((uint32_t)in[i] << 16) | ((uint32_t)in[i + 1] << 8);
        out += t[v >> 18]; out += t[(v >> 12) & 63]; out += t[(v >> 6) & 63]; out += '=';
    }
    return out;
}

std::vector<uint8_t> encode_jpeg(Bgra const &b, int quality) {
    wss::InMemoryRandomAccessStream ms;
    wgi::BitmapPropertySet props;
    props.Insert(L"ImageQuality", wgi::BitmapTypedValue(wf::PropertyValue::CreateSingle((float)quality / 100.0f), wf::PropertyType::Single));
    wgi::BitmapEncoder enc = wgi::BitmapEncoder::CreateAsync(wgi::BitmapEncoder::JpegEncoderId(), ms, props).get();
    wgi::SoftwareBitmap sb = wgi::SoftwareBitmap::CreateCopyFromBuffer(buffer_from(b.px.data(), b.px.size()),
        wgi::BitmapPixelFormat::Bgra8, b.w, b.h, wgi::BitmapAlphaMode::Ignore);
    enc.SetSoftwareBitmap(sb);
    enc.FlushAsync().get();
    return read_all(ms);
}

char *dup_cstr(std::string const &s) {
    char *p = (char *)malloc(s.size() + 1);
    if (!p) raise(CV_E_TOO_LARGE, "out of memory");
    memcpy(p, s.c_str(), s.size() + 1);
    return p;
}

// ------------------------------------------------------------------------ OCR
wmo::OcrEngine engine_for(char const *lang) {
    if (!lang || !*lang) raise(CV_E_OCR_UNAVAILABLE, "no OCR language given");
    wmo::OcrEngine e{nullptr};
    try {
        e = wmo::OcrEngine::TryCreateFromLanguage(winrt::Windows::Globalization::Language(winrt::to_hstring(std::string(lang))));
    } catch (winrt::hresult_error const &) {
        e = nullptr;
    }
    if (!e) raise(CV_E_OCR_UNAVAILABLE, std::string("OCR language not available: ") + lang);
    return e;
}

cv_code svc_render(void *, char const *path, int page, int width_px, uint8_t **bgra, int *w, int *h, cv_error *err) {
    if (bgra) *bgra = nullptr;
    if (w) *w = 0;
    if (h) *h = 0;
    if (!path || !bgra || !w || !h) return cv_fail(err, CV_E_INVALID_REQUEST, "bad arguments");
    return guarded(err, "render", [&]() -> cv_code {
        Bgra r = render_bgra_impl(path, page, width_px);
        uint8_t *p = (uint8_t *)malloc(r.px.size());
        if (!p) raise(CV_E_TOO_LARGE, "out of memory");
        memcpy(p, r.px.data(), r.px.size());
        *bgra = p; *w = r.w; *h = r.h;
        return CV_OK;
    });
}

cv_code svc_ocr(void *, uint8_t const *bgra, int w, int h, char const *lang, cv_ocr_result *out, cv_error *err) {
    if (out) { out->words = nullptr; out->n = 0; }
    if (!bgra || !out || w <= 0 || h <= 0) return cv_fail(err, CV_E_INVALID_REQUEST, "bad arguments");
    return guarded(err, "ocr", [&]() -> cv_code {
        wmo::OcrEngine eng = engine_for(lang);
        uint32_t maxd = wmo::OcrEngine::MaxImageDimension();
        if ((uint32_t)w > maxd || (uint32_t)h > maxd) raise(CV_E_INVALID_REQUEST, "bitmap exceeds the OCR maximum dimension", "width");
        wgi::SoftwareBitmap sb = wgi::SoftwareBitmap::CreateCopyFromBuffer(buffer_from(bgra, (size_t)w * (size_t)h * 4),
            wgi::BitmapPixelFormat::Bgra8, w, h, wgi::BitmapAlphaMode::Ignore);
        wmo::OcrResult res = eng.RecognizeAsync(sb).get();
        std::vector<cv_ocr_word> words;
        int line_idx = 0;
        try {
            for (auto const &line : res.Lines()) {
                for (auto const &word : line.Words()) {
                    std::string t = to_utf8(word.Text());
                    if (t.empty()) continue;
                    wf::Rect r = word.BoundingRect();
                    cv_ocr_word cw{};
                    cw.x = r.X; cw.y = r.Y; cw.w = r.Width; cw.h = r.Height; cw.line = line_idx;
                    cw.text = dup_cstr(t);
                    words.push_back(cw);
                }
                line_idx++;
            }
        } catch (...) {
            for (auto &cw : words) free(cw.text);
            throw;
        }
        if (!words.empty()) {
            cv_ocr_word *arr = (cv_ocr_word *)malloc(words.size() * sizeof(cv_ocr_word));
            if (!arr) { for (auto &cw : words) free(cw.text); raise(CV_E_TOO_LARGE, "out of memory"); }
            memcpy(arr, words.data(), words.size() * sizeof(cv_ocr_word));
            out->words = arr; out->n = words.size();
        }
        return CV_OK;
    });
}

cv_pdf_services const k_services = {nullptr, svc_render, svc_ocr};

}  // namespace

// ============================================================ exported C API
extern "C" const cv_pdf_services *cv_winrt_services(void) { return &k_services; }

extern "C" cv_code cv_winrt_render_data_url(const char *path, int page, int width_px, int quality, char **data_url,
                                            int *out_w, int *out_h, cv_error *err) {
    if (data_url) *data_url = nullptr;
    if (out_w) *out_w = 0;
    if (out_h) *out_h = 0;
    if (!path || !data_url) return cv_fail(err, CV_E_INVALID_REQUEST, "bad arguments");
    return guarded(err, "render", [&]() -> cv_code {
        if (width_px < 16 || width_px > 4096) raise(CV_E_INVALID_REQUEST, "width must be between 16 and 4096", "width");
        if (quality < 1 || quality > 100) raise(CV_E_INVALID_REQUEST, "quality must be between 1 and 100", "quality");
        Bgra r = render_bgra_impl(path, page, width_px);
        std::vector<uint8_t> jpg = encode_jpeg(r, quality);
        *data_url = dup_cstr("data:image/jpeg;base64," + base64(jpg));
        if (out_w) *out_w = r.w;
        if (out_h) *out_h = r.h;
        return CV_OK;
    });
}

extern "C" cv_code cv_winrt_render_png_file(const char *path, int page, int width_px, const char *out_png, cv_error *err) {
    if (!path || !out_png) return cv_fail(err, CV_E_INVALID_REQUEST, "bad arguments");
    return guarded(err, "render", [&]() -> cv_code {
        std::vector<uint8_t> png;
        {
            GateLock gate;
            wss::InMemoryRandomAccessStream ms = render_to_stream(path, page, width_px, wgi::BitmapEncoder::PngEncoderId());
            png = read_all(ms);
        }
        std::wstring wout = widen(out_png);
        if (wout.empty()) raise(CV_E_INVALID_REQUEST, "invalid output path", "out");
        HANDLE h = CreateFileW(wout.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            DWORD e = GetLastError();
            cv_fail_win32(err, cv_code_from_win32(e), e, out_png, "cannot create output file");
            return err ? err->code : CV_E_IO_ERROR;
        }
        DWORD wrote = 0;
        BOOL ok = WriteFile(h, png.data(), (DWORD)png.size(), &wrote, nullptr);
        DWORD e = GetLastError();
        CloseHandle(h);
        if (!ok || wrote != png.size()) {
            cv_fail_win32(err, CV_E_IO_ERROR, e, out_png, "cannot write output file");
            return err ? err->code : CV_E_IO_ERROR;
        }
        return CV_OK;
    });
}

extern "C" yyjson_mut_val *cv_winrt_ocr_caps_json(yyjson_mut_doc *d) {
    yyjson_mut_val *o = yyjson_mut_obj(d);
    yyjson_mut_val *arr = yyjson_mut_arr(d);
    bool available = false;
    std::string def;
    try {
        ensure_apartment();
        for (auto const &lang : wmo::OcrEngine::AvailableRecognizerLanguages()) {
            yyjson_mut_val *l = yyjson_mut_obj(d);
            std::string tag = to_utf8(lang.LanguageTag()), name = to_utf8(lang.DisplayName());
            yyjson_mut_obj_add_strncpy(d, l, "tag", tag.c_str(), tag.size());
            yyjson_mut_obj_add_strncpy(d, l, "name", name.c_str(), name.size());
            yyjson_mut_arr_add_val(arr, l);
            available = true;
        }
        wmo::OcrEngine e = wmo::OcrEngine::TryCreateFromUserProfileLanguages();
        if (e) def = to_utf8(e.RecognizerLanguage().LanguageTag());
    } catch (...) {
        // OCR is optional: report what was gathered so far
    }
    yyjson_mut_obj_add_bool(d, o, "available", available);
    yyjson_mut_obj_add_val(d, o, "languages", arr);
    if (def.empty()) yyjson_mut_obj_add_null(d, o, "default");
    else yyjson_mut_obj_add_strncpy(d, o, "default", def.c_str(), def.size());
    return o;
}

// Not in cv_winrt.h (lead-owned): declared by the programs that use it. Flushes stdio, runs
// cv_winrt_shutdown() and ends the process WITHOUT DLL detach (see the GPU driver note above).
extern "C" void cv_winrt_exit_process(int code) {
    cv_winrt_shutdown();
    fflush(nullptr);
    TerminateProcess(GetCurrentProcess(), (UINT)code);
    ExitProcess((UINT)code);
}

extern "C" void cv_winrt_shutdown(void) {
    try {
        {
            std::lock_guard<std::mutex> lk(g_cache_mx);
            g_cache.clear();
        }
        winrt::clear_factory_cache();
        ensure_apartment();
        CoFreeUnusedLibrariesEx(0, 0);   // lets Windows.Data.Pdf / Direct2D tear down while the GPU driver is still alive
        thread_apartment().leave();
    } catch (...) {
    }
}
