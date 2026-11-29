import { useState } from "react";
import type { ConvertOptions, TargetFormat, WatchRule } from "@/ipc/contract";
import { invoke, toIpcError } from "@/ipc/client";
import { Button, Check, Chip, Field, Panel, Select, TextInput } from "@/components/form";
import { OptionsEditor, type Section } from "@/components/OptionsEditor";
import { CONFLICT_LABELS, errorText, TARGET_LABELS, WATCH_EVENT_LABELS, watchStatusText } from "@/lib/labels";
import { baseName, formatTime } from "@/lib/format";
import { useApp } from "@/state/AppProvider";
import { IMAGE_TARGETS } from "@/lib/labels";

const ALL_TARGETS = Object.keys(TARGET_LABELS) as TargetFormat[];

function sectionsForTarget(t: TargetFormat): Section[] {
  if ((IMAGE_TARGETS as readonly string[]).includes(t)) return ["image"];
  if (t === "pdf") return ["image", "pdf"];
  if (t === "text") return ["text"];
  return ["data"];
}

function blankRule(defaults: ConvertOptions): WatchRule {
  return {
    id: "", name: "", enabled: true, folder: "", recursive: false, include: [], target: "jpg",
    options: structuredClone(defaults),
    output: { mode: "folder", folder: null, conflict: "rename" },
  };
}

function parseGlobs(s: string): string[] {
  return s.split(/[,;\n]/).map((x) => x.trim()).filter(Boolean);
}

