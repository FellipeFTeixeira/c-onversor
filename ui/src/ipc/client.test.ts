import { afterEach, beforeEach, describe, expect, it, vi } from "vitest";

async function load() {
  vi.resetModules();
  return await import("./client");
}

describe("ipc client (native mode faked)", () => {
  beforeEach(() => {
    window.__CONVERSOR_NATIVE__ = { protocol: 1, version: "0.0.0", devMode: true };
  });
  afterEach(() => {
    delete window.__CONVERSOR_NATIVE__;
    delete window.conversor_ipc;
    delete window.__conversor_emit;
    vi.useRealTimers();
  });

  it("resolves with the host response and forwards cmd + payload", async () => {
    const ipc = vi.fn().mockResolvedValue({ path: "C:\\x" });
    window.conversor_ipc = ipc;
    const { invoke, isNative } = await load();
    expect(isNative()).toBe(true);
    await expect(invoke("output.pickFolder", { initial: null })).resolves.toEqual({ path: "C:\\x" });
    expect(ipc).toHaveBeenCalledWith("output.pickFolder", { initial: null });
  });

  it("normalises rejections to IpcError", async () => {
    window.conversor_ipc = vi.fn().mockRejectedValue({ code: "not_found", message: "nope", details: { path: "C:\\a" } });
    const { invoke } = await load();
    await expect(invoke("shell.reveal", { path: "C:\\a" })).rejects.toEqual({
      code: "not_found", message: "nope", details: { path: "C:\\a" },
    });
    window.conversor_ipc = vi.fn().mockRejectedValue(new Error("boom"));
    await expect(invoke("shell.reveal", { path: "C:\\a" })).rejects.toMatchObject({ code: "internal", message: "boom" });
    window.conversor_ipc = vi.fn().mockRejectedValue('{"code":"busy","message":"b"}');
    await expect(invoke("shell.reveal", { path: "C:\\a" })).rejects.toMatchObject({ code: "busy" });
  });

  it("waits for conversor_ipc to appear (up to 2 s)", async () => {
    vi.useFakeTimers();
    const { invoke } = await load();
    const p = invoke("app.getCapabilities", {});
    await vi.advanceTimersByTimeAsync(500);
    window.conversor_ipc = vi.fn().mockResolvedValue({ ok: 1 });
    await vi.advanceTimersByTimeAsync(100);
    await expect(p).resolves.toEqual({ ok: 1 });
  });

  it("gives up after 2 s with an internal IpcError", async () => {
    vi.useFakeTimers();
    const { invoke } = await load();
    const p = invoke("app.getCapabilities", {});
    const assertion = expect(p).rejects.toMatchObject({ code: "internal" });
    await vi.advanceTimersByTimeAsync(2500);
    await assertion;
  });

  it("dispatches host events to subscribers and supports unsubscribe", async () => {
    const { on, installEmit } = await load();
    installEmit();
    const h = vi.fn();
    const off = on("job.update", h);
    const update = {
      batchId: "b_1", jobId: "j_1", inputs: ["C:\\a.png"], target: "jpg" as const,
      state: "running" as const, progress: 0.5, stage: "process",
    };
    window.__conversor_emit!({ type: "job.update", data: update });
    expect(h).toHaveBeenCalledWith(update);
    off();
    window.__conversor_emit!({ type: "job.update", data: update });
    expect(h).toHaveBeenCalledTimes(1);
  });

  it("posts drops with the dropId and files, only when the API exists", async () => {
    const { postDrop, canPostDrop } = await load();
    expect(canPostDrop()).toBe(false);
    expect(postDrop([])).toBeNull();
    const post = vi.fn();
    window.chrome = { webview: { postMessage: vi.fn(), postMessageWithAdditionalObjects: post } };
    const files = [{ name: "a.png" }];
    const id = postDrop(files)!;
    expect(id).toMatch(/^d_/);
    expect(JSON.parse(post.mock.calls[0][0])).toEqual({ conversor: "drop", dropId: id, recursive: true });
    expect(post.mock.calls[0][1]).toBe(files);
    delete window.chrome;
  });
});
