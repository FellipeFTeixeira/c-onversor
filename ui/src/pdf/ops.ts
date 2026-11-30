/** Pure builders for PdfOperation (docs/pdf-tools.md). Pages are 0-based everywhere. */
import type { Hex, PageNumberPosition, PdfOperation, QuarterTurn, WinPath } from "@/ipc/contract";

export interface OrganizeEntry { file: number; page: number; rotate: number }

/** Normalises any multiple-of-90 angle to 0, 90, 180 or 270 (clockwise). */
export function normTurn(deg: number): 0 | QuarterTurn {
  const n = ((Math.round(deg / 90) * 90) % 360 + 360) % 360;
  return n as 0 | QuarterTurn;
}

export function buildMerge(inputs: WinPath[], outputName?: string): PdfOperation {
  const name = outputName?.trim();
  return { tool: "merge", inputs, ...(name ? { outputName: name } : {}) };
}

export type SplitSpec =
  | { mode: "every_page" }
  | { mode: "every_n"; n: number }
  | { mode: "ranges"; ranges: [number, number][] };

export function buildSplit(input: WinPath, spec: SplitSpec): PdfOperation {
  if (spec.mode === "every_page") return { tool: "split", input, mode: "every_page" };
  if (spec.mode === "every_n") return { tool: "split", input, mode: "every_n", n: Math.max(1, Math.floor(spec.n)) };
  return { tool: "split", input, mode: "ranges", ranges: spec.ranges.map(([a, b]) => [a, b] as [number, number]) };
}

/** Number of files a split will produce. */
export function splitPartCount(spec: SplitSpec, pageCount: number): number {
  if (spec.mode === "every_page") return pageCount;
  if (spec.mode === "every_n") return Math.ceil(pageCount / Math.max(1, Math.floor(spec.n)));
  return spec.ranges.length;
}

/** Returns null when the removal would leave no page. */
export function buildRemove(input: WinPath, pages: number[], pageCount: number): PdfOperation | null {
  const set = [...new Set(pages)].sort((a, b) => a - b);
  if (!set.length || set.length >= pageCount) return null;
  return { tool: "remove", input, pages: set };
}

export function buildExtract(input: WinPath, pages: number[], separate: boolean): PdfOperation | null {
  const seen = new Set<number>();
  const list = pages.filter((p) => (seen.has(p) ? false : (seen.add(p), true)));
  if (!list.length) return null;
  return { tool: "extract", input, pages: list, separate };
}

export function buildOrganize(inputs: WinPath[], entries: OrganizeEntry[], outputName?: string): PdfOperation | null {
  if (!entries.length) return null;
  const name = outputName?.trim();
  return {
    tool: "organize",
    inputs,
    pages: entries.map((e) => {
      const r = normTurn(e.rotate);
      return r ? { file: e.file, page: e.page, rotate: r } : { file: e.file, page: e.page };
    }),
    ...(name ? { outputName: name } : {}),
  };
}

/** `angles` = net clockwise rotation per page index; only pages with a non-zero net turn are listed. */
export function buildRotate(input: WinPath, angles: ReadonlyMap<number, number> | Record<number, number>): PdfOperation | null {
  const entries = angles instanceof Map ? [...angles.entries()] : Object.entries(angles).map(([k, v]) => [Number(k), v] as [number, number]);
  const rotations = entries
    .map(([page, a]) => ({ page, angle: normTurn(a) }))
    .filter((r): r is { page: number; angle: QuarterTurn } => r.angle !== 0)
    .sort((a, b) => a.page - b.page);
  return rotations.length ? { tool: "rotate", input, rotations } : null;
}

export interface PageNumberSettings {
  startAt: number;
  format: string;
  position: PageNumberPosition;
  marginPt: number;
  size: number;
  color: Hex;
  /** undefined = all pages */
  pages?: number[];
}

const clamp = (v: number, lo: number, hi: number) => Math.min(hi, Math.max(lo, v));

