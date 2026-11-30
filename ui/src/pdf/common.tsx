/** Pieces shared by the PDF tools and the editor: picker, info loading, thumbnails, sortable lists, output + run panels. */
import {
  useCallback, useEffect, useMemo, useRef, useState, type CSSProperties, type KeyboardEvent, type PointerEvent as RPointerEvent, type ReactNode,
} from "react";
import type { FileInfo, IpcError, JobUpdate, PdfInfo, PdfOperation, PdfPageInfo } from "@/ipc/contract";
import { invoke, toIpcError } from "@/ipc/client";
import { Button, Chip, Field, ProgressBar, Select, TextInput, Panel } from "@/components/form";
import { CONFLICT_LABELS, errorText, STAGE_LABELS, warningText } from "@/lib/labels";
import { baseName, formatBytes } from "@/lib/format";
import { cn } from "@/lib/utils";
import { useApp } from "@/state/AppProvider";
import { isFinalState } from "@/state/reducer";
import { parsePageRanges, type RangeParse } from "./range";
import { peekRender, requestRender, RENDER_CANCELLED, type RenderResult } from "./render";

// ------------------------------------------------------------------ info loading

export function usePdfInfo(path: string | null) {
  const [state, setState] = useState<{ info: PdfInfo | null; error: IpcError | null; loading: boolean }>({ info: null, error: null, loading: false });
  useEffect(() => {
    if (!path) { setState({ info: null, error: null, loading: false }); return; }
    let live = true;
    setState({ info: null, error: null, loading: true });
    invoke("pdf.info", { path }).then(
      (info) => { if (live) setState({ info, error: null, loading: false }); },
      (e) => { if (live) setState({ info: null, error: toIpcError(e), loading: false }); },
    );
    return () => { live = false; };
  }, [path]);
  return state;
}

/** One PDF chosen by the user plus its loaded info. */
export function useSinglePdf() {
  const [file, setFile] = useState<FileInfo | null>(null);
  const { info, error, loading } = usePdfInfo(file?.path ?? null);
  return { file, setFile, info, error, loading, clear: () => setFile(null) };
}
export type SinglePdf = ReturnType<typeof useSinglePdf>;

// ------------------------------------------------------------------ picker / drop zone

export function PdfPicker({ multiple = false, onFiles, title, hint, compact }: {
  multiple?: boolean; onFiles: (files: FileInfo[]) => void; title?: string; hint?: string; compact?: boolean;
}) {
  const { registerPdfDrop, toast } = useApp();
  const cb = useRef(onFiles);
  cb.current = onFiles;
  useEffect(() => registerPdfDrop((files) => cb.current(files.filter((f) => f.kind === "pdf"))), [registerPdfDrop]);
  const pick = async () => {
    try {
      const r = await invoke("files.pick", { mode: "files", filter: "pdf", purpose: "pdf", multiple });
      const pdfs = r.files.filter((f) => f.kind === "pdf");
      if (pdfs.length) cb.current(multiple ? pdfs : pdfs.slice(0, 1));
      else if (r.skipped.length) toast("warn", "Só arquivos PDF são aceitos aqui.");
    } catch (e) {
      toast("error", errorText(toIpcError(e)));
    }
  };
  if (compact) {
    return <Button onClick={() => void pick()}>{title ?? (multiple ? "Adicionar PDFs" : "Escolher PDF")}</Button>;
  }
  return (
    <div className="flex flex-col items-center gap-3 rounded-lg border-2 border-dashed border-white/25 px-4 py-8 text-center">
      <p className="text-lg font-semibold">{title ?? (multiple ? "Solte os PDFs aqui" : "Solte um PDF aqui")}</p>
      <p className="text-xs text-white/55">{hint ?? "Ou escolha o arquivo no botão abaixo. Tudo acontece neste computador."}</p>
      <Button variant="primary" onClick={() => void pick()}>{multiple ? "Escolher PDFs" : "Escolher PDF"}</Button>
    </div>
  );
}

