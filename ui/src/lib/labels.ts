import type { ErrorCode, FileKind, IpcError, JobState, TargetFormat, WatchRuleStatus, Events } from "@/ipc/contract";

export const TARGET_LABELS: Record<TargetFormat, string> = {
  png: "PNG",
  jpg: "JPEG",
  webp: "WebP",
  bmp: "BMP",
  gif: "GIF",
  tiff: "TIFF",
  ico: "Ícone (ICO)",
  pdf: "PDF",
  csv: "CSV",
  json: "JSON",
  xlsx: "Excel (XLSX)",
  yaml: "YAML",
  text: "Texto (recodificar)",
};

export const IMAGE_TARGETS: readonly TargetFormat[] = ["png", "jpg", "webp", "bmp", "gif", "tiff", "ico"];
export const DATA_TARGETS: readonly TargetFormat[] = ["csv", "json", "xlsx", "yaml"];

export const KIND_LABELS: Record<FileKind, string> = {
  image: "Imagem",
  document: "Documento",
  spreadsheet: "Planilha",
  data: "Dados",
  text: "Texto",
  pdf: "PDF",
  unknown: "Desconhecido",
};

export const ERROR_LABELS: Record<ErrorCode, string> = {
  invalid_request: "Pedido inválido.",
  unknown_command: "Comando desconhecido.",
  protocol_mismatch: "A interface e o programa são de versões incompatíveis.",
  not_found: "Arquivo não encontrado.",
  access_denied: "Acesso negado a este arquivo ou pasta.",
  unsupported_format: "Formato de arquivo não suportado.",
  unsupported_conversion: "Esta conversão não é suportada para o arquivo.",
  unsupported_structure: "A estrutura dos dados não permite esta conversão (esperado uma lista de objetos ou de listas).",
  decode_failed: "Não foi possível ler o arquivo. Ele pode estar corrompido.",
  encode_failed: "Não foi possível gerar o arquivo de saída.",
  too_large: "O arquivo é grande demais para ser convertido.",
  limit_exceeded: "O arquivo excede os limites de estrutura ou quantidade.",
  libreoffice_missing: "LibreOffice não encontrado. Instale-o para converter documentos.",
  libreoffice_failed: "O LibreOffice não conseguiu converter o documento.",
  timeout: "A conversão demorou demais e foi interrompida.",
  cancelled: "Conversão cancelada.",
  io_error: "Erro ao ler ou gravar o arquivo.",
  busy: "O programa está ocupado. Tente novamente.",
  internal: "Erro interno inesperado.",
  pdf_password_required: "O PDF está protegido por senha; abra-o sem senha e tente de novo.",
  ocr_unavailable: "O reconhecimento de texto (OCR) do Windows não está disponível para este idioma.",
};

export function errorText(e: IpcError | undefined | null): string {
  if (!e) return "";
  return ERROR_LABELS[e.code] ?? ERROR_LABELS.internal;
}

export const WARNING_LABELS: Record<string, string> = {
  animation_flattened: "Animação reduzida ao primeiro quadro.",
  multipage_flattened: "Apenas a primeira página/quadro foi convertida.",
  alpha_flattened: "A transparência foi substituída pela cor de fundo.",
  icc_ignored: "O perfil de cor do arquivo foi ignorado.",
  metadata_not_copied: "Os metadados não puderam ser copiados.",
  upscale_skipped: "A imagem não foi ampliada (ampliação desativada).",
  encoding_fallback: "Codificação não era UTF-8; foi lida como Windows-1252.",
  multi_document: "O arquivo tinha vários documentos; o resultado é uma lista.",
  lossy_encoding: "Alguns caracteres não existem na codificação escolhida e viraram \"?\".",
  pdf_text_replaced: "Alguns caracteres não existem na fonte do PDF e foram trocados por \"?\".",
  pdf_structure_lost: "Marcadores, formulários ou links do original não puderam ser mantidos.",
  ocr_nothing_to_do: "Nenhuma página precisava de reconhecimento de texto.",
  ocr_skewed: "Algumas páginas estão inclinadas; o texto reconhecido pode ter erros.",
  pdf_repaired: "O PDF estava danificado e foi reparado automaticamente.",
};

export function warningText(id: string): string {
  return WARNING_LABELS[id] ?? `Aviso: ${id}`;
}

export const STATE_LABELS: Record<JobState | "idle", string> = {
  idle: "Pronto",
  queued: "Na fila",
  running: "Convertendo",
  done: "Concluído",
  failed: "Falhou",
  cancelled: "Cancelado",
  skipped: "Ignorado",
};

export const STAGE_LABELS: Record<string, string> = {
  queued: "Na fila",
  decode: "Lendo",
  process: "Processando",
  encode: "Codificando",
  write: "Gravando",
  libreoffice: "LibreOffice",
  done: "Concluído",
};

export const WATCH_EVENT_LABELS: Record<Events["watch.event"]["kind"], string> = {
  started: "Monitoramento iniciado",
  stopped: "Monitoramento parado",
  detected: "Arquivo detectado",
  converted: "Arquivo convertido",
  failed: "Falha na conversão",
  error: "Erro no monitoramento",
};

export const CONFLICT_LABELS = { rename: "Renomear (nome (1))", overwrite: "Sobrescrever", skip: "Pular" } as const;

export function watchStatusText(s: WatchRuleStatus | undefined, enabled: boolean): string {
  if (!enabled) return "Desativada";
  if (!s) return "Aguardando";
  if (s.error) return errorText(s.error);
  return s.active ? "Monitorando" : "Parada";
}
