# C-onversor — PDF tools (v0.2)

Owner: lead. **Read-only for workers.** Normative types: `ui/src/ipc/contract.ts` (section "PDF tools"),
engine API `native/src/engine/cv_pdf.h`, Windows Runtime bridge `native/src/winrt/cv_winrt.h`.
Everything in `docs/ipc-contract.md` still applies (transport, errors, threading, no network, atomic outputs).
Contradiction or gap → implement the most conservative reading and list it under "contract questions".

## 1. Scope

Ten tools, all 100% local:

| Tool (`PdfTool`) | UI name (pt-BR) | What it does |
|---|---|---|
| `merge` | Juntar PDF | Concatenates 2..200 PDFs in the given order. |
| `split` | Dividir PDF | Every page, every N pages, or custom ranges → one file per part. |
| `remove` | Remover páginas | Writes the document without the selected pages. |
| `extract` | Extrair páginas | Writes only the selected pages (in the order given), as one file or one file per page. |
| `organize` | Organizar PDF | Arbitrary page list from 1..200 input PDFs: reorder, delete, rotate per page, mix documents. |
| `rotate` | Rodar PDF | Adds 90/180/270° to chosen pages. |
| `pageNumbers` | Inserir números de página | Draws page numbers (Helvetica) with a format string and position. |
| `crop` | Recortar PDF | Sets the visible area (CropBox) of chosen pages. |
| `edit` | Editar PDF (own tab) | Adds text, images, freehand ink and shapes on top of pages. |
| `ocr` | OCR | Adds an invisible, selectable/searchable text layer recognised with Windows OCR. |

Not in scope: passwords (encrypt/decrypt), watermark, compression, PDF↔Office, editing existing text,
forms, signatures with certificates. A PDF that needs a **user** password fails with `pdf_password_required`.
Owner-password-only PDFs (restrictions) open normally; outputs are written **without** encryption.

## 2. Libraries (decided)

- **qpdf 12.x** (vcpkg, Apache-2.0, static) through its **C API** (`qpdf/qpdf-c.h`, object handles `qpdf_oh_*`,
  `qpdf_add_page`, `qpdf_remove_page`, `qpdf_oh_replace_key`, `qpdf_oh_new_stream`, …). The engine stays C17.
  If something truly cannot be done through the C API, a single `pdf_qpdf_extra.cpp` with an `extern "C"`
  header is allowed (justify it). qpdfjob JSON (`qpdfjob-c.h`) may be used for merge/split if simpler.
- **Windows.Data.Pdf** (built into Windows 10+) for rendering pages to bitmaps (thumbnails, previews, OCR input).
- **Windows.Media.Ocr** (built into Windows 10+) for OCR. Languages = those installed in Windows
  (`OcrEngine.AvailableRecognizerLanguages`; this machine has pt-BR). No Tesseract, no downloads.
- Rendering + OCR live in `native/src/winrt/` (C++/WinRT, C++20, `/EHsc`), exposed through the plain-C
  header `cv_winrt.h`. The engine never links WinRT directly: it receives a `cv_pdf_services` table.

## 3. Files and detection

- Detection: magic `%PDF-` within the first 1024 bytes → `detectedFormat:"pdf"`, `kind:"pdf"`, `targets:[]`.
- `files.inspect` / `files.pick` / drop take `purpose`:
  - `"convert"` (default): unchanged rules; a PDF has no targets, so it goes to `skipped` as `unsupported_format`.
  - `"pdf"`: a file is accepted **only** if `detectedFormat === "pdf"`; everything else goes to `skipped`
    (`unsupported_format`). Folders are expanded as usual.
- `files.pick` `filter:"pdf"` → dialog filter "Documentos PDF (*.pdf)" + "Todos os arquivos".
  `multiple:false` → single selection (files mode).
- `files.received` (drop) echoes `purpose`. Context-menu / CLI files keep `purpose` "convert".

## 4. Commands