/** File name + page count line with a "change" button, or the picker when nothing is chosen. */
export function SinglePdfInput({ pdf, hint }: { pdf: SinglePdf; hint?: string }) {
  const { file, info, error, loading, setFile } = pdf;
  if (!file) {
    return <Panel><PdfPicker onFiles={(f) => setFile(f[0] ?? null)} hint={hint} /></Panel>;
  }
  return (
    <Panel>
      <div className="flex flex-wrap items-center gap-3">
        <div className="min-w-0 flex-1">
          <p className="truncate text-sm font-semibold" title={file.path}>{file.name}</p>
          <p className="text-xs text-white/60" role="status">
            {loading ? "Lendo o PDF…" : error ? <span className="text-[#ff6188]">{errorText(error)}</span>
              : info ? `${info.pageCount.toLocaleString("pt-BR")} página${info.pageCount === 1 ? "" : "s"} · ${formatBytes(info.size)}` : ""}
          </p>
        </div>
        <PdfPicker compact title="Trocar PDF" onFiles={(f) => setFile(f[0] ?? null)} />
      </div>
    </Panel>
  );
}

// ------------------------------------------------------------------ range input

export function RangeInput({ value, onChange, pageCount, label = "Páginas", hint, onParsed, id }: {
  value: string; onChange: (v: string) => void; pageCount: number; label?: string; hint?: string;
  onParsed?: (r: RangeParse) => void; id?: string;
}) {
  const parsed = useMemo(() => parsePageRanges(value, pageCount), [value, pageCount]);
  const cb = useRef(onParsed);
  cb.current = onParsed;
  useEffect(() => { cb.current?.(parsed); }, [parsed]);
  const err = value.trim() && !parsed.ok ? parsed.error : null;
  return (
    <Field label={label} hint={err ? undefined : hint ?? "Exemplo: 1-3, 5, 8-10"}>
      {(fid) => (
        <>
          <TextInput id={id ?? fid} value={value} onChange={(e) => onChange(e.target.value)} placeholder="1-3, 5, 8-10"
            aria-invalid={!!err} aria-describedby={err ? `${fid}-err` : undefined} className={cn(err && "border-[#ff6188]")} />
          {err && <p id={`${fid}-err`} className="text-[11px] text-[#ff6188]" role="alert">{err}</p>}
        </>
      )}
    </Field>
  );
}

// ------------------------------------------------------------------ thumbnails

const FALLBACK_PAGE: Pick<PdfPageInfo, "width" | "height"> = { width: 595, height: 842 };

/** Lazy page thumbnail. `rotate` is an extra clockwise turn (0/90/180/270) applied in CSS only. */
export function Thumb({ path, page, pageInfo, w = 160, rotate = 0, className, children }: {
  path: string; page: number; pageInfo?: Pick<PdfPageInfo, "width" | "height">; w?: number; rotate?: number;
  className?: string; children?: ReactNode;
}) {
  const pg = pageInfo ?? FALLBACK_PAGE;
  const aspect = pg.height / pg.width;
  const swap = (((rotate % 180) + 180) % 180) !== 0;
  const imgW = swap ? w / aspect : w;
  const imgH = swap ? w : w * aspect;
  const boxH = swap ? w / aspect : w * aspect;
  const dpr = typeof window === "undefined" ? 1 : window.devicePixelRatio || 1;
  const px = Math.round(imgW * dpr);
  const hostRef = useRef<HTMLDivElement>(null);
  const [visible, setVisible] = useState(false);
  const [res, setRes] = useState<RenderResult | undefined>(() => peekRender(path, page, px));
  const [failed, setFailed] = useState(false);

  useEffect(() => {
    const el = hostRef.current;
    if (!el) return;
    if (typeof IntersectionObserver === "undefined") { setVisible(true); return; }
    const io = new IntersectionObserver((entries) => setVisible(entries.some((e) => e.isIntersecting)), { rootMargin: "300px" });
    io.observe(el);
    return () => io.disconnect();
  }, []);

  useEffect(() => {
    setFailed(false);
    const hit = peekRender(path, page, px);
    if (hit) { setRes(hit); return; }
    setRes(undefined);
    if (!visible) return;
    const req = requestRender(path, page, px);
    let live = true;
    req.promise.then((r) => { if (live) setRes(r); }, (e) => { if (live && e !== RENDER_CANCELLED) setFailed(true); });
    return () => { live = false; req.cancel(); };
  }, [path, page, px, visible]);

  const imgStyle: CSSProperties = {
    width: imgW, height: imgH, left: "50%", top: "50%", transform: `translate(-50%,-50%) rotate(${rotate}deg)`,
  };
  return (
    <div ref={hostRef} className={cn("relative overflow-hidden rounded bg-white shadow-md shadow-black/50", className)} style={{ width: w, height: boxH }}>
      {res ? (
        <img src={res.dataUrl} alt={`Página ${page + 1}`} draggable={false} className="pointer-events-none absolute max-w-none select-none transition-transform duration-150" style={imgStyle} />
      ) : (
        <div className="absolute inset-0 flex items-center justify-center bg-white/90 text-xs text-black/40">
          {failed ? "Erro" : `${page + 1}`}
        </div>
      )}
      {children}
    </div>
  );
}

