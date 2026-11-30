import { useRef, useState, type KeyboardEvent, type PointerEvent } from "react";
import type { PdfInfo } from "@/ipc/contract";
import { Button, NumberInput, Panel } from "@/components/form";
import { cn } from "@/lib/utils";
import { buildCrop, clampCropBox, type CropBox } from "../ops";
import { OutputSection, RangeInput, RunBar, SinglePdfInput, Thumb, useSinglePdf, usePdfRun } from "../common";
import type { RangeParse } from "../range";

const MIN = 0.01;
const DEFAULT_BOX: CropBox = { x: 0.05, y: 0.05, width: 0.9, height: 0.9 };
const HANDLES = ["nw", "n", "ne", "e", "se", "s", "sw", "w"] as const;
type Handle = (typeof HANDLES)[number];
const HANDLE_POS: Record<Handle, { left: string; top: string; cursor: string }> = {
  nw: { left: "0%", top: "0%", cursor: "nwse-resize" }, n: { left: "50%", top: "0%", cursor: "ns-resize" }, ne: { left: "100%", top: "0%", cursor: "nesw-resize" },
  e: { left: "100%", top: "50%", cursor: "ew-resize" }, se: { left: "100%", top: "100%", cursor: "nwse-resize" }, s: { left: "50%", top: "100%", cursor: "ns-resize" },
  sw: { left: "0%", top: "100%", cursor: "nesw-resize" }, w: { left: "0%", top: "50%", cursor: "ew-resize" },
};

/** Pure drag math in fractions of the page (exported for tests). */
export function dragBox(start: CropBox, handle: Handle | "move", dx: number, dy: number): CropBox {
  let { x, y, width: w, height: h } = start;
  if (handle === "move") {
    x = Math.min(Math.max(0, x + dx), 1 - w);
    y = Math.min(Math.max(0, y + dy), 1 - h);
    return { x, y, width: w, height: h };
  }
  const right = start.x + start.width, bottom = start.y + start.height;
  if (handle.includes("w")) { x = Math.min(Math.max(0, start.x + dx), right - MIN); w = right - x; }
  if (handle.includes("e")) { w = Math.min(Math.max(MIN, start.width + dx), 1 - start.x); }
  if (handle.includes("n")) { y = Math.min(Math.max(0, start.y + dy), bottom - MIN); h = bottom - y; }
  if (handle.includes("s")) { h = Math.min(Math.max(MIN, start.height + dy), 1 - start.y); }
  return { x, y, width: w, height: h };
}

export default function CropTool() {
  const pdf = useSinglePdf();
  return (
    <div className="flex flex-col gap-4 pb-24">
      <SinglePdfInput pdf={pdf} />
      {pdf.info && pdf.file && <Inner key={pdf.file.path} info={pdf.info} />}
    </div>
  );
}

