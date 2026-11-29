import type { ConvertOptions, ImageOptions, PdfOptions, DataOptions, TextOptions, TextEncoding } from "@/ipc/contract";
import { Check, Field, NumberInput, Select } from "./form";

export type Section = keyof ConvertOptions;

const ICO_SIZES = [16, 24, 32, 48, 64, 128, 256];
const ENCODINGS: [TextEncoding, string][] = [
  ["utf-8", "UTF-8"], ["utf-8-bom", "UTF-8 com BOM"], ["utf-16le", "UTF-16 LE"],
  ["utf-16be", "UTF-16 BE"], ["windows-1252", "Windows-1252"], ["iso-8859-1", "ISO-8859-1"],
];

export const SECTION_TITLES: Record<Section, string> = {
  image: "Imagem", pdf: "PDF", data: "Dados", text: "Texto",
};

function SubTitle({ children }: { children: string }) {
  return <h3 className="mb-2 text-xs font-semibold uppercase tracking-wider text-[#fc9867]">{children}</h3>;
}

function ImageSection({ v, set }: { v: ImageOptions; set: (v: ImageOptions) => void }) {
  const resize = v.resize ?? { mode: "none" as const };
  const sizes = v.icoSizes ?? [16, 32, 48, 256];
  return (
    <div className="grid gap-3 sm:grid-cols-2 lg:grid-cols-3">
      <Field label={`Qualidade (JPEG/WebP): ${v.quality ?? 85}`}>
        {(id) => (
          <input id={id} type="range" min={1} max={100} value={v.quality ?? 85}
            onChange={(e) => set({ ...v, quality: Number(e.target.value) })} className="accent-[#ff6188]" />
        )}
      </Field>
      <div className="flex flex-col gap-2 pt-5">
        <Check checked={!!v.lossless} onChange={(x) => set({ ...v, lossless: x })} label="WebP sem perdas (lossless)" />
        <Check checked={v.stripMetadata ?? true} onChange={(x) => set({ ...v, stripMetadata: x })}
          label="Remover metadados (EXIF/GPS)" />
      </div>
      <Field label="Cor de fundo (transparência em JPG/BMP/PDF)">
        {(id) => (
          <input id={id} type="color" value={v.background ?? "#ffffff"}
            onChange={(e) => set({ ...v, background: e.target.value })}
            className="h-9 w-20 cursor-pointer rounded-md border border-white/20 bg-black/60 p-1" />
        )}
      </Field>
      <Field label="Redimensionar">
        {(id) => (
          <Select id={id} value={resize.mode}
            onChange={(e) => set({ ...v, resize: { ...resize, mode: e.target.value as typeof resize.mode } })}>
            <option value="none">Não redimensionar</option>
            <option value="fit">Ajustar dentro de largura × altura</option>
            <option value="exact">Tamanho exato</option>
            <option value="percent">Percentual</option>
          </Select>
        )}
      </Field>
      {(resize.mode === "fit" || resize.mode === "exact") && (
        <div className="flex gap-2">
          <Field label="Largura (px)">
            {(id) => <NumberInput id={id} min={1} max={30000} value={resize.width} onChange={(w) => set({ ...v, resize: { ...resize, width: w } })} />}
          </Field>
          <Field label="Altura (px)">
            {(id) => <NumberInput id={id} min={1} max={30000} value={resize.height} onChange={(h) => set({ ...v, resize: { ...resize, height: h } })} />}
          </Field>
        </div>
      )}
      {resize.mode === "percent" && (
        <Field label="Percentual (%)">
          {(id) => <NumberInput id={id} min={1} max={1000} value={resize.percent} onChange={(p) => set({ ...v, resize: { ...resize, percent: p } })} />}
        </Field>
      )}
      {resize.mode !== "none" && (
        <div className="pt-5">
          <Check checked={!!resize.allowUpscale} onChange={(x) => set({ ...v, resize: { ...resize, allowUpscale: x } })} label="Permitir ampliar" />
        </div>
      )}
      <fieldset className="sm:col-span-2 lg:col-span-3">
        <legend className="mb-1 text-xs text-white/70">Tamanhos do ícone (ICO)</legend>
        <div className="flex flex-wrap gap-x-4 gap-y-1">
          {ICO_SIZES.map((s) => (
            <Check key={s} label={`${s}px`} checked={sizes.includes(s)}
              onChange={(on) => {
                const next = on ? [...sizes, s] : sizes.filter((x) => x !== s);
                set({ ...v, icoSizes: next.sort((a, b) => a - b) });
              }} />
          ))}
        </div>
      </fieldset>
    </div>
  );
}

function PdfSection({ v, set }: { v: PdfOptions; set: (v: PdfOptions) => void }) {
  return (
    <div className="grid gap-3 sm:grid-cols-3">
      <Field label="Tamanho da página">
        {(id) => (
          <Select id={id} value={v.pageSize ?? "a4"} onChange={(e) => set({ ...v, pageSize: e.target.value as PdfOptions["pageSize"] })}>
            <option value="a4">A4</option>
            <option value="letter">Carta (Letter)</option>
            <option value="image">Tamanho da imagem</option>
          </Select>
        )}
      </Field>
      <Field label="Orientação">
        {(id) => (
          <Select id={id} value={v.orientation ?? "auto"} onChange={(e) => set({ ...v, orientation: e.target.value as PdfOptions["orientation"] })}>
            <option value="auto">Automática</option>
            <option value="portrait">Retrato</option>
            <option value="landscape">Paisagem</option>
          </Select>
        )}
      </Field>
      <Field label="Margem (mm)" hint={v.pageSize === "image" ? "Ignorada no tamanho da imagem." : undefined}>
        {(id) => <NumberInput id={id} min={0} max={50} value={v.marginMm} onChange={(m) => set({ ...v, marginMm: m })} />}
      </Field>
    </div>
  );
}

