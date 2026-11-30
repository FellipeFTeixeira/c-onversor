import { useEffect, useRef, useState, type ComponentType, type ReactNode } from "react";
import { Button, Panel } from "@/components/form";
import { cn } from "@/lib/utils";
import MergeTool from "@/pdf/tools/MergeTool";
import SplitTool from "@/pdf/tools/SplitTool";
import PageSelectTool from "@/pdf/tools/PageSelectTool";
import { OrganizeTool, RotateTool } from "@/pdf/tools/OrganizeTool";
import NumbersTool from "@/pdf/tools/NumbersTool";
import CropTool from "@/pdf/tools/CropTool";
import OcrTool from "@/pdf/tools/OcrTool";

interface ToolDef { id: string; name: string; desc: string; icon: ReactNode; Component: ComponentType }

const svg = (d: string) => (
  <svg viewBox="0 0 24 24" className="h-6 w-6" fill="none" stroke="currentColor" strokeWidth="1.8" strokeLinecap="round" strokeLinejoin="round" aria-hidden>
    <path d={d} />
  </svg>
);

const RemoveTool = () => <PageSelectTool mode="remove" />;
const ExtractTool = () => <PageSelectTool mode="extract" />;

export const TOOLS: ToolDef[] = [
  { id: "merge", name: "Juntar PDF", desc: "Une vários PDFs em um só, na ordem que você escolher.", Component: MergeTool,
    icon: svg("M4 5h6v6H4zM14 13h6v6h-6zM10 8h4a2 2 0 0 1 2 2v3M8 11v3a2 2 0 0 0 2 2h4") },
  { id: "split", name: "Dividir PDF", desc: "Separa em arquivos por página, por blocos ou por intervalos.", Component: SplitTool,
    icon: svg("M12 3v18M4 6h5v4H4zM15 14h5v4h-5zM9 8h2M13 16h-2") },
  { id: "remove", name: "Remover páginas", desc: "Apaga as páginas que você não quer.", Component: RemoveTool,
    icon: svg("M6 4h9l3 3v13H6zM9 12h6") },
  { id: "extract", name: "Extrair páginas", desc: "Cria um PDF só com as páginas escolhidas.", Component: ExtractTool,
    icon: svg("M6 4h9l3 3v13H6zM12 17v-6m0 0-2.5 2.5M12 11l2.5 2.5") },
  { id: "organize", name: "Organizar PDF", desc: "Reordene, gire, duplique e misture páginas de vários PDFs.", Component: OrganizeTool,
    icon: svg("M4 4h7v7H4zM13 4h7v7h-7zM4 13h7v7H4zM15 16.5h5m0 0-2-2m2 2-2 2") },
  { id: "rotate", name: "Rodar PDF", desc: "Gira todas as páginas ou só algumas.", Component: RotateTool,
    icon: svg("M20 12a8 8 0 1 1-2.3-5.6M20 4v4h-4") },
  { id: "numbers", name: "Inserir números de página", desc: "Numera as páginas com o formato e a posição que quiser.", Component: NumbersTool,
    icon: svg("M6 3h12v18H6zM10 17h4M11 7l2-1v6") },
  { id: "crop", name: "Recortar PDF", desc: "Mantém só uma área de cada página.", Component: CropTool,
    icon: svg("M7 3v14h14M3 7h14v14") },
  { id: "ocr", name: "OCR (PDF pesquisável)", desc: "Reconhece o texto de PDFs escaneados com o OCR do Windows.", Component: OcrTool,
    icon: svg("M4 8V5a1 1 0 0 1 1-1h3M16 4h3a1 1 0 0 1 1 1v3M20 16v3a1 1 0 0 1-1 1h-3M8 20H5a1 1 0 0 1-1-1v-3M8 9h8M8 12h8M8 15h5") },
];

export default function PdfTools() {
  const [tool, setTool] = useState<string | null>(null);
  const backRef = useRef<HTMLButtonElement>(null);
  const cardRefs = useRef<Record<string, HTMLButtonElement | null>>({});
  const last = useRef<string | null>(null);
  useEffect(() => {
    if (tool) backRef.current?.focus();
    else if (last.current) cardRefs.current[last.current]?.focus();
  }, [tool]);

  const def = TOOLS.find((t) => t.id === tool);
  if (def) {
    const C = def.Component;
    return (
      <div className="flex flex-col gap-4">
        <div className="flex items-center gap-3">
          <Button ref={backRef} onClick={() => setTool(null)}>← Voltar</Button>
          <span className="text-[#ffd866]">{def.icon}</span>
          <div>
            <h2 className="text-lg font-semibold leading-tight">{def.name}</h2>
            <p className="text-xs text-white/60">{def.desc}</p>
          </div>
        </div>
        <C />
      </div>
    );
  }
  return (
    <Panel title="Ferramentas PDF">
      <p className="mb-4 text-sm text-white/65">Tudo é feito neste computador; seus PDFs não saem daqui. Os originais nunca são alterados.</p>
      <ul className="grid gap-3 sm:grid-cols-2 lg:grid-cols-3">
        {TOOLS.map((t) => (
          <li key={t.id}>
            <button type="button" ref={(el) => { cardRefs.current[t.id] = el; }} onClick={() => { last.current = t.id; setTool(t.id); }}
              className={cn("flex h-full w-full items-start gap-3 rounded-xl border border-white/15 bg-white/5 p-4 text-left transition-colors",
                "hover:border-[#ffd866]/70 hover:bg-white/10")}>
              <span className="mt-0.5 text-[#ff6188]">{t.icon}</span>
              <span>
                <span className="block text-sm font-semibold">{t.name}</span>
                <span className="mt-0.5 block text-xs text-white/60">{t.desc}</span>
              </span>
            </button>
          </li>
        ))}
      </ul>
    </Panel>
  );
}
