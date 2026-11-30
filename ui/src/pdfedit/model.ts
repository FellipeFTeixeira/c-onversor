/** Editor document model: items, bounds, move/resize, history and conversion to the contract's PdfEditItem. */
import type { Hex, PdfEditItem, PdfFont, PdfImageItem, PdfInkItem, PdfPoint, PdfShapeItem, PdfTextItem } from "@/ipc/contract";
import { baselineOffset, computeLineDx, LINE_HEIGHT, makeMeasure, type TextAlign } from "@/pdf/geometry";

// ---------------------------------------------------------------- items

type Id = { id: string };
export type EText = Id & {
  type: "text"; page: number; x: number; y: number; text: string; align: TextAlign;
  font: PdfFont; bold: boolean; italic: boolean; size: number; color: Hex; opacity: number;
};
export type EImage = Id & PdfImageItem;
export type EInk = Id & PdfInkItem;
export type EShape = Id & PdfShapeItem;
export type EItem = EText | EImage | EInk | EShape;

let seq = 0;
export const newId = () => `i${++seq}`;

// ---------------------------------------------------------------- text layout

export interface TextLayout { lines: string[]; widths: number[]; dx: number[]; width: number; height: number }

const layoutCache = new Map<string, TextLayout>();
export function layoutText(t: Pick<EText, "text" | "font" | "bold" | "italic" | "size" | "align">): TextLayout {
  const key = `${t.font}|${t.bold}|${t.italic}|${t.size}|${t.align}|${t.text}`;
  const hit = layoutCache.get(key);
  if (hit) return hit;
  const measure = makeMeasure(t.font, t.bold, t.italic, t.size);
  const lines = t.text.split("\n");
  const widths = lines.map((l) => measure(l));
  const out: TextLayout = {
    lines, widths, dx: computeLineDx(widths, t.align),
    width: Math.max(0, ...widths), height: lines.length * LINE_HEIGHT * t.size,
  };
  if (layoutCache.size > 500) layoutCache.clear();
  layoutCache.set(key, out);
  return out;
}

/** Baseline y of line i in page points. */
export const lineBaseline = (t: Pick<EText, "font" | "size" | "y">, i: number) => t.y + baselineOffset(t.font, t.size, i);

// ---------------------------------------------------------------- bounds

export interface Box { x: number; y: number; w: number; h: number }

export function boundsOf(it: EItem): Box {
  switch (it.type) {
    case "text": {
      const l = layoutText(it);
      return { x: it.x, y: it.y, w: Math.max(l.width, it.size * 0.5), h: l.height };
    }
    case "image": return { x: it.x, y: it.y, w: it.width, h: it.height };
    case "ink": return pointsBox(it.points, it.strokeWidth / 2);
    case "rect": case "ellipse": return { x: it.x, y: it.y, w: it.width, h: it.height };
    case "line": case "arrow": return pointsBox([it.from, it.to], it.strokeWidth / 2);
    case "polygon": return pointsBox(it.points, it.strokeWidth / 2);
  }
}

function pointsBox(p: PdfPoint[], pad = 0): Box {
  let x0 = Infinity, y0 = Infinity, x1 = -Infinity, y1 = -Infinity;
  for (const q of p) {
    if (q.x < x0) x0 = q.x;
    if (q.y < y0) y0 = q.y;
    if (q.x > x1) x1 = q.x;
    if (q.y > y1) y1 = q.y;
  }
  return { x: x0 - pad, y: y0 - pad, w: x1 - x0 + 2 * pad, h: y1 - y0 + 2 * pad };
}

/** Rotation (degrees) of the item's frame; only rect/ellipse can be rotated. */
export const rotationOf = (it: EItem): number => (it.type === "rect" || it.type === "ellipse" ? it.rotation ?? 0 : 0);

// ---------------------------------------------------------------- move

export function translateItem<T extends EItem>(it: T, dx: number, dy: number): T {
  switch (it.type) {
    case "text": case "image": case "rect": case "ellipse": return { ...it, x: it.x + dx, y: it.y + dy };
    case "ink": return { ...it, points: it.points.map((p) => ({ x: p.x + dx, y: p.y + dy })) };
    case "line": case "arrow":
      return { ...it, from: { x: it.from.x + dx, y: it.from.y + dy }, to: { x: it.to.x + dx, y: it.to.y + dy } };
    case "polygon": return { ...it, points: it.points.map((p) => ({ x: p.x + dx, y: p.y + dy })) };
  }
}

// ---------------------------------------------------------------- resize

