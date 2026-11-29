import type { IpcError } from "@/ipc/contract";
import { errorText } from "@/lib/labels";
import { useApp, type ToastKind } from "@/state/AppProvider";
import { cn } from "@/lib/utils";

const TOAST_TONE: Record<ToastKind, string> = {
  info: "border-white/25",
  success: "border-emerald-400/60",
  warn: "border-[#ffd866]/70",
  error: "border-[#ff6188]/80",
};

export function Toasts() {
  const { toasts, dismissToast } = useApp();
  return (
    <div className="pointer-events-none fixed bottom-4 right-4 z-50 flex w-[min(28rem,calc(100vw-2rem))] flex-col gap-2" aria-live="polite" role="status">
      {toasts.map((t) => (
        <div key={t.id} className={cn("pointer-events-auto flex items-start gap-3 rounded-lg border bg-black/90 p-3 text-sm shadow-lg backdrop-blur-md", TOAST_TONE[t.kind])}>
          <p className="flex-1">{t.text}</p>
          <button type="button" onClick={() => dismissToast(t.id)} aria-label="Fechar aviso" className="rounded px-1 text-white/60 hover:text-white">×</button>
        </div>
      ))}
    </div>
  );
}

export function DropOverlay() {
  const { dragging } = useApp();
  if (!dragging) return null;
  return (
    <div aria-hidden className="pointer-events-none fixed inset-0 z-40 flex items-center justify-center bg-black/75 p-6 backdrop-blur-sm">
      <div className="flex h-full w-full items-center justify-center rounded-2xl border-4 border-dashed border-[#ffd866]">
        <p className="text-2xl font-semibold text-[#ffd866]">Solte para adicionar à lista</p>
      </div>
    </div>
  );
}

export function FatalScreen({ error }: { error: IpcError | null }) {
  const mismatch = error?.code === "protocol_mismatch";
  return (
    <div role="alert" className="mx-auto mt-16 max-w-xl rounded-xl border border-[#ff6188]/70 bg-black/85 p-6 backdrop-blur-md">
      <h1 className="mb-2 text-lg font-semibold text-[#ff6188]">
        {mismatch ? "Versões incompatíveis" : "Não foi possível iniciar o C-onversor"}
      </h1>
      <p className="text-sm text-white/80">
        {mismatch
          ? "A interface e o programa são de versões diferentes. Reinstale ou atualize o C-onversor e abra-o novamente."
          : error ? errorText(error) : "Erro desconhecido."}
      </p>
      {error && <p className="mt-3 break-words text-xs text-white/45">Detalhe técnico: {error.code} — {error.message}</p>}
    </div>
  );
}
