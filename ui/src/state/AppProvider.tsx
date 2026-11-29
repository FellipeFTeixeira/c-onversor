import {
  createContext, useCallback, useContext, useEffect, useMemo, useReducer, useRef, useState,
  type ReactNode,
} from "react";
import type {
  Capabilities, ConvertOptions, FileInfo, IpcError, OutputSpec, Settings, SkippedPath, TargetFormat,
  WatchRuleStatus, Events,
} from "@/ipc/contract";
import { PROTOCOL_VERSION } from "@/ipc/contract";
import { canPostDrop, initIpc, invoke, isIpcError, isNative, on, postDrop, toIpcError } from "@/ipc/client";
import { errorText } from "@/lib/labels";
import { baseName } from "@/lib/format";
import {
  activeBatchIds, initialQueue, isActive, jobFor, queueReducer, type QueueAction, type QueueState,
} from "./reducer";
import { buildJobSpecs } from "./specs";

export type ToastKind = "info" | "success" | "warn" | "error";
export interface Toast { id: number; kind: ToastKind; text: string }
export type WatchLogEntry = { id: number; at: number } & Events["watch.event"];

export interface AppInfo { version: string; devMode: boolean; native: boolean }

interface Ctx {
  phase: "loading" | "ready" | "fatal";
  fatal: IpcError | null;
  info: AppInfo;
  capabilities: Capabilities | null;
  settings: Settings | null;
  queue: QueueState;
  options: ConvertOptions;
  setOptions: (o: ConvertOptions) => void;
  combinePdf: boolean;
  setCombinePdf: (v: boolean) => void;
  combinedName: string;
  setCombinedName: (v: string) => void;
  dragging: boolean;
  toasts: Toast[];
  toast: (kind: ToastKind, text: string) => void;
  dismissToast: (id: number) => void;
  watchStatus: Record<string, WatchRuleStatus>;
  watchLog: WatchLogEntry[];
  dispatch: (a: QueueAction) => void;
  addFiles: (files: FileInfo[], skipped?: SkippedPath[]) => void;
  pick: (mode: "files" | "folder") => Promise<void>;
  convert: () => Promise<void>;
  cancel: () => Promise<void>;
  updateSettings: (mutate: (s: Settings) => void) => Promise<Settings | null>;
  refreshCapabilities: () => Promise<void>;
  setContextMenu: (enabled: boolean) => Promise<void>;
  refreshWatchStatus: () => Promise<void>;
  /** Shows a tab when files arrive from outside (Explorer menu). */
  onExternalFiles: (cb: () => void) => void;
}

const AppContext = createContext<Ctx | null>(null);

export function useApp(): Ctx {
  const c = useContext(AppContext);
  if (!c) throw new Error("useApp outside AppProvider");
  return c;
}

const DROP_TIMEOUT_MS = 10_000;
const FALLBACK_MSG =
  "Não foi possível receber os arquivos arrastados. Use os botões \"Adicionar arquivos\" ou \"Adicionar pasta\".";

function hasFiles(e: DragEvent): boolean {
  return !!e.dataTransfer && Array.from(e.dataTransfer.types).includes("Files");
}

let toastSeq = 0;
let logSeq = 0;

