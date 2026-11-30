import { describe, expect, it } from "vitest";
import { formatPageRanges, parsePageRanges } from "./range";

describe("parsePageRanges", () => {
  it("parses pages and intervals (1-based in, 0-based out)", () => {
    const r = parsePageRanges("1-3, 5, 8-10", 12);
    expect(r).toEqual({ ok: true, pages: [0, 1, 2, 4, 7, 8, 9], ranges: [[0, 2], [4, 4], [7, 9]] });
  });
  it("keeps the written order and removes duplicates from overlaps", () => {
    const r = parsePageRanges("5, 1-3, 2-4", 12);
    expect(r.ok && r.pages).toEqual([4, 0, 1, 2, 3]);
    expect(r.ok && r.ranges).toEqual([[4, 4], [0, 2], [1, 3]]);
  });
  it("rejects invalid text", () => {
    for (const bad of ["", "a", "1-", "-3", "1--3", "1 2"]) expect(parsePageRanges(bad, 12).ok, bad).toBe(false);
  });
  it("rejects zero, inverted and out-of-range pages", () => {
    expect(parsePageRanges("0", 12)).toMatchObject({ ok: false });
    const inv = parsePageRanges("5-3", 12);
    expect(inv.ok === false && inv.error).toContain("invertido");
    const out = parsePageRanges("2, 13", 12);
    expect(out.ok === false && out.error).toContain("13");
  });
  it("accepts semicolons and en dashes", () => {
    expect(parsePageRanges("1–2; 4", 5)).toMatchObject({ ok: true, pages: [0, 1, 3] });
  });
  it("formats back to compact text", () => {
    expect(formatPageRanges([0, 1, 2, 4, 7, 8, 9])).toBe("1-3, 5, 8-10");
    expect(formatPageRanges(new Set([3]))).toBe("4");
    expect(formatPageRanges([])).toBe("");
  });
});
