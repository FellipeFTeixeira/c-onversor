import { useCallback, useEffect, useId, useLayoutEffect, useRef, useState, type KeyboardEvent, type PointerEvent } from "react";
import { createPortal } from "react-dom";
import { cn } from "@/lib/utils";

/* ---------------------------------------------------------------- color math */

type Hsv = { h: number; s: number; v: number };   // h 0..360, s/v 0..1

const HEX_RE = /^#?([0-9a-f]{6})$/i;

function hexToHsv(hex: string): Hsv | null {
  const m = HEX_RE.exec(hex.trim());
  if (!m) return null;
  const n = parseInt(m[1], 16);
  const r = ((n >> 16) & 255) / 255, g = ((n >> 8) & 255) / 255, b = (n & 255) / 255;
  const max = Math.max(r, g, b), min = Math.min(r, g, b), d = max - min;
  let h = 0;
  if (d) {
    if (max === r) h = ((g - b) / d) % 6;
    else if (max === g) h = (b - r) / d + 2;
    else h = (r - g) / d + 4;
    h *= 60;
    if (h < 0) h += 360;
  }
  return { h, s: max ? d / max : 0, v: max };
}

function hsvToHex({ h, s, v }: Hsv): string {
  const f = (k: number) => {
    const kk = (k + h / 60) % 6;
    return v - v * s * Math.max(0, Math.min(kk, 4 - kk, 1));
  };
  const to = (x: number) => Math.round(x * 255).toString(16).padStart(2, "0");
  return `#${to(f(5))}${to(f(3))}${to(f(1))}`;
}

const clamp01 = (x: number) => Math.min(1, Math.max(0, x));

/* ------------------------------------------------------------------ presets */

const PRESETS: { hex: string; name: string }[] = [
  { hex: "#ffffff", name: "Branco" },
  { hex: "#f4f1ea", name: "Papel" },
  { hex: "#d4d4d8", name: "Cinza claro" },
  { hex: "#71717a", name: "Cinza" },
  { hex: "#27272a", name: "Grafite" },
  { hex: "#000000", name: "Preto" },
  { hex: "#ff6188", name: "Rosa" },
  { hex: "#fc9867", name: "Laranja" },
  { hex: "#ffd866", name: "Amarelo" },
  { hex: "#a9dc76", name: "Verde" },
  { hex: "#78dce8", name: "Ciano" },
  { hex: "#ab9df2", name: "Lilás" },
];

/* ---------------------------------------------------------------- component */

