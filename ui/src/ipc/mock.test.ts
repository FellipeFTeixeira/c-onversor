import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";
import type { AppEvent, JobUpdate, Settings } from "./contract";
import { createMock, classify } from "./mock";

describe("mock host", () => {
  let events: AppEvent[];
  let mock: ReturnType<typeof createMock>;
  const call = async (cmd: string, payload: unknown = {}) => {
    const p = mock.transport(cmd, payload);
    p.catch(() => {}); // avoid unhandled-rejection noise; callers still observe it
    await vi.advanceTimersByTimeAsync(10); // transport resolves on a timer
    return p;
  };
  const flush = (ms: number) => vi.advanceTimersByTimeAsync(ms);

  beforeEach(() => {
    vi.useFakeTimers();
    events = [];
    mock = createMock({ emit: (e) => events.push(e), speed: 0.1 });
  });
  afterEach(() => {
    mock.dispose();
    vi.useRealTimers();
  });

  const updates = () => events.filter((e) => e.type === "job.update").map((e) => e.data as JobUpdate);

  it("classifies files per contract section 4", () => {
    expect(classify("a.jpeg").targets).toEqual(["png", "jpg", "webp", "bmp", "gif", "tiff", "ico", "pdf"]);
    expect(classify("a.docx")).toMatchObject({ kind: "document", targets: ["pdf"] });
    expect(classify("a.json").targets).toEqual(["csv", "xlsx", "yaml", "text"]);
    expect(classify("a.exe").targets).toEqual([]);
  });

  it("emits job.update transitions and batch.done; *erro* files fail with decode_failed", async () => {
    const ready = (await call("app.ready", { protocol: 1 })) as { settings: unknown };
    expect(ready.settings).toBeTruthy();
    const { batchId, jobIds } = (await call("convert.start", {
      jobs: [
        { inputs: ["C:\\mock\\ok.png"], target: "jpg" },
        { inputs: ["C:\\mock\\foto-erro.png"], target: "webp" },
        { inputs: ["C:\\mock\\doc.docx"], target: "pdf" },
      ],
      output: { mode: "same_folder", conflict: "rename" },
    })) as { batchId: string; jobIds: string[] };
    expect(jobIds).toHaveLength(3);
    await flush(5000);

    const last = (id: string) => updates().filter((u) => u.jobId === id).at(-1)!;
    expect(updates().filter((u) => u.jobId === jobIds[0]).map((u) => u.state)).toContain("running");
    expect(last(jobIds[0])).toMatchObject({ state: "done", output: "C:\\mock\\ok.jpg" });
    expect(last(jobIds[1])).toMatchObject({ state: "failed", error: { code: "decode_failed" } });
    expect(last(jobIds[2]).state).toBe("done");
    // LibreOffice jobs have indeterminate progress.
    expect(updates().filter((u) => u.jobId === jobIds[2]).every((u) => u.progress === null)).toBe(true);

    const done = events.find((e) => e.type === "batch.done");
    expect(done?.data).toMatchObject({ batchId, total: 3, done: 2, failed: 1, cancelled: 0 });
  });

  it("cancels queued and running jobs and still emits batch.done", async () => {
    const files = ["a", "b", "c", "d"].map((n) => `C:\\mock\\${n}.png`);
    const { batchId } = (await call("convert.start", {
      jobs: files.map((f) => ({ inputs: [f], target: "png" })),
      output: { mode: "same_folder", conflict: "rename" },
    })) as { batchId: string };
    await flush(150);
    const res = (await call("convert.cancel", { batchId })) as { cancelled: number };
    expect(res.cancelled).toBe(4);
    await flush(500);
    const done = events.find((e) => e.type === "batch.done")!.data as { cancelled: number; total: number };
    expect(done).toMatchObject({ total: 4, cancelled: 4 });
  });

  it("rejects targets outside the file's list and protocol mismatches", async () => {
    await expect(call("convert.start", {
      jobs: [{ inputs: ["C:\\mock\\a.png"], target: "yaml" }], output: { mode: "same_folder", conflict: "rename" },
    })).rejects.toMatchObject({ code: "unsupported_conversion" });
    await expect(call("app.ready", { protocol: 2 })).rejects.toMatchObject({ code: "protocol_mismatch" });
  });

  it("keeps settings in memory, assigns watch rule ids and toggles the context menu", async () => {
    const s = (await call("settings.get")) as Settings;
    s.watchRules.push({
      id: "", name: "Capturas", enabled: true, folder: "C:\\mock\\caps", recursive: false, include: [],
      target: "jpg", output: { mode: "folder", folder: "C:\\mock\\caps\\convertidos", conflict: "rename" },
    });
    const saved = (await call("settings.set", { settings: s })) as Settings;
    expect(saved.watchRules[0].id).toMatch(/^w_/);
    expect(events.some((e) => e.type === "watch.event" && e.data.kind === "started")).toBe(true);
    expect(await call("shell.contextMenu.set", { enabled: true })).toEqual({ registered: true });
    const caps = (await call("app.getCapabilities")) as { contextMenu: { registered: boolean } };
    expect(caps.contextMenu.registered).toBe(true);
  });
});
