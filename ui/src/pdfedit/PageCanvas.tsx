/**
 * One page of the editor: rendered bitmap + SVG overlay in page points (viewBox = displayed page size),
 * with every tool's pointer interaction. Item coordinates map 1:1 to the IPC contract.
 */
import { useEffect, useMemo, useRef, useState, type PointerEvent as RPointerEvent } from "react";
import type { PdfPageInfo, PdfPoint } from "@/ipc/contract";
import { screenToPage, PREVIEW_FONT_FAMILY, LINE_HEIGHT } from "@/pdf/geometry";
import { peekRender, requestRender } from "@/pdf/render";
import { ItemView, type Preview } from "./ItemView";
import {
  boundsOf, handlePoint, handlesFor, layoutText, newId, resizeItem, rotationOf, translateItem,
  type EInk, type EItem, type EText, type HandleId,
} from "./model";
import { recognizeStroke, smoothStroke, transformRecognized, type Recognized } from "./recognize";
import { pathData, shapeFromDrag, shapeFromRecognized, type ShapeKind } from "./shapes";
import type { EStyle } from "./StylePanel";

export type Tool = "select" | "text" | "ink" | "shape" | "erase";
export const HOLD_MS = 600;
const HOLD_SLOP_PX = 3;

type Ix =
  | { k: "move"; id: string; orig: EItem; start: PdfPoint; moved: boolean }
  | { k: "resize"; id: string; orig: EItem; handle: HandleId }
  | { k: "shape"; start: PdfPoint; id: string }
  | { k: "erase"; ids: Set<string> }
  | {
      k: "ink"; pts: PdfPoint[]; d: string; anchor: { x: number; y: number }; timer: ReturnType<typeof setTimeout> | null;
      snap: { rec: Recognized; p0: PdfPoint; id: string } | null; freeShape: boolean;
    };

export interface CanvasApi {
  items: EItem[];                       // all pages
  commit: (next: EItem[], key?: string) => void;
  /** Commits two states in a row (two undo steps). */
  commit2: (first: EItem[], second: EItem[]) => void;
  select: (id: string | null) => void;
}