/** Friendly color picker: preset swatches, a saturation/brightness area, a hue bar and a hex field. */
export function ColorField({ id, value, onChange, label }: {
  id?: string; value: string; onChange: (hex: string) => void; label: string;
}) {
  const [open, setOpen] = useState(false);
  const [hsv, setHsv] = useState<Hsv>(() => hexToHsv(value) ?? { h: 0, s: 0, v: 1 });
  const [hexDraft, setHexDraft] = useState(value);
  const rootRef = useRef<HTMLDivElement>(null);
  const triggerRef = useRef<HTMLButtonElement>(null);
  const popRef = useRef<HTMLDivElement>(null);
  const [pos, setPos] = useState<{ left: number; top: number } | null>(null);
  const popId = useId();
  const current = HEX_RE.test(value) ? value.toLowerCase() : "#ffffff";

  // Keep the internal HSV in sync when the value changes from outside (hue is kept for greys).
  useEffect(() => {
    setHexDraft(current);
    setHsv((prev) => {
      if (hsvToHex(prev) === current) return prev;
      const next = hexToHsv(current);
      return next ? { ...next, h: next.s === 0 ? prev.h : next.h } : prev;
    });
  }, [current]);

  useEffect(() => {
    if (!open) return;
    const onDown = (e: globalThis.PointerEvent) => {
      const t = e.target as Node;
      if (rootRef.current?.contains(t) || popRef.current?.contains(t)) return;
      setOpen(false);
    };
    window.addEventListener("pointerdown", onDown);
    return () => window.removeEventListener("pointerdown", onDown);
  }, [open]);

  // The popover lives in a portal (panels use backdrop-filter, which traps z-index), placed
  // below the trigger, or above it when there is no room, and kept inside the viewport.
  useLayoutEffect(() => {
    if (!open) { setPos(null); return; }
    const place = () => {
      const tr = triggerRef.current?.getBoundingClientRect();
      const pop = popRef.current;
      if (!tr) return;
      const w = pop?.offsetWidth ?? 288, h = pop?.offsetHeight ?? 380, gap = 8, pad = 8;
      const below = tr.bottom + gap + h <= window.innerHeight - pad;
      const top = below ? tr.bottom + gap : Math.max(pad, tr.top - gap - h);
      const left = Math.min(Math.max(pad, tr.left), window.innerWidth - w - pad);
      setPos({ left, top });
    };
    place();
    const raf = requestAnimationFrame(place);
    window.addEventListener("resize", place);
    window.addEventListener("scroll", place, true);
    return () => {
      cancelAnimationFrame(raf);
      window.removeEventListener("resize", place);
      window.removeEventListener("scroll", place, true);
    };
  }, [open]);

  const commit = useCallback((next: Hsv) => {
    setHsv(next);
    onChange(hsvToHex(next));
  }, [onChange]);

  const drag = (el: HTMLElement, e: PointerEvent, apply: (x: number, y: number) => void) => {
    const rect = el.getBoundingClientRect();
    const move = (cx: number, cy: number) => apply(clamp01((cx - rect.left) / rect.width), clamp01((cy - rect.top) / rect.height));
    el.setPointerCapture(e.pointerId);
    move(e.clientX, e.clientY);
    const onMove = (ev: globalThis.PointerEvent) => move(ev.clientX, ev.clientY);
    const onUp = () => {
      el.removeEventListener("pointermove", onMove);
      el.removeEventListener("pointerup", onUp);
      el.removeEventListener("pointercancel", onUp);
    };
    el.addEventListener("pointermove", onMove);
    el.addEventListener("pointerup", onUp);
    el.addEventListener("pointercancel", onUp);
  };

  const onSvKey = (e: KeyboardEvent) => {
    const step = e.shiftKey ? 0.1 : 0.02;
    const map: Record<string, [number, number]> = {
      ArrowLeft: [-step, 0], ArrowRight: [step, 0], ArrowUp: [0, step], ArrowDown: [0, -step],
    };
    const d = map[e.key];
    if (!d) return;
    e.preventDefault();
    commit({ ...hsv, s: clamp01(hsv.s + d[0]), v: clamp01(hsv.v + d[1]) });
  };

  const onHueKey = (e: KeyboardEvent) => {
    const step = e.shiftKey ? 15 : 3;
    if (e.key !== "ArrowLeft" && e.key !== "ArrowRight") return;
    e.preventDefault();
    const h = (hsv.h + (e.key === "ArrowRight" ? step : -step) + 360) % 360;
    commit({ ...hsv, h });
  };

  const close = () => { setOpen(false); triggerRef.current?.focus(); };

  return (
    <div ref={rootRef} className="relative" onKeyDown={(e) => { if (e.key === "Escape" && open) { e.stopPropagation(); close(); } }}>
      <button
        ref={triggerRef} id={id} type="button" aria-haspopup="dialog" aria-expanded={open} aria-controls={popId}
        onClick={() => setOpen((o) => !o)}
        className="group flex h-9 w-full min-w-40 items-center gap-2.5 rounded-lg border border-white/15 bg-white/[0.04] pl-1.5 pr-3 text-sm transition-colors hover:border-white/30 hover:bg-white/[0.07]"
      >
        <span className="h-6 w-6 shrink-0 rounded-md ring-1 ring-inset ring-white/25" style={{ background: current }} />
        <span className="flex-1 text-left tabular-nums uppercase tracking-wide text-white/85">{current}</span>
        <svg viewBox="0 0 12 12" className={cn("h-3 w-3 text-white/50 transition-transform", open && "rotate-180")} aria-hidden>
          <path d="M2.5 4.5 6 8l3.5-3.5" fill="none" stroke="currentColor" strokeWidth="1.5" strokeLinecap="round" strokeLinejoin="round" />
        </svg>
      </button>

      {open && createPortal(
        <div
          ref={popRef} id={popId} role="dialog" aria-label={label}
          onKeyDown={(e) => { if (e.key === "Escape") { e.stopPropagation(); close(); } }}
          style={{ left: pos?.left ?? -9999, top: pos?.top ?? -9999 }}
          className="fixed z-50 w-72 rounded-2xl border border-white/10 bg-[#0e0d11]/95 p-3.5 shadow-[0_18px_50px_-12px_rgba(0,0,0,0.9)] backdrop-blur-xl"
        >
          <p className="mb-2 text-[11px] font-medium uppercase tracking-wider text-white/45">Sugestões</p>
          <div className="grid grid-cols-6 gap-2">
            {PRESETS.map((p) => {
              const active = p.hex === current;
              return (
                <button
                  key={p.hex} type="button" title={p.name} aria-label={p.name} aria-pressed={active}
                  onClick={() => onChange(p.hex)}
                  className={cn(
                    "h-8 w-full rounded-lg ring-1 ring-inset ring-white/15 transition-transform hover:scale-110",
                    active && "ring-2 ring-[#ffd866] ring-offset-2 ring-offset-[#0e0d11]",
                  )}
                  style={{ background: p.hex }}
                />
              );
            })}
          </div>

          <p className="mb-2 mt-4 text-[11px] font-medium uppercase tracking-wider text-white/45">Personalizada</p>
          <div
            role="slider" tabIndex={0} aria-label="Saturação e brilho"
            aria-valuetext={`saturação ${Math.round(hsv.s * 100)}%, brilho ${Math.round(hsv.v * 100)}%`}
            aria-valuenow={Math.round(hsv.s * 100)} aria-valuemin={0} aria-valuemax={100}
            onKeyDown={onSvKey}
            onPointerDown={(e) => drag(e.currentTarget, e, (x, y) => commit({ ...hsv, s: x, v: 1 - y }))}
            className="relative h-32 w-full cursor-crosshair touch-none rounded-xl"
            style={{
              background: `linear-gradient(to top, #000, transparent), linear-gradient(to right, #fff, hsl(${hsv.h} 100% 50%))`,
            }}
          >
            <span
              className="pointer-events-none absolute h-4 w-4 -translate-x-1/2 -translate-y-1/2 rounded-full border-2 border-white shadow-[0_0_0_1px_rgba(0,0,0,0.5),0_2px_6px_rgba(0,0,0,0.6)]"
              style={{ left: `${hsv.s * 100}%`, top: `${(1 - hsv.v) * 100}%`, background: hsvToHex(hsv) }}
            />
          </div>

          <div
            role="slider" tabIndex={0} aria-label="Matiz" aria-valuemin={0} aria-valuemax={360} aria-valuenow={Math.round(hsv.h)}
            onKeyDown={onHueKey}
            onPointerDown={(e) => drag(e.currentTarget, e, (x) => commit({ ...hsv, h: Math.min(359.9, x * 360) }))}
            className="relative mt-3 h-3 w-full cursor-pointer touch-none rounded-full"
            style={{ background: "linear-gradient(to right, #f00, #ff0, #0f0, #0ff, #00f, #f0f, #f00)" }}
          >
            <span
              className="pointer-events-none absolute top-1/2 h-4 w-4 -translate-x-1/2 -translate-y-1/2 rounded-full border-2 border-white shadow-[0_0_0_1px_rgba(0,0,0,0.5)]"
              style={{ left: `${(hsv.h / 360) * 100}%`, background: `hsl(${hsv.h} 100% 50%)` }}
            />
          </div>

          <div className="mt-4 flex items-center gap-2">
            <span className="h-9 w-9 shrink-0 rounded-lg ring-1 ring-inset ring-white/20" style={{ background: current }} />
            <label className="flex h-9 flex-1 items-center rounded-lg border border-white/15 bg-black/40 px-2.5 text-sm focus-within:border-[#ffd866]/70">
              <span className="text-white/40">#</span>
              <input
                aria-label="Código hexadecimal" spellCheck={false} maxLength={7}
                value={hexDraft.replace(/^#/, "")}
                onChange={(e) => {
                  const t = e.target.value.replace(/[^0-9a-f]/gi, "").slice(0, 6);
                  setHexDraft(`#${t}`);
                  if (t.length === 6) onChange(`#${t.toLowerCase()}`);
                }}
                onBlur={() => setHexDraft(current)}
                className="w-full bg-transparent pl-1 uppercase tracking-wide tabular-nums outline-none"
              />
            </label>
            <button type="button" onClick={close}
              className="h-9 rounded-lg bg-white/10 px-3 text-sm font-medium hover:bg-white/20">
              Pronto
            </button>
          </div>
        </div>,
        document.body,
      )}
    </div>
  );
}
