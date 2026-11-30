# C-onversor — IPC contract (protocol 1)

Owner: lead engineer. **Read-only for Worker A and Worker B.** Normative types:
`ui/src/ipc/contract.ts` (also lead-owned, read-only). This file defines semantics. If you find
a contradiction or a gap, do not patch around it silently — implement the most conservative
reading and list it under "contract questions" in your report.

## 1. Transport

| Direction | Mechanism |
|---|---|
| UI → native request | `window.conversor_ipc(command, payload)` — a single `webview_bind` named `conversor_ipc`. webview passes the C callback `req` = JSON array `["<command>", {payload}]`. |
| native → UI response | `webview_return(w, id, status, json)`. `status 0` → promise resolves with the response object. `status 1` → promise rejects with an `IpcError` object. `json` must always be a JSON **object** (never empty, never a bare string). |
| native → UI events | `webview_eval(w, "window.__conversor_emit&&window.__conversor_emit(<AppEvent JSON>)")`, always on the UI thread (worker threads hop via `webview_dispatch`). |
| UI → native drop | `chrome.webview.postMessageWithAdditionalObjects(JSON.stringify(DropMessage), e.dataTransfer.files)` (see §5). |
| native detection | Native calls `webview_init` with `window.__CONVERSOR_NATIVE__={protocol:1,version:"x.y.z",devMode:<bool>};` before navigation. Absent ⇒ UI runs with the mock IPC (browser dev). |

