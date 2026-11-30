import { useMemo, useState } from "react";
import type { PageNumberPosition, PdfInfo } from "@/ipc/contract";
import { Field, NumberInput, Panel, Select, TextInput } from "@/components/form";
import { ColorField } from "@/components/ColorField";
import { cn } from "@/lib/utils";
import { buildPageNumbers } from "../ops";
import { formatPageNumber, pageNumberAnchor } from "../geometry";
import { OutputSection, RangeInput, RunBar, SinglePdfInput, Thumb, useSinglePdf, usePdfRun } from "../common";
import type { RangeParse } from "../range";

const POSITIONS: { id: PageNumberPosition; label: string }[] = [
  { id: "top-left", label: "Topo, esquerda" }, { id: "top-center", label: "Topo, centro" }, { id: "top-right", label: "Topo, direita" },
  { id: "bottom-left", label: "Rodapé, esquerda" }, { id: "bottom-center", label: "Rodapé, centro" }, { id: "bottom-right", label: "Rodapé, direita" },
];
const PRESETS = [
  { id: "{n}", label: "1" },
  { id: "{n} / {total}", label: "1 / 12" },
  { id: "Página {n}", label: "Página 1" },
  { id: "Página {n} de {total}", label: "Página 1 de 12" },
];

export default function NumbersTool() {
  const pdf = useSinglePdf();
  return (
    <div className="flex flex-col gap-4 pb-24">
      <SinglePdfInput pdf={pdf} />
      {pdf.info && pdf.file && <Inner key={pdf.file.path} info={pdf.info} />}
    </div>
  );
}

