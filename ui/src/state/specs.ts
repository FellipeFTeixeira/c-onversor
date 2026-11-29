import type { ConvertOptions, JobSpec, TargetFormat } from "@/ipc/contract";
import { IMAGE_TARGETS } from "@/lib/labels";
import type { QueueItem } from "./reducer";

/** Strips path separators and illegal characters; native appends ".pdf" when missing. */
export function sanitizeOutputName(name: string): string {
  return name.replace(/[\\/:*?"<>|]/g, "").replace(/[. ]+$/, "").trim();
}

/** Which option sections matter for converting `item` to `target`. */
export function optionSections(item: QueueItem, target: TargetFormat): (keyof ConvertOptions)[] {
  const out: (keyof ConvertOptions)[] = [];
  const kind = item.info.kind;
  if ((IMAGE_TARGETS as readonly string[]).includes(target)) out.push("image");
  if (target === "pdf" && kind === "image") out.push("image", "pdf");
  if (kind === "spreadsheet" && target !== "pdf") out.push("data");
  if (kind === "data" && target !== "text") out.push("data");
  if (target === "text") out.push("text");
  return [...new Set(out)];
}

export function pickOptions(all: ConvertOptions, sections: (keyof ConvertOptions)[]): ConvertOptions | undefined {
  const o: ConvertOptions = {};
  for (const s of sections) if (all[s]) (o as Record<string, unknown>)[s] = structuredClone(all[s]);
  return sections.length ? o : undefined;
}

export interface BuildOptions {
  options: ConvertOptions;
  combinePdf: boolean;
  /** Output name for the combined PDF (optional). */
  combinedName?: string;
  /** Skip these (e.g. rows that are currently running). */
  skip?: (item: QueueItem) => boolean;
}

export interface BuiltJobs {
  specs: JobSpec[];
  /** Items that went into each spec (same order as specs); needed to map jobIds back to rows. */
  groups: QueueItem[][];
  /** Rows without a (valid) target. */
  missingTarget: QueueItem[];
}

/** Items that can be combined into one PDF: images whose chosen target is pdf. */
export function combinable(items: QueueItem[]): QueueItem[] {
  return items.filter((i) => i.target === "pdf" && i.info.kind === "image" && i.info.targets.includes("pdf"));
}

export function buildJobSpecs(items: QueueItem[], opts: BuildOptions): BuiltJobs {
  const specs: JobSpec[] = [];
  const groups: QueueItem[][] = [];
  const missingTarget: QueueItem[] = [];
  const eligible: QueueItem[] = [];

  for (const it of items) {
    if (opts.skip?.(it)) continue;
    // Native is authoritative: never send a target outside the file's own list.
    if (!it.target || !it.info.targets.includes(it.target)) missingTarget.push(it);
    else eligible.push(it);
  }

  const toCombine = opts.combinePdf ? combinable(eligible) : [];
  const combineSet = toCombine.length >= 2 ? new Set(toCombine) : new Set<QueueItem>();
  let combinedAdded = false;

  for (const it of eligible) {
    if (combineSet.has(it)) {
      if (combinedAdded) continue;
      combinedAdded = true;
      const pdf = { ...opts.options.pdf };
      const name = sanitizeOutputName(opts.combinedName ?? "");
      if (name) pdf.outputName = name;
      else delete pdf.outputName;
      const merged: ConvertOptions = { ...pickOptions(opts.options, ["image"]), pdf };
      specs.push({ inputs: toCombine.map((i) => i.info.path), target: "pdf", options: merged });
      groups.push(toCombine);
      continue;
    }
    const target = it.target!;
    const options = pickOptions(opts.options, optionSections(it, target));
    if (options?.pdf) delete options.pdf.outputName;
    specs.push({ inputs: [it.info.path], target, ...(options ? { options } : {}) });
    groups.push([it]);
  }
  return { specs, groups, missingTarget };
}