function RuleForm({ initial, onCancel, onSave }: {
  initial: WatchRule; onCancel: () => void; onSave: (r: WatchRule) => Promise<boolean>;
}) {
  const { toast } = useApp();
  const [rule, setRule] = useState<WatchRule>(initial);
  const [globs, setGlobs] = useState(initial.include.join(", "));
  const [busy, setBusy] = useState(false);
  const patch = (p: Partial<WatchRule>) => setRule((r) => ({ ...r, ...p }));

  const pickFolder = async (which: "folder" | "out") => {
    try {
      const cur = which === "folder" ? rule.folder : rule.output.folder;
      const r = await invoke("output.pickFolder", { initial: cur || null });
      if (!r.path) return;
      if (which === "folder") patch({ folder: r.path });
      else patch({ output: { ...rule.output, mode: "folder", folder: r.path } });
    } catch (e) {
      toast("error", errorText(toIpcError(e)));
    }
  };

  const submit = async () => {
    const name = rule.name.trim();
    if (!name) return toast("warn", "Dê um nome à regra.");
    if (!rule.folder) return toast("warn", "Escolha a pasta a ser monitorada.");
    let output = rule.output;
    // Contract default: <folder>\convertidos when no explicit output folder was chosen.
    if (output.mode === "folder" && !output.folder) output = { ...output, folder: `${rule.folder}\\convertidos` };
    setBusy(true);
    const ok = await onSave({ ...rule, name, include: parseGlobs(globs), output });
    setBusy(false);
    if (!ok) return;
  };

  return (
    <Panel title={initial.id ? "Editar regra" : "Nova regra"}>
      <form className="grid gap-4" onSubmit={(e) => { e.preventDefault(); void submit(); }}>
        <div className="grid gap-3 md:grid-cols-2">
          <Field label="Nome da regra">
            {(id) => <TextInput id={id} value={rule.name} maxLength={80} onChange={(e) => patch({ name: e.target.value })} placeholder="ex.: Capturas de tela" />}
          </Field>
          <Field label="Converter para" hint="Arquivos que não puderem ser convertidos para este formato serão ignorados (ou registrados como falha, se combinarem com um padrão incluído).">
            {(id) => (
              <Select id={id} value={rule.target} onChange={(e) => patch({ target: e.target.value as TargetFormat })}>
                {ALL_TARGETS.map((t) => <option key={t} value={t}>{TARGET_LABELS[t]}</option>)}
              </Select>
            )}
          </Field>
          <div className="flex items-end gap-2">
            <Field label="Pasta monitorada" className="flex-1">
              {(id) => <TextInput id={id} readOnly value={rule.folder} placeholder="Nenhuma pasta escolhida" />}
            </Field>
            <Button onClick={() => void pickFolder("folder")}>Escolher pasta</Button>
          </div>
          <Field label="Filtros de nome (separados por vírgula)" hint="Use * e ?. Vazio = todos os formatos suportados.">
            {(id) => <TextInput id={id} value={globs} onChange={(e) => setGlobs(e.target.value)} placeholder="*.heic, *.png" />}
          </Field>
        </div>
        <div className="flex flex-wrap gap-6">
          <Check checked={rule.recursive} onChange={(v) => patch({ recursive: v })} label="Incluir subpastas" />
          <Check checked={rule.enabled} onChange={(v) => patch({ enabled: v })} label="Regra ativada" />
        </div>

        <div className="flex flex-wrap items-end gap-4">
          <Field label="Salvar convertidos em">
            {(id) => (
              <Select id={id} value={rule.output.mode} onChange={(e) => patch({ output: { ...rule.output, mode: e.target.value as "same_folder" | "folder" } })}>
                <option value="folder">Em uma pasta</option>
                <option value="same_folder">Na mesma pasta do original</option>
              </Select>
            )}
          </Field>
          {rule.output.mode === "folder" && (
            <div className="flex min-w-64 flex-1 items-end gap-2">
              <Field label="Pasta de saída" className="flex-1" hint="Padrão: subpasta \convertidos dentro da pasta monitorada.">
                {(id) => <TextInput id={id} readOnly value={rule.output.folder ?? ""} placeholder={rule.folder ? `${rule.folder}\\convertidos` : ""} />}
              </Field>
              <Button onClick={() => void pickFolder("out")}>Escolher pasta</Button>
            </div>
          )}
          <Field label="Se o arquivo já existir">
            {(id) => (
              <Select id={id} value={rule.output.conflict} onChange={(e) => patch({ output: { ...rule.output, conflict: e.target.value as WatchRule["output"]["conflict"] } })}>
                {(Object.keys(CONFLICT_LABELS) as (keyof typeof CONFLICT_LABELS)[]).map((k) => <option key={k} value={k}>{CONFLICT_LABELS[k]}</option>)}
              </Select>
            )}
          </Field>
        </div>

        <OptionsEditor value={rule.options ?? {}} onChange={(o) => patch({ options: o })} sections={sectionsForTarget(rule.target)} />

        <div className="flex gap-2">
          <Button type="submit" variant="primary" disabled={busy}>Salvar regra</Button>
          <Button onClick={onCancel}>Cancelar</Button>
        </div>
      </form>
    </Panel>
  );
}

