import { describe, expect, it } from "vitest";
import type { FileInfo, JobUpdate } from "@/ipc/contract";
import { activeBatchIds, initialQueue, queueReducer, type QueueAction, type QueueState } from "./reducer";

const file = (name: string, targets: FileInfo["targets"] = ["png", "jpg", "pdf"]): FileInfo => ({
  path: `C:\\t\\${name}`, name, ext: name.split(".").pop()!, size: 10, kind: "image", detectedFormat: "png", targets,
});
const upd = (jobId: string, state: JobUpdate["state"], extra: Partial<JobUpdate> = {}): JobUpdate => ({
  batchId: "b_1", jobId, inputs: [`C:\\t\\${jobId === "j_1" ? "a.png" : "b.png"}`], target: "jpg",
  state, progress: 0, stage: state, ...extra,
});
const run = (s: QueueState, ...a: QueueAction[]) => a.reduce(queueReducer, s);

describe("queue reducer", () => {
  const base = run(initialQueue,
    { type: "files.add", files: [file("a.png"), file("b.png"), file("a.png")] },
    { type: "target.setAll", target: "jpg" },
    { type: "batch.started", batchId: "b_1", jobIds: ["j_1", "j_2"], inputs: [["C:\\t\\a.png"], ["C:\\t\\b.png"]] });

  it("dedupes files and applies bulk target only where valid", () => {
    expect(base.items).toHaveLength(2);
    expect(base.items.every((i) => i.target === "jpg")).toBe(true);
    const s = run(initialQueue, { type: "files.add", files: [file("a.png"), file("n.txt", ["text"])] },
      { type: "target.setAll", target: "jpg" });
    expect(s.items.map((i) => i.target)).toEqual(["jpg", "text"]); // text-only file keeps its sole target
  });

  it("ignores a target that is not in the file's list", () => {
    const s = run(base, { type: "target.set", id: "C:\\t\\a.png", target: "yaml" });
    expect(s.items[0].target).toBe("jpg");
  });

  it("walks queued -> running -> done / failed / cancelled and emits batch summary", () => {
    let s = run(base,
      { type: "job.update", update: upd("j_1", "queued") },
      { type: "job.update", update: upd("j_2", "queued") });
    expect(activeBatchIds(s)).toEqual(["b_1"]);
    s = run(s, { type: "job.update", update: upd("j_1", "running", { progress: 0.4 }) });
    expect(s.jobs.j_1.state).toBe("running");
    s = run(s,
      { type: "job.update", update: upd("j_1", "done", { progress: 1, output: "C:\\t\\a.jpg" }) },
      { type: "job.update", update: upd("j_2", "failed", { error: { code: "decode_failed", message: "x" } }) });
    expect(s.jobs.j_1.output).toBe("C:\\t\\a.jpg");
    expect(s.jobs.j_2.error?.code).toBe("decode_failed");
    expect(activeBatchIds(s)).toEqual([]);
    // A late event cannot resurrect a final job.
    s = run(s, { type: "job.update", update: upd("j_1", "running") });
    expect(s.jobs.j_1.state).toBe("done");
    s = run(s, { type: "batch.done", summary: { batchId: "b_1", total: 2, done: 1, failed: 1, cancelled: 0, skipped: 0, durationMs: 900 } });
    expect(s.lastSummary).toMatchObject({ done: 1, failed: 1 });

    const c = run(base, { type: "job.update", update: upd("j_1", "queued") }, { type: "job.update", update: upd("j_1", "cancelled") });
    expect(c.jobs.j_1.state).toBe("cancelled");
  });

  it("ignores batch.done of batches that are not ours", () => {
    const s = run(base, { type: "batch.done", summary: { batchId: "b_99", total: 1, done: 1, failed: 0, cancelled: 0, skipped: 0, durationMs: 1 } });
    expect(s.lastSummary).toBeNull();
  });

  it("restores active jobs after a reload, creating rows for unknown inputs", () => {
    const s = run(initialQueue, { type: "jobs.restore", jobs: [upd("j_1", "running", { progress: 0.3 })] });
    expect(s.items).toHaveLength(1);
    expect(s.items[0]).toMatchObject({ id: "C:\\t\\a.png", jobId: "j_1", target: "jpg" });
    expect(s.jobs.j_1.progress).toBe(0.3);
  });
});

describe("watch-rule jobs", () => {
  const watchJob = (extra: Partial<JobUpdate> = {}): JobUpdate => ({
    batchId: "b_w1", jobId: "j_w1", inputs: ["C:\\t\\a.png"], target: "jpg", state: "running", progress: 0.2,
    stage: "process", watchRuleId: "w_1", ...extra,
  });

  it("jobs.restore with a watch job creates no row and stores nothing", () => {
    const s = run(initialQueue, { type: "jobs.restore", jobs: [watchJob()] });
    expect(s.items).toHaveLength(0);
    expect(s.jobs).toEqual({});
  });

  it("job.update / batch.started never attach watch jobs to rows; Cancelar ignores them", () => {
    let s = run(initialQueue, { type: "files.add", files: [file("a.png")] },
      { type: "job.update", update: watchJob() });
    expect(s.jobs).toEqual({});
    s = run(s, { type: "batch.started", batchId: "b_1", jobIds: ["j_1"], inputs: [["C:\\t\\a.png"]] },
      { type: "job.update", update: upd("j_1", "running") }, { type: "job.update", update: watchJob() });
    expect(activeBatchIds(s)).toEqual(["b_1"]);
  });
});
