import { useCallback, useEffect, useMemo, useReducer, useRef, useState, type ReactNode } from "react";
import type { FileInfo, PdfInfo } from "@/ipc/contract";
import { invoke, toIpcError } from "@/ipc/client";
import { Button, Panel } from "@/components/form";
import { errorText } from "@/lib/labels";
import { cn } from "@/lib/utils";
import { CSS_PX_PER_PT } from "@/pdf/geometry";
import { OutputSection, PdfPicker, RunStatus, Thumb, usePdfInfo, usePdfRun } from "@/pdf/common";
import { clearRenderCache } from "@/pdf/render";
import { useApp } from "@/state/AppProvider";
import { PageCanvas, type CanvasApi, type Tool } from "@/pdfedit/PageCanvas";
import type { Preview } from "@/pdfedit/ItemView";
import { emptyHist, histReducer, newId, toContractItems, translateItem, type EItem } from "@/pdfedit/model";
import type { ShapeKind } from "@/pdfedit/shapes";
import { applyStyle, DEFAULT_STYLE, kindOfItem, StylePanel, styleOfItem, type EStyle, type PanelKind } from "@/pdfedit/StylePanel";

const MIN_SCALE = 0.25;
const MAX_SCALE = 6;

export default function PdfEditor() {
  const { confirm, editorDirty } = useApp();
  const [file, setFile] = useState<FileInfo | null>(null);
  const { info, error, loading } = usePdfInfo(file?.path ?? null);
  const dirtyRef = useRef(false);
  dirtyRef.current = editorDirty;

  const open = useCallback(async (files: FileInfo[]) => {
    const f = files[0];
    if (!f) return;
    if (dirtyRef.current) {
      const ok = await confirm({
        title: "Descartar alterações?", message: "Há edições não salvas neste PDF. Abrir outro arquivo vai descartá-las.",
        confirmLabel: "Descartar e abrir", cancelLabel: "Continuar editando", danger: true,
      });
      if (!ok) return;
    }
    setFile(f);
  }, [confirm]);

  if (!file) {
    return (
      <Panel title="Editar PDF">
        <PdfPicker onFiles={(f) => void open(f)} title="Solte um PDF aqui para editar"
          hint="Adicione texto, imagens, desenho livre e formas. O original não é alterado: o resultado é salvo como um novo arquivo." />
      </Panel>
    );
  }
  if (!info) {
    return (
      <Panel title="Editar PDF">
        <p className={cn("text-sm", error ? "text-[#ff6188]" : "text-white/70")} role={error ? "alert" : "status"}>
          {loading ? "Abrindo o PDF…" : error ? errorText(error) : ""}
        </p>
        {error && <div className="mt-3"><PdfPicker compact title="Escolher outro PDF" onFiles={(f) => void open(f)} /></div>}
      </Panel>
    );
  }
  return <Session key={file.path} file={file} info={info} onOpen={(f) => void open(f)} />;
}

// ---------------------------------------------------------------------------------------------

const TOOL_DEFS: { id: Tool; label: string; icon: ReactNode }[] = [
  { id: "select", label: "Selecionar", icon: <path d="M5 3l14 7-6 2-2 6z" /> },
  { id: "text", label: "Texto", icon: <path d="M5 6V4h14v2M12 4v16M9 20h6" /> },
  { id: "ink", label: "Desenho livre", icon: <path d="M4 20c3-1 4-5 6-8s4 2 6-2 2-5 4-6M4 20l1-3" /> },
  { id: "shape", label: "Formas", icon: <><rect x="3" y="11" width="9" height="9" rx="1" /><circle cx="15.5" cy="8.5" r="5" /></> },
  { id: "erase", label: "Apagar", icon: <path d="M7 21h12M5 15l8-9 6 6-6 7H8zM9 11l6 6" /> },
];
const SHAPES: { id: ShapeKind; label: string }[] = [
  { id: "rect", label: "Retângulo" }, { id: "ellipse", label: "Elipse" }, { id: "line", label: "Linha" }, { id: "arrow", label: "Seta" },
];

