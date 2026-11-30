import type { Hex, PdfFont } from "@/ipc/contract";
import { Check, Field, NumberInput, Panel, Select } from "@/components/form";
import { ColorField } from "@/components/ColorField";
import type { TextAlign } from "@/pdf/geometry";
import { cn } from "@/lib/utils";
import type { EItem } from "./model";

export interface EStyle {
  color: Hex; strokeWidth: number; fill: boolean; fillColor: Hex; opacity: number;
  font: PdfFont; size: number; bold: boolean; italic: boolean; align: TextAlign;
}

export const DEFAULT_STYLE: EStyle = {
  color: "#000000", strokeWidth: 2, fill: false, fillColor: "#ffd866", opacity: 1,
  font: "helvetica", size: 18, bold: false, italic: false, align: "left",
};

export type PanelKind = "text" | "ink" | "shape" | "line" | "image" | "none";

export function kindOfItem(it: EItem): PanelKind {
  if (it.type === "text") return "text";
  if (it.type === "ink") return "ink";
  if (it.type === "image") return "image";
  if (it.type === "line" || it.type === "arrow" || (it.type === "polygon" && !it.closed)) return "line";
  return "shape";
}

/** Style values represented by an item (missing fields fall back to `base`). */
export function styleOfItem(it: EItem, base: EStyle): EStyle {
  switch (it.type) {
    case "text": return { ...base, color: it.color, opacity: it.opacity, font: it.font, size: it.size, bold: it.bold, italic: it.italic, align: it.align };
    case "image": return { ...base, opacity: it.opacity };
    case "ink": return { ...base, color: it.color, strokeWidth: it.strokeWidth, opacity: it.opacity };
    default: return { ...base, color: it.strokeColor ?? base.color, strokeWidth: it.strokeWidth, opacity: it.opacity, fill: !!it.fillColor, fillColor: it.fillColor ?? base.fillColor };
  }
}

export function applyStyle(it: EItem, p: Partial<EStyle>): EItem {
  switch (it.type) {
    case "text": return {
      ...it, ...(p.color && { color: p.color }), ...(p.opacity !== undefined && { opacity: p.opacity }), ...(p.font && { font: p.font }),
      ...(p.size !== undefined && { size: p.size }), ...(p.bold !== undefined && { bold: p.bold }), ...(p.italic !== undefined && { italic: p.italic }),
      ...(p.align && { align: p.align }),
    };
    case "image": return p.opacity !== undefined ? { ...it, opacity: p.opacity } : it;
    case "ink": return { ...it, ...(p.color && { color: p.color }), ...(p.strokeWidth !== undefined && { strokeWidth: p.strokeWidth }), ...(p.opacity !== undefined && { opacity: p.opacity }) };
    default: {
      const next = { ...it };
      if (p.color) next.strokeColor = p.color;
      if (p.strokeWidth !== undefined) next.strokeWidth = p.strokeWidth;
      if (p.opacity !== undefined) next.opacity = p.opacity;
      const canFill = it.type === "rect" || it.type === "ellipse" || (it.type === "polygon" && it.closed);
      if (canFill && (p.fill !== undefined || p.fillColor)) {
        const on = p.fill ?? !!it.fillColor;
        next.fillColor = on ? p.fillColor ?? it.fillColor ?? "#ffd866" : null;
      }
      return next;
    }
  }
}

const FONTS: { id: PdfFont; label: string }[] = [
  { id: "helvetica", label: "Helvetica (Arial)" }, { id: "times", label: "Times" }, { id: "courier", label: "Courier" },
];

function Toggle({ pressed, onClick, label, children, className }: { pressed: boolean; onClick: () => void; label: string; children: React.ReactNode; className?: string }) {
  return (
    <button type="button" aria-pressed={pressed} aria-label={label} title={label} onClick={onClick}
      className={cn("flex h-8 w-8 items-center justify-center rounded border text-sm transition-colors",
        pressed ? "border-[#ffd866] bg-[#ffd866]/15 text-[#ffd866]" : "border-white/20 text-white/70 hover:bg-white/10", className)}>
      {children}
    </button>
  );
}