// ------------------------------------------------------------------ page grid with selection

/**
 * Thumbnail grid with multi-selection: click toggles, Shift+click selects a range, arrows move focus,
 * Space/Enter toggle, Shift+arrows extend the selection.
 */
export function PageGrid({ info, selected, onChange, rotations, overlay, caption, thumbWidth = 140, label }: {
  info: PdfInfo; selected: ReadonlySet<number>; onChange: (next: Set<number>) => void; rotations?: (i: number) => number;
  overlay?: (i: number, selected: boolean) => ReactNode; caption?: (i: number) => ReactNode; thumbWidth?: number; label: string;
}) {
  const [focus, setFocus] = useState(0);
  const anchor = useRef(0);
  const host = useRef<HTMLDivElement>(null);

  const rangeSelect = (from: number, to: number, on: boolean) => {
    const next = new Set(selected);
    for (let i = Math.min(from, to); i <= Math.max(from, to); i++) on ? next.add(i) : next.delete(i);
    onChange(next);
  };
  const click = (i: number, shift: boolean) => {
    setFocus(i);
    if (shift) rangeSelect(anchor.current, i, true);
    else {
      const next = new Set(selected);
      if (next.has(i)) next.delete(i); else next.add(i);
      anchor.current = i;
      onChange(next);
    }
  };
  const columns = () => {
    const kids = host.current?.children;
    if (!kids?.length) return 1;
    const top = (kids[0] as HTMLElement).offsetTop;
    let n = 0;
    while (n < kids.length && (kids[n] as HTMLElement).offsetTop === top) n++;
    return Math.max(1, n);
  };
  const moveFocus = (to: number) => {
    const t = Math.max(0, Math.min(info.pageCount - 1, to));
    setFocus(t);
    (host.current?.children[t] as HTMLElement | undefined)?.focus();
    return t;
  };
  const onKey = (e: KeyboardEvent, i: number) => {
    let t: number | null = null;
    if (e.key === "ArrowRight") t = i + 1;
    else if (e.key === "ArrowLeft") t = i - 1;
    else if (e.key === "ArrowDown") t = i + columns();
    else if (e.key === "ArrowUp") t = i - columns();
    else if (e.key === "Home") t = 0;
    else if (e.key === "End") t = info.pageCount - 1;
    else if (e.key === " " || e.key === "Enter") { e.preventDefault(); click(i, e.shiftKey); return; }
    else if (e.key.toLowerCase() === "a" && (e.ctrlKey || e.metaKey)) { e.preventDefault(); onChange(new Set(info.pages.map((_, k) => k))); return; }
    if (t === null) return;
    e.preventDefault();
    const dest = moveFocus(t);
    if (e.shiftKey) rangeSelect(anchor.current, dest, true);
    else anchor.current = dest;
  };

  return (
    <div ref={host} role="listbox" aria-multiselectable aria-label={label} className="grid justify-center gap-4"
      style={{ gridTemplateColumns: `repeat(auto-fill, minmax(${thumbWidth}px, ${thumbWidth}px))` }}>
      {info.pages.map((pg, i) => {
        const sel = selected.has(i);
        return (
          <div key={i} role="option" aria-selected={sel} tabIndex={i === focus ? 0 : -1} aria-label={`Página ${i + 1}`}
            onClick={(e) => click(i, e.shiftKey)} onKeyDown={(e) => onKey(e, i)} onFocus={() => setFocus(i)}
            className="flex cursor-pointer flex-col items-center gap-1 rounded-lg p-1.5 outline-offset-2 hover:bg-white/5">
            <Thumb path={info.path} page={i} pageInfo={pg} w={thumbWidth} rotate={rotations?.(i) ?? 0}
              className={cn(sel && "ring-2 ring-[#ff6188]")}>
              {overlay?.(i, sel)}
            </Thumb>
            <span className={cn("text-xs", sel ? "font-semibold text-[#ffd866]" : "text-white/65")}>{caption ? caption(i) : i + 1}</span>
          </div>
        );
      })}
    </div>
  );
}

// ------------------------------------------------------------------ sortable (pointer based)

export type DropMark = "before" | "after" | null;