export function PageCanvas({
  path, pageIdx, page, scale, tool, shapeKind, shapeFreehand, style, selId, previews, api,
}: {
  path: string; pageIdx: number; page: PdfPageInfo; scale: number; tool: Tool; shapeKind: ShapeKind; shapeFreehand: boolean;
  style: EStyle; selId: string | null; previews: Record<string, Preview>; api: CanvasApi;
}) {
  const svgRef = useRef<SVGSVGElement>(null);
  const liveInk = useRef<SVGPathElement>(null);
  const ix = useRef<Ix | null>(null);
  const [draft, setDraft] = useState<EItem | null>(null);
  const [popId, setPopId] = useState<string | null>(null);
  const draftRef = useRef<EItem | null>(null);
  // Keep the live item in a ref too: pointerup must see the last pointermove even before React re-rendered.
  const put = (it: EItem | null) => { draftRef.current = it; setDraft(it); };
  const [erased, setErased] = useState<Set<string>>(new Set());
  const [editing, setEditing] = useState<{ item: EText; isNew: boolean } | null>(null);
  const editingRef = useRef(editing);
  editingRef.current = editing;
  const apiRef = useRef(api);
  apiRef.current = api;
  const styleRef = useRef(style);
  styleRef.current = style;
  const scaleRef = useRef(scale);
  scaleRef.current = scale;

  const pageItems = useMemo(() => api.items.filter((i) => i.page === pageIdx), [api.items, pageIdx]);

  const toPage = (cx: number, cy: number): PdfPoint => screenToPage(cx, cy, svgRef.current!.getBoundingClientRect(), page);

  // ------------------------------------------------------------ text editing
  const finishEdit = () => {
    const ed = editingRef.current;
    if (!ed) return;
    editingRef.current = null;
    setEditing(null);
    const a = apiRef.current;
    const empty = !ed.item.text.trim();
    if (ed.isNew) {
      if (empty) return;
      a.commit([...a.items, ed.item]);
      a.select(ed.item.id);
    } else if (empty) {
      a.commit(a.items.filter((i) => i.id !== ed.item.id));
      a.select(null);
    } else {
      a.commit(a.items.map((i) => (i.id === ed.item.id ? ed.item : i)));
    }
  };
  const startEdit = (item: EText, isNew: boolean) => {
    editingRef.current = { item, isNew };
    setEditing({ item, isNew });
    apiRef.current.select(isNew ? null : item.id);
  };

  // Leaving the tool or the page ends an edit in progress.
  useEffect(() => () => finishEdit(), []); // eslint-disable-line react-hooks/exhaustive-deps
  useEffect(() => { if (tool !== "text" && tool !== "select") finishEdit(); }, [tool]);

  // ------------------------------------------------------------ pointer handling
  const shapeStyle = (kind: ShapeKind) => ({
    strokeColor: styleRef.current.color, strokeWidth: styleRef.current.strokeWidth, opacity: styleRef.current.opacity,
    fillColor: styleRef.current.fill && (kind === "rect" || kind === "ellipse") ? styleRef.current.fillColor : null,
  });

  const trySnap = () => {
    const s = ix.current;
    if (!s || s.k !== "ink" || s.snap) return;
    const rec = recognizeStroke(s.pts, { minLength: 10 });
    if (!rec) return;
    const st = styleRef.current;
    const id = newId();
    s.snap = { rec, p0: s.pts[s.pts.length - 1], id };
    if (liveInk.current) liveInk.current.style.display = "none";
    setPopId(id);
    put(shapeFromRecognized(rec, { strokeColor: st.color, strokeWidth: st.strokeWidth, opacity: st.opacity }, pageIdx, id));
  };
  const armTimer = (s: Extract<Ix, { k: "ink" }>) => {
    if (s.timer) clearTimeout(s.timer);
    s.timer = setTimeout(trySnap, HOLD_MS);
  };

  const onPointerDown = (e: RPointerEvent<SVGSVGElement>) => {
    if (e.pointerType === "mouse" && e.button !== 0) return;
    const a = apiRef.current;
    if (editingRef.current) finishEdit();
    const p = toPage(e.clientX, e.clientY);
    const target = e.target as Element;
    const hitId = target.closest("[data-item]")?.getAttribute("data-item") ?? null;
    const handle = target.closest("[data-handle]")?.getAttribute("data-handle") as HandleId | null;
    const capture = () => { try { svgRef.current!.setPointerCapture(e.pointerId); } catch { /* synthetic pointer */ } e.preventDefault(); };

    if (tool === "select") {
      const sel = selId ? a.items.find((i) => i.id === selId) : undefined;
      if (handle && sel) {
        ix.current = { k: "resize", id: sel.id, orig: sel, handle };
        capture();
      } else if (hitId) {
        const it = a.items.find((i) => i.id === hitId);
        if (!it) return;
        a.select(hitId);
        ix.current = { k: "move", id: hitId, orig: it, start: p, moved: false };
        capture();
      } else a.select(null);
    } else if (tool === "text") {
      const hit = hitId ? a.items.find((i) => i.id === hitId) : undefined;
      if (hit?.type === "text") startEdit(hit, false);
      else {
        const st = styleRef.current;
        startEdit({ id: newId(), type: "text", page: pageIdx, x: p.x, y: p.y - st.size * LINE_HEIGHT * 0.5, text: "", align: st.align, font: st.font, bold: st.bold, italic: st.italic, size: st.size, color: st.color, opacity: st.opacity }, true);
      }
      e.preventDefault();
    } else if (tool === "erase") {
      const ids = new Set<string>();
      if (hitId) ids.add(hitId);
      ix.current = { k: "erase", ids };
      setErased(new Set(ids));
      capture();
    } else if (tool === "ink" || (tool === "shape" && shapeFreehand)) {
      const s: Extract<Ix, { k: "ink" }> = {
        k: "ink", pts: [p], d: `M${p.x} ${p.y}`, anchor: { x: e.clientX, y: e.clientY }, timer: null, snap: null, freeShape: tool === "shape",
      };
      ix.current = s;
      if (liveInk.current) { liveInk.current.style.display = ""; liveInk.current.setAttribute("d", s.d + `L${p.x} ${p.y}`); }
      armTimer(s);
      capture();
    } else if (tool === "shape") {
      ix.current = { k: "shape", start: p, id: newId() };
      capture();
    }
  };

  const onPointerMove = (e: RPointerEvent<SVGSVGElement>) => {
    const s = ix.current;
    if (!s) return;
    const mods = { shift: e.shiftKey, alt: e.altKey };
    if (s.k === "ink") {
      if (s.snap) {
        // QuickShape: while still holding, the pointer scales / rotates the snapped shape around its centre.
        const q = toPage(e.clientX, e.clientY);
        const rec = s.snap.rec;
        const c = centerOf(rec);
        const r0 = Math.hypot(s.snap.p0.x - c.x, s.snap.p0.y - c.y) || 1;
        const k = Math.max(0.05, Math.hypot(q.x - c.x, q.y - c.y) / r0);
        let deg = (Math.atan2(q.y - c.y, q.x - c.x) - Math.atan2(s.snap.p0.y - c.y, s.snap.p0.x - c.x)) * (180 / Math.PI);
        if (Math.abs(deg) < 2) deg = 0;
        const st = styleRef.current;
        put(shapeFromRecognized(transformRecognized(rec, k, deg), { strokeColor: st.color, strokeWidth: st.strokeWidth, opacity: st.opacity }, pageIdx, s.snap.id));
        return;
      }
      const evs = e.nativeEvent.getCoalescedEvents?.() ?? [];
      const list = evs.length ? evs : [e.nativeEvent];
      const minStep = 0.6 / scaleRef.current;
      for (const ev of list) {
        const q = toPage(ev.clientX, ev.clientY);
        const last = s.pts[s.pts.length - 1];
        if (Math.hypot(q.x - last.x, q.y - last.y) < minStep) continue;
        s.pts.push(q);
        s.d += `L${q.x} ${q.y}`;
      }
      liveInk.current?.setAttribute("d", s.d);
      // Hold detection: moving more than the slop restarts the countdown.
      if (Math.hypot(e.clientX - s.anchor.x, e.clientY - s.anchor.y) >= HOLD_SLOP_PX) {
        s.anchor = { x: e.clientX, y: e.clientY };
        armTimer(s);
      }
      return;
    }
    const p = toPage(e.clientX, e.clientY);
    if (s.k === "move") {
      const dx = p.x - s.start.x, dy = p.y - s.start.y;
      if (!s.moved && Math.hypot(dx, dy) * scaleRef.current < 3) return;
      s.moved = true;
      put(translateItem(s.orig, dx, dy));
    } else if (s.k === "resize") {
      put(resizeItem(s.orig, s.handle, p, e.shiftKey));
    } else if (s.k === "shape") {
      put(shapeFromDrag(shapeKind, s.start, p, mods, shapeStyle(shapeKind), pageIdx, s.id));
    } else if (s.k === "erase") {
      const el = document.elementFromPoint(e.clientX, e.clientY)?.closest("[data-item]");
      const id = el?.getAttribute("data-item");
      if (id && !s.ids.has(id)) { s.ids.add(id); setErased(new Set(s.ids)); }
    }
  };

  const endInteraction = (cancel: boolean) => {
    const s = ix.current;
    ix.current = null;
    if (!s) return;
    const a = apiRef.current;
    const d = draftRef.current;
    put(null);
    setPopId(null);
    if (s.k === "ink") {
      if (s.timer) clearTimeout(s.timer);
      liveInk.current?.setAttribute("d", "");
      if (cancel) return;
      const st = styleRef.current;
      const ink: EInk = { id: newId(), type: "ink", page: pageIdx, points: smoothStroke(s.pts), strokeWidth: st.strokeWidth, color: st.color, opacity: st.opacity };
      if (s.snap && d) a.commit2([...a.items, ink], [...a.items, d]); // undo returns to the freehand stroke first
      else a.commit([...a.items, ink]);
      return;
    }
    if (cancel) { setErased(new Set()); return; }
    if (s.k === "move" && s.moved && d) a.commit(a.items.map((i) => (i.id === d.id ? d : i)));
    else if (s.k === "resize" && d) a.commit(a.items.map((i) => (i.id === d.id ? d : i)));
    else if (s.k === "shape" && d) {
      const b = boundsOf(d);
      if (Math.max(b.w, b.h) >= 2 || d.type === "line" || d.type === "arrow") {
        const tooShort = (d.type === "line" || d.type === "arrow") && Math.hypot(d.to.x - d.from.x, d.to.y - d.from.y) < 2;
        if (!tooShort) a.commit([...a.items, d]);
      }
    } else if (s.k === "erase") {
      setErased(new Set());
      if (s.ids.size) { a.commit(a.items.filter((i) => !s.ids.has(i.id))); a.select(null); }
    }
  };

  const onDoubleClick = (e: RPointerEvent<SVGSVGElement> | React.MouseEvent<SVGSVGElement>) => {
    const id = (e.target as Element).closest("[data-item]")?.getAttribute("data-item");
    const it = id ? api.items.find((i) => i.id === id) : undefined;
    if (it?.type === "text") startEdit(it, false);
  };

  // ------------------------------------------------------------ render
  const interactive = tool === "select" || tool === "erase" || tool === "text";
  const shown = pageItems
    .filter((i) => !(editing && !editing.isNew && editing.item.id === i.id) && !erased.has(i.id))
    .map((i) => (draft && draft.id === i.id ? draft : i));
  const draftIsNew = draft && !pageItems.some((i) => i.id === draft.id);
  const selItem = selId ? (draft && draft.id === selId ? draft : pageItems.find((i) => i.id === selId)) : undefined;
  const cursor = tool === "select" ? "default" : tool === "text" ? "text" : tool === "erase" ? "pointer" : "crosshair";
  const st = style;

  return (
    <div className="relative bg-white shadow-xl shadow-black/60" style={{ width: page.width * scale, height: page.height * scale }}>
      <PageBitmap path={path} pageIdx={pageIdx} page={page} scale={scale} />
      <svg ref={svgRef} viewBox={`0 0 ${page.width} ${page.height}`} preserveAspectRatio="none" className="absolute inset-0 h-full w-full touch-none select-none"
        style={{ cursor }} data-testid="page-svg"
        onPointerDown={onPointerDown} onPointerMove={onPointerMove} onPointerUp={() => endInteraction(false)} onPointerCancel={() => endInteraction(true)}
        onDoubleClick={onDoubleClick}>
        {shown.map((it) => (
          <ItemView key={it.id} item={it} scale={scale} interactive={interactive} preview={it.type === "image" ? previews[it.path] : undefined} />
        ))}
        {draftIsNew && draft && <ItemView key={draft.id} item={draft} scale={scale} interactive={false} preview={draft.type === "image" ? previews[draft.path] : undefined} pop={draft.id === popId} />}
        <path ref={liveInk} fill="none" stroke={st.color} strokeOpacity={st.opacity} strokeWidth={st.strokeWidth} strokeLinecap="round" strokeLinejoin="round" pointerEvents="none" />
        {tool === "select" && selItem && !editing && <SelectionOverlay item={selItem} scale={scale} />}
      </svg>
      {editing && <TextEditor item={editing.item} scale={scale} onChange={(text) => { const ed = editingRef.current; if (ed) { const n = { ...ed, item: { ...ed.item, text } }; editingRef.current = n; setEditing(n); } }} onDone={finishEdit} />}
    </div>
  );
}

