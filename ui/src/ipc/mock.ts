/**
 * In-memory mock of the native host, used for browser development and tests.
 * Only loaded through a dynamic import (see client.ts). Nothing here touches the network.
 */
import { dispatchEvent, setMockTransport, type Transport } from "./client";
import {
  PROTOCOL_VERSION,
  type AppEvent,
  type BatchId,
  type Capabilities,
  type DetectedFormat,
  type ErrorCode,
  type FileInfo,
  type FileKind,
  type IpcError,
  type JobId,
  type JobSpec,
  type JobUpdate,
  type OutputSpec,
  type PdfInfo,
  type PdfOperation,
  type PdfPageInfo,
  type PdfTool,
  type FilePurpose,
  type Settings,
  type SkippedPath,
  type TargetFormat,
  type WatchRule,
  type WatchRuleStatus,
} from "./contract";

const IMAGE_FORMATS: DetectedFormat[] = ["png", "jpg", "webp", "bmp", "gif", "tiff", "ico", "heic", "avif"];
const DOC_FORMATS: DetectedFormat[] = ["docx", "pptx", "odt", "ods", "odp", "doc", "xls", "ppt", "rtf"];
const IMAGE_TARGETS: TargetFormat[] = ["png", "jpg", "webp", "bmp", "gif", "tiff", "ico", "pdf"];

const EXT_ALIAS: Record<string, DetectedFormat> = {
  jpeg: "jpg", tif: "tiff", yml: "yaml", md: "txt", log: "txt", ini: "txt", xml: "txt", html: "txt", htm: "txt", srt: "txt",
};
const KNOWN: DetectedFormat[] = [...IMAGE_FORMATS, ...DOC_FORMATS, "xlsx", "csv", "tsv", "json", "yaml", "txt"];

/** Classifies a file name per contract section 4 (the real host uses magic bytes). */
export function classify(name: string): Pick<FileInfo, "kind" | "detectedFormat" | "targets" | "ext"> {
  const dot = name.lastIndexOf(".");
  const ext = dot >= 0 ? name.slice(dot + 1).toLowerCase() : "";
  if (ext === "pdf") return { ext, kind: "pdf", detectedFormat: "pdf", targets: [] };
  const fmt = EXT_ALIAS[ext] ?? (KNOWN.includes(ext as DetectedFormat) ? (ext as DetectedFormat) : null);
  let kind: FileKind = "unknown";
  let targets: TargetFormat[] = [];
  if (fmt) {
    if (IMAGE_FORMATS.includes(fmt)) { kind = "image"; targets = IMAGE_TARGETS; }
    else if (DOC_FORMATS.includes(fmt)) { kind = "document"; targets = ["pdf"]; }
    else if (fmt === "xlsx") { kind = "spreadsheet"; targets = ["pdf", "csv", "json"]; }
    else if (fmt === "csv" || fmt === "tsv") { kind = "data"; targets = ["json", "xlsx", "text"]; }
    else if (fmt === "json") { kind = "data"; targets = ["csv", "xlsx", "yaml", "text"]; }
    else if (fmt === "yaml") { kind = "data"; targets = ["json", "text"]; }
    else { kind = "text"; targets = ["text"]; }
  }
  return { ext, kind, detectedFormat: fmt, targets: [...targets] };
}

function hash(s: string): number {
  let h = 2166136261;
  for (let i = 0; i < s.length; i++) h = Math.imul(h ^ s.charCodeAt(i), 16777619);
  return h >>> 0;
}

function baseName(p: string): string {
  return p.slice(p.lastIndexOf("\\") + 1);
}
function dirName(p: string): string {
  const i = p.lastIndexOf("\\");
  return i > 0 ? p.slice(0, i) : p;
}
function stem(name: string): string {
  const i = name.lastIndexOf(".");
  return i > 0 ? name.slice(0, i) : name;
}

export function fakeFileInfo(path: string): FileInfo {
  const name = baseName(path);
  return { path, name, size: 20_000 + (hash(name) % 6_000_000), ...classify(name) };
}

const SAMPLE_FILES = [
  "foto-praia.png", "retrato.jpg", "logo.webp", "captura.bmp", "relatorio.docx", "planilha.xlsx",
  "dados.csv", "clientes.json", "config.yaml", "notas.txt", "foto-erro.png",
];