export function buildPageNumbers(input: WinPath, s: PageNumberSettings): PdfOperation {
  const pages = s.pages ? [...new Set(s.pages)].sort((a, b) => a - b) : undefined;
  return {
    tool: "pageNumbers",
    input,
    ...(pages ? { pages } : {}),
    startAt: clamp(Math.round(s.startAt), 0, 100000),
    format: s.format.slice(0, 64) || "{n}",
    position: s.position,
    marginPt: clamp(s.marginPt, 0, 144),
    size: clamp(s.size, 4, 72),
    color: s.color,
  };
}

export interface CropBox { x: number; y: number; width: number; height: number }

/** Clamps a crop box to the unit square with at least 1 % on each side. */
export function clampCropBox(b: CropBox): CropBox {
  const width = clamp(b.width, 0.01, 1);
  const height = clamp(b.height, 0.01, 1);
  const r6 = (v: number) => Math.round(v * 1e6) / 1e6;
  return { x: r6(clamp(b.x, 0, 1 - width)), y: r6(clamp(b.y, 0, 1 - height)), width: r6(width), height: r6(height) };
}

export function buildCrop(input: WinPath, box: CropBox, pages?: number[]): PdfOperation {
  const sorted = pages ? [...new Set(pages)].sort((a, b) => a - b) : undefined;
  return { tool: "crop", input, box: clampCropBox(box), ...(sorted ? { pages: sorted } : {}) };
}

export function buildOcr(input: WinPath, language: string, skipPagesWithText: boolean): PdfOperation {
  return { tool: "ocr", input, language, skipPagesWithText };
}

/** Light structural validation mirroring docs/pdf-tools.md (used by tests and before sending). Returns an error text or null. */
export function validateOp(op: PdfOperation, pageCount?: number): string | null {
  const okPage = (p: number) => Number.isInteger(p) && p >= 0 && (pageCount === undefined || p < pageCount);
  switch (op.tool) {
    case "merge": return op.inputs.length >= 2 && op.inputs.length <= 200 ? null : "merge: 2..200 inputs";
    case "split":
      if (op.mode === "every_n") return op.n >= 1 ? null : "split: n >= 1";
      if (op.mode === "ranges") {
        if (!op.ranges.length || op.ranges.length > 500) return "split: 1..500 ranges";
        return op.ranges.every(([a, b]) => okPage(a) && okPage(b) && a <= b) ? null : "split: bad range";
      }
      return null;
    case "remove":
      if (!op.pages.every(okPage)) return "remove: bad page";
      return pageCount === undefined || new Set(op.pages).size < pageCount ? null : "remove: must leave a page";
    case "extract": return op.pages.length && op.pages.every(okPage) ? null : "extract: bad pages";
    case "organize":
      if (!op.pages.length || op.inputs.length > 200) return "organize: bad size";
      return op.pages.every((p) => p.file >= 0 && p.file < op.inputs.length && Number.isInteger(p.page) && p.page >= 0 && (p.rotate === undefined || [0, 90, 180, 270].includes(p.rotate))) ? null : "organize: bad entry";
    case "rotate": return op.rotations.length && op.rotations.every((r) => okPage(r.page) && [90, 180, 270].includes(r.angle)) ? null : "rotate: bad rotations";
    case "pageNumbers":
      if (op.pages && (!op.pages.every(okPage) || op.pages.some((p, i) => i > 0 && p <= op.pages![i - 1]))) return "pageNumbers: bad pages";
      if (op.format.length < 1 || op.format.length > 64) return "pageNumbers: format length";
      return op.startAt >= 0 && op.startAt <= 100000 && op.marginPt >= 0 && op.marginPt <= 144 && op.size >= 4 && op.size <= 72 && /^#[0-9a-fA-F]{6}$/.test(op.color) ? null : "pageNumbers: bad value";
    case "crop": {
      const b = op.box;
      const eps = 1e-9;
      return b.width >= 0.01 - eps && b.height >= 0.01 - eps && b.x >= 0 && b.y >= 0 && b.x + b.width <= 1 + eps && b.y + b.height <= 1 + eps ? null : "crop: bad box";
    }
    case "edit": return op.items.length >= 1 && op.items.length <= 5000 ? null : "edit: 1..5000 items";
    case "ocr": return op.language ? null : "ocr: language";
  }
}

export type { PageNumberPosition };
