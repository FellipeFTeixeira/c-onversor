import { describe, expect, it } from "vitest";
import type { FileInfo, ConvertOptions } from "@/ipc/contract";
import type { QueueItem } from "./reducer";
import { buildJobSpecs, sanitizeOutputName } from "./specs";

const mk = (name: string, kind: FileInfo["kind"], targets: FileInfo["targets"], target: QueueItem["target"]): QueueItem => ({
  id: `C:\\t\\${name}`, target,
  info: { path: `C:\\t\\${name}`, name, ext: name.split(".").pop()!, size: 1, kind, detectedFormat: null, targets },
});
const IMG: FileInfo["targets"] = ["png", "jpg", "webp", "bmp", "gif", "tiff", "ico", "pdf"];
const options: ConvertOptions = {
  image: { quality: 70, background: "#000000" },
  pdf: { pageSize: "a4", outputName: "stale" },
  data: { jsonIndent: 4 },
  text: { eol: "lf" },
};

describe("buildJobSpecs", () => {
  it("builds one spec per file with only the relevant option sections", () => {
    const items = [
      mk("a.png", "image", IMG, "jpg"),
      mk("d.csv", "data", ["json", "xlsx", "text"], "json"),
      mk("t.txt", "text", ["text"], "text"),
      mk("r.docx", "document", ["pdf"], "pdf"),
    ];
    const { specs } = buildJobSpecs(items, { options, combinePdf: false });
    expect(specs).toEqual([
      { inputs: ["C:\\t\\a.png"], target: "jpg", options: { image: options.image } },
      { inputs: ["C:\\t\\d.csv"], target: "json", options: { data: options.data } },
      { inputs: ["C:\\t\\t.txt"], target: "text", options: { text: options.text } },
      { inputs: ["C:\\t\\r.docx"], target: "pdf" },
    ]);
  });

  it("combines 2+ image->pdf rows into one multi-input spec with the output name", () => {
    const items = [
      mk("1.png", "image", IMG, "pdf"), mk("x.jpg", "image", IMG, "png"),
      mk("2.png", "image", IMG, "pdf"), mk("3.png", "image", IMG, "pdf"),
      mk("r.docx", "document", ["pdf"], "pdf"),
    ];
    const { specs, groups } = buildJobSpecs(items, { options, combinePdf: true, combinedName: "meu:doc" });
    expect(specs).toHaveLength(3);
    expect(specs[0].inputs).toEqual(["C:\\t\\1.png", "C:\\t\\2.png", "C:\\t\\3.png"]);
    expect(specs[0].options?.pdf?.outputName).toBe("meudoc");
    expect(specs[1]).toMatchObject({ inputs: ["C:\\t\\x.jpg"], target: "png" });
    expect(specs[2]).toMatchObject({ inputs: ["C:\\t\\r.docx"], target: "pdf" });
    expect(groups[0]).toHaveLength(3);
    // Per-file PDFs never carry the combined output name.
    const single = buildJobSpecs([mk("1.png", "image", IMG, "pdf"), mk("2.png", "image", IMG, "pdf")], { options, combinePdf: false });
    expect(single.specs.every((s) => s.options?.pdf?.outputName === undefined)).toBe(true);
  });

  it("does not combine a single image", () => {
    const { specs } = buildJobSpecs([mk("1.png", "image", IMG, "pdf")], { options, combinePdf: true });
    expect(specs[0].inputs).toHaveLength(1);
  });

  it("filters targets per file: invalid or missing targets are not sent", () => {
    const items = [
      mk("a.png", "image", IMG, "yaml"),
      mk("t.txt", "text", ["text"], null),
      mk("ok.png", "image", IMG, "webp"),
      mk("busy.png", "image", IMG, "webp"),
    ];
    const built = buildJobSpecs(items, { options, combinePdf: false, skip: (i) => i.info.name === "busy.png" });
    expect(built.specs.map((s) => s.inputs[0])).toEqual(["C:\\t\\ok.png"]);
    expect(built.missingTarget.map((i) => i.info.name)).toEqual(["a.png", "t.txt"]);
  });

  it("sanitises output names", () => {
    expect(sanitizeOutputName(' a/b\\c:*?"<>| . ')).toBe("abc");
  });
});