Rules:
- All strings UTF-8. Paths are absolute Windows paths with `\`. Native accepts `/` and normalises.
  Native converts to UTF-16 and uses only `W` APIs; paths longer than 240 chars are prefixed `\\?\` internally.
- Unknown command → reject `unknown_command`. Malformed payload / wrong types / out-of-range
  values → reject `invalid_request` with `details.field`. Unknown payload fields are ignored.
- Any command may resolve asynchronously (native may call `webview_return` from a worker thread;
  webview 0.12 `webview_return` is thread-safe because it dispatches internally).
- The bound callback must never block the UI thread for more than ~50 ms, **except**
  `files.pick` / `output.pickFolder` (modal dialogs run on the UI thread from a `webview_dispatch` callback, not inside the bound callback itself, so no nested modal loop runs inside WebView2's message handler; the folder expansion after the dialog runs on a worker).
- Max request size accepted: 8 MiB. Max `paths`/`jobs` per call: 10 000.

## 2. Lifecycle

1. UI installs `window.__conversor_emit` **first**, then calls `app.ready {protocol: 1}`.
2. Native buffers events produced before the first `app.ready` (max 1000, oldest dropped) and flushes
   them right after resolving it. `app.ready` may be called again (page reload / HMR): it always
   returns the current snapshot (`pendingFiles` is cleared once returned; `activeJobs` = non-final jobs).
   v1 gap: paths from the command line / a second instance that arrive before `app.ready` and are skipped
   (unsupported, missing) are dropped silently; there is no `pendingSkipped` field.
3. If `protocol` differs, native rejects `protocol_mismatch`; UI shows a blocking error.
4. Window close ⇒ cancel all jobs, kill LibreOffice children, stop watchers, join threads (≤ 3 s), exit.
   Watched folders only work while the app is open (no tray in v1).

## 3. Commands

| Command | Notes |
|---|---|
| `app.ready` | See §2. `version` = native app version string. |
| `app.getCapabilities` | Re-probes LibreOffice (path from settings or auto: `HKLM\SOFTWARE\LibreOffice\UNO\InstallPath` → `C:\Program Files\LibreOffice\program`) and WIC codecs (HEIC/AVIF decode only if the OS codec exists). |
| `files.inspect` | Expands folders (recursive default `true`, skips hidden/system files and reparse points/junctions to avoid loops, max depth 32, max 10 000 files → rest reported as `limit_exceeded`). Files with no targets are returned in `skipped` with `unsupported_format`. Runs on a worker thread. |
| `files.pick` | `IFileOpenDialog` (`FOS_ALLOWMULTISELECT` for files, `FOS_PICKFOLDERS` for folder), owner = main window. Then same expansion as `files.inspect`. Cancel ⇒ `{files:[], skipped:[]}` (resolve, not reject). Filter labels in pt-BR ("Imagens", "Documentos", "Dados", "Texto", "Todos os arquivos"). |
| `output.pickFolder` | Folder dialog. Cancel ⇒ `{path:null}`. |
| `convert.start` | Validates **every** job synchronously (target ∈ that file's `targets`; multi-input only for image→pdf; `output.folder` exists or can be created) and rejects the whole call with `invalid_request`/`unsupported_conversion` (`details.jobIndex`) if any is invalid. Otherwise enqueues, resolves `{batchId, jobIds}` immediately, then emits `job.update` (`queued` for each, then transitions) and finally `batch.done`. *Clarification (round 1):* "synchronously" means all-or-nothing **before** the promise settles; native may run the validation (header reads) on a worker thread. The `queued` `job.update` events of a batch may arrive **before or after** the `convert.start` promise resolves; the UI must handle both orders. Every job's `queued` update is emitted before any other update of that job, and `batch.done` is emitted after the final `job.update` of every job in the batch. Missing option fields are filled from `settings.defaults`. |
| `convert.cancel` | By `jobId` or whole `batchId` (one of them required). Queued jobs → `cancelled` immediately; running jobs stop at the next checkpoint (LibreOffice: job object terminated). Returns count of jobs that were not yet final. |
| `settings.get` / `settings.set` | `settings.set` is a full replace: native validates, clamps, fills defaults, assigns ids to new watch rules (`id: ""`), persists atomically, restarts watchers, returns the normalized object. `ui` > 16 KiB → `invalid_request`. A watch rule's `target` may be any `TargetFormat`; it is not checked against files here (see §7). |
| `shell.contextMenu.set` | Writes/deletes the HKCU keys (§7). Returns real registry state afterwards. |
| `shell.reveal` | `SHOpenFolderAndSelectItems` for an existing path (file or folder); any existing path is allowed (not limited to outputs). Missing path ⇒ `not_found`. |
| `shell.open` | `ShellExecuteW(open)` — **only** for paths produced as job outputs in this process; otherwise `access_denied`. |
| `watch.status` | Live status of each rule in settings. |
| `pdf.info` / `pdf.render` / `pdf.run` | PDF tools (v0.2): see `docs/pdf-tools.md`. `files.inspect` / `files.pick` / the drop message also take `purpose` ("convert" default, or "pdf"). |
| `window.control` | `{action}`: `state` (query only), `minimize`, `toggleMaximize`, `close`; resolves `{maximized}`. Unknown action ⇒ `invalid_request` (`details.field = "action"`). The main window has no native caption: the UI draws the title bar, marks it with CSS `app-region: drag` (WebView2 non-client region support: drag, double-click maximize, system menu) and uses this command for its buttons. Native emits `window.changed {maximized}` when the state changes. |

## 4. Format matrix (native is authoritative via `FileInfo.targets`)

Detection = magic bytes first (PNG `89 50 4E 47`, JPEG `FF D8 FF`, GIF `GIF87a/89a`, BMP `BM`,
TIFF `II*\0`/`MM\0*`, WebP `RIFF....WEBP`, ICO `00 00 01 00`, ISO-BMFF `ftyp` brands heic/heix/mif1/avif,
ZIP `PK\3\4` + extension for OOXML/ODF, OLE `D0 CF 11 E0` + extension for doc/xls/ppt, RTF `{\rtf`),
then extension for text formats. Mismatched extension is fine (content wins).

| Input (detectedFormat) | kind | targets (in this order) |
|---|---|---|
| png jpg webp bmp gif tiff ico (+ heic avif if decodable) | image | png, jpg, webp, bmp, gif, tiff, ico, pdf |
| docx pptx odt ods odp doc xls ppt rtf | document | pdf |
| xlsx | spreadsheet | pdf, csv, json |
| csv tsv | data | json, xlsx, text |
| json | data | csv, xlsx, yaml, text |
| yaml (`.yaml`/`.yml`) | data | json, text |
| txt (`.txt .md .log .ini .xml .html .htm .srt`) | text | text |

Same-format re-encode (e.g. jpg→jpg to strip metadata/resize) is allowed.

## 5. Drag & drop (decision)

**Primary:** WebView2 `postMessageWithAdditionalObjects`. UI handles `dragover`/`drop` on `window`
with `preventDefault()` (prevents WebView2 navigating to the file), then posts
`JSON.stringify({conversor:"drop", dropId, recursive:true})` + `e.dataTransfer.files`.
Native registers its **own** `add_WebMessageReceived` handler on `ICoreWebView2` (obtained from
`webview_get_native_handle(w, WEBVIEW_NATIVE_HANDLE_KIND_BROWSER_CONTROLLER)` → `get_CoreWebView2`),
QIs args to `ICoreWebView2WebMessageReceivedEventArgs2`, iterates `get_AdditionalObjects`, QIs each to
`ICoreWebView2File`, `get_Path`. Folders are expanded like `files.inspect`. Result is emitted as
`files.received {source:"drop", dropId, ...}`. If zero paths resolved: `files`=[] and
`error {code:"unsupported_format"|"internal"}`. webview's own handler ignores this message
(it has no `method`), so the two handlers coexist.
Ignore messages whose JSON lacks `conversor:"drop"` and any message whose source URI is not the app origin.

**Fallback:** buttons "Adicionar arquivos" / "Adicionar pasta" → `files.pick`. UI shows a pt-BR toast
pointing to them when `postMessageWithAdditionalObjects` is unavailable or a drop resolves no files.

## 6. Conversion semantics

General
- Outputs are written to `<final>.c-onv.tmp` in the destination folder, then `MoveFileExW(REPLACE_EXISTING)`.
  No partial outputs on failure/cancel. Name reservation is race-free (create the final name with
  `CREATE_NEW` as placeholder, then replace it).
- Name: `<stem>.<targetExt>` (jpg→`.jpg`, tiff→`.tiff`, yaml→`.yaml`, text→original ext).
  `rename` ⇒ `<stem> (1).<ext>`, `(2)`, …; `overwrite` replaces; `skip` ⇒ state `skipped` (in v1 `skipped` is produced **only** by this policy).
  **An input is never overwritten**, whatever the policy: if the output path equals an input path, `rename` is forced.
- Combined PDF name: `options.pdf.outputName` or `<first input stem> (combinado).pdf`, placed per OutputSpec
  (`same_folder` = folder of the first input).
- Parallelism: `settings.maxParallelJobs` worker threads (1..4, default 2). LibreOffice jobs are serialised
  (one `soffice` at a time). `job.update` throttled to ≤ 10/s per job; state transitions are never dropped.
- Limits (constants in native): image file ≤ 512 MiB and ≤ 100 megapixels and each side ≤ 30 000;
  data/text file ≤ 256 MiB; JSON/YAML nesting ≤ 512; YAML total nodes after alias expansion ≤ 1 000 000;
  XLSX output ≤ 1 048 576 rows × 16 384 cols. Violations ⇒ `too_large` / `limit_exceeded`.

Images (decoders: Windows Imaging Component; WebP: libwebp)
- EXIF orientation is always applied to pixels. `stripMetadata:true` (default) writes no EXIF/GPS/XMP/IPTC.
  `false` = best-effort copy for same-container jpg/tiff/png only (orientation tag reset to 1).
- Embedded ICC profile: convert pixels to sRGB when stripping (should; warning `icc_ignored` if not done).
- Alpha → jpg/bmp/pdf: composited over `background`. gif: 256-colour palette via WIC
  (`IWICPalette::InitializeFromBitmap` + error-diffusion dither), 1 transparent index if alpha present.
- ico: PNG-compressed entries for each `icoSizes` (≤ source size unless only one size is possible), square-padded transparent.
- Animated gif/webp and multi-page tiff: first frame only + warning `animation_flattened` / `multipage_flattened`.
- Unknown warning ids (future versions) must be shown by the UI with a generic pt-BR text, never dropped.
- Warning ids (complete list for v1; UI maps each to pt-BR text): `animation_flattened`, `multipage_flattened`,
  `alpha_flattened`, `icc_ignored`, `metadata_not_copied`, `upscale_skipped`, `encoding_fallback`, `multi_document`, `lossy_encoding`.

PDF from images (hand-written PDF 1.4 writer, streamed to disk)
- One page per input, in order. JPEG input with no resize and orientation 1 and 1 or 3 components ⇒ embedded as-is
  (`/DCTDecode`); everything else ⇒ RGB8 or Gray8 `/FlateDecode` (zlib). Alpha flattened on `background`.
- `pageSize:"image"` ⇒ page = pixels × 72 / dpi (dpi from file = WIC frame resolution, clamped 1..4800; default 96 when absent), capped at 14 400 pt per side (scaled).
  a4 = 595.28 × 841.89 pt, letter = 612 × 792 pt; image scaled to fit inside the margins (aspect preserved, may upscale), centred.
- Info dictionary: `/Producer (C-onversor)` only.

Office → PDF (LibreOffice)
- `soffice.com --headless --norestore --nologo --nodefault --nolockcheck -env:UserInstallation=file:///<%LOCALAPPDATA%>/C-onversor/lo-profile --convert-to pdf --outdir <tmp job dir> <input>`
  (dedicated profile so a running LibreOffice instance does not swallow the request). Child in a Job Object
  with `KILL_ON_JOB_CLOSE`, `CREATE_NO_WINDOW`, timeout 300 s ⇒ `timeout`. Missing output ⇒ `libreoffice_failed`
  (`details.exitCode`, last 2 KiB of stdout/stderr in `details.log`). Progress is `null`, stage `libreoffice`.

Data
- CSV parse: RFC 4180 (quotes, `""`, CR/LF/CRLF, newlines in quotes), BOM stripped, input must be UTF-8 or
  falls back to windows-1252 (warning `encoding_fallback`). `auto` delimiter: pick among `, ; \t |` the one
  with the most consistent count over the first 20 lines (ties → `,`). Ragged rows padded/allowed.
- CSV→JSON: `csvHeader:true` ⇒ array of objects (duplicate/empty header names become `col_<n>`), else array of arrays.
  `inferTypes`: `^-?(0|[1-9]\d*)(\.\d+)?([eE][+-]?\d+)?$` (≤ 15 significant digits) → number; `true/false` → bool;
  empty → `null`; everything else (incl. `007`, `01310-100`, `12,50`) → string.
- JSON→CSV/XLSX: top level must be an array of objects (header = union of keys in first-seen order) or array of
  arrays; else `unsupported_structure`. Nested objects/arrays are written as compact JSON text in the cell.
- XLSX write: libxlsxwriter (numbers as numbers, bools as booleans, header row bold). XLSX read (→ csv/json):
  xlsxio, selected `sheet`; values as text with numeric inference; dates come out as Excel serial numbers (known v1 gap).
- YAML→JSON: libyaml, YAML 1.2 core schema for plain scalars (null/~, true/false, ints, floats incl. .inf/.nan→string),
  quoted scalars are strings, merge keys `<<` supported, anchors/aliases expanded within limits, multiple documents ⇒
  JSON array + warning `multi_document`. Non-string keys are stringified.
- JSON→YAML: block style, 2-space indent; strings that would re-parse as non-strings (`true`, `no`, `null`, `~`,
  numbers, leading/trailing spaces, `:`/`#` hazards, empty) are double-quoted.
- All JSON/CSV/YAML outputs are UTF-8 without BOM (except `csvOutputBom`), LF line endings for JSON/YAML, CRLF for CSV.

Text re-encode (`target:"text"`)
- `sourceEncoding:"auto"`: BOM (UTF-8/16LE/16BE) → else valid UTF-8 → else windows-1252. Win32
  `MultiByteToWideChar`/`WideCharToMultiByte` (cp 65001, 1252, 28591; UTF-16BE via byte swap).
- Unrepresentable characters in the target encoding ⇒ replaced with `?` and warning `lossy_encoding`.
- `eol` normalises all of CRLF/LF/CR to the requested one; `keep` leaves them.
- Output file name = `<stem>.<ext>` per OutputSpec (same folder ⇒ forced rename, since it equals the input).

## 7. Shell integration

Context menu (HKCU only, no admin). `<exe>` = full path of `c-onversor.exe`:
```
HKCU\Software\Classes\*\shell\C-onversor
    MUIVerb          = "Converter com C-onversor"
    Icon             = "<exe>",0
    MultiSelectModel = "Player"
    \command  (Default) = "<exe>" --files "%1"
HKCU\Software\Classes\Directory\shell\C-onversor   (same values and command)
```
Then `SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, NULL, NULL)`. On Windows 11 the entry lives in
"Mostrar mais opções" (classic menu) — documented limitation (the modern menu needs a packaged IExplorerCommand).
Optional (should): `AppliesTo` AQS restricting `*` to supported extensions; drop it if it misbehaves.
If the registered exe path differs from the running exe, `app.ready` reports `registered:false`.

Single instance & multi-select forwarding (Explorer starts one process per selected item):
- Mutex `Local\C-onversor.v1.SingleInstance`. First owner = primary. Primary creates the pipe server **before**
  creating the webview: `\\.\pipe\C-onversor.v1.<user SID string>`, first instance with
  `FILE_FLAG_FIRST_PIPE_INSTANCE`, `PIPE_REJECT_REMOTE_CLIENTS`, message mode, unlimited instances, dedicated thread.
- Secondary: retry connecting for up to 10 s (`WaitNamedPipeW`), `GetNamedPipeServerProcessId` →
  `AllowSetForegroundWindow(pid)`, write one UTF-8 JSON message `{"v":1,"files":["C:\\..."]}` (≤ 64 KiB;
  split into several messages if larger), read ack `{"ok":true}`, exit 0. If no primary answers, become primary.
- Primary: reject messages > 64 KiB or invalid JSON; verify client session id equals own; debounce 400 ms and
  merge everything received into ONE `files.received {source:"instance"}` event; restore + foreground the window.
  Before `app.ready`, received files accumulate in `pendingFiles`.
- CLI: `c-onversor.exe [--files] <path>...` (primary's own args ⇒ `pendingFiles`, source `cli`),
  `--register-context-menu`, `--unregister-context-menu` (exit 0/1, no window), `--dev-url=http://localhost:5173`
  (only `http://localhost:*` / `http://127.0.0.1:*` accepted), `--ui-dir=<dir>`, `--debug` (devtools + context menu).

Watched folders
- One thread per enabled rule, `ReadDirectoryChangesW` (overlapped, 64 KiB buffer, `FILE_NOTIFY_CHANGE_FILE_NAME|SIZE|LAST_WRITE`).
  `FILE_ACTION_ADDED` and `RENAMED_NEW_NAME` ⇒ candidate if it matches `include` (or any supported file when empty) and is not
  inside the rule's output folder and is not a file C-onversor itself wrote.
- A candidate is converted when size+mtime are stable for 1.5 s and it opens with share mode 0; give up after 10 min (`failed/timeout`).
- Pre-existing files are not processed. Buffer overflow ⇒ `watch.event {kind:"error"}` (no rescan in v1).
- Conversions go through the same job queue plus `watch.event`. *Clarification (round 1):* each detected file is submitted as its **own single-job batch**
  (`job.update` + `batch.done` are emitted as usual) and every `JobUpdate` of such a job carries `watchRuleId`. The UI keeps these jobs out of the converter
  queue (also when they come back in `app.ready.activeJobs`) and shows them only in the watched-folder screen.
- Only files whose `FileInfo.targets` include the rule's `target` are converted. A non-matching file is ignored silently when `include` is empty, and reported as
  `watch.event {kind:"failed", error.code:"unsupported_conversion"}` when it matched an explicit `include` glob. The UI may offer all `TargetFormat`s for a rule.

## 8. WebView hosting & network lockdown

- Release: `ICoreWebView2_3::SetVirtualHostNameToFolderMapping(L"c-onversor.example", <uiDir>, DENY_CORS)` and
  navigate `https://c-onversor.example/index.html`. `<uiDir>` = `--ui-dir` → `<exeDir>\ui` → `<exeDir>\..\..\..\ui\dist`
  (build tree convenience; first that contains `index.html`). Nothing found ⇒ `webview_set_html` with a pt-BR error page.
- Dev: `--dev-url` ⇒ navigate there.
- Lockdown (native): `NavigationStarting` cancels any top-level URI outside the app origin (or dev origin);
  `NewWindowRequested` ⇒ handled, denied; `WebResourceRequested` filter `*` blocks (403) any `http(s)`/`ws(s)` request that is
  not the app/dev origin; `IsReputationCheckingRequired=FALSE` (no SmartScreen lookups); default context menu, status bar,
  accelerator keys for devtools and zoom disabled unless `--debug`. User data folder: `%LOCALAPPDATA%\C-onversor\WebView2`
  (set `WEBVIEW2_USER_DATA_FOLDER` before `webview_create`). Extra browser args via
  `WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS="--disable-background-networking --disable-component-update --no-pings --disable-domain-reliability"`.
- UI (Worker B): production `index.html` carries a CSP meta: `default-src 'self'; script-src 'self'; style-src 'self' 'unsafe-inline';
  img-src 'self' data: blob:; font-src 'self' data:; connect-src 'self'; frame-src 'self'; object-src 'none'; base-uri 'none'`.
  (If the halftone background stays an inline `srcdoc` iframe, `script-src` needs `'unsafe-inline'` — preferred is moving it to
  `public/halftone.html` + `public/halftone.js` so `script-src 'self'` holds.)

## 9. Persistent files

| What | Where |
|---|---|
| Settings | `%APPDATA%\C-onversor\settings.json` (UTF-8, pretty JSON, atomic write; corrupt file ⇒ renamed `settings.corrupt-<ts>.json`, defaults used) |
| Temp | `%LOCALAPPDATA%\C-onversor\tmp\<jobId>\` (deleted after each job; whole dir purged at startup) |
| LibreOffice profile | `%LOCALAPPDATA%\C-onversor\lo-profile` |
| WebView2 data | `%LOCALAPPDATA%\C-onversor\WebView2` |
| Log (optional) | `%LOCALAPPDATA%\C-onversor\log.txt`, ≤ 1 MiB rotating, no file contents, paths only |

No network access at runtime, no telemetry, no update checks.

## 10. Headless CLI (for tests and review) — `c-onversor-cli.exe`

Console exe linking the same engine (no webview):
```
c-onversor-cli caps
c-onversor-cli inspect <path>...                      -> prints {"files":[...],"skipped":[...]}
c-onversor-cli convert --to <target> [--out <dir>] [--conflict rename|overwrite|skip]
                       [--options '<ConvertOptions JSON>'] [--combine] <input>...
```
`convert` prints one `JobUpdate` JSON per line for each final state; exit 0 = all done/skipped,
1 = any failed, 2 = usage error. `--combine` = one image→pdf job with all inputs.
