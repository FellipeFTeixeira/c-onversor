import { describe, expect, it } from "vitest";
import {
  arrowGeometry, baselineOffset, computeLineDx, formatPageNumber, pageNumberAnchor, pageToScreen, screenToPage,
} from "./geometry";

describe("text metrics", () => {
  it("baseline follows docs/pdf-tools.md", () => {
    expect(baselineOffset("helvetica", 10, 0)).toBeCloseTo(9.465, 3);
    expect(baselineOffset("helvetica", 10, 2)).toBeCloseTo(9.465 + 24, 3);
    expect(baselineOffset("courier", 100, 0)).toBeCloseTo(((1.2 - 1.133) / 2 + 0.833) * 100, 6);
    expect(baselineOffset("times", 20, 1)).toBeCloseTo(((1.2 - 1.107) / 2 + 0.891 + 1.2) * 20, 6);
  });
  it("dx for left / center / right", () => {
    const w = [100, 40, 70];
    expect(computeLineDx(w, "left")).toEqual([0, 0, 0]);
    expect(computeLineDx(w, "center")).toEqual([0, 30, 15]);
    expect(computeLineDx(w, "right")).toEqual([0, 60, 30]);
    expect(computeLineDx([], "center")).toEqual([]);
  });
});

describe("arrow geometry", () => {
  it("head of length max(8, 4 x width), half-width 0.5 L, tip at `to`", () => {
    const g = arrowGeometry({ x: 0, y: 0 }, { x: 100, y: 0 }, 2);
    expect(g.headLength).toBe(8);
    expect(g.head[0]).toEqual({ x: 100, y: 0 });
    expect(g.head[1]).toEqual({ x: 92, y: 4 });
    expect(g.head[2]).toEqual({ x: 92, y: -4 });
    expect(g.shaft).toEqual([{ x: 0, y: 0 }, { x: 92, y: 0 }]);
  });
  it("wide strokes get a longer head", () => {
    expect(arrowGeometry({ x: 0, y: 0 }, { x: 0, y: 100 }, 5).headLength).toBe(20);
  });
  it("short segments draw only a scaled head", () => {
    const g = arrowGeometry({ x: 0, y: 0 }, { x: 4, y: 0 }, 1);
    expect(g.shaft).toBeNull();
    expect(g.headLength).toBe(4);
    expect(g.head[1]).toEqual({ x: 0, y: 2 });
  });
});

describe("page numbers", () => {
  it("formats tokens", () => {
    expect(formatPageNumber("Página {n} de {total}", 3, 12)).toBe("Página 3 de 12");
    expect(formatPageNumber("{n}/{total} - {n}", 1, 2)).toBe("1/2 - 1");
  });
  it("anchors", () => {
    const b = pageNumberAnchor("bottom-right", 600, 800, 36, 10);
    expect(b).toEqual({ x: 564, y: 800 - 36 - 0.212 * 10, anchor: "end" });
    expect(pageNumberAnchor("top-center", 600, 800, 20, 10)).toEqual({ x: 300, y: 20 + 9.05, anchor: "middle" });
    expect(pageNumberAnchor("top-left", 600, 800, 20, 10)).toMatchObject({ x: 20, anchor: "start" });
  });
});

describe("display-space conversion", () => {
  const page = { width: 595, height: 842 };
  it("is independent of zoom", () => {
    for (const zoom of [0.5, 1, 1.333, 2.75]) {
      const rect = { left: 40, top: 20, width: page.width * zoom, height: page.height * zoom };
      const p = screenToPage(rect.left + 100 * zoom, rect.top + 250 * zoom, rect, page);
      expect(p.x).toBeCloseTo(100, 9);
      expect(p.y).toBeCloseTo(250, 9);
      const s = pageToScreen({ x: 100, y: 250 }, rect, page);
      expect(s.x).toBeCloseTo(rect.left + 100 * zoom, 9);
      expect(s.y).toBeCloseTo(rect.top + 250 * zoom, 9);
    }
  });
  it("maps the corners", () => {
    const rect = { left: 0, top: 0, width: 300, height: 421 };
    expect(screenToPage(300, 421, rect, page)).toEqual({ x: 595, y: 842 });
  });
});
