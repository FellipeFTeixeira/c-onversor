# C-onversor — known gaps (v1)

Items found in the round 1 and round 2 reviews and accepted for later. None of them blocks v1. The product-level
limitations (Win11 modern context menu, watch folders only while the app runs, XLSX dates as serial numbers, first
frame only for animated/multi-page images, no AVIF/HEIC encoding) are listed in `architecture.md`.

## Native (`native/`)

- `stripMetadata:false` does not copy metadata yet; the job emits the warning `metadata_not_copied` (metadata is always stripped).
- The optional context-menu `AppliesTo` AQS filter (§7 "should") is not implemented; the entry appears for every file.
- A LibreOffice job that waits for the single soffice slot is already reported as `running` (it should stay `queued` until it gets the slot).
- `shell.reveal` and `shell.contextMenu.set` run on the UI thread; `SHOpenFolderAndSelectItems` can occasionally take longer than ~50 ms.
- The single-instance pipe uses the default DACL. It is mitigated by `PIPE_REJECT_REMOTE_CLIENTS`, the per-user SID in the pipe name and the session-id check. An explicit owner-only DACL would be stricter.
- `invalid_request` for a multi-input job whose target is not pdf has `details.jobIndex` but no `details.field`.
- If persisting `settings.json` fails, `settings.set` still resolves with the normalized settings; the failure is not reported.
- Watch rule ids are derived from the current maximum, so an id can be reused after the rule with the highest id is deleted.
- `Settings.defaults.image.resize` omits `width`/`height`/`percent` when `mode` is `none` (the contract says every leaf is filled).
- LibreOffice is started with `bInheritHandles=TRUE`; restrict inheritance to the log/NUL handles with `PROC_THREAD_ATTRIBUTE_HANDLE_LIST`.
- Paths from the command line or a second instance that arrive before `app.ready` and are skipped (unsupported, missing) are dropped silently (no `pendingSkipped`; see contract §2).
- Shutdown: a worker thread that has just passed the `events_shutdown()` check can still call `webview_dispatch` after the message loop has ended. The window is tiny, the join budgets bound it and the thread data is leaked rather than freed.
- HEIC/AVIF decoding is advertised when the Windows codec is present, but it has not been tested with a real sample.

## Window chrome

- The main window has no native caption (custom title bar in the UI). It can be resized from the left, right and bottom edges and the bottom corners, but not from the top edge: the WebView2 child window covers that strip.
- The maximize button does not show the Windows 11 snap-layouts flyout on hover (that needs `HTMAXBUTTON` hit-testing, which WebView2 non-client regions do not provide). Win+arrows and dragging to screen edges still snap.

## UI (`ui/`)

- The mock IPC chunk is shipped in `dist/` (it is loaded only with `?mock=1` outside the host, never inside it).
- The drop fallback toast fires after 10 s. A very large folder drop (thousands of files) can take longer and show a false warning before the files arrive.
- With "Animação de fundo" off, the halftone keeps its last frame on screen instead of being hidden.
- Keyboard-only flows and focus rings have not been exercised end to end.
- Rows already converted to the same target are skipped when "Converter" is pressed again (deliberate UX; change the target or clear the list to redo).

## Not yet tested end to end

- A real Explorer drag and drop into the WebView2 window, including folder drops. The native handler was verified with real `File` objects posted through `postMessageWithAdditionalObjects`.
- The "Adicionar arquivos" / "Adicionar pasta" pickers clicked from the UI. The output-folder picker was opened through IPC in the packaged exe (dialog shown, cancel returns `{path:null}`); both pickers now open from a `webview_dispatch` callback.
- EXIF orientation and GPS stripping with a real phone photo (verified with a synthetic JPEG: orientation 6 plus a GPS IFD).
- 1000+ rows inside the native host (verified in the browser mock with 1500 rows).