| Command | Semantics |
|---|---|
| `pdf.info {path}` | Worker thread. qpdf opens the file (recovery on). Returns `PdfInfo`. Errors: `not_found`, `access_denied`, `unsupported_format` (not a PDF), `pdf_password_required`, `decode_failed`, `too_large` (> 1 GiB or > 10 000 pages). |
| `pdf.render {path,page,width,quality?}` | Worker thread (render queue, max 2 concurrent renders, FIFO). Windows.Data.Pdf renders the page **as displayed** on white, scaled to `width` px (16..4096), JPEG `quality` (default 85) → `{dataUrl:"data:image/jpeg;base64,…", width, height}`. `height/width` equals `PdfPageInfo.height/width` (±1 px). Page out of range → `invalid_request` (`details.field="page"`). Documents are cached (max 4 open, keyed by path+size+mtime). |
| `pdf.run {op, output}` | Validates `op` synchronously (shape, types, ranges, limits, files exist) via `cv_pdf_op_from_json` + existence checks; rejects `invalid_request` (`details.field`, e.g. `"op.items[3].points"`). Page indices are checked against the real document **in the job** (failure → job `failed`, `invalid_request`). Otherwise creates a **single-job batch**, resolves `{batchId, jobId}` and runs it in the normal job pool (`maxParallelJobs`). Every `job.update` carries `tool`, `target:"pdf"`, `inputs` = the op's input PDFs. `convert.cancel` works. `batch.done` as usual. |

| `image.preview {path,maxSize}` | Worker thread. Existing WIC loader (`cv_image_load`, orientation applied, image limits), scaled so the longest side ≤ `maxSize` (16..2048), encoded as PNG (alpha kept) → `{dataUrl:"data:image/png;base64,…", width, height}` where width/height are the **original** oriented pixel size. Used by the editor to preview image items. |

`app.ready.capabilities` / `app.getCapabilities` gain `ocr: {available, languages:[{tag,name}], default}`.
`shell.open` accepts every path in `outputs` and the `output` folder of a pdf.run job.

## 5. Outputs

Placed per `OutputSpec` (`same_folder` = folder of the first input), conflict policy as in §6 of the IPC contract,
temp + atomic move, inputs never overwritten.

| Tool | Output |
|---|---|
| merge | `outputName` (sanitised, `.pdf` appended) or `<first stem> (unido).pdf` |
| organize | `outputName` or `<first stem> (organizado).pdf` |
| split | folder `<stem> (dividido)` (conflict policy applies to the **folder** name: rename → `(dividido) (1)`), files `<stem> - parte 1.pdf`, `- parte 2.pdf`… (`every_page`: `<stem> - página 1.pdf` using 1-based page numbers) |
| extract | `separate:false` → `<stem> (extraído).pdf`; `separate:true` → folder `<stem> (páginas extraídas)` with `<stem> - página <n>.pdf` |
| remove | `<stem> (páginas removidas).pdf` |
| rotate | `<stem> (girado).pdf` |
| pageNumbers | `<stem> (numerado).pdf` |
| crop | `<stem> (recortado).pdf` |
| edit | `<stem> (editado).pdf` |
| ocr | `<stem> (OCR).pdf` |

Multi-file results: `output` = the folder, `outputs` = every file. Split/extract-separate write into a temp
folder and move it in place at the end (no partial folder on failure/cancel).
qpdf write settings: object streams preserve, stream data preserve (do not recompress), no linearization,
`/Producer` left as-is. Keep document-level data where qpdf keeps it for page copies (bookmarks/forms may be
lost when pages are copied between documents: document it as a known gap, do not crash).

## 6. Page assembly (merge, split, remove, extract, organize, rotate)

All are one primitive: output = ordered list of `(source document, page index, extra rotation)`.
- Pages are copied with qpdf foreign-page copy (`qpdf_add_page` from another `qpdf_data`) or kept in place.
- The same source page may appear more than once (organize, overlapping split ranges): copy it as a new page
  object each time (qpdf requires distinct page objects; use a shallow copy of the page dictionary).