function Icon({ children }: { children: ReactNode }) {
  return <svg viewBox="0 0 24 24" className="h-[18px] w-[18px]" fill="none" stroke="currentColor" strokeWidth="1.8" strokeLinecap="round" strokeLinejoin="round" aria-hidden>{children}</svg>;
}

function ToolBtn({ pressed, onClick, label, children, disabled }: { pressed?: boolean; onClick: () => void; label: string; children: ReactNode; disabled?: boolean }) {
  return (
    <button type="button" aria-pressed={pressed} disabled={disabled} onClick={onClick} title={label}
      className={cn("flex items-center gap-1.5 rounded-md border px-2.5 py-1.5 text-xs font-semibold transition-colors disabled:opacity-40",
        pressed ? "border-[#ffd866] bg-[#ffd866]/15 text-[#ffd866]" : "border-white/20 text-white/80 hover:bg-white/10")}>
      {children}
    </button>
  );
}

function useFillHeight() {
  const ref = useRef<HTMLDivElement>(null);
  const [h, setH] = useState(640);
  useEffect(() => {
    const calc = () => {
      const top = ref.current?.getBoundingClientRect().top ?? 0;
      setH(Math.max(520, window.innerHeight - top - 16));
    };
    calc();
    window.addEventListener("resize", calc);
    return () => window.removeEventListener("resize", calc);
  }, []);
  return [ref, h] as const;
}