/**
 * Drag-to-reorder with pointer events. Spread `itemProps(i)` on every item inside `containerRef`.
 * Interactive children (buttons, inputs) must carry `data-nodrag`.
 */
export function useSortable({ count, onMove, horizontal }: { count: number; onMove: (from: number, to: number) => void; horizontal: boolean }) {
  const containerRef = useRef<HTMLElement | null>(null);
  const [drag, setDrag] = useState<{ from: number; drop: number } | null>(null);
  const st = useRef<{ from: number; id: number; x: number; y: number; active: boolean; drop: number; last: { x: number; y: number }; timer: ReturnType<typeof setInterval> | null } | null>(null);
  const moveRef = useRef(onMove);
  moveRef.current = onMove;

  const dropIndexAt = (x: number, y: number): number => {
    const kids = Array.from(containerRef.current?.querySelectorAll<HTMLElement>(":scope > [data-sortable]") ?? []);
    let best = -1, bd = Infinity, before = true;
    kids.forEach((el, k) => {
      const r = el.getBoundingClientRect();
      const cx = r.left + r.width / 2, cy = r.top + r.height / 2;
      const inside = x >= r.left && x <= r.right && y >= r.top && y <= r.bottom;
      const d = inside ? -1 : Math.hypot(cx - x, cy - y);
      if (d < bd) { bd = d; best = k; before = horizontal ? x < cx : y < cy; }
    });
    if (best < 0) return count;
    return best + (before ? 0 : 1);
  };

  const finish = (commit: boolean) => {
    const s = st.current;
    if (!s) return;
    if (s.timer) clearInterval(s.timer);
    st.current = null;
    setDrag(null);
    if (commit && s.active) {
      const to = s.drop > s.from ? s.drop - 1 : s.drop;
      if (to !== s.from) moveRef.current(s.from, to);
    }
  };

  const itemProps = (i: number) => ({
    "data-sortable": i,
    onPointerDown: (e: RPointerEvent<HTMLElement>) => {
      if (e.button !== 0 || (e.target as HTMLElement).closest("[data-nodrag],button,input,select,textarea,a")) return;
      try { e.currentTarget.setPointerCapture(e.pointerId); } catch { /* synthetic pointer */ }
      st.current = { from: i, id: e.pointerId, x: e.clientX, y: e.clientY, active: false, drop: i, last: { x: e.clientX, y: e.clientY }, timer: null };
    },
    onPointerMove: (e: RPointerEvent<HTMLElement>) => {
      const s = st.current;
      if (!s || e.pointerId !== s.id) return;
      s.last = { x: e.clientX, y: e.clientY };
      if (!s.active) {
        if (Math.hypot(e.clientX - s.x, e.clientY - s.y) < 5) return;
        s.active = true;
        // Auto-scroll the nearest scrollable ancestor while the pointer is near its edge.
        let sc: HTMLElement | null = containerRef.current;
        while (sc && !/(auto|scroll)/.test(getComputedStyle(sc).overflowY)) sc = sc.parentElement;
        s.timer = setInterval(() => {
          if (!sc) return;
          const r = sc.getBoundingClientRect();
          const y = s.last.y;
          if (y < r.top + 50) sc.scrollTop -= 14; else if (y > r.bottom - 50) sc.scrollTop += 14;
        }, 16);
      }
      s.drop = dropIndexAt(e.clientX, e.clientY);
      setDrag({ from: s.from, drop: s.drop });
    },
    onPointerUp: (e: RPointerEvent<HTMLElement>) => {
      if (st.current && e.pointerId === st.current.id) finish(true);
    },
    onPointerCancel: () => finish(false),
    onLostPointerCapture: () => finish(false),
  });

  const mark = (i: number): DropMark => {
    if (!drag || drag.drop === drag.from || drag.drop === drag.from + 1) return null;
    if (drag.drop === i) return "before";
    if (drag.drop === count && i === count - 1) return "after";
    return null;
  };
  useEffect(() => () => { if (st.current?.timer) clearInterval(st.current.timer); }, []);
  return { containerRef, dragFrom: drag?.from ?? null, itemProps, mark };
}

/** Tailwind classes for the insertion marker next to an item. */
export function markClass(m: DropMark, horizontal: boolean): string {
  if (!m) return "";
  if (horizontal) return m === "before" ? "shadow-[-5px_0_0_0_#ffd866]" : "shadow-[5px_0_0_0_#ffd866]";
  return m === "before" ? "shadow-[0_-4px_0_0_#ffd866]" : "shadow-[0_4px_0_0_#ffd866]";
}

