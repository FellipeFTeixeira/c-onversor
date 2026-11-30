/** Builders for shape items from drags and from recognised strokes. */
import type { PdfPoint, PdfShapeStyle } from "@/ipc/contract";
import type { EShape } from "./model";
import { newId } from "./model";
import type { Recognized } from "./recognize";

export type ShapeKind = "rect" | "ellipse" | "line" | "arrow";
export interface Mods { shift: boolean; alt: boolean }

/** Shape from a drag between two page points. Shift = square / circle / 45-degree angles, Alt = from the centre. */
export function shapeFromDrag(kind: ShapeKind, a: PdfPoint, b: PdfPoint, mods: Mods, style: PdfShapeStyle, page: number, id = newId()): EShape {
  if (kind === "line" || kind === "arrow") {
    let to = b;
    if (mods.shift) {
      const ang = Math.round(Math.atan2(b.y - a.y, b.x - a.x) / (Math.PI / 4)) * (Math.PI / 4);
      const len = Math.hypot(b.x - a.x, b.y - a.y);
      to = { x: a.x + Math.cos(ang) * len, y: a.y + Math.sin(ang) * len };
    }
    const from = mods.alt ? { x: 2 * a.x - to.x, y: 2 * a.y - to.y } : a;
    return { ...style, id, page, type: kind, from, to };
  }
  let dx = b.x - a.x, dy = b.y - a.y;
  if (mods.shift) {
    const s = Math.max(Math.abs(dx), Math.abs(dy));
    dx = Math.sign(dx || 1) * s;
    dy = Math.sign(dy || 1) * s;
  }
  let x0: number, y0: number, w: number, h: number;
  if (mods.alt) { x0 = a.x - Math.abs(dx); y0 = a.y - Math.abs(dy); w = 2 * Math.abs(dx); h = 2 * Math.abs(dy); }
  else { x0 = Math.min(a.x, a.x + dx); y0 = Math.min(a.y, a.y + dy); w = Math.abs(dx); h = Math.abs(dy); }
  return { ...style, id, page, type: kind, x: x0, y: y0, width: w, height: h };
}

/** Converts a recognised stroke into a contract shape (current stroke style, no fill). */
export function shapeFromRecognized(r: Recognized, style: Pick<PdfShapeStyle, "strokeColor" | "strokeWidth" | "opacity">, page: number, id = newId()): EShape {
  const base = { ...style, fillColor: null, id, page };
  switch (r.kind) {
    case "line": return { ...base, type: "line", from: r.from, to: r.to };
    case "circle": case "ellipse":
      return { ...base, type: "ellipse", x: r.cx - r.rx, y: r.cy - r.ry, width: 2 * r.rx, height: 2 * r.ry, ...(r.rotation ? { rotation: r.rotation } : {}) };
    case "rectangle": case "square":
      return { ...base, type: "rect", x: r.cx - r.width / 2, y: r.cy - r.height / 2, width: r.width, height: r.height, ...(r.rotation ? { rotation: r.rotation } : {}) };
    case "triangle": case "polygon": return { ...base, type: "polygon", points: r.points, closed: true };
    case "polyline": return { ...base, type: "polygon", points: r.points, closed: false };
  }
}

/** SVG path data for a polyline of page points. */
export function pathData(points: PdfPoint[], close = false): string {
  if (!points.length) return "";
  let d = `M${points[0].x} ${points[0].y}`;
  for (let i = 1; i < points.length; i++) d += `L${points[i].x} ${points[i].y}`;
  return close ? d + "Z" : d;
}
