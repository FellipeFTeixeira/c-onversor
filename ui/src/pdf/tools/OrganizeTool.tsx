import { useEffect, useRef, useState, type KeyboardEvent, type ReactNode } from "react";
import type { FileInfo, PdfInfo } from "@/ipc/contract";
import { invoke, toIpcError } from "@/ipc/client";
import { Button, Field, Panel, TextInput } from "@/components/form";
import { errorText } from "@/lib/labels";
import { cn } from "@/lib/utils";
import { useApp } from "@/state/AppProvider";
import { buildOrganize, buildRotate, normTurn } from "../ops";
import { markClass, OutputSection, PdfPicker, RunBar, SinglePdfInput, Thumb, useSinglePdf, useSortable, usePdfRun } from "../common";

function IconBtn({ label, onClick, children, danger }: { label: string; onClick: () => void; children: ReactNode; danger?: boolean }) {
  return (
    <button type="button" aria-label={label} title={label} onClick={(e) => { e.stopPropagation(); onClick(); }}
      className={cn("flex h-7 w-7 items-center justify-center rounded text-sm hover:bg-white/15", danger ? "text-[#ff6188]" : "text-white/80")}>
      {children}
    </button>
  );
}

// ------------------------------------------------------------------ Organizar

interface Item { uid: number; file: number; page: number; rotate: number }
let uidSeq = 0;
const pagesOf = (file: number, info: PdfInfo): Item[] => info.pages.map((_, page) => ({ uid: ++uidSeq, file, page, rotate: 0 }));

export function OrganizeTool() {
  const pdf = useSinglePdf();
  return (
    <div className="flex flex-col gap-4 pb-24">
      <SinglePdfInput pdf={pdf} hint="Depois você poderá adicionar páginas de outros PDFs." />
      {pdf.info && pdf.file && <OrganizeInner key={pdf.file.path} first={pdf.info} />}
    </div>
  );
}

function OrganizeInner({ first }: { first: PdfInfo }) {
  const { toast } = useApp();
  const [infos, setInfos] = useState<PdfInfo[]>([first]);
  const [items, setItems] = useState<Item[]>(() => pagesOf(0, first));
  const [name, setName] = useState("");
  const [focusUid, setFocusUid] = useState<number | null>(null);
  const host = useRef<HTMLUListElement | null>(null);
  const run = usePdfRun();

  useEffect(() => {
    if (focusUid === null) return;
    host.current?.querySelector<HTMLElement>(`[data-uid="${focusUid}"]`)?.focus();
  }, [focusUid, items]);

  const move = (from: number, to: number) => setItems((l) => {
    if (to < 0 || to >= l.length) return l;
    const a = [...l];
    const [x] = a.splice(from, 1);
    a.splice(to, 0, x);
    return a;
  });
  const sortable = useSortable({ count: items.length, onMove: move, horizontal: true });
  const rotate = (uid: number, d: number) => setItems((l) => l.map((x) => (x.uid === uid ? { ...x, rotate: normTurn(x.rotate + d) } : x)));
  const remove = (uid: number) => setItems((l) => l.filter((x) => x.uid !== uid));
  const duplicate = (uid: number) => setItems((l) => {
    const i = l.findIndex((x) => x.uid === uid);
    if (i < 0) return l;
    const a = [...l];
    a.splice(i + 1, 0, { ...l[i], uid: ++uidSeq });
    return a;
  });

  const infosRef = useRef<PdfInfo[]>([first]);
  const addFiles = async (files: FileInfo[]) => {
    for (const f of files) {
      try {
        const info = await invoke("pdf.info", { path: f.path });
        const at = infosRef.current.length;
        infosRef.current = [...infosRef.current, info];
        setInfos(infosRef.current);
        setItems((it) => [...it, ...pagesOf(at, info)]);
      } catch (e) {
        toast("error", `${f.name}: ${errorText(toIpcError(e))}`);
      }
    }
  };
  const restore = () => { infosRef.current = [first]; setInfos([first]); setItems(pagesOf(0, first)); };

  const onKey = (e: KeyboardEvent, i: number, uid: number) => {
    if ((e.ctrlKey || e.metaKey) && e.key === "ArrowLeft") { e.preventDefault(); move(i, i - 1); setFocusUid(uid); }
    else if ((e.ctrlKey || e.metaKey) && e.key === "ArrowRight") { e.preventDefault(); move(i, i + 1); setFocusUid(uid); }
    else if (e.key === "Delete" || e.key === "Backspace") { e.preventDefault(); remove(uid); }
    else if (e.key === "ArrowLeft" && i > 0) { e.preventDefault(); setFocusUid(items[i - 1].uid); }
    else if (e.key === "ArrowRight" && i < items.length - 1) { e.preventDefault(); setFocusUid(items[i + 1].uid); }
    else if (e.key.toLowerCase() === "r" && !e.ctrlKey) { e.preventDefault(); rotate(uid, e.shiftKey ? -90 : 90); }
    else if (e.key.toLowerCase() === "d" && (e.ctrlKey || e.metaKey)) { e.preventDefault(); duplicate(uid); }
  };

  const op = buildOrganize(infos.map((i) => i.path), items.map((x) => ({ file: x.file, page: x.page, rotate: x.rotate })), name);
  const multi = infos.length > 1;
  return (
    <>
      <Panel title={`Páginas (${items.length})`}
        actions={<>
          <PdfPicker compact multiple title="Adicionar PDF" onFiles={(f) => void addFiles(f)} />
          <Button size="sm" onClick={restore}>Restaurar</Button>
        </>}>
        <p className="mb-3 text-xs text-white/55">
          Arraste as páginas para reordenar. Com o teclado: selecione uma página e use Ctrl+← / Ctrl+→; R gira, Ctrl+D duplica, Delete remove.
        </p>
        <ul ref={(el) => { host.current = el; sortable.containerRef.current = el; }} aria-label="Páginas do novo PDF"
          className="grid justify-center gap-4" style={{ gridTemplateColumns: "repeat(auto-fill, 140px)" }}>
          {items.map((it, i) => (
            <li key={it.uid} data-uid={it.uid} tabIndex={0} aria-label={`Posição ${i + 1}: página ${it.page + 1}${multi ? ` do arquivo ${it.file + 1}` : ""}`}
              onKeyDown={(e) => onKey(e, i, it.uid)} {...sortable.itemProps(i)}
              className={cn("flex cursor-grab touch-none select-none flex-col items-center gap-1 rounded-lg p-1.5 outline-offset-2 hover:bg-white/5",
                sortable.dragFrom === i && "opacity-40", markClass(sortable.mark(i), true))}>
              <Thumb path={infos[it.file].path} page={it.page} pageInfo={infos[it.file].pages[it.page]} w={124} rotate={it.rotate} />
              <span className="text-xs font-semibold text-[#ffd866]">{i + 1}
                {multi && <span className="ml-1 font-normal text-white/55">· arq. {it.file + 1} p. {it.page + 1}</span>}
              </span>
              <div data-nodrag className="flex">
                <IconBtn label="Girar para a esquerda" onClick={() => rotate(it.uid, -90)}>↺</IconBtn>
                <IconBtn label="Girar para a direita" onClick={() => rotate(it.uid, 90)}>↻</IconBtn>
                <IconBtn label="Duplicar página" onClick={() => duplicate(it.uid)}>⧉</IconBtn>
                <IconBtn label="Excluir página" danger onClick={() => remove(it.uid)}>✕</IconBtn>
              </div>
            </li>
          ))}
        </ul>
        {items.length === 0 && <p className="py-6 text-center text-sm text-white/60">Todas as páginas foram excluídas. Clique em “Restaurar”.</p>}
        {multi && (
          <ol className="mt-4 list-decimal pl-6 text-xs text-white/60">
            {infos.map((i) => <li key={i.path} className="truncate">{i.name} ({i.pageCount} páginas)</li>)}
          </ol>
        )}
      </Panel>
      <Panel title="Resultado">
        <Field label="Nome do PDF (opcional)" hint="Sem nome, usa “<primeiro arquivo> (organizado).pdf”.">
          {(id) => <TextInput id={id} value={name} maxLength={120} onChange={(e) => setName(e.target.value)} />}
        </Field>
      </Panel>
      <OutputSection />
      <RunBar run={run} label="Criar PDF" disabledReason={op ? null : "Mantenha ao menos uma página."} onRun={() => op && void run.run(op)} />
    </>
  );
}

