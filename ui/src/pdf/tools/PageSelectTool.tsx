import { useState } from "react";
import type { PdfInfo } from "@/ipc/contract";
import { Button, Check, Panel } from "@/components/form";
import { buildExtract, buildRemove } from "../ops";
import { formatPageRanges, type RangeParse } from "../range";
import { OutputSection, PageGrid, RangeInput, RunBar, SinglePdfInput, useSinglePdf, usePdfRun } from "../common";

/** "Remover páginas" and "Extrair páginas": thumbnails toggle the selection, the range text stays in sync. */
export default function PageSelectTool({ mode }: { mode: "remove" | "extract" }) {
  const pdf = useSinglePdf();
  return (
    <div className="flex flex-col gap-4 pb-24">
      <SinglePdfInput pdf={pdf} />
      {pdf.info && pdf.file && <Inner key={pdf.file.path} mode={mode} info={pdf.info} />}
    </div>
  );
}

function Inner({ mode, info }: { mode: "remove" | "extract"; info: PdfInfo }) {
  const [order, setOrder] = useState<number[]>([]); // written order (extract keeps it)
  const [text, setText] = useState("");
  const [separate, setSeparate] = useState(false);
  const run = usePdfRun();
  const remove = mode === "remove";
  const selected = new Set(order);

  const setFromGrid = (next: Set<number>) => {
    const sorted = [...next].sort((a, b) => a - b);
    setOrder(sorted);
    setText(formatPageRanges(sorted));
  };
  const fromText = (r: RangeParse) => setOrder(r.ok ? r.pages : []);

  const op = remove ? buildRemove(info.path, order, info.pageCount) : buildExtract(info.path, order, separate);
  const reason = !order.length
    ? (remove ? "Selecione as páginas a remover." : "Selecione as páginas a extrair.")
    : remove && !op ? "O PDF precisa manter pelo menos 1 página." : null;

  return (
    <>
      <Panel title={remove ? "Páginas a remover" : "Páginas a extrair"}
        actions={<>
          <Button size="sm" onClick={() => setFromGrid(new Set(info.pages.map((_, i) => i)))}>Selecionar tudo</Button>
          <Button size="sm" disabled={!order.length} onClick={() => setFromGrid(new Set())}>Limpar seleção</Button>
        </>}>
        <div className="mb-4 max-w-md">
          <RangeInput value={text} onChange={setText} pageCount={info.pageCount} onParsed={fromText}
            hint="Clique nas miniaturas (Shift para um intervalo) ou digite aqui. Exemplo: 1-3, 5, 8-10" />
        </div>
        <PageGrid info={info} selected={selected} onChange={setFromGrid} label={remove ? "Páginas a remover" : "Páginas a extrair"}
          overlay={(i, sel) => remove && sel ? (
            <div aria-hidden className="absolute inset-0 bg-black/55">
              <svg viewBox="0 0 100 100" preserveAspectRatio="none" className="h-full w-full">
                <path d="M6 6 L94 94 M94 6 L6 94" stroke="#ff6188" strokeWidth="5" strokeLinecap="round" vectorEffect="non-scaling-stroke" />
              </svg>
            </div>
          ) : !remove && sel ? <div aria-hidden className="absolute inset-0 bg-[#ff6188]/15" /> : null} />
        <p className="mt-3 text-sm text-white/80" aria-live="polite">
          {order.length === 0 ? "Nenhuma página selecionada."
            : remove ? `${order.length} página${order.length === 1 ? "" : "s"} será${order.length === 1 ? "" : "ão"} removida${order.length === 1 ? "" : "s"}; restam ${Math.max(0, info.pageCount - selected.size)}.`
              : `${order.length} página${order.length === 1 ? "" : "s"} selecionada${order.length === 1 ? "" : "s"}.`}
        </p>
      </Panel>
      {!remove && (
        <Panel>
          <Check checked={separate} onChange={setSeparate} label="Um arquivo por página"
            hint="Cria uma pasta com um PDF para cada página extraída, em vez de um único PDF." />
        </Panel>
      )}
      <OutputSection />
      <RunBar run={run} label={remove ? "Remover páginas" : "Extrair páginas"} disabledReason={reason} onRun={() => op && void run.run(op)} />
    </>
  );
}