function centerOf(r: Recognized): PdfPoint {
  switch (r.kind) {
    case "line": return { x: (r.from.x + r.to.x) / 2, y: (r.from.y + r.to.y) / 2 };
    case "circle": case "ellipse": case "rectangle": case "square": return { x: r.cx, y: r.cy };
    default: {
      const xs = r.points.map((p) => p.x), ys = r.points.map((p) => p.y);
      return { x: (Math.min(...xs) + Math.max(...xs)) / 2, y: (Math.min(...ys) + Math.max(...ys)) / 2 };
    }
  }
}

// ---------------------------------------------------------------- selection frame + handles

function SelectionOverlay({ item, scale }: { item: EItem; scale: number }) {
  const b = boundsOf(item);
  const rot = rotationOf(item);
  const hs = 9 / scale;
  const handles = handlesFor(item);
  const lineLike = item.type === "line" || item.type === "arrow";
  return (
    <g transform={rot ? `rotate(${rot} ${b.x + b.w / 2} ${b.y + b.h / 2})` : undefined}>
      {!lineLike && <rect x={b.x} y={b.y} width={b.w} height={b.h} fill="none" stroke="#ffd866" strokeWidth={1.5} strokeDasharray="5 3" vectorEffect="non-scaling-stroke" pointerEvents="none" />}
      {handles.map((h) => {
        const p = handlePoint(item, h);
        const cur = h === "p0" || h === "p1" ? "move" : h === "n" || h === "s" ? "ns-resize" : h === "e" || h === "w" ? "ew-resize" : h === "nw" || h === "se" ? "nwse-resize" : "nesw-resize";
        return (
          <rect key={h} data-handle={h} x={p.x - hs / 2} y={p.y - hs / 2} width={hs} height={hs} rx={hs * 0.2}
            fill="#ffd866" stroke="#000" strokeWidth={1} vectorEffect="non-scaling-stroke" style={{ cursor: cur }} pointerEvents="all" />
        );
      })}
    </g>
  );
}

