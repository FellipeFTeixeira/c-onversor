# C-onversor — architecture (v1)

Local-only Windows 11 file converter. C core + WebView2 UI (webview/webview 0.12.0). No network at runtime.

## Repository layout and ownership

```
C-onversor/
  docs/                 lead (read-only for workers): architecture.md, ipc-contract.md
  samples/              lead (read-only): tiny inputs for smoke tests
  native/               Worker A: C sources, CMake, vcpkg manifest, scripts, resources, tests
  ui/                   Worker B: React 19 + Vite + TS + Tailwind v4 (the former 21st-test prototype)
  ui/src/ipc/contract.ts  lead (read-only): normative IPC types
  build/, dist/         generated (gitignored). native/build/ = CMake tree, dist/C-onversor/ = packaged app
```

## Runtime picture

```
 Explorer context menu ──(one process per item)──► c-onversor.exe (secondary) ──named pipe──┐
                                                                                          ▼
 c-onversor.exe (primary)                                                                   
   UI thread: Win32 window + WebView2 (webview_run)  ◄── webview_dispatch ── worker threads
     - conversor_ipc dispatcher (bind/return)                                  - job pool (1..4)
     - wv2_host: drop paths, virtual host, lockdown                             - LibreOffice slot (1)
     - IFileOpenDialog pickers                                                  - pipe server thread
   engine (static lib, pure C, no UI): detect, image (WIC + libwebp), ico,      - watcher threads
     pdf writer, office (soffice.com), csv/json/xlsx/yaml, text encodings, fs utils
```

## Decisions

| Topic | Decision | Why |
|---|---|---|
| Image codecs | **WIC** (built into Windows) for PNG/JPEG/GIF/TIFF/BMP/ICO decode+encode (ICO encode hand-written, PNG-in-ICO), HEIC/AVIF decode when the OS codec exists; **libwebp** (vcpkg) for WebP; resize via `IWICBitmapScaler` (Fant/HighQualityCubic) | Zero-dependency, Microsoft-maintained/patched decoders for untrusted input, tiny build. libvips rejected: glib/cairo/… tree, very long, memory-hungry build on a memory-starved machine. stb_image rejected for untrusted input. |
| Images → PDF | Hand-written minimal PDF 1.4 writer (DCTDecode passthrough for JPEG, Flate via zlib otherwise), streamed to disk | ~400 lines, no libpng/libharu dependency chain, exact control. |
| JSON | yyjson | Fast, C, MIT. |
| YAML | libyaml | Reference C implementation. |
| XLSX | libxlsxwriter (write), xlsxio (read) | Pure C, small (minizip/zlib/expat). |
| CSV / encodings | Hand-written RFC 4180 parser; Win32 code-page APIs | No dependency needed. |
| Office → PDF | `soffice.com` child process, dedicated `-env:UserInstallation`, Job Object, serialised | User requirement; isolated from any open LibreOffice. |
| Drag & drop | `postMessageWithAdditionalObjects` + `ICoreWebView2File::get_Path`; fallback native pickers | Only way to get real paths from a WebView2 drop. WM_DROPFILES does not reach the host while WebView2 covers it. |
| COM glue language | **C with `COBJMACROS`** (WebView2.h is MIDL-generated and has C bindings; handlers = static vtables). Escape hatch: if WebView2.h C mode does not compile, the single file `native/src/app/wv2_host.c` may become `wv2_host.cpp` (extern "C", no exceptions/STL across the boundary) — must be justified in the report. | User wants C. |
| UI serving | WebView2 virtual host `https://c-onversor.example/` → `<exeDir>\ui`; dev: `--dev-url` to Vite | file:// breaks Vite's module scripts (CORS); virtual host is a secure origin, no server, no network. |
| Single instance | Named mutex + per-user named pipe, 400 ms debounce merge | Explorer launches one process per selected file for static verbs. |
| Toolchain | MSVC 14.44 (VS 2022 Build Tools), bundled CMake 3.31 + Ninja, vcpkg manifest mode at `C:\vcpkg`, overlay triplet `x64-windows-static-rel` (static libs, static CRT `/MT`, release-only deps) | Single self-contained exe; release-only deps halve build time/disk. |
| webview/webview | CMake FetchContent, tag 0.12.0, `WEBVIEW_MSWEBVIEW2_VERSION=1.0.4370.26` (its default 1.0.1150.38 lacks `postMessageWithAdditionalObjects`/`ICoreWebView2File`) | No vcpkg port exists. |
| Threads | UI thread only for webview/COM UI; jobs on a pool; every C→JS hop via `webview_dispatch` | Never block the UI. |

## Build outputs

`native/build/<preset>/c-onversor.exe` (GUI), `c-onversor-cli.exe` (console, same engine, for tests), `engine_tests.exe` (ctest).
`native/scripts/package.ps1` assembles `dist/C-onversor/{c-onversor.exe, c-onversor-cli.exe, ui/...}` from the build + `ui/dist`.

## Known v1 limitations

Win11 modern context menu not supported (classic "Mostrar mais opções" only); watch folders only while the app runs;
XLSX dates read as serial numbers; animated/multi-page images flattened to first frame; no AVIF/HEIC encoding.

Review-round findings accepted for later are tracked in `docs/known-gaps.md`.