/** Deterministic fake document model for a path (see pdf.info). */
export function fakePdfInfo(path: string): PdfInfo {
  const name = baseName(path);
  const pageCount = /grande/i.test(name) ? 300 : 12;
  const pages: PdfPageInfo[] = [];
  for (let i = 0; i < pageCount; i++) {
    const k = i % 12;
    if (k === 2) pages.push({ width: 842, height: 595, rotation: 0, hasText: true });
    else if (k === 4) pages.push({ width: 595, height: 842, rotation: 90, hasText: false });
    else pages.push({ width: 595, height: 842, rotation: 0, hasText: k % 3 !== 0 });
  }
  return { path, name, size: 120_000 + (hash(name) % 4_000_000), pageCount, pages };
}

const PIXEL_PNG = "data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAYAAAAfFcSJAAAADUlEQVR42mP8z8BQDwAEhQGAhKmMIQAAAABJRU5ErkJggg==";

function canvasUrl(w: number, h: number, type: string, q: number | undefined, draw: (ctx: CanvasRenderingContext2D) => void): string {
  const c = document.createElement("canvas");
  c.width = w;
  c.height = h;
  const ctx = c.getContext("2d");
  if (!ctx) return PIXEL_PNG; // jsdom has no canvas
  draw(ctx);
  return c.toDataURL(type, q);
}

/** Draws a fake page (heading bar, page number, grey "text" lines). */
export function fakeRender(path: string, page: number, width: number, quality = 85): { dataUrl: string; width: number; height: number } {
  const info = fakePdfInfo(path);
  const pg = info.pages[page];
  const w = Math.max(16, Math.min(4096, Math.round(width)));
  const h = Math.max(1, Math.round((w * pg.height) / pg.width));
  const dataUrl = canvasUrl(w, h, "image/jpeg", quality / 100, (ctx) => {
    ctx.fillStyle = "#ffffff";
    ctx.fillRect(0, 0, w, h);
    const u = w / pg.width; // pixels per point
    ctx.fillStyle = "#e8e8ef";
    ctx.fillRect(40 * u, 40 * u, pg.width * u - 80 * u, 36 * u);
    ctx.fillStyle = "#333";
    ctx.font = `bold ${22 * u}px sans-serif`;
    ctx.textBaseline = "middle";
    ctx.fillText(`Página ${page + 1}`, 50 * u, 58 * u);
    ctx.fillStyle = "#bbb";
    let seed = hash(path + page);
    for (let y = 100; y < pg.height - 50; y += 16) {
      seed = Math.imul(seed ^ y, 2654435761) >>> 0;
      const frac = pg.hasText || y < 400 ? 0.55 + (seed % 45) / 100 : 0;
      ctx.fillRect(50 * u, y * u, (pg.width - 100) * frac * u, 6 * u);
    }
    ctx.strokeStyle = "#999";
    ctx.lineWidth = Math.max(1, u);
    ctx.strokeRect(0.5, 0.5, w - 1, h - 1);
    ctx.fillStyle = "#c8c8d0";
    ctx.font = `${14 * u}px sans-serif`;
    ctx.textBaseline = "alphabetic";
    ctx.fillText(`${info.name} - ${Math.round(pg.width)} x ${Math.round(pg.height)} pt${pg.rotation ? ` - /Rotate ${pg.rotation}` : ""}`, 50 * u, pg.height * u - 24 * u);
  });
  return { dataUrl, width: w, height: h };
}