export function AppProvider({ children }: { children: ReactNode }) {
  const [phase, setPhase] = useState<Ctx["phase"]>("loading");
  const [fatal, setFatal] = useState<IpcError | null>(null);
  const [info, setInfo] = useState<AppInfo>({ version: "", devMode: false, native: isNative() });
  const [capabilities, setCapabilities] = useState<Capabilities | null>(null);
  const [settings, setSettings] = useState<Settings | null>(null);
  const [queue, dispatchQueue] = useReducer(queueReducer, initialQueue);
  const [options, setOptions] = useState<ConvertOptions>({});
  const [combinePdf, setCombinePdf] = useState(true);
  const [combinedName, setCombinedName] = useState("");
  const [dragging, setDragging] = useState(false);
  const [toasts, setToasts] = useState<Toast[]>([]);
  const [watchStatus, setWatchStatus] = useState<Record<string, WatchRuleStatus>>({});
  const [watchLog, setWatchLog] = useState<WatchLogEntry[]>([]);

  const queueRef = useRef(queue);
  queueRef.current = queue;
  const settingsRef = useRef(settings);
  settingsRef.current = settings;
  const optionsRef = useRef(options);
  optionsRef.current = options;
  const combineRef = useRef({ combinePdf, combinedName });
  combineRef.current = { combinePdf, combinedName };
  const externalCb = useRef<(() => void) | null>(null);
  const pendingDrops = useRef(new Map<string, ReturnType<typeof setTimeout>>());

  const dismissToast = useCallback((id: number) => setToasts((t) => t.filter((x) => x.id !== id)), []);
  const toast = useCallback((kind: ToastKind, text: string) => {
    const id = ++toastSeq;
    setToasts((t) => [...t.slice(-3), { id, kind, text }]);
    setTimeout(() => setToasts((t) => t.filter((x) => x.id !== id)), kind === "error" ? 9000 : 5500);
  }, []);

  const dispatch = useCallback((a: QueueAction) => dispatchQueue(a), []);

  const addFiles = useCallback((files: FileInfo[], skipped: SkippedPath[] = []) => {
    if (files.length) dispatchQueue({ type: "files.add", files });
    if (skipped.length) {
      const first = skipped[0];
      toast("warn", `${skipped.length} item(ns) ignorado(s). ${baseName(first.path)}: ${errorText({ code: first.reason, message: "" })}`);
    }
    if (!files.length && !skipped.length) toast("info", "Nenhum arquivo suportado encontrado.");
  }, [toast]);

  const pick = useCallback(async (mode: "files" | "folder") => {
    try {
      const r = await invoke("files.pick", { mode, recursive: true });
      if (r.files.length || r.skipped.length) addFiles(r.files, r.skipped);
    } catch (e) {
      toast("error", errorText(toIpcError(e)));
    }
  }, [addFiles, toast]);

  // ----- startup + events -----
  useEffect(() => {
    let disposed = false;
    const offs: (() => void)[] = [];

    // Coalesce high-rate job.update events into one render per ~50 ms.
    let buffer: QueueAction[] = [];
    let flushTimer: ReturnType<typeof setTimeout> | null = null;
    const enqueue = (a: QueueAction) => {
      buffer.push(a);
      flushTimer ??= setTimeout(() => {
        flushTimer = null;
        const actions = buffer;
        buffer = [];
        dispatchQueue(actions.length === 1 ? actions[0] : { type: "multi", actions });
      }, 50);
    };

    const refreshWatch = async () => {
      try {
        const r = await invoke("watch.status", {});
        if (!disposed) setWatchStatus(Object.fromEntries(r.rules.map((s) => [s.id, s])));
      } catch { /* non-fatal */ }
    };
    let watchTimer: ReturnType<typeof setTimeout> | null = null;

    (async () => {
      await initIpc(); // installs __conversor_emit before the first app.ready
      if (disposed) return;

      offs.push(on("job.update", (u) => enqueue({ type: "job.update", update: u })));
      offs.push(on("batch.done", (s) => enqueue({ type: "batch.done", summary: s })));
      offs.push(on("settings.changed", (s) => setSettings(s)));
      offs.push(on("files.received", (ev) => {
        if (ev.dropId) {
          const t = pendingDrops.current.get(ev.dropId);
          if (t) { clearTimeout(t); pendingDrops.current.delete(ev.dropId); }
        }
        if (ev.error || ev.files.length === 0) {
          toast("warn", ev.error ? `${errorText(ev.error)} ${FALLBACK_MSG}` : FALLBACK_MSG);
          if (ev.skipped.length) addFiles([], ev.skipped);
          return;
        }
        addFiles(ev.files, ev.skipped);
        if (ev.source !== "drop") {
          toast("info", `${ev.files.length} arquivo(s) recebido(s) pelo Explorer.`);
          externalCb.current?.();
        }
      }));
      offs.push(on("watch.event", (ev) => {
        setWatchLog((l) => [{ id: ++logSeq, at: Date.now(), ...ev }, ...l].slice(0, 100));
        if (ev.kind !== "detected") {
          watchTimer ??= setTimeout(() => { watchTimer = null; void refreshWatch(); }, 300);
        }
      }));

      try {
        const r = await invoke("app.ready", { protocol: PROTOCOL_VERSION });
        if (disposed) return;
        setInfo({ version: r.version, devMode: r.devMode, native: isNative() });
        setCapabilities(r.capabilities);
        setSettings(r.settings);
        setOptions(structuredClone(r.settings.defaults) as ConvertOptions);
        if (r.pendingFiles.length) dispatchQueue({ type: "files.add", files: r.pendingFiles });
        if (r.activeJobs.length) dispatchQueue({ type: "jobs.restore", jobs: r.activeJobs });
        setPhase("ready");
        void refreshWatch();
      } catch (e) {
        if (disposed) return;
        setFatal(toIpcError(e));
        setPhase("fatal");
      }
    })();

    return () => {
      disposed = true;
      offs.forEach((o) => o());
      if (flushTimer) clearTimeout(flushTimer);
      if (watchTimer) clearTimeout(watchTimer);
    };
  }, [addFiles, toast]);

  // ----- drag & drop (contract section 5) -----
  useEffect(() => {
    let depth = 0;
    const onDragEnter = (e: DragEvent) => {
      if (!hasFiles(e)) return;
      e.preventDefault();
      depth++;
      setDragging(true);
    };
    const onDragOver = (e: DragEvent) => {
      e.preventDefault(); // required so WebView2 does not navigate to the file
      if (e.dataTransfer) e.dataTransfer.dropEffect = hasFiles(e) ? "copy" : "none";
    };
    const onDragLeave = (e: DragEvent) => {
      if (!hasFiles(e)) return;
      depth = Math.max(0, depth - 1);
      if (depth === 0) setDragging(false);
    };
    const onDrop = (e: DragEvent) => {
      e.preventDefault();
      depth = 0;
      setDragging(false);
      const dt = e.dataTransfer;
      if (!dt || dt.files.length === 0) return;
      if (isNative()) {
        if (!canPostDrop()) { toast("warn", FALLBACK_MSG); return; }
        const dropId = postDrop(dt.files, true);
        if (!dropId) { toast("warn", FALLBACK_MSG); return; }
        pendingDrops.current.set(dropId, setTimeout(() => {
          pendingDrops.current.delete(dropId);
          toast("warn", FALLBACK_MSG);
        }, DROP_TIMEOUT_MS));
      } else {
        // Browser (mock) mode: browsers hide real paths, so fabricate C:\mock\<name>.
        const paths = Array.from(dt.files).map((f) => `C:\\mock\\${f.name}`);
        invoke("files.inspect", { paths, recursive: true })
          .then((r) => addFiles(r.files, r.skipped))
          .catch((err) => toast("error", errorText(toIpcError(err))));
      }
    };
    window.addEventListener("dragenter", onDragEnter);
    window.addEventListener("dragover", onDragOver);
    window.addEventListener("dragleave", onDragLeave);
    window.addEventListener("drop", onDrop);
    const drops = pendingDrops.current;
    return () => {
      window.removeEventListener("dragenter", onDragEnter);
      window.removeEventListener("dragover", onDragOver);
      window.removeEventListener("dragleave", onDragLeave);
      window.removeEventListener("drop", onDrop);
      drops.forEach(clearTimeout);
      drops.clear();
    };
  }, [addFiles, toast]);

  // ----- actions -----
  const convert = useCallback(async () => {
    const q = queueRef.current;
    const s = settingsRef.current;
    if (!s) return;
    const output: OutputSpec = s.output;
    if (output.mode === "folder" && !output.folder) {
      toast("warn", "Escolha a pasta de saída antes de converter.");
      return;
    }
    const built = buildJobSpecs(q.items, {
      options: optionsRef.current,
      combinePdf: combineRef.current.combinePdf,
      combinedName: combineRef.current.combinedName,
      skip: (it) => {
        const j = jobFor(q, it);
        // Skip rows already running and rows already converted to the same target.
        return isActive(j) || (j?.state === "done" && j.target === it.target);
      },
    });
    if (built.missingTarget.length) {
      toast("warn", `${built.missingTarget.length} arquivo(s) sem formato de destino foram ignorados.`);
    }
    if (!built.specs.length) {
      if (!built.missingTarget.length) toast("info", "Nada para converter: adicione arquivos ou altere o formato de destino.");
      return;
    }
    try {
      const r = await invoke("convert.start", { jobs: built.specs, output });
      dispatchQueue({
        type: "batch.started", batchId: r.batchId, jobIds: r.jobIds, inputs: built.specs.map((sp) => sp.inputs),
      });
    } catch (e) {
      const err = toIpcError(e);
      // jobIndex indexes the JobSpec list, so map it back to the rows of that spec.
      const ji = err.details?.jobIndex;
      const row = typeof ji === "number" ? built.groups[ji]?.[0] : undefined;
      toast("error", row ? `${row.info.name}: ${errorText(err)}` : errorText(err));
    }
  }, [toast]);

  const cancel = useCallback(async () => {
    const ids = activeBatchIds(queueRef.current);
    try {
      for (const batchId of ids) await invoke("convert.cancel", { batchId });
    } catch (e) {
      toast("error", errorText(toIpcError(e)));
    }
  }, [toast]);

  const saveChain = useRef<Promise<unknown>>(Promise.resolve());
  // `mutate` runs asynchronously (saves are serialised), so callers must capture event values
  // (e.g. `e.target.value`) before calling, never read them inside `mutate`.
  const updateSettings = useCallback((mutate: (s: Settings) => void): Promise<Settings | null> => {
    const run = async (): Promise<Settings | null> => {
      const cur = settingsRef.current;
      if (!cur) return null;
      const next = structuredClone(cur);
      mutate(next);
      try {
        const saved = await invoke("settings.set", { settings: next });
        settingsRef.current = saved;
        setSettings(saved);
        return saved;
      } catch (e) {
        toast("error", `Não foi possível salvar as configurações. ${errorText(toIpcError(e))}`);
        return null;
      }
    };
    const p = saveChain.current.then(run, run);
    saveChain.current = p;
    return p;
  }, [toast]);

  const refreshCapabilities = useCallback(async () => {
    try {
      setCapabilities(await invoke("app.getCapabilities", {}));
    } catch (e) {
      toast("error", errorText(toIpcError(e)));
    }
  }, [toast]);

  const setContextMenu = useCallback(async (enabled: boolean) => {
    try {
      const r = await invoke("shell.contextMenu.set", { enabled });
      setCapabilities((c) => (c ? { ...c, contextMenu: { registered: r.registered } } : c));
      if (r.registered !== enabled) toast("warn", "O Windows não confirmou a alteração do menu de contexto.");
      else toast("success", enabled ? "Item adicionado ao menu do Explorer." : "Item removido do menu do Explorer.");
    } catch (e) {
      toast("error", errorText(toIpcError(e)));
    }
  }, [toast]);

  const refreshWatchStatus = useCallback(async () => {
    try {
      const r = await invoke("watch.status", {});
      setWatchStatus(Object.fromEntries(r.rules.map((s) => [s.id, s])));
    } catch { /* ignore */ }
  }, []);

  const onExternalFiles = useCallback((cb: () => void) => { externalCb.current = cb; }, []);

  const value = useMemo<Ctx>(() => ({
    phase, fatal, info, capabilities, settings, queue, options, setOptions, combinePdf, setCombinePdf,
    combinedName, setCombinedName, dragging, toasts, toast, dismissToast, watchStatus, watchLog, dispatch,
    addFiles, pick, convert, cancel, updateSettings, refreshCapabilities, setContextMenu, refreshWatchStatus,
    onExternalFiles,
  }), [phase, fatal, info, capabilities, settings, queue, options, combinePdf, combinedName, dragging, toasts,
    toast, dismissToast, watchStatus, watchLog, dispatch, addFiles, pick, convert, cancel, updateSettings,
    refreshCapabilities, setContextMenu, refreshWatchStatus, onExternalFiles]);

  return <AppContext.Provider value={value}>{children}</AppContext.Provider>;
}

export { isIpcError };
export type { TargetFormat };
