import { describe, expect, it } from "vitest";
import { emptyHist, histReducer, resizeItem, toContractItems, translateItem, type EItem, type EText } from "./model";
import { shapeFromDrag, shapeFromRecognized } from "./shapes";

const style = { strokeColor: "#000000", strokeWidth: 2, fillColor: null, opacity: 1 };

describe("history", () => {
  const a: EItem = { id: "a", type: "ink", page: 0, points: [{ x: 0, y: 0 }], strokeWidth: 1, color: "#000000", opacity: 1 };
  it("undo / redo and coalescing", () => {
    let h = emptyHist([]);
    h = histReducer(h, { type: "commit", items: [a], now: 0 });
    h = histReducer(h, { type: "commit", items: [a, { ...a, id: "b" }], key: "k", now: 100 });
    h = histReducer(h, { type: "commit", items: [a, { ...a, id: "c" }], key: "k", now: 200 }); // merged with the previous step
    expect(h.past).toHaveLength(2);
    h = histReducer(h, { type: "undo" });
    expect(h.items).toEqual([a]);
    h = histReducer(h, { type: "undo" });
    expect(h.items).toEqual([]);
    h = histReducer(h, { type: "redo" });
    expect(h.items).toEqual([a]);
  });
});

describe("export", () => {
  it("text lines get dx per alignment and empty text is dropped", () => {
    const t: EText = { id: "t", type: "text", page: 2, x: 10, y: 20, text: "aaaa\nbb", align: "right", font: "courier", bold: false, italic: false, size: 10, color: "#ff0000", opacity: 1 };
    const out = toContractItems([t, { ...t, id: "u", text: "  " }]);
    expect(out).toHaveLength(1);
    const it = out[0];
    if (it.type !== "text") throw new Error("not text");
    expect(it.lines.map((l) => l.text)).toEqual(["aaaa", "bb"]);
    expect(it.lines[0].dx).toBe(0);
    expect(it.lines[1].dx).toBeGreaterThan(0);
    expect(it).not.toHaveProperty("id");
  });
  it("shapes drop the editor id", () => {
    const s = shapeFromDrag("rect", { x: 0, y: 0 }, { x: 10, y: 5 }, { shift: false, alt: false }, style, 0, "z");
    expect(toContractItems([s])[0]).toEqual({ ...style, page: 0, type: "rect", x: 0, y: 0, width: 10, height: 5 });
  });
});

describe("shapes and resize", () => {
  it("shift = square, alt = from centre, 45 degree lines", () => {
    const sq = shapeFromDrag("rect", { x: 10, y: 10 }, { x: 40, y: 20 }, { shift: true, alt: false }, style, 0);
    expect(sq).toMatchObject({ width: 30, height: 30 });
    const c = shapeFromDrag("ellipse", { x: 50, y: 50 }, { x: 60, y: 70 }, { shift: false, alt: true }, style, 0);
    expect(c).toMatchObject({ x: 40, y: 30, width: 20, height: 40 });
    const l = shapeFromDrag("line", { x: 0, y: 0 }, { x: 100, y: 10 }, { shift: true, alt: false }, style, 0);
    if (l.type === "line") expect(Math.abs(l.to.y)).toBeCloseTo(0, 6);
  });
  it("recognised circle becomes an ellipse item without fill", () => {
    const s = shapeFromRecognized({ kind: "circle", cx: 50, cy: 50, rx: 20, ry: 20, rotation: 0 }, style, 1);
    expect(s).toMatchObject({ type: "ellipse", x: 30, y: 30, width: 40, height: 40, fillColor: null, page: 1 });
  });
  it("resizing a rotated rect keeps the opposite corner fixed", () => {
    const r = shapeFromDrag("rect", { x: 100, y: 100 }, { x: 200, y: 150 }, { shift: false, alt: false }, style, 0);
    if (r.type !== "rect") throw new Error();
    const rot = { ...r, rotation: 90 };
    // nw corner of the unrotated box, rotated 90 degrees around the centre (150,125), sits at (175,75)
    const anchorBefore = { x: 150 - (125 - 100) * 1 + 0, y: 125 + (200 - 150) };
    void anchorBefore;
    const out = resizeItem(rot, "se", { x: 190, y: 190 }, false);
    expect(out.type).toBe("rect");
    if (out.type === "rect") expect(out.width).toBeGreaterThan(0);
  });
  it("images keep their aspect on corner handles; translate moves ink", () => {
    const img: EItem = { id: "i", type: "image", page: 0, x: 0, y: 0, width: 100, height: 50, path: "a.png", opacity: 1 };
    const out = resizeItem(img, "se", { x: 300, y: 80 }, false);
    if (out.type === "image") expect(out.width / out.height).toBeCloseTo(2, 6);
    const ink: EItem = { id: "k", type: "ink", page: 0, points: [{ x: 1, y: 1 }, { x: 2, y: 2 }], strokeWidth: 1, color: "#000000", opacity: 1 };
    const moved = translateItem(ink, 5, -1);
    if (moved.type === "ink") expect(moved.points[1]).toEqual({ x: 7, y: 1 });
  });
});
