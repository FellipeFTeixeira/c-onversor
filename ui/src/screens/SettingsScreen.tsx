import { useEffect, useState } from "react";
import type { ConvertOptions } from "@/ipc/contract";
import { invoke, toIpcError } from "@/ipc/client";
import { Button, Check, Chip, Field, Panel, Select, TextInput } from "@/components/form";
import { OptionsEditor } from "@/components/OptionsEditor";
import { errorText } from "@/lib/labels";
import { useApp } from "@/state/AppProvider";
import { animationEnabled } from "@/state/ui";

export default function SettingsScreen() {
  const { settings, capabilities, info, updateSettings, refreshCapabilities, setContextMenu, toast, setOptions } = useApp();
  const [defaults, setDefaults] = useState<ConvertOptions>({});
  const [dirty, setDirty] = useState(false);
  const [loPath, setLoPath] = useState("");

  useEffect(() => {
    if (settings && !dirty) setDefaults(structuredClone(settings.defaults) as ConvertOptions);
    if (settings) setLoPath(settings.libreofficePath ?? "");
    // Re-sync only when the saved settings change.
    // eslint-disable-next-line react-hooks/exhaustive-deps
  }, [settings]);

  if (!settings || !capabilities) return null;
  const lo = capabilities.libreoffice;
  const registered = capabilities.contextMenu.registered;

  const saveDefaults = async () => {
    const saved = await updateSettings((s) => { s.defaults = structuredClone(defaults) as typeof s.defaults; });
    if (saved) {
      setDirty(false);
      setOptions(structuredClone(saved.defaults) as ConvertOptions);
      toast("success", "Opções padrão salvas.");
    }
  };

  const pickLo = async () => {
    try {
      const r = await invoke("output.pickFolder", { initial: settings.libreofficePath });
      if (r.path) setLoPath(r.path);
    } catch (e) {
      toast("error", errorText(toIpcError(e)));
    }
  };
  const saveLo = async () => {
    const v = loPath.trim();
    const saved = await updateSettings((s) => { s.libreofficePath = v ? v : null; });
    if (saved) { await refreshCapabilities(); toast("success", "Caminho do LibreOffice salvo."); }
  };

  return (
    <div className="flex flex-col gap-4 pb-8">
      <Panel title="Integração com o Windows">
        <Check
          checked={registered}
          onChange={(v) => void setContextMenu(v)}
          label={"Mostrar \"Converter com C-onversor\" no menu do Explorer"}
          hint={"No Windows 11, o item aparece em \"Mostrar mais opções\" (menu clássico), ao clicar com o botão direito em arquivos e pastas."}
        />
      </Panel>

      <Panel title="LibreOffice (documentos e planilhas para PDF)">
        <div className="mb-3 flex flex-wrap items-center gap-3 text-sm">
          <Chip tone={lo.available ? "ok" : "bad"}>{lo.available ? "Encontrado" : "Não encontrado"}</Chip>
          {lo.available && <span className="text-white/70">{lo.version ? `Versão ${lo.version} · ` : ""}{lo.path}</span>}
          {!lo.available && <span className="text-white/60">Sem o LibreOffice, documentos do Office não podem ser convertidos em PDF.</span>}
          <Button size="sm" onClick={() => void refreshCapabilities()}>Detectar novamente</Button>
        </div>
        <div className="flex flex-wrap items-end gap-2">
          <Field label="Caminho manual (pasta \program do LibreOffice; vazio = detectar sozinho)" className="min-w-72 flex-1">
            {(id) => <TextInput id={id} value={loPath} onChange={(e) => setLoPath(e.target.value)} placeholder="C:\Program Files\LibreOffice\program" />}
          </Field>
          <Button onClick={() => void pickLo()}>Escolher pasta</Button>
          <Button variant="primary" onClick={() => void saveLo()}>Salvar caminho</Button>
        </div>
      </Panel>

      <Panel title="Desempenho">
        <Field label="Conversões simultâneas" hint="De 1 a 4. Documentos do LibreOffice sempre são convertidos um por vez.">
          {(id) => (
            <Select id={id} className="w-28" value={settings.maxParallelJobs}
              onChange={(e) => {
                // Read the value now: the mutator runs later, after React has reset the controlled select.
                const n = Number(e.target.value);
                void updateSettings((s) => { s.maxParallelJobs = n; });
              }}>
              {[1, 2, 3, 4].map((n) => <option key={n} value={n}>{n}</option>)}
            </Select>
          )}
        </Field>
      </Panel>

      <Panel title="Aparência">
        <Check
          checked={animationEnabled(settings)}
          onChange={(v) => void updateSettings((s) => { s.ui = { ...s.ui, backgroundAnimation: v }; })}
          label="Animação de fundo"
          hint="Desative para economizar processador e bateria. Também é desativada automaticamente se o Windows pedir menos movimento."
        />
      </Panel>

      <Panel
        title="Opções padrão de conversão"
        actions={<Button variant="primary" disabled={!dirty} onClick={() => void saveDefaults()}>Salvar padrões</Button>}
      >
        <OptionsEditor value={defaults} onChange={(o) => { setDefaults(o); setDirty(true); }} sections={["image", "pdf", "data", "text"]} />
      </Panel>

      <Panel title="Sobre o C-onversor">
        <p className="text-sm text-white/80">
          Seus arquivos nunca saem do computador: toda a conversão acontece localmente, sem envio para servidores, sem telemetria e sem verificação de atualizações.
        </p>
        <p className="mt-2 text-xs text-white/50">
          Versão {info.version || "—"}{info.native ? "" : " · modo simulado (navegador, sem o programa nativo)"}
        </p>
      </Panel>
    </div>
  );
}
