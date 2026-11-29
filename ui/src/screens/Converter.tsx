import { useCallback, useMemo } from "react";
import type { TargetFormat } from "@/ipc/contract";
import { invoke, toIpcError } from "@/ipc/client";
import { Button, Check, Field, Panel, Select, TextInput } from "@/components/form";
import { FileList } from "@/components/FileList";
import { OptionsEditor, type Section } from "@/components/OptionsEditor";
import { CONFLICT_LABELS, errorText, TARGET_LABELS } from "@/lib/labels";
import { formatDuration } from "@/lib/format";
import { useApp } from "@/state/AppProvider";
import { isActive } from "@/state/reducer";
import { combinable, optionSections } from "@/state/specs";

const ALL_TARGETS = Object.keys(TARGET_LABELS) as TargetFormat[];

export default function Converter() {
  const {
    queue, dispatch, pick, convert, cancel, options, setOptions, combinePdf, setCombinePdf, combinedName, setCombinedName,
    settings, updateSettings, toast,
  } = useApp();
  const { items, jobs, lastSummary } = queue;

  const activeCount = useMemo(() => Object.values(jobs).filter(isActive).length, [jobs]);
  const finishedCount = useMemo(
    () => items.filter((i) => i.jobId && jobs[i.jobId] && !isActive(jobs[i.jobId])).length, [items, jobs]);

  const bulkTargets = useMemo(() => {
    const set = new Set<TargetFormat>();
    for (const it of items) it.info.targets.forEach((t) => set.add(t));
    return ALL_TARGETS.filter((t) => set.has(t));
  }, [items]);

  const sections = useMemo<Section[]>(() => {
    const s = new Set<Section>();
    for (const it of items) if (it.target && it.info.targets.includes(it.target)) optionSections(it, it.target).forEach((x) => s.add(x));
    return (["image", "pdf", "data", "text"] as Section[]).filter((x) => s.has(x));
  }, [items]);

  const canCombine = useMemo(() => combinable(items).length >= 2, [items]);

  const onTarget = useCallback((id: string, target: TargetFormat | null) => dispatch({ type: "target.set", id, target }), [dispatch]);
  const onRemove = useCallback((id: string) => dispatch({ type: "files.remove", ids: [id] }), [dispatch]);
  const onOpen = useCallback((path: string) => {
    invoke("shell.open", { path }).catch((e) => toast("error", errorText(toIpcError(e))));
  }, [toast]);
  const onReveal = useCallback((path: string) => {
    invoke("shell.reveal", { path }).catch((e) => toast("error", errorText(toIpcError(e))));
  }, [toast]);

  const output = settings?.output;
  // Opens the native folder dialog. Choosing a folder switches the output to "folder" mode;
  // cancelling keeps the previous mode (so "Em outra pasta" never sticks without a folder).
  const pickOutput = async () => {
    try {
      const r = await invoke("output.pickFolder", { initial: output?.folder ?? null });
      if (r.path) {
        const folder = r.path;
        await updateSettings((s) => { s.output = { ...s.output, mode: "folder", folder }; });
      }
    } catch (e) {
      toast("error", errorText(toIpcError(e)));
    }
  };
  const onOutputMode = (mode: "same_folder" | "folder") => {
    if (mode === "folder") void pickOutput();
    else void updateSettings((s) => { s.output = { ...s.output, mode }; });
  };

  return (
    <div className="flex flex-col gap-4 pb-24">
      <Panel>
        <div className="flex flex-col items-center gap-3 rounded-lg border-2 border-dashed border-white/25 px-4 py-8 text-center">
          <p className="text-lg font-semibold">Solte arquivos ou pastas aqui</p>
          <p className="text-xs text-white/55">Imagens, documentos, planilhas, dados (CSV, JSON, YAML) e texto. Tudo é convertido neste computador.</p>
          <div className="flex flex-wrap justify-center gap-2">
            <Button variant="primary" onClick={() => void pick("files")}>Adicionar arquivos</Button>
            <Button onClick={() => void pick("folder")}>Adicionar pasta</Button>
          </div>
        </div>
      </Panel>

      {items.length > 0 && (
        <Panel
          title={`Arquivos (${items.length.toLocaleString("pt-BR")})`}
          actions={
            <>
              <label className="flex items-center gap-2 text-xs text-white/70">
                Converter todos para
                <Select
                  aria-label="Converter todos para"
                  value=""
                  onChange={(e) => e.target.value && dispatch({ type: "target.setAll", target: e.target.value as TargetFormat })}
                  className="py-1 text-xs"
                >
                  <option value="">Escolha…</option>
                  {bulkTargets.map((t) => <option key={t} value={t}>{TARGET_LABELS[t]}</option>)}
                </Select>
              </label>
              <Button size="sm" disabled={finishedCount === 0} onClick={() => dispatch({ type: "files.clearFinished" })}>Limpar concluídos</Button>
              <Button size="sm" variant="danger" disabled={activeCount > 0} onClick={() => dispatch({ type: "files.clear" })}>Limpar tudo</Button>
            </>
          }
        >
          <FileList items={items} jobs={jobs} onTarget={onTarget} onRemove={onRemove} onOpen={onOpen} onReveal={onReveal} />
          {canCombine && (
            <div className="mt-3 flex flex-wrap items-end gap-4 rounded-lg border border-white/10 bg-white/5 p-3">
              <Check checked={combinePdf} onChange={setCombinePdf} label="Combinar em um único PDF"
                hint="As imagens com destino PDF viram páginas de um só arquivo, na ordem da lista." />
              {combinePdf && (
                <Field label="Nome do PDF combinado (opcional)" className="min-w-64 flex-1">
                  {(id) => <TextInput id={id} value={combinedName} maxLength={120} placeholder="ex.: fotos-da-viagem"
                    onChange={(e) => setCombinedName(e.target.value)} />}
                </Field>
              )}
            </div>
          )}
        </Panel>
      )}

      {sections.length > 0 && (
        <Panel title="Opções de conversão">
          <OptionsEditor value={options} onChange={setOptions} sections={sections} />
        </Panel>
      )}

      {output && (
        <Panel title="Saída">
          <div className="flex flex-wrap items-end gap-4">
            <Field label="Salvar em">
              {(id) => (
                <Select id={id} value={output.mode}
                  onChange={(e) => onOutputMode(e.target.value as "same_folder" | "folder")}>
                  <option value="same_folder">Na mesma pasta do original</option>
                  <option value="folder">Em outra pasta</option>
                </Select>
              )}
            </Field>
            {output.mode === "folder" && (
              <div className="flex min-w-64 flex-1 items-end gap-2">
                <Field label="Pasta de saída" className="flex-1">
                  {(id) => <TextInput id={id} readOnly value={output.folder ?? ""} placeholder="Nenhuma pasta escolhida" />}
                </Field>
                <Button onClick={() => void pickOutput()}>Escolher pasta</Button>
              </div>
            )}
            <Field label="Se o arquivo já existir">
              {(id) => (
                <Select id={id} value={output.conflict}
                  onChange={(e) => {
                    // Read the value now: the mutator runs later, after React has reset the controlled select.
                    const conflict = e.target.value as typeof output.conflict;
                    void updateSettings((s) => { s.output = { ...s.output, conflict }; });
                  }}>
                  {(Object.keys(CONFLICT_LABELS) as (keyof typeof CONFLICT_LABELS)[]).map((k) => <option key={k} value={k}>{CONFLICT_LABELS[k]}</option>)}
                </Select>
              )}
            </Field>
          </div>
        </Panel>
      )}

      <div className="sticky bottom-3 z-10 flex flex-wrap items-center gap-3 rounded-xl border border-white/15 bg-black/85 p-3 backdrop-blur-md">
        <Button variant="primary" disabled={items.length === 0} onClick={() => void convert()}>Converter</Button>
        <Button variant="danger" disabled={activeCount === 0} onClick={() => void cancel()}>Cancelar</Button>
        <p className="min-w-0 flex-1 text-sm text-white/75" aria-live="polite">
          {activeCount > 0
            ? `Convertendo… ${activeCount.toLocaleString("pt-BR")} em andamento.`
            : lastSummary
              ? `Lote concluído em ${formatDuration(lastSummary.durationMs)}: ${lastSummary.done} convertido(s), ${lastSummary.failed} com falha, ${lastSummary.cancelled} cancelado(s), ${lastSummary.skipped} ignorado(s) de ${lastSummary.total}.`
              : items.length === 0 ? "Adicione arquivos para começar." : "Escolha o formato de cada arquivo e clique em Converter."}
        </p>
      </div>
    </div>
  );
}