export type HandleId = "nw" | "n" | "ne" | "e" | "se" | "s" | "sw" | "w" | "p0" | "p1";
export const BOX_HANDLES: HandleId[] = ["nw", "n", "ne", "e", "se", "s", "sw", "w"];
const CORNERS: HandleId[] = ["nw", "ne", "se", "sw"];

export function handlesFor(it: EItem): HandleId[] {
  if (it.type === "line" || it.type === "arrow") return ["p0", "p1"];
  if (it.type === "text") return CORNERS;
  return BOX_HANDLES;
}

const DIR: Record<string, [number, number]> = {
  nw: [-1, -1], n: [0, -1], ne: [1, -1], e: [1, 0], se: [1, 1], s: [0, 1], sw: [-1, 1], w: [-1, 0],
};

/** Handle position in the item's local (unrotated) frame, page points. */
export function handlePoint(it: EItem, h: HandleId): PdfPoint {
  if (h === "p0" && (it.type === "line" || it.type === "arrow")) return it.from;
  if (h === "p1" && (it.type === "line" || it.type === "arrow")) return it.to;
  const b = boundsOf(it);
  const [dx, dy] = DIR[h];
  return { x: b.x + b.w / 2 + (dx * b.w) / 2, y: b.y + b.h / 2 + (dy * b.h) / 2 };
}

const MIN_SIZE = 2;

function rot(p: PdfPoint, deg: number): PdfPoint {
  const a = (deg * Math.PI) / 180;
  return { x: p.x * Math.cos(a) - p.y * Math.sin(a), y: p.x * Math.sin(a) + p.y * Math.cos(a) };
}

/**
 * Resizes `start` by dragging `handle` to the page point `p`. Works in the item's own (rotated) frame so rotated
 * rectangles and ellipses resize correctly: the opposite handle stays fixed in page space.
 */
export function resizeItem(start: EItem, handle: HandleId, p: PdfPoint, shift: boolean): EItem {
  if (start.type === "line" || start.type === "arrow") {
    const other = handle === "p0" ? start.to : start.from;
    let q = p;
    if (shift) {
      const ang = Math.round(Math.atan2(p.y - other.y, p.x - other.x) / (Math.PI / 4)) * (Math.PI / 4);
      const len = Math.hypot(p.x - other.x, p.y - other.y);
      q = { x: other.x + Math.cos(ang) * len, y: other.y + Math.sin(ang) * len };
    }
    return handle === "p0" ? { ...start, from: q } : { ...start, to: q };
  }
  if (start.type === "text") return resizeText(start, handle, p);

  const b = boundsOf(start);
  const [hx, hy] = DIR[handle];
  const theta = rotationOf(start);
  const c = { x: b.x + b.w / 2, y: b.y + b.h / 2 };
  const keepAspect = start.type === "image" ? hx !== 0 && hy !== 0 : shift && hx !== 0 && hy !== 0;
  // Anchor = opposite handle, in page space.
  const aLocal = { x: -hx * b.w / 2, y: -hy * b.h / 2 };
  const aRot = rot(aLocal, theta);
  const anchor = { x: c.x + aRot.x, y: c.y + aRot.y };
  const q = rot({ x: p.x - anchor.x, y: p.y - anchor.y }, -theta); // pointer relative to the anchor, local axes
  let w = hx !== 0 ? Math.max(MIN_SIZE, hx * q.x) : b.w;
  let h = hy !== 0 ? Math.max(MIN_SIZE, hy * q.y) : b.h;
  if (keepAspect) {
    const s = Math.max(w / b.w, h / b.h);
    w = b.w * s;
    h = b.h * s;
  }
  const off = rot({ x: (hx * w) / 2, y: (hy * h) / 2 }, theta);
  const nc = { x: anchor.x + off.x, y: anchor.y + off.y };
  const nb: Box = { x: nc.x - w / 2, y: nc.y - h / 2, w, h };

  if (start.type === "image" || start.type === "rect" || start.type === "ellipse") {
    return { ...start, x: nb.x, y: nb.y, width: nb.w, height: nb.h };
  }
  // ink / polygon: scale the points from the (axis-aligned) bounding box
  const sx = b.w > 0 ? nb.w / b.w : 1, sy = b.h > 0 ? nb.h / b.h : 1;
  const map = (pt: PdfPoint) => ({ x: nb.x + (pt.x - b.x) * sx, y: nb.y + (pt.y - b.y) * sy });
  if (start.type === "ink") return { ...start, points: start.points.map(map) };
  if (start.type === "polygon") return { ...start, points: start.points.map(map) };
  return start;
}

