import { memo, useEffect, useRef, useState } from "react";
import type { JobUpdate, TargetFormat } from "@/ipc/contract";
import { errorText, KIND_LABELS, STAGE_LABELS, STATE_LABELS, TARGET_LABELS, warningText } from "@/lib/labels";
import { formatBytes } from "@/lib/format";
import type { QueueItem } from "@/state/reducer";
import { Button, Chip, ProgressBar, Select } from "./form";

/** Fixed row height keeps windowing trivial and cheap. */
export const ROW_H = 78;
const VIEWPORT_MAX = 468;
const OVERSCAN = 6;

const TONES: Record<string, "neutral" | "info" | "ok" | "bad" | "warn"> = {
  idle: "neutral", queued: "neutral", running: "info", done: "ok", failed: "bad", cancelled: "warn", skipped: "warn",
};

interface RowProps {
  item: QueueItem;
  job: JobUpdate | undefined;
  /** Rows combined into one PDF share a single job; this marks them. */
  combined: boolean;
  onTarget: (id: string, t: TargetFormat | null) => void;
  onRemove: (id: string) => void;
  onOpen: (path: string) => void;
  onReveal: (path: string) => void;
}

const Row = memo(function Row({ item, job, combined, onTarget, onRemove, onOpen, onReveal }: RowProps) {
  const state = job?.state ?? "idle";
  const active = job && (job.state === "queued" || job.state === "running");
  const info = item.info;
  const output = job?.state === "done" ? job.output : undefined;
  return (
    <div className="flex h-full flex-col justify-center gap-1.5 border-b border-white/5 px-3">
      <div className="flex items-center gap-3">
        <div className="min-w-0 flex-1">
          <div className="truncate text-sm font-semibold" title={info.path}>{info.name}</div>
          <div className="truncate text-[11px] text-white/50">
            {info.detectedFormat ? info.detectedFormat.toUpperCase() : info.ext.toUpperCase() || "?"} · {KIND_LABELS[info.kind]} · {formatBytes(info.size)}
            {combined && " · PDF combinado"}
          </div>
        </div>
        <Select
          aria-label={`Converter ${info.name} para`}
          value={item.target ?? ""}
          disabled={!!active}
          onChange={(e) => onTarget(item.id, (e.target.value || null) as TargetFormat | null)}
          className="w-44 shrink-0 py-1 text-xs"
        >
          <option value="">Escolha…</option>
          {info.targets.map((t) => <option key={t} value={t}>{TARGET_LABELS[t]}</option>)}
        </Select>
        <Chip tone={TONES[state]} className="w-24 shrink-0 text-center">{STATE_LABELS[state]}</Chip>
        <div className="flex shrink-0 gap-1">
          {output && <Button size="sm" variant="ghost" onClick={() => onOpen(output)} aria-label={`Abrir ${info.name} convertido`}>Abrir</Button>}
          <Button size="sm" variant="ghost" onClick={() => onReveal(output ?? info.path)} aria-label={`Mostrar ${info.name} na pasta`}>Mostrar na pasta</Button>
          <Button size="sm" variant="ghost" disabled={!!active} onClick={() => onRemove(item.id)} aria-label={`Remover ${info.name} da lista`}>Remover</Button>
        </div>
      </div>
      <div className="h-6 min-w-0">
        {active && job && (
          <div className="flex items-center gap-2">
            <ProgressBar value={job.state === "queued" ? 0 : job.progress} label={`Progresso de ${info.name}`} />
            <span className="w-24 shrink-0 text-right text-[11px] text-white/60">
              {job.state === "running" ? STAGE_LABELS[job.stage] ?? job.stage : ""}
              {job.state === "running" && job.progress !== null ? ` ${Math.round(job.progress * 100)}%` : ""}
            </span>
          </div>
        )}
        {job?.state === "failed" && (
          <p className="truncate text-xs text-[#ff6188]" title={job.error?.message}>{errorText(job.error)}</p>
        )}
        {job?.state === "done" && (
          <p className="truncate text-xs text-white/60" title={output}>
            {job.warnings?.length ? <span className="text-[#ffd866]">{job.warnings.map(warningText).join(" ")} </span> : null}
            {output}
          </p>
        )}
        {(job?.state === "cancelled" || job?.state === "skipped") && (
          <p className="truncate text-xs text-white/50">{job.state === "cancelled" ? "Conversão cancelada." : "Arquivo já existe; ignorado."}</p>
        )}
      </div>
    </div>
  );
});

export function FileList({ items, jobs, onTarget, onRemove, onOpen, onReveal }: {
  items: QueueItem[];
  jobs: Record<string, JobUpdate>;
  onTarget: RowProps["onTarget"];
  onRemove: RowProps["onRemove"];
  onOpen: RowProps["onOpen"];
  onReveal: RowProps["onReveal"];
}) {
  const ref = useRef<HTMLDivElement>(null);
  const [top, setTop] = useState(0);
  const total = items.length * ROW_H;
  const height = Math.min(total, VIEWPORT_MAX);

  // Keep the scroll position valid when rows are removed.
  useEffect(() => {
    const el = ref.current;
    if (el && el.scrollTop > Math.max(0, total - height)) el.scrollTop = Math.max(0, total - height);
  }, [total, height]);

  const first = Math.max(0, Math.floor(top / ROW_H) - OVERSCAN);
  const last = Math.min(items.length, Math.ceil((top + height) / ROW_H) + OVERSCAN);
  const rows = [];
  for (let i = first; i < last; i++) {
    const it = items[i];
    const job = it.jobId ? jobs[it.jobId] : undefined;
    rows.push(
      <div
        key={it.id} role="listitem" aria-posinset={i + 1} aria-setsize={items.length}
        style={{ position: "absolute", top: i * ROW_H, left: 0, right: 0, height: ROW_H }}
      >
        <Row item={it} job={job} combined={!!job && job.inputs.length > 1} onTarget={onTarget} onRemove={onRemove} onOpen={onOpen} onReveal={onReveal} />
      </div>,
    );
  }

  return (
    <div
      ref={ref} role="list" aria-label="Arquivos para converter" tabIndex={-1}
      onScroll={(e) => setTop(e.currentTarget.scrollTop)}
      style={{ height, overflowY: "auto", position: "relative" }}
      className="rounded-lg border border-white/10 bg-black/30"
    >
      <div style={{ height: total, position: "relative" }}>{rows}</div>
    </div>
  );
}
