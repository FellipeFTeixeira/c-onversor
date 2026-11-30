import { useState } from "react";
import type { PdfInfo } from "@/ipc/contract";
import { Check, Field, Panel, Select } from "@/components/form";
import { useApp } from "@/state/AppProvider";
import { buildOcr } from "../ops";
import { OutputSection, RunBar, SinglePdfInput, useSinglePdf, usePdfRun } from "../common";

export default function OcrTool() {
  const pdf = useSinglePdf();
  const { capabilities } = useApp();
  const ocr = capabilities?.ocr;
  return (
    <div className="flex flex-col gap-4 pb-24">
      {!ocr?.available && (
        <Panel>
          <p role="alert" className="text-sm text-[#ffd866]">
            O reconhecimento de texto (OCR) não está disponível neste computador. Ele usa o recurso de OCR do Windows; instale um
            pacote de idioma em Configurações do Windows &gt; Hora e idioma &gt; Idioma e região e tente de novo.
          </p>
        </Panel>
      )}
      <SinglePdfInput pdf={pdf} hint="Funciona melhor com PDFs escaneados (imagens de páginas)." />
      {pdf.info && pdf.file && ocr && <Inner key={pdf.file.path} info={pdf.info} />}
    </div>
  );
}

function Inner({ info }: { info: PdfInfo }) {
  const { capabilities, settings, updateSettings } = useApp();
  const ocr = capabilities!.ocr;
  const stored = typeof settings?.ui.ocrLanguage === "string" ? settings.ui.ocrLanguage : null;
  const initial = [stored, ocr.default].find((t) => t && ocr.languages.some((l) => l.tag === t)) ?? ocr.languages[0]?.tag ?? "";
  const [lang, setLang] = useState(initial);
  const [skip, setSkip] = useState(true);
  const run = usePdfRun();
  const withText = info.pages.filter((p) => p.hasText).length;
  const disabled = !ocr.available || !lang;

  return (
    <>
      <Panel title="Reconhecimento de texto">
        <div className="flex flex-col gap-4">
          <Field label="Idioma dos documentos" hint={ocr.available ? undefined : "Nenhum idioma de OCR instalado."}>
            {(id) => (
              <Select id={id} value={lang} disabled={disabled} className="max-w-xs" onChange={(e) => {
                // Capture the value before the async settings mutator runs.
                const tag = e.target.value;
                setLang(tag);
                void updateSettings((s) => { s.ui.ocrLanguage = tag; });
              }}>
                {ocr.languages.map((l) => <option key={l.tag} value={l.tag}>{l.name}</option>)}
              </Select>
            )}
          </Field>
          <Check checked={skip} onChange={setSkip} disabled={disabled} label="Pular páginas que já têm texto"
            hint={`${withText} de ${info.pageCount} página${info.pageCount === 1 ? "" : "s"} já parece${withText === 1 ? "" : "m"} ter texto selecionável.`} />
          <p className="rounded-lg border border-white/10 bg-white/5 p-3 text-xs text-white/70">
            O reconhecimento acontece neste computador, com o OCR do Windows: nada é enviado pela internet. O PDF resultante ganha uma camada de
            texto invisível, para você pesquisar e copiar o texto, e a aparência das páginas não muda.
          </p>
        </div>
      </Panel>
      <OutputSection />
      <RunBar run={run} label="Reconhecer texto" disabledReason={disabled ? "OCR indisponível." : null} onRun={() => void run.run(buildOcr(info.path, lang, skip))} />
    </>
  );
}
