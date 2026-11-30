import type {
  BatchId,
  ConvertOptions,
  Events,
  FileInfo,
  JobId,
  JobUpdate,
  TargetFormat,
} from "@/ipc/contract";
import { baseName } from "@/lib/format";

export const FINAL_STATES = ["done", "failed", "cancelled", "skipped"] as const;

export function isFinalState(state: JobUpdate["state"]): boolean {
  return (FINAL_STATES as readonly string[]).includes(state);
}

/** One row of the conversion queue. */
export interface QueueItem {
  /** Same as info.path (unique per queue). */
  id: string;
  info: FileInfo;
  /** Chosen target, or null when none chosen yet. Always one of info.targets. */
  target: TargetFormat | null;
  /** Job currently/last associated with this row. */
  jobId?: JobId;
}

export type BatchSummary = Events["batch.done"];

export interface QueueState {
  items: QueueItem[];
  /** All job updates seen, by id (latest wins). */
  jobs: Record<JobId, JobUpdate>;
  /** Summaries of finished batches that belong to this queue. */
  summaries: Record<BatchId, BatchSummary>;
  /** Most recent summary shown in the UI. */
  lastSummary: BatchSummary | null;
}

export const initialQueue: QueueState = { items: [], jobs: {}, summaries: {}, lastSummary: null };

export type QueueAction =
  | { type: "files.add"; files: FileInfo[]; defaultTarget?: TargetFormat | null }
  | { type: "files.remove"; ids: string[] }
  | { type: "files.clear" }
  | { type: "files.clearFinished" }
  | { type: "target.set"; id: string; target: TargetFormat | null }
  | { type: "target.setAll"; target: TargetFormat }
  | { type: "batch.started"; batchId: BatchId; jobIds: JobId[]; inputs: string[][] }
  | { type: "jobs.restore"; jobs: JobUpdate[] }
  | { type: "job.update"; update: JobUpdate }
  | { type: "batch.done"; summary: BatchSummary }
  /** Several actions applied in one render (event coalescing). */
  | { type: "multi"; actions: QueueAction[] };

/** True when a job is in a non-final state. */
export function isActive(job: JobUpdate | undefined): boolean {
  return !!job && !isFinalState(job.state);
}

function synthInfo(path: string, target: TargetFormat): FileInfo {
  const name = baseName(path);
  const dot = name.lastIndexOf(".");
  return {
    path, name, ext: dot >= 0 ? name.slice(dot + 1).toLowerCase() : "", size: 0, kind: "unknown",
    detectedFormat: null, targets: [target],
  };
}

export function queueReducer(state: QueueState, action: QueueAction): QueueState {
  switch (action.type) {
    case "files.add": {
      const seen = new Set(state.items.map((i) => i.id));
      const added: QueueItem[] = [];
      for (const f of action.files) {
        if (seen.has(f.path) || f.targets.length === 0) continue;
        seen.add(f.path);
        const dt = action.defaultTarget;
        // Targets always come from the native FileInfo; a default is applied only when valid for the file.
        const target = dt && f.targets.includes(dt) ? dt : f.targets.length === 1 ? f.targets[0] : null;
        added.push({ id: f.path, info: f, target });
      }
      return added.length ? { ...state, items: [...state.items, ...added] } : state;
    }
    case "files.remove": {
      const rm = new Set(action.ids);
      return { ...state, items: state.items.filter((i) => !rm.has(i.id)) };
    }
    case "files.clear":
      return { ...initialQueue };
    case "files.clearFinished":
      return {
        ...state,
        items: state.items.filter((i) => {
          const j = i.jobId ? state.jobs[i.jobId] : undefined;
          return !(j && isFinalState(j.state));
        }),
      };
    case "target.set":
      return {
        ...state,
        items: state.items.map((i) =>
          i.id === action.id && (action.target === null || i.info.targets.includes(action.target))
            ? { ...i, target: action.target }
            : i,
        ),
      };
    case "target.setAll":
      return {
        ...state,
        items: state.items.map((i) => {
          const j = i.jobId ? state.jobs[i.jobId] : undefined;
          if (isActive(j) || !i.info.targets.includes(action.target)) return i;
          return i.target === action.target ? i : { ...i, target: action.target };
        }),
      };
    case "batch.started": {
      const byPath = new Map<string, JobId>();
      action.jobIds.forEach((jid, k) => action.inputs[k]?.forEach((p) => byPath.set(p, jid)));
      return {
        ...state,
        lastSummary: null,
        items: state.items.map((i) => {
          const jid = byPath.get(i.id);
          return jid ? { ...i, jobId: jid } : i;
        }),
      };
    }
    case "jobs.restore": {
      const jobs = { ...state.jobs };
      const items = [...state.items];
      const index = new Map(items.map((it, k) => [it.id, k]));
      for (const u of action.jobs) {
        if (u.watchRuleId || u.tool) continue; // watch-rule and PDF-tool jobs never belong to the queue
        jobs[u.jobId] = u;
        for (const p of u.inputs) {
          const k = index.get(p);
          if (k === undefined) {
            index.set(p, items.length);
            items.push({ id: p, info: synthInfo(p, u.target), target: u.target, jobId: u.jobId });
          } else {
            items[k] = { ...items[k], jobId: u.jobId };
          }
        }
      }
      return { ...state, jobs, items };
    }
    case "job.update": {
      if (action.update.watchRuleId || action.update.tool) return state;
      const prev = state.jobs[action.update.jobId];
      // Never move a job backwards out of a final state (late/duplicate events).
      if (prev && isFinalState(prev.state)) return state;
      return { ...state, jobs: { ...state.jobs, [action.update.jobId]: action.update } };
    }
    case "multi":
      return action.actions.reduce(queueReducer, state);
    case "batch.done": {
      const mine = Object.values(state.jobs).some((j) => j.batchId === action.summary.batchId);
      if (!mine) return state;
      return {
        ...state,
        summaries: { ...state.summaries, [action.summary.batchId]: action.summary },
        lastSummary: action.summary,
      };
    }
  }
}

/** Per-row convenience: the job for an item. */
export function jobFor(state: QueueState, item: QueueItem): JobUpdate | undefined {
  return item.jobId ? state.jobs[item.jobId] : undefined;
}

export function activeBatchIds(state: QueueState): BatchId[] {
  const ids = new Set<BatchId>();
  const used = new Set(state.items.map((i) => i.jobId));
  for (const j of Object.values(state.jobs)) {
    if (isActive(j) && used.has(j.jobId)) ids.add(j.batchId);
  }
  return [...ids];
}

export type { ConvertOptions };
