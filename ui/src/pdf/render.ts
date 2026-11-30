/**
 * Page rendering cache + request queue for pdf.render.
 * - cached by path + page + width (LRU, bounded),
 * - at most MAX_IN_FLIGHT requests at the same time,
 * - requests nobody waits for any more are dropped before they start (scrolled away thumbnails).
 */
import { invoke } from "@/ipc/client";

export interface RenderResult { dataUrl: string; width: number; height: number }

const MAX_IN_FLIGHT = 4;
const MAX_CACHE = 300;

const cache = new Map<string, RenderResult>();
const queued: Task[] = [];
const byKey = new Map<string, Task>();
let running = 0;

interface Task {
  key: string;
  path: string;
  page: number;
  width: number;
  refs: number;
  started: boolean;
  resolve: (r: RenderResult) => void;
  reject: (e: unknown) => void;
  promise: Promise<RenderResult>;
}

export const RENDER_CANCELLED = Symbol("render-cancelled");

export function renderKey(path: string, page: number, width: number): string {
  return `${path}|${page}|${Math.round(width)}`;
}

export function peekRender(path: string, page: number, width: number): RenderResult | undefined {
  const k = renderKey(path, page, width);
  const hit = cache.get(k);
  if (hit) { cache.delete(k); cache.set(k, hit); }
  return hit;
}

/** Drops cached renders (all, or only one file's: use after the file changed on disk). */
export function clearRenderCache(path?: string): void {
  if (!path) { cache.clear(); return; }
  for (const k of [...cache.keys()]) if (k.startsWith(`${path}|`)) cache.delete(k);
}

function pump() {
  while (running < MAX_IN_FLIGHT && queued.length) {
    const t = queued.shift()!;
    if (t.refs <= 0) { byKey.delete(t.key); continue; }
    t.started = true;
    running++;
    invoke("pdf.render", { path: t.path, page: t.page, width: t.width })
      .then((r) => {
        cache.set(t.key, r);
        if (cache.size > MAX_CACHE) cache.delete(cache.keys().next().value!);
        t.resolve(r);
      }, t.reject)
      .finally(() => {
        running--;
        byKey.delete(t.key);
        pump();
      });
  }
}

/**
 * Asks for a render. `priority` puts the request at the front of the queue (the page being edited).
 * Call `cancel()` when the result is no longer needed.
 */
export function requestRender(path: string, page: number, width: number, priority = false): { promise: Promise<RenderResult>; cancel: () => void } {
  const w = Math.max(16, Math.min(4096, Math.round(width)));
  const key = renderKey(path, page, w);
  const hit = peekRender(path, page, w);
  if (hit) return { promise: Promise.resolve(hit), cancel: () => {} };
  let task = byKey.get(key);
  if (!task) {
    let resolve!: Task["resolve"], reject!: Task["reject"];
    const promise = new Promise<RenderResult>((res, rej) => { resolve = res; reject = rej; });
    promise.catch(() => {}); // never an unhandled rejection; consumers add their own handlers
    task = { key, path, page, width: w, refs: 0, started: false, resolve, reject, promise };
    byKey.set(key, task);
    if (priority) queued.unshift(task); else queued.push(task);
    queueMicrotask(pump);
  }
  task.refs++;
  const t = task;
  let done = false;
  return {
    promise: t.promise,
    cancel: () => {
      if (done) return;
      done = true;
      t.refs--;
      if (t.refs <= 0 && !t.started) {
        const i = queued.indexOf(t);
        if (i >= 0) queued.splice(i, 1);
        byKey.delete(t.key);
        t.reject(RENDER_CANCELLED);
      }
    },
  };
}
