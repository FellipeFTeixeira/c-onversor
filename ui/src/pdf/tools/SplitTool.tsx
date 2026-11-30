import { useMemo, useState } from "react";
import { Field, NumberInput, Panel } from "@/components/form";
import { buildSplit, splitPartCount, type SplitSpec } from "../ops";
import { OutputSection, RangeInput, RunBar, SinglePdfInput, useSinglePdf, usePdfRun } from "../common";
import type { RangeParse } from "../range";
import { cn } from "@/lib/utils";

type Mode = SplitSpec["mode"];
const MODES: { id: Mode; label: string; hint: string }[] = [
  { id: "every_page", label: "Cada página", hint: "Um arquivo para cada página." },
  { id: "every_n", label: "A cada N páginas", hint: "Grupos de páginas seguidas." },
  { id: "ranges", label: "Intervalos personalizados", hint: "Você escolhe os intervalos." },
];

export default function SplitTool() {
  const pdf = useSinglePdf();
  const [mode, setMode] = useState<Mode>("every_page");
  const [n, setN] = useState<number | undefined>(5);
  const [text, setText] = useState("");
  const [parsed, setParsed] = useState<RangeParse | null>(null);
  const run = usePdfRun();
  const info = pdf.info;

  const spec = useMemo<SplitSpec | null>(() => {
    if (mode === "every_page") return { mode };
    if (mode === "every_n") return n && n >= 1 ? { mode, n } : null;
    return parsed?.ok && parsed.ranges.length <= 500 ? { mode, ranges: parsed.ranges } : null;
  }, [mode, n, parsed]);
  const count = info && spec ? splitPartCount(spec, info.pageCount) : 0;
  const reason = !info ? "Escolha um PDF." : !spec ? (mode === "ranges" ? "Informe intervalos válidos." : "Informe quantas páginas por arquivo.") : null;

  return (
    <div className="flex flex-col gap-4 pb-24">
      <SinglePdfInput pdf={pdf} />
      {info && (
        <Panel title="Como dividir">
          <div role="radiogroup" aria-label="Modo de divisão" className="mb-4 grid gap-2 sm:grid-cols-3">
            {MODES.map((m) => (
              <button key={m.id} type="button" role="radio" aria-checked={mode === m.id} onClick={() => setMode(m.id)}
                className={cn("rounded-lg border p-3 text-left transition-colors", mode === m.id ? "border-[#ffd866] bg-[#ffd866]/10" : "border-white/15 hover:bg-white/10")}>
                <span className="block text-sm font-semibold">{m.label}</span>
                <span className="text-xs text-white/60">{m.hint}</span>
              </button>
            ))}
          </div>
          {mode === "every_n" && (
            <Field label="Páginas por arquivo">
              {(id) => <NumberInput id={id} value={n} min={1} max={Math.max(1, info.pageCount)} onChange={setN} />}
            </Field>
          )}
          {mode === "ranges" && (
            <RangeInput value={text} onChange={setText} pageCount={info.pageCount} label="Intervalos (cada um vira um arquivo)" onParsed={setParsed}
              hint="Exemplo: 1-3, 4-6, 7-12. Os intervalos podem se sobrepor." />
          )}
          <p className="mt-3 text-sm text-white/80" aria-live="polite">
            {spec ? <>Serão criados <strong className="text-[#ffd866]">{count.toLocaleString("pt-BR")}</strong> arquivo{count === 1 ? "" : "s"}, numa pasta nova ao lado do original.</> : "—"}
          </p>
        </Panel>
      )}
      <OutputSection />
      <RunBar run={run} label="Dividir PDF" disabledReason={reason} onRun={() => spec && pdf.file && void run.run(buildSplit(pdf.file.path, spec))} />
    </div>
  );
}
