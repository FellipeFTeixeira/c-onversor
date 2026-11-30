/** Page-range text ("1-3, 5, 8-10"): 1-based for the user, 0-based in the results. */

export type RangeParse =
  | { ok: true; pages: number[]; ranges: [number, number][] }
  | { ok: false; error: string };

/**
 * Parses a list of pages and intervals separated by commas or semicolons.
 * `pages` is the expansion (0-based, in the order written, duplicates removed);
 * `ranges` keeps each interval as written (0-based, inclusive; overlaps allowed).
 */
export function parsePageRanges(text: string, pageCount: number): RangeParse {
  const src = text.trim();
  if (!src) return { ok: false, error: "Informe as páginas, por exemplo 1-3, 5, 8-10." };
  const ranges: [number, number][] = [];
  for (const raw of src.split(/[,;]/)) {
    const tok = raw.trim();
    if (!tok) continue;
    const m = /^(\d+)\s*(?:[-–]\s*(\d+))?$/.exec(tok);
    if (!m) return { ok: false, error: `Trecho inválido: "${tok}". Use números e intervalos como 1-3, 5.` };
    const a = Number(m[1]);
    const b = m[2] === undefined ? a : Number(m[2]);
    if (a < 1 || b < 1) return { ok: false, error: "As páginas começam em 1." };
    if (b < a) return { ok: false, error: `Intervalo invertido: ${a}-${b}.` };
    const over = Math.max(a, b);
    if (over > pageCount) {
      return { ok: false, error: `A página ${over} não existe: o PDF tem ${pageCount} página${pageCount === 1 ? "" : "s"}.` };
    }
    ranges.push([a - 1, b - 1]);
  }
  if (!ranges.length) return { ok: false, error: "Informe as páginas, por exemplo 1-3, 5, 8-10." };
  const seen = new Set<number>();
  const pages: number[] = [];
  for (const [a, b] of ranges) {
    for (let p = a; p <= b; p++) {
      if (!seen.has(p)) {
        seen.add(p);
        pages.push(p);
      }
    }
  }
  return { ok: true, pages, ranges };
}

/** Formats 0-based pages as compact 1-based text ("1-3, 5"). Order is ascending. */
export function formatPageRanges(pages: Iterable<number>): string {
  const sorted = [...new Set(pages)].sort((x, y) => x - y);
  const out: string[] = [];
  for (let i = 0; i < sorted.length; ) {
    let j = i;
    while (j + 1 < sorted.length && sorted[j + 1] === sorted[j] + 1) j++;
    out.push(j > i ? `${sorted[i] + 1}-${sorted[j] + 1}` : `${sorted[i] + 1}`);
    i = j + 1;
  }
  return out.join(", ");
}