export function fakeImagePreview(path: string, maxSize: number): { dataUrl: string; width: number; height: number } {
  const name = baseName(path);
  const ow = 800 + (hash(name) % 4) * 200;
  const oh = 600;
  const k = Math.min(1, maxSize / Math.max(ow, oh));
  const w = Math.max(1, Math.round(ow * k));
  const h = Math.max(1, Math.round(oh * k));
  const hue = hash(name) % 360;
  const dataUrl = canvasUrl(w, h, "image/png", undefined, (ctx) => {
    // Transparent corners (alpha) with a coloured badge and a letter: a "logo".
    ctx.clearRect(0, 0, w, h);
    const g = ctx.createLinearGradient(0, 0, w, h);
    g.addColorStop(0, `hsl(${hue},85%,60%)`);
    g.addColorStop(1, `hsl(${(hue + 60) % 360},85%,55%)`);
    ctx.fillStyle = g;
    ctx.beginPath();
    ctx.ellipse(w / 2, h / 2, w * 0.48, h * 0.48, 0, 0, Math.PI * 2);
    ctx.fill();
    ctx.fillStyle = "rgba(255,255,255,0.92)";
    ctx.font = `bold ${h * 0.5}px sans-serif`;
    ctx.textAlign = "center";
    ctx.textBaseline = "middle";
    ctx.fillText((name[0] ?? "C").toUpperCase(), w / 2, h / 2 + h * 0.03);
  });
  return { dataUrl, width: ow, height: oh };
}

function outExt(target: TargetFormat, input: string): string {
  if (target === "text") {
    const n = baseName(input);
    return n.includes(".") ? n.slice(n.lastIndexOf(".") + 1) : "txt";
  }
  return target;
}

export function defaultSettings(): Settings {
  return {
    version: 1,
    output: { mode: "same_folder", folder: null, conflict: "rename" },
    defaults: {
      image: { quality: 85, lossless: false, resize: { mode: "none", allowUpscale: false }, stripMetadata: true, background: "#ffffff", icoSizes: [16, 32, 48, 256] },
      pdf: { pageSize: "a4", orientation: "auto", marginMm: 10 },
      data: { csvDelimiter: "auto", csvOutputDelimiter: ",", csvOutputBom: false, csvHeader: true, jsonIndent: 2, inferTypes: true, sheet: 0 },
      text: { encoding: "utf-8", sourceEncoding: "auto", eol: "keep" },
    },
    maxParallelJobs: 2,
    libreofficePath: null,
    watchRules: [],
    ui: {},
  };
}

interface MockJob {
  update: JobUpdate;
  startedAt: number | null;
  durationMs: number;
  /** Progress fraction (0..1) at which the job fails, with `failCode`. */
  failAt: number | null;
  failCode: ErrorCode;
  cancelRequested: boolean;
  office: boolean;
  outputName?: string;
  /** Set for pdf.run jobs. */
  op?: PdfOperation;
}

interface MockBatch {
  id: BatchId;
  jobIds: JobId[];
  startedAt: number;
  done: boolean;
}

export interface MockOptions {
  emit?: (e: AppEvent) => void;
  now?: () => number;
  /** Multiplies simulated durations (tests use a small value). */
  speed?: number;
}

function err(code: ErrorCode, message: string, details?: IpcError["details"]): IpcError {
  return details ? { code, message, details } : { code, message };
}

const FINAL = ["done", "failed", "cancelled", "skipped"];