// ------------------------------------------------------------------ output section

export function OutputSection({ title = "Saída" }: { title?: string }) {
  const { settings, updateSettings, toast } = useApp();
  const output = settings?.output;
  if (!output) return null;
  // Same behaviour as the converter: picking a folder switches to "folder" mode; cancelling keeps the previous mode.
  const pickOutput = async () => {
    try {
      const r = await invoke("output.pickFolder", { initial: output.folder ?? null });
      if (r.path) {
        const folder = r.path;
        await updateSettings((s) => { s.output = { ...s.output, mode: "folder", folder }; });
      }
    } catch (e) {
      toast("error", errorText(toIpcError(e)));
    }
  };
  return (
    <Panel title={title}>
      <div className="flex flex-wrap items-end gap-4">
        <Field label="Salvar em">
          {(id) => (
            <Select id={id} value={output.mode} onChange={(e) => {
              const mode = e.target.value as "same_folder" | "folder";
              if (mode === "folder") void pickOutput();
              else void updateSettings((s) => { s.output = { ...s.output, mode }; });
            }}>
              <option value="same_folder">Na mesma pasta do original</option>
              <option value="folder">Em outra pasta</option>
            </Select>
          )}
        </Field>
        {output.mode === "folder" && (
          <div className="flex min-w-64 flex-1 items-end gap-2">
            <Field label="Pasta de saída" className="flex-1">
              {(id) => <TextInput id={id} readOnly value={output.folder ?? ""} placeholder="Nenhuma pasta escolhida" />}
            </Field>
            <Button onClick={() => void pickOutput()}>Escolher pasta</Button>
          </div>
        )}
        <Field label="Se o arquivo já existir">
          {(id) => (
            <Select id={id} value={output.conflict} onChange={(e) => {
              // Read the value now: the mutator runs later, after React has reset the controlled select.
              const conflict = e.target.value as typeof output.conflict;
              void updateSettings((s) => { s.output = { ...s.output, conflict }; });
            }}>
              {(Object.keys(CONFLICT_LABELS) as (keyof typeof CONFLICT_LABELS)[]).map((k) => <option key={k} value={k}>{CONFLICT_LABELS[k]}</option>)}
            </Select>
          )}
        </Field>
      </div>
    </Panel>
  );
}

// ------------------------------------------------------------------ running a PDF job

export function usePdfRun() {
  const { pdfJobs, settings, toast } = useApp();
  const [jobId, setJobId] = useState<string | null>(null);
  const [starting, setStarting] = useState(false);
  const [startError, setStartError] = useState<IpcError | null>(null);
  const job: JobUpdate | undefined = jobId ? pdfJobs[jobId] : undefined;
  const running = starting || (!!jobId && (!job || !isFinalState(job.state)));

  const run = useCallback(async (op: PdfOperation): Promise<boolean> => {
    const output = settings?.output;
    if (!output) return false;
    if (output.mode === "folder" && !output.folder) {
      toast("warn", "Escolha a pasta de saída antes de continuar.");
      return false;
    }
    setStartError(null);
    setJobId(null);
    setStarting(true);
    try {
      const r = await invoke("pdf.run", { op, output });
      setJobId(r.jobId);
      return true;
    } catch (e) {
      setStartError(toIpcError(e));
      return false;
    } finally {
      setStarting(false);
    }
  }, [settings, toast]);

  const cancel = useCallback(async () => {
    if (!jobId) return;
    try { await invoke("convert.cancel", { jobId }); } catch (e) { toast("error", errorText(toIpcError(e))); }
  }, [jobId, toast]);

  const reset = useCallback(() => { setJobId(null); setStartError(null); }, []);
  return { run, cancel, reset, job, running, startError, jobId };
}
export type PdfRun = ReturnType<typeof usePdfRun>;

export function useShellActions() {
  const { toast } = useApp();
  return {
    open: (path: string) => { invoke("shell.open", { path }).catch((e) => toast("error", errorText(toIpcError(e)))); },
    reveal: (path: string) => { invoke("shell.reveal", { path }).catch((e) => toast("error", errorText(toIpcError(e)))); },
  };
}