function DataSection({ v, set }: { v: DataOptions; set: (v: DataOptions) => void }) {
  return (
    <div className="grid gap-3 sm:grid-cols-2 lg:grid-cols-3">
      <Field label="Delimitador do CSV de entrada">
        {(id) => (
          <Select id={id} value={v.csvDelimiter ?? "auto"} onChange={(e) => set({ ...v, csvDelimiter: e.target.value as DataOptions["csvDelimiter"] })}>
            <option value="auto">Detectar automaticamente</option>
            <option value=",">Vírgula (,)</option>
            <option value=";">Ponto e vírgula (;)</option>
            <option value={"\t"}>Tabulação</option>
            <option value="|">Barra vertical (|)</option>
          </Select>
        )}
      </Field>
      <Field label="Delimitador do CSV de saída">
        {(id) => (
          <Select id={id} value={v.csvOutputDelimiter ?? ","} onChange={(e) => set({ ...v, csvOutputDelimiter: e.target.value as DataOptions["csvOutputDelimiter"] })}>
            <option value=",">Vírgula (,)</option>
            <option value=";">Ponto e vírgula (;)</option>
            <option value={"\t"}>Tabulação</option>
          </Select>
        )}
      </Field>
      <Field label="Indentação do JSON">
        {(id) => (
          <Select id={id} value={String(v.jsonIndent ?? 2)} onChange={(e) => set({ ...v, jsonIndent: Number(e.target.value) as 0 | 2 | 4 })}>
            <option value="0">Compacto</option>
            <option value="2">2 espaços</option>
            <option value="4">4 espaços</option>
          </Select>
        )}
      </Field>
      <Field label="Planilha (nome ou número, começando em 0)">
        {(id) => (
          <input id={id} type="text" value={String(v.sheet ?? 0)}
            onChange={(e) => {
              const t = e.target.value;
              set({ ...v, sheet: /^\d+$/.test(t) ? Number(t) : t });
            }}
            className="rounded-md border border-white/20 bg-black/60 px-2 py-1.5 text-sm" />
        )}
      </Field>
      <div className="flex flex-col gap-2 sm:col-span-2 lg:pt-5">
        <Check checked={v.csvOutputBom ?? false} onChange={(x) => set({ ...v, csvOutputBom: x })}
          label="Adicionar BOM ao CSV" hint="Ajuda o Excel em português a reconhecer acentos." />
        <Check checked={v.csvHeader ?? true} onChange={(x) => set({ ...v, csvHeader: x })}
          label="Primeira linha é o cabeçalho" />
        <Check checked={v.inferTypes ?? true} onChange={(x) => set({ ...v, inferTypes: x })}
          label="Inferir tipos (números, verdadeiro/falso, nulo)" />
      </div>
    </div>
  );
}

function TextSection({ v, set }: { v: TextOptions; set: (v: TextOptions) => void }) {
  return (
    <div className="grid gap-3 sm:grid-cols-3">
      <Field label="Codificação de saída">
        {(id) => (
          <Select id={id} value={v.encoding ?? "utf-8"} onChange={(e) => set({ ...v, encoding: e.target.value as TextEncoding })}>
            {ENCODINGS.map(([k, l]) => <option key={k} value={k}>{l}</option>)}
          </Select>
        )}
      </Field>
      <Field label="Codificação de origem">
        {(id) => (
          <Select id={id} value={v.sourceEncoding ?? "auto"} onChange={(e) => set({ ...v, sourceEncoding: e.target.value as TextOptions["sourceEncoding"] })}>
            <option value="auto">Detectar automaticamente</option>
            {ENCODINGS.map(([k, l]) => <option key={k} value={k}>{l}</option>)}
          </Select>
        )}
      </Field>
      <Field label="Quebras de linha">
        {(id) => (
          <Select id={id} value={v.eol ?? "keep"} onChange={(e) => set({ ...v, eol: e.target.value as TextOptions["eol"] })}>
            <option value="keep">Manter</option>
            <option value="lf">LF (Unix)</option>
            <option value="crlf">CRLF (Windows)</option>
            <option value="cr">CR (Mac antigo)</option>
          </Select>
        )}
      </Field>
    </div>
  );
}

export function OptionsEditor({ value, onChange, sections }: {
  value: ConvertOptions; onChange: (v: ConvertOptions) => void; sections: Section[];
}) {
  return (
    <div className="flex flex-col gap-5">
      {sections.map((s) => (
        <div key={s}>
          <SubTitle>{SECTION_TITLES[s]}</SubTitle>
          {s === "image" && <ImageSection v={value.image ?? {}} set={(v) => onChange({ ...value, image: v })} />}
          {s === "pdf" && <PdfSection v={value.pdf ?? {}} set={(v) => onChange({ ...value, pdf: v })} />}
          {s === "data" && <DataSection v={value.data ?? {}} set={(v) => onChange({ ...value, data: v })} />}
          {s === "text" && <TextSection v={value.text ?? {}} set={(v) => onChange({ ...value, text: v })} />}
        </div>
      ))}
    </div>
  );
}