export function StylePanel({ kind, values, onChange, title }: { kind: PanelKind; values: EStyle; onChange: (p: Partial<EStyle>) => void; title: string }) {
  return (
    <Panel title={title} className="!p-3">
      {kind === "none" ? (
        <p className="text-xs text-white/55">Selecione uma ferramenta ou um item para ajustar cor, espessura e mais.</p>
      ) : (
        <div className="flex flex-col gap-3">
          {kind !== "image" && (
            <Field label={kind === "text" ? "Cor do texto" : "Cor do traço"}>
              {(id) => <ColorField id={id} label={kind === "text" ? "Cor do texto" : "Cor do traço"} value={values.color} onChange={(color) => onChange({ color })} />}
            </Field>
          )}
          {(kind === "ink" || kind === "shape" || kind === "line") && (
            <Field label={`Espessura: ${values.strokeWidth} pt`}>
              {(id) => <input id={id} type="range" min={0.25} max={40} step={0.25} value={values.strokeWidth} className="accent-[#ff6188]"
                onChange={(e) => onChange({ strokeWidth: Number(e.target.value) })} />}
            </Field>
          )}
          {kind === "shape" && (
            <div className="flex items-center gap-3">
              <Check checked={values.fill} onChange={(fill) => onChange({ fill })} label="Preencher" />
              {values.fill && <ColorField label="Cor do preenchimento" value={values.fillColor} onChange={(fillColor) => onChange({ fillColor, fill: true })} />}
            </div>
          )}
          {kind === "text" && (
            <>
              <Field label="Fonte">
                {(id) => <Select id={id} value={values.font} onChange={(e) => { const font = e.target.value as PdfFont; onChange({ font }); }}>
                  {FONTS.map((f) => <option key={f.id} value={f.id}>{f.label}</option>)}
                </Select>}
              </Field>
              <div className="flex flex-wrap items-end gap-2">
                <Field label="Tamanho (pt)">{(id) => <NumberInput id={id} value={Math.round(values.size * 10) / 10} min={4} max={400} step={1} onChange={(v) => v !== undefined && onChange({ size: v })} />}</Field>
                <Toggle pressed={values.bold} label="Negrito" onClick={() => onChange({ bold: !values.bold })} className="font-bold">B</Toggle>
                <Toggle pressed={values.italic} label="Itálico" onClick={() => onChange({ italic: !values.italic })} className="italic">I</Toggle>
              </div>
              <div role="group" aria-label="Alinhamento" className="flex gap-1">
                {(["left", "center", "right"] as const).map((a) => (
                  <Toggle key={a} pressed={values.align === a} label={a === "left" ? "Alinhar à esquerda" : a === "center" ? "Centralizar" : "Alinhar à direita"} onClick={() => onChange({ align: a })}>
                    <svg viewBox="0 0 16 16" className="h-4 w-4" fill="none" stroke="currentColor" strokeWidth="1.6" strokeLinecap="round" aria-hidden>
                      {a === "left" ? <path d="M2 3h12M2 7h8M2 11h12M2 15h8" /> : a === "center" ? <path d="M2 3h12M4 7h8M2 11h12M4 15h8" /> : <path d="M2 3h12M6 7h8M2 11h12M6 15h8" />}
                    </svg>
                  </Toggle>
                ))}
              </div>
            </>
          )}
          <Field label={`Opacidade: ${Math.round(values.opacity * 100)}%`}>
            {(id) => <input id={id} type="range" min={0.05} max={1} step={0.05} value={values.opacity} className="accent-[#ff6188]"
              onChange={(e) => onChange({ opacity: Number(e.target.value) })} />}
          </Field>
        </div>
      )}
    </Panel>
  );
}