function Session({ file, info, onOpen }: { file: FileInfo; info: PdfInfo; onOpen: (f: FileInfo[]) => void }) {
  const { setEditorDirty, toast, confirmReq } = useApp();
  const [hist, dispatch] = useReducer(histReducer, undefined, () => emptyHist([]));
  const [savedItems, setSavedItems] = useState<EItem[]>(hist.items);
  const [pageIdx, setPageIdx] = useState(0);
  const [tool, setTool] = useState<Tool>("select");
  const [shapeKind, setShapeKind] = useState<ShapeKind>("rect");
  const [shapeFree, setShapeFree] = useState(false);
  const [style, setStyle] = useState<EStyle>(DEFAULT_STYLE);
  const [selId, setSelId] = useState<string | null>(null);
  const [previews, setPreviews] = useState<Record<string, Preview>>({});
  const [fit, setFit] = useState(true);
  const [manual, setManual] = useState(CSS_PX_PER_PT);
  const [avail, setAvail] = useState(700);
  const [rootRef, height] = useFillHeight();
  const scroller = useRef<HTMLDivElement>(null);
  const run = usePdfRun();
  const items = hist.items;
  const itemsRef = useRef(items);
  itemsRef.current = items;

  const dirty = items !== savedItems;
  useEffect(() => { setEditorDirty(dirty); }, [dirty, setEditorDirty]);
  useEffect(() => () => setEditorDirty(false), [setEditorDirty]);
  useEffect(() => {
    if (!dirty) return;
    const h = (e: BeforeUnloadEvent) => { e.preventDefault(); };
    window.addEventListener("beforeunload", h);
    return () => window.removeEventListener("beforeunload", h);
  }, [dirty]);

  const page = info.pages[pageIdx];
  const fitScale = Math.max(MIN_SCALE, Math.min(MAX_SCALE, (avail - 48) / page.width));
  const scale = fit ? fitScale : manual;

  useEffect(() => {
    const el = scroller.current;
    if (!el) return;
    const ro = new ResizeObserver(() => setAvail(el.clientWidth));
    ro.observe(el);
    setAvail(el.clientWidth);
    return () => ro.disconnect();
  }, []);

  const commit = useCallback((next: EItem[], key?: string) => dispatch({ type: "commit", items: next, key, now: Date.now() }), []);
  const commit2 = useCallback((a: EItem[], b: EItem[]) => {
    dispatch({ type: "commit", items: a, now: Date.now() });
    dispatch({ type: "commit", items: b, now: Date.now() });
  }, []);
  const api = useMemo<CanvasApi>(() => ({ items, commit, commit2, select: setSelId }), [items, commit, commit2]);

  const selected = selId ? items.find((i) => i.id === selId) : undefined;
  useEffect(() => { if (selId && !selected) setSelId(null); }, [selId, selected]);

  // ---- zoom
  const zoomTo = useCallback((next: number, anchor?: { x: number; y: number }) => {
    const el = scroller.current;
    const clamped = Math.max(MIN_SCALE, Math.min(MAX_SCALE, next));
    const prev = fit ? fitScale : manual;
    if (el && anchor) {
      const r = el.getBoundingClientRect();
      const ax = anchor.x - r.left + el.scrollLeft, ay = anchor.y - r.top + el.scrollTop;
      const k = clamped / prev;
      requestAnimationFrame(() => { el.scrollLeft = ax * k - (anchor.x - r.left); el.scrollTop = ay * k - (anchor.y - r.top); });
    }
    setFit(false);
    setManual(clamped);
  }, [fit, fitScale, manual]);
  const zoomRef = useRef(zoomTo);
  zoomRef.current = zoomTo;
  const scaleRef = useRef(scale);
  scaleRef.current = scale;
  useEffect(() => {
    const el = scroller.current;
    if (!el) return;
    const onWheel = (e: WheelEvent) => {
      if (!e.ctrlKey) return;
      e.preventDefault();
      zoomRef.current(scaleRef.current * Math.exp(-e.deltaY * 0.0015), { x: e.clientX, y: e.clientY });
    };
    el.addEventListener("wheel", onWheel, { passive: false });
    return () => el.removeEventListener("wheel", onWheel);
  }, []);

  // ---- style panel
  const panelKind: PanelKind = selected ? kindOfItem(selected)
    : tool === "text" ? "text" : tool === "ink" ? "ink" : tool === "shape" ? (shapeKind === "line" || shapeKind === "arrow" ? "line" : "shape") : "none";
  const values = selected ? styleOfItem(selected, style) : style;
  const onStyle = (patch: Partial<EStyle>) => {
    setStyle((s) => ({ ...s, ...patch }));
    if (selected) {
      const key = `style:${selected.id}:${Object.keys(patch).join(",")}`;
      commit(items.map((i) => (i.id === selected.id ? applyStyle(i, patch) : i)), key);
    }
  };

  // ---- actions
  const changePage = (p: number) => {
    const n = Math.max(0, Math.min(info.pageCount - 1, p));
    if (n === pageIdx) return;
    setSelId(null);
    setPageIdx(n);
  };

  const addImage = async () => {
    try {
      const r = await invoke("files.pick", { mode: "files", filter: "images", multiple: false });
      const f = r.files[0];
      if (!f) { if (r.skipped.length) toast("warn", "Escolha um arquivo de imagem."); return; }
      const pv = await invoke("image.preview", { path: f.path, maxSize: 1024 });
      setPreviews((m) => ({ ...m, [f.path]: { dataUrl: pv.dataUrl, width: pv.width, height: pv.height } }));
      // 96 dpi pixels -> points, then fit into half the page keeping the aspect.
      let w = pv.width * 0.75, h = pv.height * 0.75;
      const k = Math.min(1, (page.width * 0.5) / w, (page.height * 0.5) / h);
      w *= k; h *= k;
      const it: EItem = { id: newId(), type: "image", page: pageIdx, x: (page.width - w) / 2, y: (page.height - h) / 2, width: w, height: h, path: f.path, opacity: 1 };
      commit([...itemsRef.current, it]);
      setSelId(it.id);
      setTool("select");
    } catch (e) {
      toast("error", errorText(toIpcError(e)));
    }
  };

  const duplicate = () => {
    if (!selected) return;
    const copy = { ...translateItem(selected, 14, 14), id: newId() } as EItem;
    commit([...items, copy]);
    setSelId(copy.id);
  };
  const removeSelected = () => { if (selected) { commit(items.filter((i) => i.id !== selected.id)); setSelId(null); } };

  // ---- keyboard
  const kb = useRef({ undo: () => {}, redo: () => {}, duplicate, removeSelected, nudge: (_dx: number, _dy: number) => {} });
  kb.current = {
    undo: () => dispatch({ type: "undo" }), redo: () => dispatch({ type: "redo" }), duplicate, removeSelected,
    nudge: (dx, dy) => { if (selected) commit(items.map((i) => (i.id === selected.id ? translateItem(i, dx, dy) : i)), `nudge:${selected.id}`); },
  };
  useEffect(() => {
    const onKey = (e: KeyboardEvent) => {
      const t = e.target as HTMLElement | null;
      if (t && (t.closest("input,textarea,select,[contenteditable]") || t.closest("[role=slider]"))) return;
      if (confirmReq) return;
      const ctrl = e.ctrlKey || e.metaKey;
      const k = e.key.toLowerCase();
      if (ctrl && k === "z") { e.preventDefault(); e.shiftKey ? kb.current.redo() : kb.current.undo(); }
      else if (ctrl && k === "y") { e.preventDefault(); kb.current.redo(); }
      else if (ctrl && k === "d") { e.preventDefault(); kb.current.duplicate(); }
      else if (ctrl && (e.key === "0")) { e.preventDefault(); setFit(true); }
      else if (ctrl && (e.key === "+" || e.key === "=")) { e.preventDefault(); zoomRef.current(scaleRef.current * 1.25); }
      else if (ctrl && e.key === "-") { e.preventDefault(); zoomRef.current(scaleRef.current / 1.25); }
      else if (!ctrl && (e.key === "Delete" || e.key === "Backspace")) { e.preventDefault(); kb.current.removeSelected(); }
      else if (!ctrl && e.key === "Escape") setSelId(null);
      else if (!ctrl && e.key.startsWith("Arrow") && !(t instanceof HTMLButtonElement)) {
        const step = e.shiftKey ? 10 : 1;
        const d = e.key === "ArrowLeft" ? [-step, 0] : e.key === "ArrowRight" ? [step, 0] : e.key === "ArrowUp" ? [0, -step] : [0, step];
        e.preventDefault();
        kb.current.nudge(d[0], d[1]);
      }
    };
    window.addEventListener("keydown", onKey);
    return () => window.removeEventListener("keydown", onKey);
  }, [confirmReq]);

  // ---- saving
  const exported = useMemo(() => toContractItems(items), [items]);
  const snapshot = useRef<EItem[] | null>(null);
  const save = async () => {
    if (!exported.length) return;
    snapshot.current = items;
    await run.run({ tool: "edit", input: info.path, items: exported });
  };
  const doneJob = run.job?.state === "done" ? run.job.jobId : null;
  useEffect(() => {
    if (doneJob && snapshot.current) {
      setSavedItems(snapshot.current);
      snapshot.current = null;
      clearRenderCache(info.path);
    }
  }, [doneJob, info.path]);
  const saveReason = !exported.length ? "Faça pelo menos uma alteração (texto, imagem, desenho ou forma)." : exported.length > 5000 ? "Há itens demais (máximo de 5.000)." : null;

  const countByPage = useMemo(() => {
    const m = new Map<number, number>();
    for (const i of items) m.set(i.page, (m.get(i.page) ?? 0) + 1);
    return m;
  }, [items]);

  return (
    <div ref={rootRef} className="grid min-h-0 gap-3" style={{ height, gridTemplateColumns: "128px minmax(0,1fr) 300px" }}>
      {/* thumbnails */}
      <nav aria-label="Páginas" className="min-h-0 overflow-y-auto rounded-xl border border-white/10 bg-black/70 p-2 backdrop-blur-md">
        <ul className="flex flex-col items-center gap-3">
          {info.pages.map((pg, i) => (
            <li key={i}>
              <button type="button" onClick={() => changePage(i)} aria-current={i === pageIdx ? "page" : undefined} aria-label={`Página ${i + 1}${countByPage.get(i) ? `, ${countByPage.get(i)} edições` : ""}`}
                className={cn("relative flex flex-col items-center gap-1 rounded-md p-1 transition-colors", i === pageIdx ? "bg-[#ffd866]/15" : "hover:bg-white/10")}>
                <Thumb path={info.path} page={i} pageInfo={pg} w={92} className={cn(i === pageIdx && "ring-2 ring-[#ffd866]")} />
                <span className={cn("text-[11px]", i === pageIdx ? "font-semibold text-[#ffd866]" : "text-white/65")}>{i + 1}</span>
                {countByPage.get(i) ? (
                  <span className="absolute right-0.5 top-0.5 min-w-4 rounded-full bg-[#ff6188] px-1 text-center text-[10px] font-bold leading-4 text-black" aria-hidden>{countByPage.get(i)}</span>
                ) : null}
              </button>
            </li>
          ))}
        </ul>
      </nav>

      {/* canvas column */}
      <div className="flex min-h-0 min-w-0 flex-col gap-2">
        <div className="flex flex-wrap items-center gap-2 rounded-xl border border-white/10 bg-black/70 p-2 backdrop-blur-md" role="toolbar" aria-label="Ferramentas de edição">
          {TOOL_DEFS.map((t) => (
            <ToolBtn key={t.id} pressed={tool === t.id} label={t.label} onClick={() => setTool(t.id)}><Icon>{t.icon}</Icon>{t.label}</ToolBtn>
          ))}
          <ToolBtn label="Imagem" onClick={() => void addImage()}><Icon><rect x="3" y="4" width="18" height="16" rx="2" /><circle cx="9" cy="10" r="2" /><path d="M21 17l-5-5-9 8" /></Icon>Imagem</ToolBtn>
          <span className="mx-1 h-6 w-px bg-white/15" aria-hidden />
          <ToolBtn label="Desfazer (Ctrl+Z)" disabled={!hist.past.length} onClick={() => dispatch({ type: "undo" })}><Icon><path d="M9 14L4 9l5-5M4 9h10a6 6 0 0 1 0 12h-3" /></Icon>Desfazer</ToolBtn>
          <ToolBtn label="Refazer (Ctrl+Y)" disabled={!hist.future.length} onClick={() => dispatch({ type: "redo" })}><Icon><path d="M15 14l5-5-5-5M20 9H10a6 6 0 0 0 0 12h3" /></Icon>Refazer</ToolBtn>
          <span className="mx-1 h-6 w-px bg-white/15" aria-hidden />
          <div className="flex items-center gap-1" role="group" aria-label="Zoom">
            <Button size="sm" variant="ghost" aria-label="Diminuir zoom" onClick={() => zoomTo(scale / 1.25)}>−</Button>
            <button type="button" className="w-14 rounded px-1 py-1 text-center text-xs tabular-nums text-white/80 hover:bg-white/10" title="Ajustar à largura (Ctrl+0)" onClick={() => setFit(true)}>
              {Math.round((scale / CSS_PX_PER_PT) * 100)}%
            </button>
            <Button size="sm" variant="ghost" aria-label="Aumentar zoom" onClick={() => zoomTo(scale * 1.25)}>+</Button>
            <Button size="sm" variant={fit ? "secondary" : "ghost"} aria-pressed={fit} onClick={() => setFit(true)}>Ajustar</Button>
          </div>
          <div className="ml-auto flex items-center gap-1" role="group" aria-label="Página">
            <Button size="sm" variant="ghost" aria-label="Página anterior" disabled={pageIdx === 0} onClick={() => changePage(pageIdx - 1)}>◀</Button>
            <span className="text-xs tabular-nums text-white/80">{pageIdx + 1} / {info.pageCount}</span>
            <Button size="sm" variant="ghost" aria-label="Próxima página" disabled={pageIdx >= info.pageCount - 1} onClick={() => changePage(pageIdx + 1)}>▶</Button>
          </div>
        </div>
        {tool === "shape" && (
          <div className="flex flex-wrap items-center gap-2 rounded-xl border border-white/10 bg-black/70 p-2 text-xs backdrop-blur-md" role="toolbar" aria-label="Formas">
            {SHAPES.map((s) => <ToolBtn key={s.id} pressed={shapeKind === s.id} label={s.label} onClick={() => setShapeKind(s.id)}>{s.label}</ToolBtn>)}
            <span className="mx-1 h-6 w-px bg-white/15" aria-hidden />
            <ToolBtn pressed={!shapeFree} label="Arrastar para desenhar" onClick={() => setShapeFree(false)}>Arrastar</ToolBtn>
            <ToolBtn pressed={shapeFree} label="À mão livre: segure parado no fim do traço para virar a forma perfeita" onClick={() => setShapeFree(true)}>À mão livre</ToolBtn>
            <span className="text-white/55">{shapeFree ? "Desenhe e segure parado ~0,6 s: o traço vira a forma perfeita." : "Shift: proporcional/45°. Alt: a partir do centro."}</span>
          </div>
        )}
        {tool === "ink" && (
          <p className="rounded-xl border border-white/10 bg-black/70 px-3 py-1.5 text-xs text-white/60 backdrop-blur-md">
            Dica: ao terminar o traço, segure o mouse parado por ~0,6 s e ele vira a forma perfeita (reta, círculo, retângulo…). Ainda segurando, mova para ajustar tamanho e giro.
          </p>
        )}
        <div ref={scroller} tabIndex={-1} aria-label="Página em edição"
          className="relative min-h-0 flex-1 overflow-auto rounded-xl border border-white/10 bg-black/55 outline-none backdrop-blur-md">
          <div className="flex min-h-full min-w-full w-max p-6">
            <div className="m-auto">
              <PageCanvas key={pageIdx} path={info.path} pageIdx={pageIdx} page={page} scale={scale} tool={tool} shapeKind={shapeKind} shapeFreehand={shapeFree}
                style={values} selId={selId} previews={previews} api={api} />
            </div>
          </div>
        </div>
      </div>

      {/* right column */}
      <div className="flex min-h-0 flex-col gap-3 overflow-y-auto pr-1">
        <StylePanel kind={panelKind} values={values} onChange={onStyle}
          title={selected ? "Item selecionado" : tool === "text" ? "Texto" : tool === "ink" ? "Desenho livre" : tool === "shape" ? "Formas" : "Estilo"} />
        {selected && (
          <div className="flex gap-2">
            <Button size="sm" className="flex-1" onClick={duplicate}>Duplicar</Button>
            <Button size="sm" variant="danger" className="flex-1" onClick={removeSelected}>Excluir</Button>
          </div>
        )}
        <Panel title="Salvar" className="!p-3">
          <p className="mb-2 truncate text-xs text-white/60" title={file.path}>{file.name}</p>
          <p className="mb-3 text-xs text-white/60">{exported.length ? `${exported.length} ${exported.length === 1 ? "edição" : "edições"} ${dirty ? (exported.length === 1 ? "não salva" : "não salvas") : (exported.length === 1 ? "salva" : "salvas")}.` : "Nenhuma edição ainda."}</p>
          <Button variant="primary" className="w-full" disabled={run.running || !!saveReason} onClick={() => void save()}>Salvar PDF</Button>
          {saveReason && <p className="mt-2 text-[11px] text-white/50">{saveReason}</p>}
          <div className="mt-3"><RunStatus run={run} doneText="PDF salvo!" /></div>
        </Panel>
        <OutputSection title="Onde salvar" />
        <PdfPicker compact title="Abrir outro PDF" onFiles={onOpen} />
      </div>
    </div>
  );
}