// ------------------------------------------------------------------ Rodar

export function RotateTool() {
  const pdf = useSinglePdf();
  return (
    <div className="flex flex-col gap-4 pb-24">
      <SinglePdfInput pdf={pdf} />
      {pdf.info && pdf.file && <RotateInner key={pdf.file.path} info={pdf.info} />}
    </div>
  );
}

function RotateInner({ info }: { info: PdfInfo }) {
  const [rot, setRot] = useState<number[]>(() => info.pages.map(() => 0));
  const run = usePdfRun();
  const turn = (i: number, d: number) => setRot((r) => r.map((v, k) => (k === i ? normTurn(v + d) : v)));
  const all = (d: number) => setRot((r) => r.map((v) => normTurn(v + d)));
  const op = buildRotate(info.path, new Map(rot.map((v, i) => [i, v] as [number, number])));
  const changed = rot.filter((v) => v !== 0).length;
  return (
    <>
      <Panel title="Girar páginas"
        actions={<>
          <Button size="sm" onClick={() => all(-90)}>↺ Girar todas</Button>
          <Button size="sm" onClick={() => all(90)}>Girar todas ↻</Button>
          <Button size="sm" disabled={!changed} onClick={() => setRot(info.pages.map(() => 0))}>Desfazer giros</Button>
        </>}>
        <ul aria-label="Páginas" className="grid justify-center gap-4" style={{ gridTemplateColumns: "repeat(auto-fill, 140px)" }}>
          {info.pages.map((pg, i) => (
            <li key={i} className="flex flex-col items-center gap-1 rounded-lg p-1.5">
              <Thumb path={info.path} page={i} pageInfo={pg} w={124} rotate={rot[i]} className={cn(rot[i] && "ring-2 ring-[#fc9867]")} />
              <span className={cn("text-xs", rot[i] ? "font-semibold text-[#fc9867]" : "text-white/65")}>{i + 1}{rot[i] ? ` · ${rot[i]}°` : ""}</span>
              <div className="flex">
                <IconBtn label={`Girar página ${i + 1} para a esquerda`} onClick={() => turn(i, -90)}>↺</IconBtn>
                <IconBtn label={`Girar página ${i + 1} para a direita`} onClick={() => turn(i, 90)}>↻</IconBtn>
              </div>
            </li>
          ))}
        </ul>
        <p className="mt-3 text-sm text-white/80" aria-live="polite">{changed ? `${changed} página${changed === 1 ? "" : "s"} com giro.` : "Nenhuma página girada ainda."}</p>
      </Panel>
      <OutputSection />
      <RunBar run={run} label="Aplicar giros" disabledReason={op ? null : "Gire pelo menos uma página."} onRun={() => op && void run.run(op)} />
    </>
  );
}
