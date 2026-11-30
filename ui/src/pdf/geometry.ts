/** Display-space helpers shared by the page-number preview, the cropper and the editor (docs/pdf-tools.md section 7 and 8). */
import type { PageNumberPosition, PdfFont, PdfPoint } from "@/ipc/contract";

// ---------------------------------------------------------------- text metrics

export const FONT_METRICS: Record<PdfFont, { ascent: number; descent: number }> = {
  helvetica: { ascent: 0.905, descent: 0.212 },
  times: { ascent: 0.891, descent: 0.216 },
  courier: { ascent: 0.833, descent: 0.3 },
};

/** Preview fonts are metric-compatible with the PDF standard 14. */
export const PREVIEW_FONT_FAMILY: Record<PdfFont, string> = {
  helvetica: "Arial, 'Liberation Sans', Helvetica, sans-serif",
  times: "'Times New Roman', 'Liberation Serif', Times, serif",
  courier: "'Courier New', 'Liberation Mono', Courier, monospace",
};
const CANVAS_FAMILY: Record<PdfFont, string> = {
  helvetica: "Arial, 'Liberation Sans', sans-serif",
  times: "'Times New Roman', 'Liberation Serif', serif",
  courier: "'Courier New', 'Liberation Mono', monospace",
};

export const LINE_HEIGHT = 1.2;

/** Baseline of line `i`, measured from the top of the text block, in points. */
export function baselineOffset(font: PdfFont, size: number, i: number): number {
  const { ascent, descent } = FONT_METRICS[font];
  return ((LINE_HEIGHT - (ascent + descent)) / 2 + ascent + LINE_HEIGHT * i) * size;
}

export type TextAlign = "left" | "center" | "right";

/** Line start offsets inside a block as wide as its widest line (0 for left). */
export function computeLineDx(widths: number[], align: TextAlign): number[] {
  const block = Math.max(0, ...widths);
  return widths.map((w) => (align === "center" ? (block - w) / 2 : align === "right" ? block - w : 0));
}

export type MeasureFn = (text: string) => number;

let measureCtx: CanvasRenderingContext2D | null | undefined;
/** Canvas-based measurer in the preview font; falls back to a crude estimate when canvas is unavailable (tests). */
export function makeMeasure(font: PdfFont, bold: boolean, italic: boolean, size: number): MeasureFn {
  if (measureCtx === undefined) {
    try { measureCtx = document.createElement("canvas").getContext("2d"); } catch { measureCtx = null; }
  }
  const ctx = measureCtx;
  if (!ctx) return (t) => t.length * size * (font === "courier" ? 0.6 : 0.5);
  // Measure at a fixed large size and scale: avoids sub-pixel hinting differences at tiny sizes.
  const REF = 100;
  ctx.font = `${italic ? "italic " : ""}${bold ? "bold " : ""}${REF}px ${CANVAS_FAMILY[font]}`;
  const f = ctx.font;
  return (t) => {
    ctx.font = f;
    return (ctx.measureText(t).width * size) / REF;
  };
}

// ---------------------------------------------------------------- arrow

export interface ArrowGeometry {
  /** Shaft from `from` to the head base; null when the segment is shorter than the head. */
  shaft: [PdfPoint, PdfPoint] | null;
  /** Filled triangle: tip, base corner 1, base corner 2. */
  head: [PdfPoint, PdfPoint, PdfPoint];
  headLength: number;
}

/** docs/pdf-tools.md "Arrow": L = max(8, 4 x strokeWidth), base half-width 0.5 L, tip at `to`. */
export function arrowGeometry(from: PdfPoint, to: PdfPoint, strokeWidth: number): ArrowGeometry {
  const dx = to.x - from.x;
  const dy = to.y - from.y;
  const len = Math.hypot(dx, dy);
  const L0 = Math.max(8, 4 * strokeWidth);
  if (len < 1e-9) return { shaft: null, head: [to, to, to], headLength: 0 };
  const ux = dx / len;
  const uy = dy / len;
  const L = Math.min(L0, len); // shorter than the head: draw only the head, scaled to the segment
  const base = { x: to.x - ux * L, y: to.y - uy * L };
  const hw = 0.5 * L;
  const head: ArrowGeometry["head"] = [
    { x: to.x, y: to.y },
    { x: base.x - uy * hw, y: base.y + ux * hw },
    { x: base.x + uy * hw, y: base.y - ux * hw },
  ];
  return { shaft: len > L0 ? [from, base] : null, head, headLength: L };
}

// ---------------------------------------------------------------- page numbers

export function formatPageNumber(format: string, n: number, total: number): string {
  return format.replace(/\{n\}/g, String(n)).replace(/\{total\}/g, String(total));
}

export interface NumberAnchor { x: number; y: number; anchor: "start" | "middle" | "end" }

/** Where the page number goes, in display space. x with text-anchor start/middle/end equals the engine's (W-w)/2 etc. */
export function pageNumberAnchor(position: PageNumberPosition, W: number, H: number, margin: number, size: number): NumberAnchor {
  const [vert, horiz] = position.split("-") as ["top" | "bottom", "left" | "center" | "right"];
  const y = vert === "top" ? margin + FONT_METRICS.helvetica.ascent * size : H - margin - FONT_METRICS.helvetica.descent * size;
  if (horiz === "left") return { x: margin, y, anchor: "start" };
  if (horiz === "right") return { x: W - margin, y, anchor: "end" };
  return { x: W / 2, y, anchor: "middle" };
}

// ---------------------------------------------------------------- display space <-> screen

export interface RectLike { left: number; top: number; width: number; height: number }

/** Screen (client) pixels -> page points, for a page element whose bounding box is `rect`. Independent of zoom. */
export function screenToPage(clientX: number, clientY: number, rect: RectLike, page: { width: number; height: number }): PdfPoint {
  return {
    x: ((clientX - rect.left) / rect.width) * page.width,
    y: ((clientY - rect.top) / rect.height) * page.height,
  };
}

export function pageToScreen(p: PdfPoint, rect: RectLike, page: { width: number; height: number }): { x: number; y: number } {
  return { x: rect.left + (p.x / page.width) * rect.width, y: rect.top + (p.y / page.height) * rect.height };
}

/** CSS pixels per PDF point for "100 %" (96 dpi). */
export const CSS_PX_PER_PT = 96 / 72;
