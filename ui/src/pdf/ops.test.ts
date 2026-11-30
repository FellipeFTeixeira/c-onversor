import { describe, expect, it } from "vitest";
import {
  buildCrop, buildExtract, buildMerge, buildOcr, buildOrganize, buildPageNumbers, buildRemove, buildRotate,
  buildSplit, clampCropBox, normTurn, splitPartCount, validateOp,
} from "./ops";

describe("op builders", () => {
  it("merge", () => {
    const op = buildMerge(["a.pdf", "b.pdf"], "  junto ");
    expect(op).toEqual({ tool: "merge", inputs: ["a.pdf", "b.pdf"], outputName: "junto" });
    expect(validateOp(op)).toBeNull();
    expect(buildMerge(["a", "b"], " ")).not.toHaveProperty("outputName");
    expect(validateOp(buildMerge(["a"]))).not.toBeNull();
  });
  it("split modes and part count", () => {
    expect(buildSplit("a.pdf", { mode: "every_page" })).toEqual({ tool: "split", input: "a.pdf", mode: "every_page" });
    expect(buildSplit("a.pdf", { mode: "every_n", n: 5.9 })).toMatchObject({ mode: "every_n", n: 5 });
    const r = buildSplit("a.pdf", { mode: "ranges", ranges: [[0, 2], [2, 5]] });
    expect(validateOp(r, 12)).toBeNull();
    expect(splitPartCount({ mode: "every_page" }, 12)).toBe(12);
    expect(splitPartCount({ mode: "every_n", n: 5 }, 12)).toBe(3);
    expect(splitPartCount({ mode: "ranges", ranges: [[0, 2], [2, 5]] }, 12)).toBe(2);
  });
  it("remove keeps at least one page", () => {
    expect(buildRemove("a.pdf", [2, 0, 2], 5)).toEqual({ tool: "remove", input: "a.pdf", pages: [0, 2] });
    expect(buildRemove("a.pdf", [0, 1, 2], 3)).toBeNull();
    expect(buildRemove("a.pdf", [], 3)).toBeNull();
  });
  it("extract keeps order and drops duplicates", () => {
    expect(buildExtract("a.pdf", [4, 0, 4, 1], true)).toEqual({ tool: "extract", input: "a.pdf", pages: [4, 0, 1], separate: true });
    expect(buildExtract("a.pdf", [], false)).toBeNull();
  });
  it("organize: rotation, duplicates, several files", () => {
    const op = buildOrganize(["a.pdf", "b.pdf"], [
      { file: 0, page: 1, rotate: 0 }, { file: 0, page: 1, rotate: 90 }, { file: 1, page: 0, rotate: -90 }, { file: 0, page: 2, rotate: 360 },
    ]);
    expect(op).toEqual({
      tool: "organize", inputs: ["a.pdf", "b.pdf"],
      pages: [{ file: 0, page: 1 }, { file: 0, page: 1, rotate: 90 }, { file: 1, page: 0, rotate: 270 }, { file: 0, page: 2 }],
    });
    expect(validateOp(op!)).toBeNull();
    expect(buildOrganize(["a.pdf"], [])).toBeNull();
  });
  it("rotate lists only net non-zero rotations", () => {
    const op = buildRotate("a.pdf", new Map([[3, 360], [1, 90], [0, -90], [2, 180], [4, 0]]));
    expect(op).toEqual({ tool: "rotate", input: "a.pdf", rotations: [{ page: 0, angle: 270 }, { page: 1, angle: 90 }, { page: 2, angle: 180 }] });
    expect(buildRotate("a.pdf", new Map([[0, 360]]))).toBeNull();
    expect(normTurn(-450)).toBe(270);
  });
  it("pageNumbers", () => {
    const op = buildPageNumbers("a.pdf", { startAt: 1, format: "Página {n} de {total}", position: "bottom-center", marginPt: 36, size: 12, color: "#000000", pages: [4, 2, 2] });
    expect(op).toMatchObject({ tool: "pageNumbers", pages: [2, 4], position: "bottom-center" });
    expect(validateOp(op, 12)).toBeNull();
    const all = buildPageNumbers("a.pdf", { startAt: -3, format: "", position: "top-left", marginPt: 500, size: 2, color: "#ff0000" });
    expect(all).toMatchObject({ startAt: 0, format: "{n}", marginPt: 144, size: 4 });
    expect(all).not.toHaveProperty("pages");
  });
  it("crop fractions are clamped", () => {
    expect(clampCropBox({ x: -0.2, y: 0.95, width: 0.5, height: 0.5 })).toEqual({ x: 0, y: 0.5, width: 0.5, height: 0.5 });
    expect(clampCropBox({ x: 0.9, y: 0, width: 0.001, height: 2 })).toEqual({ x: 0.9, y: 0, width: 0.01, height: 1 });
    const op = buildCrop("a.pdf", { x: 0.1, y: 0.1, width: 0.9, height: 0.9 }, [3, 1]);
    expect(op).toMatchObject({ tool: "crop", pages: [1, 3], box: { x: 0.1, y: 0.1, width: 0.9, height: 0.9 } });
    expect(validateOp(op)).toBeNull();
  });
  it("ocr", () => {
    expect(buildOcr("a.pdf", "pt-BR", true)).toEqual({ tool: "ocr", input: "a.pdf", language: "pt-BR", skipPagesWithText: true });
  });
});