export default function Watch() {
  const { settings, updateSettings, watchStatus, watchLog, toast } = useApp();
  const [editing, setEditing] = useState<WatchRule | null>(null);
  const [confirming, setConfirming] = useState<string | null>(null);
  if (!settings) return null;
  const rules = settings.watchRules;

  const save = async (r: WatchRule): Promise<boolean> => {
    const saved = await updateSettings((s) => {
      const k = r.id ? s.watchRules.findIndex((x) => x.id === r.id) : -1;
      if (k >= 0) s.watchRules[k] = r; else s.watchRules.push(r);
    });
    if (saved) { setEditing(null); toast("success", "Regra salva."); }
    return !!saved;
  };
  const toggle = (r: WatchRule) => void updateSettings((s) => {
    const x = s.watchRules.find((y) => y.id === r.id);
    if (x) x.enabled = !x.enabled;
  });
  const remove = (r: WatchRule) => {
    // Two-step inline confirmation (native JS dialogs are not reliable inside the host).
    if (confirming !== r.id) { setConfirming(r.id); return; }
    setConfirming(null);
    void updateSettings((s) => { s.watchRules = s.watchRules.filter((x) => x.id !== r.id); });
  };

  return (
    <div className="flex flex-col gap-4 pb-8">
      <Panel
        title="Pastas monitoradas"
        actions={<Button variant="primary" onClick={() => setEditing(blankRule(settings.defaults as ConvertOptions))}>Nova regra</Button>}
      >
        <p className="mb-3 text-xs text-white/55">
          Arquivos novos que aparecerem nestas pastas são convertidos automaticamente. O monitoramento só funciona enquanto o C-onversor estiver aberto; arquivos que já estavam na pasta não são convertidos.
        </p>
        {rules.length === 0 ? (
          <p className="rounded-lg border border-dashed border-white/20 p-6 text-center text-sm text-white/60">Nenhuma regra criada ainda.</p>
        ) : (
          <ul className="flex flex-col gap-2">
            {rules.map((r) => {
              const st = watchStatus[r.id];
              const live = r.enabled && st?.active;
              return (
                <li key={r.id} className="rounded-lg border border-white/10 bg-white/5 p-3">
                  <div className="flex flex-wrap items-center gap-3">
                    <div className="min-w-0 flex-1">
                      <p className="truncate text-sm font-semibold">{r.name}</p>
                      <p className="truncate text-xs text-white/55" title={r.folder}>{r.folder} → {TARGET_LABELS[r.target]}{r.recursive ? " · subpastas" : ""}</p>
                      {r.include.length > 0 && <p className="truncate text-[11px] text-white/45">Filtros: {r.include.join(", ")}</p>}
                    </div>
                    <Chip tone={st?.error ? "bad" : live ? "ok" : "neutral"}>{watchStatusText(st, r.enabled)}</Chip>
                    <span className="text-xs text-white/60" title="Convertidos / falhas / último evento">
                      {st?.processed ?? 0} ok · {st?.failed ?? 0} falhas · {formatTime(st?.lastEventAt ?? null)}
                    </span>
                    <div className="flex gap-1">
                      <Button size="sm" onClick={() => toggle(r)}>{r.enabled ? "Desativar" : "Ativar"}</Button>
                      <Button size="sm" onClick={() => setEditing(structuredClone(r))}>Editar</Button>
                      <Button size="sm" variant="danger" onClick={() => remove(r)} onBlur={() => setConfirming(null)}>{confirming === r.id ? "Confirmar exclusão" : "Excluir"}</Button>
                    </div>
                  </div>
                </li>
              );
            })}
          </ul>
        )}
      </Panel>

      {editing && <RuleForm key={editing.id || "new"} initial={editing} onCancel={() => setEditing(null)} onSave={save} />}

      <Panel title="Eventos recentes">
        {watchLog.length === 0 ? (
          <p className="text-sm text-white/50">Nenhum evento ainda.</p>
        ) : (
          <ul className="max-h-72 overflow-y-auto text-xs" aria-label="Eventos recentes">
            {watchLog.slice(0, 50).map((ev) => {
              const rule = rules.find((r) => r.id === ev.ruleId);
              const bad = ev.kind === "failed" || ev.kind === "error";
              return (
                <li key={ev.id} className="flex gap-3 border-b border-white/5 py-1.5">
                  <time className="w-16 shrink-0 text-white/45">{new Date(ev.at).toLocaleTimeString("pt-BR")}</time>
                  <span className="w-28 shrink-0 truncate text-white/70" title={rule?.name}>{rule?.name ?? ev.ruleId}</span>
                  <span className={bad ? "w-44 shrink-0 text-[#ff6188]" : "w-44 shrink-0 text-[#fc9867]"}>{WATCH_EVENT_LABELS[ev.kind]}</span>
                  <span className="min-w-0 flex-1 truncate text-white/60" title={ev.path}>
                    {ev.path ? baseName(ev.path) : ""}{ev.error ? ` — ${errorText(ev.error)}` : ""}
                  </span>
                </li>
              );
            })}
          </ul>
        )}
      </Panel>
    </div>
  );
}