export function createMock(opts: MockOptions = {}) {
  const emit = opts.emit ?? dispatchEvent;
  const now = opts.now ?? (() => Date.now());
  const speed = opts.speed ?? 1;

  let settings = defaultSettings();
  let contextMenu = false;
  const libreoffice = { available: true, path: "C:\\Program Files\\LibreOffice\\program", version: "24.8.2" };
  let jobSeq = 0;
  let batchSeq = 0;
  let ruleSeq = 0;
  const jobs = new Map<JobId, MockJob>();
  const batches = new Map<BatchId, MockBatch>();
  const batchOutputs = new Map<BatchId, OutputSpec>();
  const outputs = new Set<string>();
  const ruleStatus = new Map<string, WatchRuleStatus>();
  let timer: ReturnType<typeof setInterval> | null = null;
  let watchTimer: ReturnType<typeof setInterval> | null = null;

  const caps = (): Capabilities => ({
    libreoffice: { ...libreoffice },
    imageDecode: ["png", "jpg", "webp", "bmp", "gif", "tiff", "ico"],
    imageEncode: ["png", "jpg", "webp", "bmp", "gif", "tiff", "ico", "pdf"],
    contextMenu: { registered: contextMenu },
    ocr: {
      available: true,
      languages: [{ tag: "pt-BR", name: "Português (Brasil)" }, { tag: "en-US", name: "Inglês (Estados Unidos)" }],
      default: "pt-BR",
    },
  });

  const isFinal = (j: MockJob) => FINAL.includes(j.update.state);

  function push(job: MockJob, patch: Partial<JobUpdate>) {
    job.update = { ...job.update, ...patch };
    emit({ type: "job.update", data: { ...job.update } });
  }

  function finishBatchIfDone(b: MockBatch) {
    if (b.done) return;
    const js = b.jobIds.map((id) => jobs.get(id)!);
    if (!js.every(isFinal)) return;
    b.done = true;
    const count = (s: string) => js.filter((j) => j.update.state === s).length;
    emit({
      type: "batch.done",
      data: {
        batchId: b.id, total: js.length, done: count("done"), failed: count("failed"),
        cancelled: count("cancelled"), skipped: count("skipped"), durationMs: Math.max(1, now() - b.startedAt),
      },
    });
  }

  function tick() {
    const t = now();
    for (const j of jobs.values()) {
      if (j.update.state !== "running") continue;
      if (j.cancelRequested) {
        push(j, { state: "cancelled", stage: "done" });
        continue;
      }
      const p = Math.min(1, (t - j.startedAt!) / j.durationMs);
      if (j.failAt !== null && p >= j.failAt) {
        push(j, {
          state: "failed", progress: j.office ? null : p, stage: j.office ? "libreoffice" : "decode",
          error: err(j.failCode, "Mock: simulated failure", { path: j.update.inputs[0] }),
        });
      } else if (p >= 1) {
        const first = j.update.inputs[0];
        const spec = batchOutputs.get(j.update.batchId) ?? settings.output;
        const dir = spec.mode === "folder" && spec.folder ? spec.folder : dirName(first);
        if (j.op) {
          const r = pdfOutputs(j.op, dir);
          outputs.add(r.output);
          r.outputs?.forEach((o) => outputs.add(o));
          const warnings = pdfWarnings(j.op);
          push(j, {
            state: "done", progress: 1, stage: "done", output: r.output,
            ...(r.outputs ? { outputs: r.outputs } : {}), ...(warnings.length ? { warnings } : {}),
          });
          continue;
        }
        const name = j.update.inputs.length > 1
          ? j.outputName ? (/\.pdf$/i.test(j.outputName) ? j.outputName : `${j.outputName}.pdf`) : `${stem(baseName(first))} (combinado).pdf`
          : `${stem(baseName(first))}.${outExt(j.update.target, first)}`;
        const output = `${dir}\\${name}`;
        outputs.add(output);
        const warnings = j.update.target === "jpg" && /\.png$/i.test(first) ? ["alpha_flattened"]
          : /\.gif$/i.test(first) ? ["animation_flattened"] : undefined;
        push(j, { state: "done", progress: j.office ? null : 1, stage: "done", output, ...(warnings ? { warnings } : {}) });
      } else {
        const stage = j.office ? "libreoffice" : p < 0.25 ? "decode" : p < 0.7 ? "process" : p < 0.9 ? "encode" : "write";
        push(j, { progress: j.office ? null : p, stage });
      }
    }

    let running = [...jobs.values()].filter((j) => j.update.state === "running").length;
    for (const j of jobs.values()) {
      if (running >= settings.maxParallelJobs) break;
      if (j.update.state === "queued") {
        j.startedAt = t;
        running++;
        push(j, { state: "running", progress: j.office ? null : 0, stage: j.office ? "libreoffice" : "decode" });
      }
    }

    for (const b of batches.values()) finishBatchIfDone(b);
    if (![...jobs.values()].some((j) => !isFinal(j))) stopTimer();
  }

  function startTimer() {
    timer ??= setInterval(tick, 100);
  }
  function stopTimer() {
    if (timer) clearInterval(timer);
    timer = null;
  }

  function syncWatchers() {
    for (const r of settings.watchRules) {
      if (!ruleStatus.has(r.id)) {
        ruleStatus.set(r.id, { id: r.id, active: false, processed: 0, failed: 0, lastEventAt: null });
      }
    }
    for (const id of [...ruleStatus.keys()]) {
      const rule = settings.watchRules.find((r) => r.id === id);
      const st = ruleStatus.get(id)!;
      if (!rule) { ruleStatus.delete(id); continue; }
      if (rule.enabled && !st.active) {
        st.active = true;
        st.lastEventAt = new Date(now()).toISOString();
        emit({ type: "watch.event", data: { ruleId: id, kind: "started" } });
      } else if (!rule.enabled && st.active) {
        st.active = false;
        st.lastEventAt = new Date(now()).toISOString();
        emit({ type: "watch.event", data: { ruleId: id, kind: "stopped" } });
      }
    }
    const anyEnabled = settings.watchRules.some((r) => r.enabled);
    if (anyEnabled && !watchTimer) {
      let n = 0;
      watchTimer = setInterval(() => {
        const rules = settings.watchRules.filter((r) => r.enabled);
        if (!rules.length) return;
        const r = rules[n % rules.length];
        const st = ruleStatus.get(r.id);
        if (!st) return;
        n++;
        const k = n;
        const path = `${r.folder}\\captura-${k}.png`;
        emit({ type: "watch.event", data: { ruleId: r.id, kind: "detected", path } });
        // Each detected file is its own single-job batch, tagged with watchRuleId (contract section 7).
        const wj = { batchId: `b_w${k}`, jobId: `j_w${k}`, inputs: [path], target: r.target, watchRuleId: r.id, progress: 0 as number | null };
        emit({ type: "job.update", data: { ...wj, state: "queued", stage: "queued" } });
        setTimeout(() => {
          st.lastEventAt = new Date(now()).toISOString();
          const failed = k % 4 === 0;
          const outPath = `${r.output.folder ?? r.folder}\\captura-${k}.${outExt(r.target, path)}`;
          emit(failed
            ? { type: "job.update", data: { ...wj, state: "failed", stage: "decode", error: err("decode_failed", "Mock: simulated failure") } }
            : { type: "job.update", data: { ...wj, state: "done", progress: 1, stage: "done", output: outPath } });
          emit({ type: "batch.done", data: { batchId: wj.batchId, total: 1, done: failed ? 0 : 1, failed: failed ? 1 : 0, cancelled: 0, skipped: 0, durationMs: 800 } });
          if (failed) {
            st.failed++;
            emit({ type: "watch.event", data: { ruleId: r.id, kind: "failed", path, error: err("decode_failed", "Mock: simulated failure") } });
          } else {
            st.processed++;
            emit({ type: "watch.event", data: { ruleId: r.id, kind: "converted", path, output: `${r.output.folder ?? r.folder}\\captura-${k}.${outExt(r.target, path)}` } });
          }
        }, 800 * speed);
      }, 9000 * speed);
    } else if (!anyEnabled && watchTimer) {
      clearInterval(watchTimer);
      watchTimer = null;
    }
  }

  function inspect(paths: string[], purpose: FilePurpose = "convert"): { files: FileInfo[]; skipped: SkippedPath[] } {
    const files: FileInfo[] = [];
    const skipped: SkippedPath[] = [];
    for (const raw of paths) {
      const path = raw.replace(/\//g, "\\");
      if (!baseName(path).includes(".")) {
        // Extension-less paths are treated as folders: expand into a few sample files.
        for (const n of purpose === "pdf" ? ["a.pdf", "b.pdf"] : ["a.png", "b.jpg", "c.txt"]) files.push(fakeFileInfo(`${path}\\${n}`));
        continue;
      }
      const info = fakeFileInfo(path);
      if (purpose === "pdf") {
        if (info.kind === "pdf") files.push(info);
        else skipped.push({ path, reason: "unsupported_format" });
      } else if (info.kind === "pdf") files.push(info); // targets [] : the UI points to the PDF tabs
      else if (info.targets.length === 0) skipped.push({ path, reason: "unsupported_format" });
      else files.push(info);
    }
    return { files, skipped };
  }

  function pdfOutputs(op: PdfOperation, dir: string): { output: string; outputs?: string[] } {
    const first = op.tool === "merge" || op.tool === "organize" ? op.inputs[0] : op.input;
    const st = stem(baseName(first));
    const named = (n: string | undefined, fallback: string) => (n ? (/\.pdf$/i.test(n) ? n : `${n}.pdf`) : fallback);
    switch (op.tool) {
      case "merge": return { output: `${dir}\\${named(op.outputName, `${st} (unido).pdf`)}` };
      case "organize": return { output: `${dir}\\${named(op.outputName, `${st} (organizado).pdf`)}` };
      case "split": {
        const folder = `${dir}\\${st} (dividido)`;
        const total = fakePdfInfo(first).pageCount;
        const count = op.mode === "every_page" ? total : op.mode === "every_n" ? Math.ceil(total / op.n) : op.ranges.length;
        const files = Array.from({ length: count }, (_, i) => `${folder}\\${st} - ${op.mode === "every_page" ? "página" : "parte"} ${i + 1}.pdf`);
        return { output: folder, outputs: files };
      }
      case "extract":
        if (op.separate) {
          const folder = `${dir}\\${st} (páginas extraídas)`;
          return { output: folder, outputs: op.pages.map((p) => `${folder}\\${st} - página ${p + 1}.pdf`) };
        }
        return { output: `${dir}\\${st} (extraído).pdf` };
      case "remove": return { output: `${dir}\\${st} (páginas removidas).pdf` };
      case "rotate": return { output: `${dir}\\${st} (girado).pdf` };
      case "pageNumbers": return { output: `${dir}\\${st} (numerado).pdf` };
      case "crop": return { output: `${dir}\\${st} (recortado).pdf` };
      case "edit": return { output: `${dir}\\${st} (editado).pdf` };
      case "ocr": return { output: `${dir}\\${st} (OCR).pdf` };
    }
  }

  function pdfWarnings(op: PdfOperation): string[] {
    const w: string[] = [];
    if (op.tool === "edit" && op.items.some((it) => it.type === "text" && it.lines.some((l) => /[^\u0000-ÿ–—‘-„•…€]/.test(l.text)))) {
      w.push("pdf_text_replaced");
    }
    if (op.tool === "merge" && op.inputs.length > 2) w.push("pdf_structure_lost");
    if (op.tool === "ocr" && op.skipPagesWithText && fakePdfInfo(op.input).pages.every((p) => p.hasText)) w.push("ocr_nothing_to_do");
    return w;
  }

  function checkPages(pages: number[] | undefined, count: number, field: string) {
    for (const p of pages ?? []) {
      if (!Number.isInteger(p) || p < 0 || p >= count) throw err("invalid_request", `page out of range: ${p}`, { field });
    }
  }

  function startPdf(op: PdfOperation, output: OutputSpec) {
    if (!op || typeof op !== "object") throw err("invalid_request", "op missing", { field: "op" });
    if (output?.mode === "folder" && !output.folder) throw err("invalid_request", "folder required", { field: "output.folder" });
    const inputs = op.tool === "merge" || op.tool === "organize" ? op.inputs : [op.input];
    if (!inputs?.length || inputs.some((i) => typeof i !== "string" || !i)) throw err("invalid_request", "inputs", { field: "op.inputs" });
    for (const i of inputs) {
      if (/senha/i.test(baseName(i))) throw err("pdf_password_required", "password required", { path: i });
    }
    const n = op.tool === "merge" || op.tool === "organize" ? 0 : fakePdfInfo(inputs[0]).pageCount;
    switch (op.tool) {
      case "merge":
        if (op.inputs.length < 2) throw err("invalid_request", "merge needs 2+ inputs", { field: "op.inputs" });
        break;
      case "split":
        if (op.mode === "ranges") for (const [a, b] of op.ranges) checkPages([a, b], n, "op.ranges");
        if (op.mode === "every_n" && !(op.n >= 1)) throw err("invalid_request", "n", { field: "op.n" });
        break;
      case "remove":
        checkPages(op.pages, n, "op.pages");
        if (new Set(op.pages).size >= n) throw err("invalid_request", "must keep a page", { field: "op.pages" });
        break;
      case "extract":
        checkPages(op.pages, n, "op.pages");
        if (!op.pages.length) throw err("invalid_request", "no pages", { field: "op.pages" });
        break;
      case "organize":
        if (!op.pages.length) throw err("invalid_request", "no pages", { field: "op.pages" });
        break;
      case "rotate": checkPages(op.rotations.map((r) => r.page), n, "op.rotations"); break;
      case "pageNumbers": checkPages(op.pages, n, "op.pages"); break;
      case "crop": checkPages(op.pages, n, "op.pages"); break;
      case "edit":
        if (!op.items.length || op.items.length > 5000) throw err("invalid_request", "items", { field: "op.items" });
        op.items.forEach((it, k) => checkPages([it.page], n, `op.items[${k}].page`));
        break;
      case "ocr":
        if (!op.language) throw err("invalid_request", "language", { field: "op.language" });
        break;
    }
    const batchId = `b_${++batchSeq}`;
    const id = `j_${++jobSeq}`;
    batchOutputs.set(batchId, output);
    const fails = inputs.some((i) => /erro/i.test(baseName(i)));
    const job: MockJob = {
      update: { batchId, jobId: id, inputs, target: "pdf", state: "queued", progress: 0, stage: "queued", tool: op.tool as PdfTool },
      startedAt: null, durationMs: (1500 + (hash(id) % 1500)) * speed, failAt: fails ? 0.5 : null, failCode: "decode_failed",
      cancelRequested: false, office: false, op,
    };
    jobs.set(id, job);
    emit({ type: "job.update", data: { ...job.update } });
    batches.set(batchId, { id: batchId, jobIds: [id], startedAt: now(), done: false });
    startTimer();
    return { batchId, jobId: id };
  }

  function validateJobs(specs: JobSpec[]) {
    if (!Array.isArray(specs) || specs.length === 0) throw err("invalid_request", "jobs is empty", { field: "jobs" });
    specs.forEach((s, jobIndex) => {
      if (!s.inputs?.length) throw err("invalid_request", "inputs is empty", { jobIndex, field: "inputs" });
      const infos = s.inputs.map(fakeFileInfo);
      if (s.inputs.length > 1 && !(s.target === "pdf" && infos.every((i) => i.kind === "image"))) {
        throw err("invalid_request", "multi-input only for image->pdf", { jobIndex, field: "inputs" });
      }
      for (const i of infos) {
        if (!i.targets.includes(s.target)) throw err("unsupported_conversion", `${i.name} cannot become ${s.target}`, { jobIndex, path: i.path });
      }
    });
  }

  function startConvert(specs: JobSpec[], output: OutputSpec) {
    validateJobs(specs);
    if (output?.mode === "folder" && !output.folder) throw err("invalid_request", "folder required", { field: "output.folder" });
    const batchId = `b_${++batchSeq}`;
    const jobIds: JobId[] = [];
    batchOutputs.set(batchId, output);
    for (const s of specs) {
      const id = `j_${++jobSeq}`;
      jobIds.push(id);
      const first = fakeFileInfo(s.inputs[0]);
      const office = first.kind === "document" || (first.kind === "spreadsheet" && s.target === "pdf");
      const missing = office && !libreoffice.available;
      const fails = s.inputs.some((i) => /erro/i.test(baseName(i)));
      const job: MockJob = {
        update: {
          batchId, jobId: id, inputs: s.inputs, target: s.target, state: "queued",
          progress: office ? null : 0, stage: "queued",
        },
        startedAt: null,
        durationMs: (office ? 2500 : 1000 + (hash(id + first.name) % 2000)) * speed,
        failAt: missing ? 0.05 : fails ? 0.5 : null,
        failCode: missing ? "libreoffice_missing" : office ? "libreoffice_failed" : "decode_failed",
        cancelRequested: false,
        office,
        outputName: s.inputs.length > 1 ? s.options?.pdf?.outputName : undefined,
      };
      jobs.set(id, job);
      emit({ type: "job.update", data: { ...job.update } });
    }
    batches.set(batchId, { id: batchId, jobIds, startedAt: now(), done: false });
    startTimer();
    return { batchId, jobIds };
  }

  function cancel(p: { batchId?: string; jobId?: string }) {
    let n = 0;
    for (const j of jobs.values()) {
      if (isFinal(j)) continue;
      if (!(j.update.jobId === p.jobId || (p.batchId && j.update.batchId === p.batchId))) continue;
      n++;
      if (j.update.state === "queued") push(j, { state: "cancelled", stage: "done" });
      else j.cancelRequested = true;
    }
    for (const b of batches.values()) finishBatchIfDone(b);
    return { cancelled: n };
  }

  async function handle(cmd: string, payload: unknown): Promise<unknown> {
    // The mock trusts its caller's shapes; the real host validates strictly.
    // eslint-disable-next-line @typescript-eslint/no-explicit-any
    const p = (payload ?? {}) as any;
    switch (cmd) {
      case "app.ready":
        if (p.protocol !== PROTOCOL_VERSION) throw err("protocol_mismatch", `UI speaks ${p.protocol}, mock speaks ${PROTOCOL_VERSION}`);
        syncWatchers();
        return {
          protocol: PROTOCOL_VERSION, version: "0.1.0-mock", devMode: true, capabilities: caps(),
          settings: structuredClone(settings), pendingFiles: [],
          activeJobs: [...jobs.values()].filter((j) => !isFinal(j)).map((j) => ({ ...j.update })),
        };
      case "app.getCapabilities":
        return caps();
      case "files.inspect":
        return inspect(p.paths ?? [], p.purpose);
      case "files.pick": {
        if (p.mode === "folder") return inspect(["C:\\mock\\Pasta de exemplo"], p.purpose);
        let names = SAMPLE_FILES;
        if (p.purpose === "pdf" || p.filter === "pdf") names = ["contrato.pdf", "relatorio-anual.pdf", "apresentacao.pdf"];
        else if (p.filter === "images") names = ["logo-empresa.png", "foto-praia.png", "retrato.jpg"];
        if (p.multiple === false) names = names.slice(0, 1);
        return { files: names.map((n) => fakeFileInfo(`C:\\mock\\${n}`)), skipped: [] };
      }
      case "pdf.info":
        if (/senha/i.test(baseName(p.path ?? ""))) throw err("pdf_password_required", "password required", { path: p.path });
        if (!/\.pdf$/i.test(p.path ?? "")) throw err("unsupported_format", "not a pdf", { path: p.path });
        return fakePdfInfo(p.path);
      case "pdf.render": {
        const info = fakePdfInfo(p.path);
        if (!Number.isInteger(p.page) || p.page < 0 || p.page >= info.pageCount) throw err("invalid_request", "page out of range", { field: "page" });
        await new Promise((r) => setTimeout(r, (30 + (hash(String(p.page)) % 60)) * speed));
        return fakeRender(p.path, p.page, p.width, p.quality);
      }
      case "image.preview":
        return fakeImagePreview(p.path, p.maxSize ?? 512);
      case "pdf.run":
        return startPdf(p.op, p.output);
      case "output.pickFolder":
        return { path: "C:\\mock\\saida" };
      case "convert.start":
        return startConvert(p.jobs, p.output);
      case "convert.cancel":
        return cancel(p);
      case "settings.get":
        return structuredClone(settings);
      case "settings.set": {
        const s = structuredClone(p.settings as Settings);
        if (JSON.stringify(s.ui ?? {}).length > 16 * 1024) throw err("invalid_request", "ui too large", { field: "settings.ui" });
        s.maxParallelJobs = Math.min(4, Math.max(1, Math.round(s.maxParallelJobs || 2)));
        s.watchRules = (s.watchRules ?? []).map((r: WatchRule) => (r.id ? r : { ...r, id: `w_${++ruleSeq}` }));
        settings = s;
        syncWatchers();
        return structuredClone(settings);
      }
      case "shell.contextMenu.set":
        contextMenu = !!p.enabled;
        return { registered: contextMenu };
      case "shell.reveal":
        return {};
      case "shell.open":
        if (!outputs.has(p.path)) throw err("access_denied", "only outputs produced in this session can be opened", { path: p.path });
        return {};
      case "window.control":
        return { maximized: false };
      case "watch.status":
        syncWatchers();
        return { rules: [...ruleStatus.values()].map((s) => ({ ...s })) };
      default:
        throw err("unknown_command", `unknown command ${cmd}`);
    }
  }

  const transport: Transport = (cmd, payload) =>
    new Promise((resolve, reject) => {
      // Resolve asynchronously, like the real host.
      setTimeout(() => handle(cmd, payload).then(resolve, reject), 5);
    });

  return {
    transport,
    dispose() {
      stopTimer();
      if (watchTimer) clearInterval(watchTimer);
      watchTimer = null;
    },
    setLibreOfficeAvailable(v: boolean) { libreoffice.available = v; },
  };
}

export function installMock(): void {
  setMockTransport(createMock().transport);
}