function Inner({ info }: { info: PdfInfo }) {
  const [page, setPage] = useState(0);
  const [box, setBox] = useState<CropBox>(DEFAULT_BOX);
  const [scope, setScope] = useState<"all" | "this" | "custom">("all");
  const [text, setText] = useState("");
  const [parsed, setParsed] = useState<RangeParse | null>(null);
  const overlay = useRef<HTMLDivElement>(null);
  const drag = useRef<{ handle: Handle | "move"; box: CropBox; fx: number; fy: number } | null>(null);
  const run = usePdfRun();
  const pg = info.pages[page];

  const frac = (e: PointerEvent) => {
    const r = overlay.current!.getBoundingClientRect();
    return { fx: (e.clientX - r.left) / r.width, fy: (e.clientY - r.top) / r.height };
  };
  const onDown = (e: PointerEvent) => {
    if (e.button !== 0) return;
    const h = (e.target as HTMLElement).closest<HTMLElement>("[data-h]")?.dataset.h as Handle | undefined;
    const onBox = (e.target as HTMLElement).closest("[data-box]");
    if (!h && !onBox) return;
    overlay.current!.setPointerCapture(e.pointerId);
    drag.current = { handle: h ?? "move", box, ...frac(e) };
    e.preventDefault();
  };
  const onMove = (e: PointerEvent) => {
    const d = drag.current;
    if (!d) return;
    const f = frac(e);
    setBox(dragBox(d.box, d.handle, f.fx - d.fx, f.fy - d.fy));
  };
  const onUp = () => { drag.current = null; };
  const onKey = (e: KeyboardEvent) => {
    const step = e.shiftKey ? 0.05 : 0.005;
    const d = e.key === "ArrowLeft" ? [-step, 0] : e.key === "ArrowRight" ? [step, 0] : e.key === "ArrowUp" ? [0, -step] : e.key === "ArrowDown" ? [0, step] : null;
    if (!d) return;
    e.preventDefault();
    // Ctrl/Alt + arrows resize from the bottom-right corner; plain arrows move.
    setBox((b) => dragBox(b, e.ctrlKey || e.altKey ? "se" : "move", d[0], d[1]));
  };

  const pages = scope === "all" ? undefined : scope === "this" ? [page] : parsed?.ok ? parsed.pages : null;
  const reason = pages === null ? "Informe páginas válidas." : null;
  const pct = (v: number) => `${Math.round(v * 100)}%`;
  const b = clampCropBox(box);

  return (
    <>
      <div className="grid gap-4 lg:grid-cols-[auto_minmax(0,1fr)]">
        <Panel title="Área a manter" className="self-start">
          <div className="mb-3 flex items-center justify-center gap-2">
            <Button size="sm" disabled={page === 0} onClick={() => setPage((p) => p - 1)} aria-label="Página anterior">◀</Button>
            <span className="flex items-center gap-1 text-sm">Página
              <NumberInput value={page + 1} min={1} max={info.pageCount} aria-label="Página exibida" onChange={(v) => v && setPage(v - 1)} />
              de {info.pageCount}
            </span>
            <Button size="sm" disabled={page >= info.pageCount - 1} onClick={() => setPage((p) => p + 1)} aria-label="Próxima página">▶</Button>
          </div>
          <div className="relative mx-auto select-none" style={{ width: 460 }}>
            <Thumb path={info.path} page={page} pageInfo={pg} w={460} />
            <div ref={overlay} className="absolute inset-0 touch-none overflow-hidden" onPointerDown={onDown} onPointerMove={onMove} onPointerUp={onUp} onPointerCancel={onUp}>
              <div data-box tabIndex={0} role="group" aria-label="Área de recorte. Setas movem, Ctrl com setas redimensiona."
                onKeyDown={onKey}
                className="absolute cursor-move border-2 border-[#ffd866] outline-offset-2"
                style={{ left: `${b.x * 100}%`, top: `${b.y * 100}%`, width: `${b.width * 100}%`, height: `${b.height * 100}%`, boxShadow: "0 0 0 9999px rgba(0,0,0,0.58)" }}>
                {HANDLES.map((h) => (
                  <span key={h} data-h={h} aria-hidden className="absolute h-3.5 w-3.5 rounded-sm border-2 border-black bg-[#ffd866]"
                    style={{ left: HANDLE_POS[h].left, top: HANDLE_POS[h].top, cursor: HANDLE_POS[h].cursor, transform: "translate(-50%,-50%)" }} />
                ))}
              </div>
            </div>
          </div>
          <p className="mt-2 text-center text-xs text-white/60" aria-live="polite">
            Esquerda {pct(b.x)} · Topo {pct(b.y)} · Largura {pct(b.width)} · Altura {pct(b.height)}
          </p>
        </Panel>
        <Panel title="Aplicar a">
          <fieldset className="flex flex-col gap-2">
            <legend className="sr-only">Páginas</legend>
            {([["all", "Todas as páginas"], ["this", "Só esta página"], ["custom", "Páginas específicas"]] as const).map(([id, l]) => (
              <label key={id} className="flex items-center gap-2 text-sm">
                <input type="radio" name="crop-scope" checked={scope === id} onChange={() => setScope(id)} className="accent-[#ff6188]" />
                {id === "this" ? `Só esta página (${page + 1})` : l}
              </label>
            ))}
            {scope === "custom" && <div className="max-w-xs"><RangeInput value={text} onChange={setText} pageCount={info.pageCount} onParsed={setParsed} /></div>}
          </fieldset>
          <p className={cn("mt-4 rounded-lg border border-white/10 bg-white/5 p-3 text-xs text-white/70")}>
            O conteúdo fora da área fica oculto, não é apagado. A área é proporcional à página, então vale igualmente para páginas de tamanhos diferentes.
          </p>
          <div className="mt-3"><Button size="sm" onClick={() => setBox(DEFAULT_BOX)}>Restaurar área</Button></div>
        </Panel>
      </div>
      <OutputSection />
      <RunBar run={run} label="Recortar PDF" disabledReason={reason} onRun={() => void run.run(buildCrop(info.path, box, pages ?? undefined))} />
    </>
  );
}
