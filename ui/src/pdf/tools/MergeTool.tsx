import { useEffect, useRef, useState } from "react";
import type { FileInfo, IpcError, PdfInfo } from "@/ipc/contract";
import { invoke, toIpcError } from "@/ipc/client";
import { Button, Field, Panel, TextInput } from "@/components/form";
import { errorText } from "@/lib/labels";
import { formatBytes } from "@/lib/format";
import { cn } from "@/lib/utils";
import { buildMerge } from "../ops";
import { markClass, OutputSection, PdfPicker, RunBar, useSortable, usePdfRun } from "../common";

interface Entry { uid: number; file: FileInfo; info?: PdfInfo; error?: IpcError }
let uidSeq = 0;

export default function MergeTool() {
  const [entries, setEntries] = useState<Entry[]>([]);
  const [name, setName] = useState("");
  const run = usePdfRun();
  const loading = useRef(new Set<number>());

  // Load page counts for newly added files.
  useEffect(() => {
    for (const en of entries) {
      if (en.info || en.error || loading.current.has(en.uid)) continue;
      loading.current.add(en.uid);
      invoke("pdf.info", { path: en.file.path }).then(
        (info) => setEntries((l) => l.map((x) => (x.uid === en.uid ? { ...x, info } : x))),
        (e) => setEntries((l) => l.map((x) => (x.uid === en.uid ? { ...x, error: toIpcError(e) } : x))),
      );
    }
  }, [entries]);

  const add = (files: FileInfo[]) => setEntries((l) => [...l, ...files.map((file) => ({ uid: ++uidSeq, file }))]);
  const move = (from: number, to: number) => setEntries((l) => {
    const a = [...l];
    const [x] = a.splice(from, 1);
    a.splice(to, 0, x);
    return a;
  });
  const sortable = useSortable({ count: entries.length, onMove: move, horizontal: false });

  const total = entries.reduce((n, e) => n + (e.info?.pageCount ?? 0), 0);
  const hasError = entries.some((e) => e.error);
  const reason = entries.length < 2 ? "Adicione pelo menos 2 PDFs." : hasError ? "Remova os arquivos com erro." : entries.some((e) => !e.info) ? "Lendo os arquivos…" : null;

  return (
    <div className="flex flex-col gap-4 pb-24">
      <Panel title={`Arquivos (${entries.length})`} actions={entries.length > 0 ? <><PdfPicker compact multiple title="Adicionar mais" onFiles={add} /><Button size="sm" variant="danger" onClick={() => setEntries([])}>Limpar</Button></> : null}>
        {entries.length === 0 ? (
          <PdfPicker multiple title="Solte os PDFs aqui" hint="Escolha 2 ou mais PDFs; depois ordene como quiser (arraste ou use as setas)." onFiles={add} />
        ) : (
          <>
            <ul ref={(el) => { sortable.containerRef.current = el; }} className="flex flex-col gap-2" aria-label="Ordem dos PDFs">
              {entries.map((en, i) => (
                <li key={en.uid} {...sortable.itemProps(i)}
                  className={cn("flex cursor-grab items-center gap-3 rounded-lg border border-white/10 bg-white/5 px-3 py-2 touch-none select-none",
                    sortable.dragFrom === i && "opacity-40", markClass(sortable.mark(i), false))}>
                  <span aria-hidden className="text-white/40">⋮⋮</span>
                  <span className="w-6 text-center text-sm font-semibold text-[#ffd866]">{i + 1}</span>
                  <div className="min-w-0 flex-1">
                    <p className="truncate text-sm font-semibold" title={en.file.path}>{en.file.name}</p>
                    <p className={cn("text-xs", en.error ? "text-[#ff6188]" : "text-white/60")}>
                      {en.error ? errorText(en.error) : en.info ? `${en.info.pageCount} página${en.info.pageCount === 1 ? "" : "s"} · ${formatBytes(en.info.size)}` : "Lendo…"}
                    </p>
                  </div>
                  <div data-nodrag className="flex items-center gap-1">
                    <Button size="sm" variant="ghost" aria-label={`Mover ${en.file.name} para cima`} disabled={i === 0} onClick={() => move(i, i - 1)}>↑</Button>
                    <Button size="sm" variant="ghost" aria-label={`Mover ${en.file.name} para baixo`} disabled={i === entries.length - 1} onClick={() => move(i, i + 1)}>↓</Button>
                    <Button size="sm" variant="ghost" aria-label={`Remover ${en.file.name}`} onClick={() => setEntries((l) => l.filter((x) => x.uid !== en.uid))}>✕</Button>
                  </div>
                </li>
              ))}
            </ul>
            <p className="mt-2 text-xs text-white/55">{total.toLocaleString("pt-BR")} páginas no total. Arraste os itens ou use ↑ ↓ para mudar a ordem.</p>
          </>
        )}
      </Panel>
      {entries.length > 0 && (
        <Panel title="Resultado">
          <Field label="Nome do PDF unido (opcional)" hint="Sem nome, usa “<primeiro arquivo> (unido).pdf”.">
            {(id) => <TextInput id={id} value={name} maxLength={120} placeholder="ex.: contrato-completo" onChange={(e) => setName(e.target.value)} />}
          </Field>
        </Panel>
      )}
      <OutputSection />
      <RunBar run={run} label="Juntar PDFs" disabledReason={reason} onRun={() => void run.run(buildMerge(entries.map((e) => e.file.path), name))} />
    </div>
  );
}