// ---------------------------------------------------------------- in-place text editor

function TextEditor({ item, scale, onChange, onDone }: { item: EText; scale: number; onChange: (t: string) => void; onDone: () => void }) {
  const ref = useRef<HTMLTextAreaElement>(null);
  useEffect(() => { ref.current?.focus({ preventScroll: true }); ref.current?.setSelectionRange(item.text.length, item.text.length); }, []); // eslint-disable-line react-hooks/exhaustive-deps
  const l = layoutText({ ...item, text: item.text || " " });
  const px = item.size * scale;
  return (
    <textarea ref={ref} value={item.text} wrap="off" spellCheck={false} aria-label="Texto"
      onChange={(e) => onChange(e.target.value)} onBlur={onDone}
      onKeyDown={(e) => {
        e.stopPropagation();
        if (e.key === "Escape" || (e.key === "Enter" && (e.ctrlKey || e.metaKey))) { e.preventDefault(); onDone(); }
      }}
      className="absolute resize-none overflow-hidden border-0 bg-[#ffd866]/10 p-0 outline-2 outline-dashed outline-[#ffd866]"
      style={{
        left: item.x * scale, top: item.y * scale, width: Math.max(l.width * scale + px, px * 3), height: Math.max(l.height * scale, px * LINE_HEIGHT),
        fontFamily: PREVIEW_FONT_FAMILY[item.font], fontSize: px, lineHeight: LINE_HEIGHT, fontWeight: item.bold ? 700 : 400,
        fontStyle: item.italic ? "italic" : "normal", color: item.color, opacity: item.opacity, textAlign: item.align, whiteSpace: "pre",
      }} />
  );
}