function resizeText(t: EText, handle: HandleId, p: PdfPoint): EText {
  const b = boundsOf(t);
  const [hx, hy] = DIR[handle];
  const anchor = { x: hx > 0 ? b.x : b.x + b.w, y: hy > 0 ? b.y : b.y + b.h };
  const s = Math.max(Math.abs(p.x - anchor.x) / Math.max(b.w, 1), Math.abs(p.y - anchor.y) / Math.max(b.h, 1));
  const size = Math.min(400, Math.max(4, t.size * s));
  const k = size / t.size;
  const nw = b.w * k, nh = b.h * k;
  return { ...t, size, x: hx > 0 ? anchor.x : anchor.x - nw, y: hy > 0 ? anchor.y : anchor.y - nh };
}

// ---------------------------------------------------------------- hit test helpers

export function pointInBox(p: PdfPoint, b: Box, pad = 0): boolean {
  return p.x >= b.x - pad && p.x <= b.x + b.w + pad && p.y >= b.y - pad && p.y <= b.y + b.h + pad;
}

// ---------------------------------------------------------------- export

const r2 = (v: number) => Math.round(v * 100) / 100;
const pt = (p: PdfPoint): PdfPoint => ({ x: r2(p.x), y: r2(p.y) });

/** Converts editor items to the contract's items. Empty text is dropped. */
export function toContractItems(items: EItem[]): PdfEditItem[] {
  const out: PdfEditItem[] = [];
  for (const it of items) {
    switch (it.type) {
      case "text": {
        if (!it.text.trim()) break;
        const l = layoutText(it);
        const t: PdfTextItem = {
          type: "text", page: it.page, x: r2(it.x), y: r2(it.y),
          lines: l.lines.map((text, i) => ({ text, dx: r2(l.dx[i]) })),
          font: it.font, bold: it.bold, italic: it.italic, size: Math.min(400, Math.max(4, r2(it.size))), color: it.color, opacity: it.opacity,
        };
        out.push(t);
        break;
      }
      case "image": {
        const { id: _id, ...rest } = it;
        void _id;
        out.push({ ...rest, x: r2(it.x), y: r2(it.y), width: r2(it.width), height: r2(it.height) });
        break;
      }
      case "ink": {
        const { id: _id, ...rest } = it;
        void _id;
        out.push({ ...rest, points: limitPoints(it.points, 20000).map(pt), strokeWidth: clampSW(it.strokeWidth) });
        break;
      }
      default: {
        const { id: _id, ...rest } = it;
        void _id;
        const s = { ...rest, strokeWidth: clampSW(it.strokeWidth) } as PdfShapeItem;
        if (s.type === "line" || s.type === "arrow") { s.from = pt(s.from); s.to = pt(s.to); }
        else if (s.type === "polygon") s.points = s.points.map(pt);
        else { s.x = r2(s.x); s.y = r2(s.y); s.width = r2(s.width); s.height = r2(s.height); if (s.rotation !== undefined) s.rotation = r2(s.rotation); }
        out.push(s);
      }
    }
  }
  return out;
}

const clampSW = (v: number) => Math.min(100, Math.max(0.25, r2(v)));

function limitPoints(p: PdfPoint[], max: number): PdfPoint[] {
  if (p.length <= max) return p;
  const step = p.length / max;
  const out: PdfPoint[] = [];
  for (let i = 0; i < max - 1; i++) out.push(p[Math.floor(i * step)]);
  out.push(p[p.length - 1]);
  return out;
}

// ---------------------------------------------------------------- history

export interface Hist { items: EItem[]; past: EItem[][]; future: EItem[][]; key: string | null; t: number }
export const emptyHist = (items: EItem[] = []): Hist => ({ items, past: [], future: [], key: null, t: 0 });

export type HistAction =
  | { type: "commit"; items: EItem[]; key?: string; now: number }
  | { type: "undo" } | { type: "redo" } | { type: "reset"; items?: EItem[] };

const MAX_HISTORY = 200;

export function histReducer(h: Hist, a: HistAction): Hist {
  switch (a.type) {
    case "commit": {
      if (a.items === h.items) return h;
      // Same key within 800 ms (sliders, nudging): merge into one undo step.
      const merge = a.key !== undefined && a.key === h.key && a.now - h.t < 800 && h.past.length > 0;
      return {
        items: a.items,
        past: merge ? h.past : [...h.past.slice(-(MAX_HISTORY - 1)), h.items],
        future: [], key: a.key ?? null, t: a.now,
      };
    }
    case "undo":
      if (!h.past.length) return h;
      return { items: h.past[h.past.length - 1], past: h.past.slice(0, -1), future: [h.items, ...h.future], key: null, t: 0 };
    case "redo":
      if (!h.future.length) return h;
      return { items: h.future[0], past: [...h.past, h.items], future: h.future.slice(1), key: null, t: 0 };
    case "reset": return emptyHist(a.items);
  }
}
