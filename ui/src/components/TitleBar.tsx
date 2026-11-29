import { useEffect, useState, type CSSProperties, type ReactNode } from "react";
import { invoke, on } from "@/ipc/client";
import { cn } from "@/lib/utils";

// The native window has no caption: this bar is the drag region (WebView2 non-client region
// support turns `app-region: drag` into a real caption: drag, double-click maximize, Win+arrows,
// right-click system menu). Buttons opt out with `no-drag`.
const DRAG = { appRegion: "drag", WebkitAppRegion: "drag" } as CSSProperties;
const NO_DRAG = { appRegion: "no-drag", WebkitAppRegion: "no-drag" } as CSSProperties;

function CaptionButton({ label, onClick, danger, children }: {
  label: string; onClick: () => void; danger?: boolean; children: ReactNode;
}) {
  return (
    <button
      type="button" aria-label={label} title={label} onClick={onClick} style={NO_DRAG}
      className={cn(
        "flex h-full w-12 items-center justify-center text-white/70 transition-colors focus-visible:outline-offset-[-2px]",
        danger ? "hover:bg-[#ff6188] hover:text-black" : "hover:bg-white/10 hover:text-white",
      )}
    >
      <svg viewBox="0 0 10 10" className="h-2.5 w-2.5" aria-hidden fill="none" stroke="currentColor" strokeWidth="1">
        {children}
      </svg>
    </button>
  );
}

export function TitleBar() {
  const [maximized, setMaximized] = useState(false);

  useEffect(() => {
    let alive = true;
    invoke("window.control", { action: "state" }).then((r) => { if (alive) setMaximized(r.maximized); }).catch(() => {});
    const off = on("window.changed", (d) => setMaximized(d.maximized));
    return () => { alive = false; off(); };
  }, []);

  const act = (action: "minimize" | "toggleMaximize" | "close") => {
    invoke("window.control", { action }).then((r) => setMaximized(r.maximized)).catch(() => {});
  };

  return (
    <div
      style={DRAG}
      className="relative z-20 flex h-9 shrink-0 select-none items-center border-b border-white/[0.06] bg-black/35 backdrop-blur-md"
    >
      <div className="flex items-center gap-2 pl-3">
        <img src="./app-icon.png" alt="" className="h-[18px] w-[18px]" draggable={false} />
        <span className="text-[13px] font-medium tracking-wide text-white/75">C-onversor</span>
      </div>
      <div className="ml-auto flex h-full">
        <CaptionButton label="Minimizar" onClick={() => act("minimize")}>
          <path d="M0 5.5h10" />
        </CaptionButton>
        <CaptionButton label={maximized ? "Restaurar" : "Maximizar"} onClick={() => act("toggleMaximize")}>
          {maximized ? (
            <>
              <rect x="0.5" y="2.5" width="7" height="7" />
              <path d="M2.5 2.5V0.5h7v7h-2" />
            </>
          ) : (
            <rect x="0.5" y="0.5" width="9" height="9" />
          )}
        </CaptionButton>
        <CaptionButton label="Fechar" danger onClick={() => act("close")}>
          <path d="M0.5 0.5l9 9M9.5 0.5l-9 9" />
        </CaptionButton>
      </div>
    </div>
  );
}