// ---------------------------------------------------------------- bitmap

/** The rendered page, re-requested (debounced) at the new size when zooming; the old image is scaled meanwhile. */
function PageBitmap({ path, pageIdx, page, scale }: { path: string; pageIdx: number; page: PdfPageInfo; scale: number }) {
  const dpr = window.devicePixelRatio || 1;
  const target = Math.max(64, Math.min(4096, Math.ceil((page.width * scale * dpr) / 64) * 64));
  const [shown, setShown] = useState<{ page: number; url: string } | null>(null);
  const shownRef = useRef(shown);
  shownRef.current = shown;
  const [failed, setFailed] = useState(false);

  useEffect(() => {
    setFailed(false);
    const hit = peekRender(path, pageIdx, target);
    if (hit) { setShown({ page: pageIdx, url: hit.dataUrl }); return; }
    let live = true;
    let req: ReturnType<typeof requestRender> | null = null;
    const delay = shownRef.current?.page === pageIdx ? 250 : 0;
    const t = setTimeout(() => {
      req = requestRender(path, pageIdx, target, true);
      req.promise.then((r) => { if (live) setShown({ page: pageIdx, url: r.dataUrl }); }, () => { if (live) setFailed(true); });
    }, delay);
    return () => { live = false; clearTimeout(t); req?.cancel(); };
  }, [path, pageIdx, target]);

  if (shown && shown.page === pageIdx) {
    return <img src={shown.url} alt={`Página ${pageIdx + 1}`} draggable={false} className="pointer-events-none absolute inset-0 h-full w-full select-none" />;
  }
  return (
    <div className="absolute inset-0 flex items-center justify-center text-sm text-black/40" role="status">
      {failed ? "Não foi possível exibir a página." : "Carregando página…"}
    </div>
  );
}

export { pathData };
