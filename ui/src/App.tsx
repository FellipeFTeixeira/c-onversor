import { useCallback, useEffect, useRef, useState, type CSSProperties, type KeyboardEvent } from "react";
import HalftoneFlow from "@/components/ui/halftone-flow";
import ASCIIText from "@/components/ui/ASCIIText";
import { ConfirmDialog, DropOverlay, FatalScreen, Toasts } from "@/components/Overlays";
import { TitleBar } from "@/components/TitleBar";
import { AppProvider, useApp } from "@/state/AppProvider";
import { animationEnabled, useDocumentHidden, useReducedMotion } from "@/state/ui";
import Converter from "@/screens/Converter";
import Watch from "@/screens/Watch";
import PdfTools from "@/screens/PdfTools";
import PdfEditor from "@/screens/PdfEditor";
import SettingsScreen from "@/screens/SettingsScreen";
import { cn } from "@/lib/utils";

const TITLE = "C-onversor";

// Contrast scrim: blurs the halftone dots (which compete with the ASCII cells) and darkens
// an elliptical band behind the header, fading out toward the edges. A flat dim sits below it
// so the panels stay readable over the animation.
const SCRIM_MASK = "radial-gradient(ellipse 70% 100% at 50% 0%, #000 35%, transparent 100%)";
const SCRIM_STYLE: CSSProperties = {
  background:
    "radial-gradient(ellipse 70% 100% at 50% 0%, rgba(0,0,0,0.88) 0%, rgba(0,0,0,0.7) 45%, rgba(0,0,0,0) 100%)",
  backdropFilter: "blur(10px)",
  WebkitBackdropFilter: "blur(10px)",
  maskImage: SCRIM_MASK,
  WebkitMaskImage: SCRIM_MASK,
  height: 150,
};

const TABS = [
  { id: "converter", label: "Converter" },
  { id: "pdf", label: "Ferramentas PDF" },
  { id: "edit", label: "Editar PDF" },
  { id: "watch", label: "Pasta monitorada" },
  { id: "settings", label: "Configurações" },
] as const;
type TabId = (typeof TABS)[number]["id"];

function Shell() {
  const { phase, fatal, settings, info, onExternalFiles, setDropPurpose, editorDirty, confirm } = useApp();
  const [tab, setTabRaw] = useState<TabId>("converter");
  const tabRef = useRef(tab);
  tabRef.current = tab;
  const dirtyRef = useRef(editorDirty);
  dirtyRef.current = editorDirty;
  // Leaving the editor with unsaved edits asks first.
  const setTab = useCallback(async (next: TabId) => {
    if (next === tabRef.current) return;
    if (tabRef.current === "edit" && dirtyRef.current) {
      const ok = await confirm({
        title: "Descartar alterações?", message: "Há edições não salvas no Editar PDF. Sair desta aba vai descartá-las.",
        confirmLabel: "Descartar e sair", cancelLabel: "Continuar editando", danger: true,
      });
      if (!ok) return;
    }
    setTabRaw(next);
  }, [confirm]);
  // A drop goes to the active tab: PDF tabs accept only PDFs.
  useEffect(() => { setDropPurpose(tab === "pdf" || tab === "edit" ? "pdf" : "convert"); }, [tab, setDropPurpose]);
  const reduced = useReducedMotion();
  const hidden = useDocumentHidden();
  const animate = animationEnabled(settings) && !reduced && !hidden;
  const tabRefs = useRef<Record<string, HTMLButtonElement | null>>({});

  useEffect(() => onExternalFiles(() => void setTab("converter")), [onExternalFiles, setTab]);
  const wide = tab === "pdf" || tab === "edit";

  const onTabKey = (e: KeyboardEvent, i: number) => {
    let n = i;
    if (e.key === "ArrowRight") n = (i + 1) % TABS.length;
    else if (e.key === "ArrowLeft") n = (i - 1 + TABS.length) % TABS.length;
    else if (e.key === "Home") n = 0;
    else if (e.key === "End") n = TABS.length - 1;
    else return;
    e.preventDefault();
    void setTab(TABS[n].id);
    tabRefs.current[TABS[n].id]?.focus();
  };

  return (
    <main className="relative h-screen w-full overflow-hidden bg-black">
      <HalftoneFlow className="absolute inset-0 h-full w-full" paused={!animate} />
      <div className="pointer-events-none absolute inset-0 bg-black/45" aria-hidden />
      <div aria-hidden className="pointer-events-none absolute inset-x-0 top-0" style={SCRIM_STYLE} />

      <div className="relative flex h-full flex-col">
        {info.native && <TitleBar />}
        <header className="relative h-[104px] shrink-0">
          <div className="absolute inset-0" style={{ filter: "drop-shadow(0 0 6px rgba(0,0,0,0.9))" }}>
            <ASCIIText
              text={TITLE}
              asciiFontSize={4}
              colors={["#ff6188", "#fc9867", "#ffd866"]}
              textScale={1.5}
              blocks={0.9}
              waves={1}
              waveSpeed={1}
              chroma={0.4}
              tilt={1}
              hueShift={1}
              scramble={0.6}
              clickRipple
              idle
              interactive
              paused={!animate}
            />
          </div>
          <h1 className="sr-only">C-onversor</h1>
          <p className="absolute bottom-1 right-4 text-[11px] text-white/45">
            {info.native ? `v${info.version}` : "modo simulado (navegador)"}
          </p>
        </header>

        {phase === "ready" && (
          <nav role="tablist" aria-label="Seções" className={cn("mx-auto flex w-full gap-1 px-4", wide ? "max-w-[1700px]" : "max-w-5xl")}>
            {TABS.map((t, i) => (
              <button
                key={t.id} type="button" role="tab" id={`tab-${t.id}`} aria-selected={tab === t.id}
                aria-controls={`panel-${t.id}`} tabIndex={tab === t.id ? 0 : -1}
                ref={(el) => { tabRefs.current[t.id] = el; }}
                onClick={() => void setTab(t.id)} onKeyDown={(e) => onTabKey(e, i)}
                className={cn(
                  "rounded-t-lg border border-b-0 px-4 py-2 text-sm font-semibold transition-colors",
                  tab === t.id
                    ? "border-white/15 bg-black/75 text-[#ffd866] backdrop-blur-md"
                    : "border-transparent text-white/65 hover:bg-white/10 hover:text-white",
                )}
              >
                {t.label}
              </button>
            ))}
          </nav>
        )}

        <div className="min-h-0 flex-1 overflow-y-auto">
          <div className={cn("mx-auto px-4 py-4", wide ? "max-w-[1700px]" : "max-w-5xl")}>
            {phase === "loading" && <p className="mt-10 text-center text-sm text-white/60" role="status">Carregando…</p>}
            {phase === "fatal" && <FatalScreen error={fatal} />}
            {phase === "ready" && (
              <div role="tabpanel" id={`panel-${tab}`} aria-labelledby={`tab-${tab}`}>
                {tab === "converter" && <Converter />}
                {tab === "pdf" && <PdfTools />}
                {tab === "edit" && <PdfEditor />}
                {tab === "watch" && <Watch />}
                {tab === "settings" && <SettingsScreen />}
              </div>
            )}
          </div>
        </div>
      </div>

      <Toasts />
      <DropOverlay />
      <ConfirmDialog />
    </main>
  );
}

export default function App() {
  return (
    <AppProvider>
      <Shell />
    </AppProvider>
  );
}