/** Progress while running, then the result (open / reveal / list of files), warnings or the error. */
export function RunStatus({ run, doneText }: { run: PdfRun; doneText?: string }) {
  const { job, running, startError, cancel } = run;
  const { open, reveal } = useShellActions();
  if (startError) {
    return <p role="alert" className="rounded-lg border border-[#ff6188]/60 bg-[#ff6188]/10 p-3 text-sm text-[#ff6188]">{errorText(startError)}</p>;
  }
  if (!run.jobId && !running) return null;
  if (running || !job || !isFinalState(job.state)) {
    return (
      <div className="flex flex-col gap-2 rounded-lg border border-white/15 bg-white/5 p-3" role="status" aria-live="polite">
        <div className="flex items-center justify-between gap-3 text-sm">
          <span>{job?.state === "queued" || !job ? "Na fila…" : `${STAGE_LABELS[job.stage] ?? "Processando"}…`}</span>
          <div className="flex items-center gap-3">
            <span className="tabular-nums text-white/70">{job?.progress != null ? `${Math.round(job.progress * 100)}%` : ""}</span>
            <Button size="sm" variant="danger" onClick={() => void cancel()}>Cancelar</Button>
          </div>
        </div>
        <ProgressBar value={job?.progress ?? null} label="Progresso" />
      </div>
    );
  }
  if (job.state === "failed") {
    return (
      <div role="alert" className="rounded-lg border border-[#ff6188]/60 bg-[#ff6188]/10 p-3 text-sm">
        <p className="font-semibold text-[#ff6188]">Não foi possível concluir.</p>
        <p className="text-white/80">{errorText(job.error)}</p>
      </div>
    );
  }
  if (job.state === "cancelled" || job.state === "skipped") {
    return <p role="status" className="rounded-lg border border-white/15 bg-white/5 p-3 text-sm text-white/80">{job.state === "cancelled" ? "Cancelado." : "Ignorado (o arquivo já existia)."}</p>;
  }
  const outs = job.outputs;
  return (
    <div role="status" className="flex flex-col gap-2 rounded-lg border border-emerald-400/50 bg-emerald-400/10 p-3 text-sm">
      <p className="font-semibold text-emerald-300">{doneText ?? (outs ? `Pronto: ${outs.length} arquivo(s) criado(s).` : "Pronto!")}</p>
      {job.output && !outs && <p className="break-all text-xs text-white/70">{job.output}</p>}
      {job.warnings?.length ? (
        <ul className="list-disc pl-5 text-xs text-[#ffd866]">{job.warnings.map((w) => <li key={w}>{warningText(w)}</li>)}</ul>
      ) : null}
      {job.output && (
        <div className="flex flex-wrap gap-2">
          {outs ? <Button size="sm" variant="primary" onClick={() => open(job.output!)}>Abrir pasta</Button> : (
            <>
              <Button size="sm" variant="primary" onClick={() => open(job.output!)}>Abrir</Button>
              <Button size="sm" onClick={() => reveal(job.output!)}>Mostrar na pasta</Button>
            </>
          )}
        </div>
      )}
      {outs && (
        <ul className="max-h-48 overflow-y-auto rounded border border-white/10 bg-black/40 text-xs">
          {outs.map((f) => (
            <li key={f} className="flex items-center justify-between gap-2 border-b border-white/5 px-2 py-1 last:border-0">
              <span className="truncate" title={f}>{baseName(f)}</span>
              <span className="flex shrink-0 gap-1">
                <button type="button" className="rounded px-1.5 py-0.5 text-[#ffd866] hover:bg-white/10" onClick={() => open(f)}>Abrir</button>
                <button type="button" className="rounded px-1.5 py-0.5 text-white/70 hover:bg-white/10" onClick={() => reveal(f)}>Mostrar</button>
              </span>
            </li>
          ))}
        </ul>
      )}
    </div>
  );
}

/** Sticky action bar: run button + short status line, with the run status below. */
export function RunBar({ run, label, onRun, disabledReason, doneText }: {
  run: PdfRun; label: string; onRun: () => void; disabledReason?: string | null; doneText?: string;
}) {
  return (
    <div className="sticky bottom-3 z-10 flex flex-col gap-3 rounded-xl border border-white/15 bg-black/85 p-3 backdrop-blur-md">
      <div className="flex flex-wrap items-center gap-3">
        <Button variant="primary" disabled={run.running || !!disabledReason} onClick={onRun}>{label}</Button>
        <p className="min-w-0 flex-1 text-xs text-white/60" aria-live="polite">{disabledReason ?? ""}</p>
      </div>
      <RunStatus run={run} doneText={doneText} />
    </div>
  );
}

export function PdfBadge({ children }: { children: ReactNode }) {
  return <Chip tone="info">{children}</Chip>;
}
