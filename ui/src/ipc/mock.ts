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

  function inspect(paths: string[]): { files: FileInfo[]; skipped: SkippedPath[] } {
    const files: FileInfo[] = [];
    const skipped: SkippedPath[] = [];
    for (const raw of paths) {
      const path = raw.replace(/\//g, "\\");
      if (!baseName(path).includes(".")) {
        // Extension-less paths are treated as folders: expand into a few sample files.
        for (const n of ["a.png", "b.jpg", "c.txt"]) files.push(fakeFileInfo(`${path}\\${n}`));
        continue;
      }
      const info = fakeFileInfo(path);
      if (info.targets.length === 0) skipped.push({ path, reason: "unsupported_format" });
      else files.push(info);
    }
    return { files, skipped };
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
        return inspect(p.paths ?? []);
      case "files.pick":
        if (p.mode === "folder") return inspect(["C:\\mock\\Pasta de exemplo"]);
        return { files: SAMPLE_FILES.map((n) => fakeFileInfo(`C:\\mock\\${n}`)), skipped: [] };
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