- Rotation: new `/Rotate` = `(existing + extra) mod 360`, existing read through the page tree inheritance.
- `remove`: removing all pages → `invalid_request` (`details.field="op.pages"`).
- Duplicated indices in `remove` are ignored; in `extract`/`organize` they produce duplicate pages.

## 7. Display space

Every coordinate in `edit` items is in **display space**: points, origin = top-left of the page as displayed
(visible box = CropBox ∩ MediaBox; `/Rotate` applied), x right, y down; extent = `PdfPageInfo.width × height`.
The engine maps display → PDF user space:
1. Let the visible box be `[llx, lly, urx, ury]`, W = urx−llx, H = ury−lly, R = effective /Rotate.
2. Unrotated display coordinates (u, v) with origin top-left of the unrotated box:
   R=0: (u,v)=(x,y); R=90: (u,v)=(y, H−x); R=180: (u,v)=(W−x, H−y); R=270: (u,v)=(W−y, x).
3. User space: X = llx + u, Y = ury − v.
The engine writes this as one `cm` matrix at the start of the overlay stream, so items are emitted in display space.
**Acceptance test:** the same edit (a rectangle at x=36,y=36,w=100,h=50) must appear at the top-left corner of the
rendered page for pages with /Rotate 0, 90, 180 and 270 and for a page with a non-zero-origin CropBox.

`crop.box` is in fractions of the displayed page (0..1, width,height > 0, x+width ≤ 1, y+height ≤ 1, min 1% each).
The engine converts to user space with the same mapping and sets `/CropBox` (and clears `/TrimBox`, `/ArtBox`,
`/BleedBox` if they extend past it). Content outside is hidden, not removed (known gap; say so in the UI hint).

## 8. Overlay content (edit, pageNumbers, ocr)

For each touched page the engine appends a new content stream and wraps the original content so its
graphics state cannot leak: page `/Contents` becomes `[ "q" , <original streams…> , "Q" , <overlay> ]`.
Resources needed by the overlay (fonts, images, ExtGState) are added to a fresh page-level `/Resources`
copy with unique names (`/CvF1`, `/CvIm1`, `/CvGs1`, …) so existing names are never shadowed.
Inherited resources must be resolved (copy the inherited dictionary onto the page before adding names).

- **Colors:** DeviceRGB. **Opacity:** ExtGState `/CA` and `/ca` = opacity (shared per distinct value).
- **Fonts:** standard 14, no embedding, `/Encoding /WinAnsiEncoding`: helvetica → Helvetica / Helvetica-Bold /
  Helvetica-Oblique / Helvetica-BoldOblique; times → Times-Roman / Times-Bold / Times-Italic / Times-BoldItalic;
  courier → Courier / Courier-Bold / Courier-Oblique / Courier-BoldOblique. Text is converted UTF-8 → cp1252 with
  `WideCharToMultiByte(1252)`; unmappable characters become `?` and the job gets warning `pdf_text_replaced`.
- **Text metrics** (normative, the UI preview uses Arial / Times New Roman / Courier New, which are metric-compatible):
  line box = `1.2 × size`; ascent/descent: helvetica 0.905/0.212, times 0.891/0.216, courier 0.833/0.300.
  Baseline of line i = `y + ((1.2 − (asc + desc)) / 2 + asc + 1.2 × i) × size`; line start x = `x + lines[i].dx`.
- **Image item:** decoded with the existing WIC loader (`cv_image_load`, orientation applied); embedded as
  `/FlateDecode` RGB 8-bit plus an `/SMask` when it has alpha (JPEG without alpha may be passed through as
  `/DCTDecode`). Placed stretched to `x,y,width,height`. Same `path` used several times → one XObject.
  Limits: the image limits of the IPC contract; at most 100 distinct images per operation.
- **Ink:** polyline, stroke width, round caps (`1 J`) and joins (`1 j`). One point → a dot (zero-length line with round cap).
- **Shapes:** rect/ellipse with optional `rotation` (degrees clockwise around the centre); ellipse = 4 cubic Béziers
  (κ = 0.5523). Fill then stroke (`B`), fill only (`f`), stroke only (`S`). polygon `closed:false` = polyline (no fill).
