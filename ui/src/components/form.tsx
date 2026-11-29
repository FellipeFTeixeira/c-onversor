import { useId, type ButtonHTMLAttributes, type ReactNode, type SelectHTMLAttributes, type InputHTMLAttributes } from "react";
import { cn } from "@/lib/utils";

export function Panel({ title, children, className, actions, id }: {
  title?: ReactNode; children: ReactNode; className?: string; actions?: ReactNode; id?: string;
}) {
  return (
    <section id={id} className={cn("rounded-xl border border-white/10 bg-black/70 p-4 backdrop-blur-md", className)}>
      {(title || actions) && (
        <header className="mb-3 flex flex-wrap items-center justify-between gap-2">
          {title && <h2 className="text-sm font-semibold uppercase tracking-wider text-[#ffd866]">{title}</h2>}
          {actions && <div className="flex flex-wrap items-center gap-2">{actions}</div>}
        </header>
      )}
      {children}
    </section>
  );
}

type BtnVariant = "primary" | "secondary" | "danger" | "ghost";
const VARIANTS: Record<BtnVariant, string> = {
  primary: "bg-[#ff6188] text-black hover:bg-[#ff7a9b] disabled:bg-white/15 disabled:text-white/40",
  secondary: "border border-white/25 bg-white/5 text-[#fdf9f3] hover:bg-white/15 disabled:opacity-40",
  danger: "border border-[#ff6188]/60 bg-[#ff6188]/10 text-[#ff6188] hover:bg-[#ff6188]/25 disabled:opacity-40",
  ghost: "text-[#fdf9f3]/80 hover:bg-white/10 disabled:opacity-40",
};

export function Button({ variant = "secondary", size = "md", className, ...rest }:
  ButtonHTMLAttributes<HTMLButtonElement> & { variant?: BtnVariant; size?: "sm" | "md" }) {
  return (
    <button
      type="button"
      {...rest}
      className={cn(
        "inline-flex items-center justify-center gap-2 rounded-md font-semibold transition-colors disabled:cursor-not-allowed",
        size === "sm" ? "px-2 py-1 text-xs" : "px-3.5 py-2 text-sm",
        VARIANTS[variant], className,
      )}
    />
  );
}

const CONTROL =
  "rounded-md border border-white/20 bg-black/60 px-2 py-1.5 text-sm text-[#fdf9f3] disabled:opacity-40 hover:border-white/40";

export function Field({ label, hint, children, className }: {
  label: string; hint?: string; children: (id: string) => ReactNode; className?: string;
}) {
  const id = useId();
  return (
    <div className={cn("flex flex-col gap-1", className)}>
      <label htmlFor={id} className="text-xs text-white/70">{label}</label>
      {children(id)}
      {hint && <p className="text-[11px] text-white/45">{hint}</p>}
    </div>
  );
}

export function Select({ className, ...rest }: SelectHTMLAttributes<HTMLSelectElement>) {
  return <select {...rest} className={cn(CONTROL, className)} />;
}

export function TextInput({ className, ...rest }: InputHTMLAttributes<HTMLInputElement>) {
  return <input type="text" {...rest} className={cn(CONTROL, className)} />;
}

/** Number input that only reports valid, clamped numbers; empty reports undefined. */
export function NumberInput({ value, onChange, min, max, step = 1, id, className, disabled, "aria-label": ariaLabel }: {
  value: number | undefined; onChange: (v: number | undefined) => void; min: number; max: number;
  step?: number; id?: string; className?: string; disabled?: boolean; "aria-label"?: string;
}) {
  return (
    <input
      id={id} type="number" min={min} max={max} step={step} disabled={disabled} aria-label={ariaLabel}
      value={value ?? ""}
      onChange={(e) => {
        if (e.target.value === "") return onChange(undefined);
        const n = Number(e.target.value);
        if (Number.isFinite(n)) onChange(Math.min(max, Math.max(min, n)));
      }}
      className={cn(CONTROL, "w-24", className)}
    />
  );
}

export function Check({ checked, onChange, label, hint, disabled }: {
  checked: boolean; onChange: (v: boolean) => void; label: ReactNode; hint?: string; disabled?: boolean;
}) {
  const id = useId();
  return (
    <div className="flex items-start gap-2">
      <input
        id={id} type="checkbox" checked={checked} disabled={disabled}
        onChange={(e) => onChange(e.target.checked)}
        className="mt-0.5 h-4 w-4 shrink-0 accent-[#ff6188]"
      />
      <label htmlFor={id} className="text-sm leading-tight">
        {label}
        {hint && <span className="mt-0.5 block text-[11px] font-normal text-white/50">{hint}</span>}
      </label>
    </div>
  );
}

const CHIP_TONES = {
  neutral: "border-white/20 text-white/70",
  info: "border-[#fc9867]/60 text-[#fc9867]",
  ok: "border-emerald-400/50 text-emerald-300",
  bad: "border-[#ff6188]/70 text-[#ff6188]",
  warn: "border-[#ffd866]/60 text-[#ffd866]",
} as const;

export function Chip({ tone = "neutral", children, className }: {
  tone?: keyof typeof CHIP_TONES; children: ReactNode; className?: string;
}) {
  return (
    <span className={cn("inline-block rounded-full border px-2 py-0.5 text-[11px] font-semibold whitespace-nowrap", CHIP_TONES[tone], className)}>
      {children}
    </span>
  );
}

export function ProgressBar({ value, label }: { value: number | null; label: string }) {
  return (
    <div
      role="progressbar" aria-label={label} aria-valuemin={0} aria-valuemax={100}
      aria-valuenow={value === null ? undefined : Math.round(value * 100)}
      className="relative h-1.5 w-full overflow-hidden rounded-full bg-white/10"
    >
      {value === null ? (
        <div className="indeterminate-bar absolute inset-y-0 left-0 w-1/4 rounded-full bg-[#fc9867]" />
      ) : (
        <div className="h-full rounded-full bg-gradient-to-r from-[#ff6188] via-[#fc9867] to-[#ffd866]" style={{ width: `${Math.round(value * 100)}%` }} />
      )}
    </div>
  );
}
