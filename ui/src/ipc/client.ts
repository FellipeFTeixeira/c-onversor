import {
  PROTOCOL_VERSION,
  type AppEvent,
  type CommandName,
  type DropMessage,
  type ErrorCode,
  type FilePurpose,
  type EventName,
  type Events,
  type IpcError,
  type Req,
  type Res,
} from "./contract";

/** A function that executes a command; the mock registers one when running outside the host. */
export type Transport = (cmd: string, payload: unknown) => Promise<unknown>;

type Handler<E extends EventName> = (data: Events[E]) => void;

const listeners = new Map<EventName, Set<Handler<EventName>>>();
let mockTransport: Transport | null = null;

/** True when running inside the native host (flag injected before page scripts). */
export function isNative(): boolean {
  return typeof window !== "undefined" && window.__CONVERSOR_NATIVE__ !== undefined;
}

/** Turns anything thrown/rejected by the transport into an IpcError. */
export function toIpcError(e: unknown): IpcError {
  if (e && typeof e === "object" && typeof (e as { code?: unknown }).code === "string") {
    const o = e as { code: ErrorCode; message?: unknown; details?: IpcError["details"] };
    const err: IpcError = { code: o.code, message: typeof o.message === "string" ? o.message : String(o.code) };
    if (o.details) err.details = o.details;
    return err;
  }
  if (typeof e === "string") {
    // Some hosts reject with a JSON string.
    try {
      const parsed: unknown = JSON.parse(e);
      if (parsed && typeof parsed === "object") return toIpcError(parsed);
    } catch {
      /* not JSON */
    }
    return { code: "internal", message: e };
  }
  return { code: "internal", message: e instanceof Error ? e.message : String(e) };
}

export function isIpcError(e: unknown): e is IpcError {
  return !!e && typeof e === "object" && typeof (e as { code?: unknown }).code === "string";
}

/** Delivers an event to every subscriber. Installed as window.__conversor_emit. */
export function dispatchEvent(ev: AppEvent): void {
  const set = listeners.get(ev.type);
  if (!set) return;
  for (const h of [...set]) {
    try {
      (h as Handler<typeof ev.type>)(ev.data as never);
    } catch (err) {
      console.error("event handler failed", ev.type, err);
    }
  }
}

/** Subscribes to a native event. Returns the unsubscribe function. */
export function on<E extends EventName>(type: E, handler: Handler<E>): () => void {
  let set = listeners.get(type);
  if (!set) listeners.set(type, (set = new Set()));
  set.add(handler as Handler<EventName>);
  return () => {
    set!.delete(handler as Handler<EventName>);
  };
}

/** Must run BEFORE the first app.ready (the host buffers events until then). */
export function installEmit(): void {
  window.__conversor_emit = dispatchEvent;
}

export function setMockTransport(t: Transport | null): void {
  mockTransport = t;
}

async function waitForNativeIpc(timeoutMs = 2000): Promise<NonNullable<Window["conversor_ipc"]>> {
  const start = Date.now();
  while (typeof window.conversor_ipc !== "function") {
    if (Date.now() - start > timeoutMs) {
      throw { code: "internal", message: "conversor_ipc not available" } satisfies IpcError;
    }
    await new Promise((r) => setTimeout(r, 25));
  }
  return window.conversor_ipc;
}

export async function invoke<C extends CommandName>(cmd: C, payload: Req<C>): Promise<Res<C>> {
  try {
    if (isNative()) {
      const ipc = await waitForNativeIpc();
      return (await ipc(cmd, payload)) as Res<C>;
    }
    if (mockTransport) return (await mockTransport(cmd, payload)) as Res<C>;
    throw { code: "internal", message: "no transport (not native, mock disabled)" } satisfies IpcError;
  } catch (e) {
    throw toIpcError(e);
  }
}

/** Mock is allowed in dev builds or with ?mock=1, and never inside the host. */
export function mockAllowed(): boolean {
  if (isNative()) return false;
  return import.meta.env.DEV || new URLSearchParams(window.location.search).get("mock") === "1";
}

let initPromise: Promise<void> | null = null;

/** Installs the emit hook and, when not native, the mock transport. Idempotent. */
export function initIpc(): Promise<void> {
  initPromise ??= (async () => {
    installEmit();
    if (!isNative() && mockAllowed()) {
      const { installMock } = await import("./mock");
      installMock();
    }
  })();
  return initPromise;
}

// ---------------------------------------------------------------------------
// Drag & drop (contract section 5)
// ---------------------------------------------------------------------------

export function canPostDrop(): boolean {
  return isNative() && typeof window.chrome?.webview?.postMessageWithAdditionalObjects === "function";
}

let dropCounter = 0;

/**
 * Sends the dropped File objects to the host. Returns the dropId to correlate with the
 * `files.received` event, or null if the host API is unavailable.
 */
export function postDrop(files: ArrayLike<unknown>, recursive = true, purpose?: FilePurpose): string | null {
  if (!canPostDrop()) return null;
  const dropId = `d_${Date.now().toString(36)}_${++dropCounter}`;
  const msg: DropMessage = { conversor: "drop", dropId, recursive, ...(purpose === "pdf" ? { purpose } : {}) };
  window.chrome!.webview!.postMessageWithAdditionalObjects!(JSON.stringify(msg), files);
  return dropId;
}

export { PROTOCOL_VERSION };