function Inner({ info }: { info: PdfInfo }) {
  const [position, setPosition] = useState<PageNumberPosition>("bottom-center");
  const [preset, setPreset] = useState("Página {n} de {total}");
  const [custom, setCustom] = useState("{n}");
  const [startAt, setStartAt] = useState<number | undefined>(1);
  const [scope, setScope] = useState<"all" | "from" | "custom">("all");
  const [fromPage, setFromPage] = useState<number | undefined>(2);
  const [text, setText] = useState("");
  const [parsed, setParsed] = useState<RangeParse | null>(null);
  const [margin, setMargin] = useState<number | undefined>(36);
  const [size, setSize] = useState<number | undefined>(12);
  const [color, setColor] = useState("#000000");
  const run = usePdfRun();

  const format = preset === "custom" ? custom : preset;
  const pages = useMemo<number[] | undefined | null>(() => {
    if (scope === "all") return undefined;
    if (scope === "from") {
      const f = Math.min(Math.max(1, fromPage ?? 1), info.pageCount);
      return Array.from({ length: info.pageCount - f + 1 }, (_, i) => f - 1 + i);
    }
    return parsed?.ok ? [...parsed.pages].sort((a, b) => a - b) : null;
  }, [scope, fromPage, parsed, info.pageCount]);

  const start = startAt ?? 1;
  const count = pages === undefined ? info.pageCount : pages?.length ?? 0;
  const firstPage = pages === undefined ? 0 : pages?.[0] ?? 0;
  const pg = info.pages[firstPage];
  const sz = size ?? 12;
  const mg = margin ?? 36;
  const label = formatPageNumber(format || "{n}", start, start + Math.max(0, count - 1));
  const anchor = pageNumberAnchor(position, pg.width, pg.height, mg, sz);

  const reason = !format.trim() ? "Informe o formato do número." : pages === null ? "Informe páginas válidas." : count === 0 ? "Nenhuma página selecionada." : null;

  return (
    <>
      <div className="grid gap-4 lg:grid-cols-[minmax(0,1fr)_auto]">
        <Panel title="Aparência">
          <div className="flex flex-col gap-4">
            <div>
              <p className="mb-1 text-xs text-white/70">Posição</p>
              <div role="radiogroup" aria-label="Posição do número" className="grid w-64 grid-cols-3 gap-1.5">
                {POSITIONS.map((p) => (
                  <button key={p.id} type="button" role="radio" aria-checked={position === p.id} aria-label={p.label} title={p.label}
                    onClick={() => setPosition(p.id)}
                    className={cn("flex h-9 items-center justify-center rounded border text-xs transition-colors",
                      position === p.id ? "border-[#ffd866] bg-[#ffd866]/15 text-[#ffd866]" : "border-white/20 text-white/60 hover:bg-white/10")}>
                    {p.id.startsWith("top") ? "▔" : "▁"}{p.id.endsWith("left") ? "◂" : p.id.endsWith("right") ? "▸" : "•"}
                  </button>
                ))}
              </div>
            </div>
            <div className="flex flex-wrap items-end gap-4">
              <Field label="Formato">
                {(id) => (
                  <Select id={id} value={preset} onChange={(e) => setPreset(e.target.value)}>
                    {PRESETS.map((p) => <option key={p.id} value={p.id}>{p.label}</option>)}
                    <option value="custom">Personalizado…</option>
                  </Select>
                )}
              </Field>
              {preset === "custom" && (
                <Field label="Texto" hint="Use {n} para o número e {total} para o total." className="min-w-56">
                  {(id) => <TextInput id={id} value={custom} maxLength={64} onChange={(e) => setCustom(e.target.value)} />}
                </Field>
              )}
              <Field label="Começar em">
                {(id) => <NumberInput id={id} value={startAt} min={0} max={100000} onChange={setStartAt} />}
              </Field>
            </div>
            <div className="flex flex-wrap items-end gap-4">
              <Field label="Margem (pt)">{(id) => <NumberInput id={id} value={margin} min={0} max={144} onChange={setMargin} />}</Field>
              <Field label="Tamanho (pt)">{(id) => <NumberInput id={id} value={size} min={4} max={72} onChange={setSize} />}</Field>
              <Field label="Cor">{(id) => <ColorField id={id} label="Cor do número" value={color} onChange={setColor} />}</Field>
            </div>
            <fieldset className="flex flex-col gap-2">
              <legend className="mb-1 text-xs text-white/70">Quais páginas</legend>
              {([["all", "Todas as páginas"], ["from", "A partir da página…"], ["custom", "Personalizado"]] as const).map(([id, l]) => (
                <label key={id} className="flex items-center gap-2 text-sm">
                  <input type="radio" name="num-scope" checked={scope === id} onChange={() => setScope(id)} className="accent-[#ff6188]" />
                  {l}
                  {id === "from" && scope === "from" && <NumberInput value={fromPage} min={1} max={info.pageCount} aria-label="Primeira página numerada" onChange={setFromPage} />}
                </label>
              ))}
              {scope === "custom" && <div className="max-w-xs"><RangeInput value={text} onChange={setText} pageCount={info.pageCount} onParsed={setParsed} label="Páginas numeradas" /></div>}
            </fieldset>
          </div>
        </Panel>
        <Panel title="Prévia" className="self-start">
          <Thumb path={info.path} page={firstPage} pageInfo={pg} w={300}>
            <svg viewBox={`0 0 ${pg.width} ${pg.height}`} className="absolute inset-0 h-full w-full" aria-hidden>
              <text x={anchor.x} y={anchor.y} textAnchor={anchor.anchor} fontFamily="Arial, 'Liberation Sans', Helvetica, sans-serif" fontSize={sz} fill={color}>{label}</text>
            </svg>
          </Thumb>
          <p className="mt-2 text-center text-xs text-white/55">Página {firstPage + 1} · {count} página{count === 1 ? "" : "s"} numerada{count === 1 ? "" : "s"}</p>
        </Panel>
      </div>
      <OutputSection />
      <RunBar run={run} label="Inserir números" disabledReason={reason}
        onRun={() => void run.run(buildPageNumbers(info.path, { startAt: start, format, position, marginPt: mg, size: sz, color, pages: pages ?? undefined }))} />
    </>
  );
}