- **Arrow:** shaft from `from` to the head base; head = filled triangle in `strokeColor` with length
  `L = max(8, 4 × strokeWidth)` and base half-width `0.5 × L`, tip at `to`. If the segment is shorter than L,
  draw only the head scaled to the segment length. `strokeColor:null` on line/arrow → `invalid_request`.
- **Page numbers:** for the k-th numbered page (0-based, in `pages` order) the text is `format` with `{n}` =
  `startAt + k` and `{total}` = `startAt + count − 1`. Helvetica at `size`, colour `color`. Width measured with
  the Helvetica AFM widths (embed the WinAnsi width table; unit-test digits = 556, space = 278, `i` = 222,
  `m` = 833, `W` = 944). Positions: left → x = margin; center → x = (W−w)/2; right → x = W−margin−w;
  top → baseline at margin + 0.905·size; bottom → baseline at H − margin − 0.212·size (display space).
- **OCR text layer:** text render mode `3 Tr` (invisible), Helvetica, one `BT…ET` per line. Each word placed at
  its box: font size = box height in points, horizontal scaling `Tz` so the word's Helvetica width equals the box
  width; a space is appended to every word except the last of the line. Words with empty text are skipped.

## 9. OCR pipeline

Per page (skip it when `skipPagesWithText` and `PdfPageInfo.hasText`):
1. `svc->render_bgra` at a width giving ≈ 300 DPI (`width_pt / 72 × 300`), clamped so the longest side ≤ 10 000 px
   (`OcrEngine.MaxImageDimension`) and ≥ 1 000 px.
2. `svc->ocr(bgra, w, h, language)` → words in pixels → display space (× page_width_pt / w).
3. Append the text layer (§8). Progress = pages done / pages to process, stage `"render"` then `"ocr"`.
Cancel is checked between pages. Language not installed / OCR unavailable → `ocr_unavailable`.
If every page is skipped the job still writes the copy and adds warning `ocr_nothing_to_do`.
Rotated text inside a scan is not corrected (known gap: `OcrResult.TextAngle` may be reported as warning
`ocr_skewed` when |angle| > 2°).

## 10. Warnings (new ids; the UI maps them to pt-BR)

`pdf_text_replaced` (characters outside Windows-1252 became `?`), `pdf_structure_lost` (bookmarks/forms/links
could not be carried over), `ocr_nothing_to_do`, `ocr_skewed`, `pdf_repaired` (qpdf had to recover a damaged file).

## 11. Limits

Input PDF ≤ 1 GiB, ≤ 10 000 pages per document and per output; merge/organize ≤ 200 inputs; edit ≤ 5 000 items,
≤ 500 000 points in total, text ≤ 10 000 characters per item; split ranges ≤ 500; OCR ≤ 2 000 pages per job.
Violations → `invalid_request` (shape) or `too_large` / `limit_exceeded`.

## 12. CLI additions (`c-onversor-cli`, Worker A)

```
c-onversor-cli pdf-info <path>                                -> PdfInfo JSON
c-onversor-cli pdf-run --op '<PdfOperation JSON>' | --op-file <file.json>
                       [--out <dir>] [--conflict rename|overwrite|skip]   -> JobUpdate lines (with tool/outputs)
c-onversor-cli pdf-render <path> <page> <width> <out.png>     -> renders through cv_winrt_render_png_file
c-onversor-cli caps                                           -> now includes "ocr"
```
Exit codes as `convert`.

## 13. UI (Worker C)

Two new tabs: **"Ferramentas PDF"** (the nine non-edit tools) and **"Editar PDF"** (the editor).
Final tab order: Converter · Ferramentas PDF · Editar PDF · Pasta monitorada · Configurações.
The briefs define the screens; the shape-snapping behaviour is specified in the Worker C brief.
