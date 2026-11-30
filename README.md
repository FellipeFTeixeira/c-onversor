# C-onversor

Conversor de arquivos 100% local para Windows (C + WebView2). Nenhum arquivo sai do computador:
sem internet, sem telemetria, sem nuvem.

Converte imagens (PNG, JPG, WebP, BMP, GIF, TIFF, ICO), imagens e documentos do Office para PDF,
e dados/texto (CSV ↔ JSON ↔ XLSX, YAML ↔ JSON, recodificação de texto). Aceita arrastar e soltar,
lotes, o menu de contexto do Explorer e pastas monitoradas.

**Ferramentas PDF** (também 100% locais): juntar, dividir, remover e extrair páginas, organizar,
girar, inserir números de página, recortar e **OCR** (gera um PDF pesquisável com o OCR do próprio
Windows). A aba **Editar PDF** adiciona texto, imagens, desenho à mão livre e formas sobre as páginas;
segure o mouse parado no fim de um traço e ele vira a forma perfeita (reta, círculo, retângulo…).

## Download e instalação

> **Baixe aqui:** [**C-onversor-win64.zip**](https://github.com/FellipeFTeixeira/c-onversor/releases/latest/download/C-onversor-win64.zip)
> — versão atual: [**0.2.0**](https://github.com/FellipeFTeixeira/c-onversor/releases/tag/v0.2.0) (ferramentas PDF, editor de PDF e OCR)
> (todas as versões: [Releases](https://github.com/FellipeFTeixeira/c-onversor/releases))

O app é portátil: não tem instalador, basta extrair e abrir.

1. Baixe o `C-onversor-win64.zip` no link acima.
2. Clique com o botão direito no zip → **Extrair tudo…** e escolha uma pasta fixa, por exemplo
   `%LOCALAPPDATA%\Programs\C-onversor` (cole esse caminho na barra de endereço do Explorer).
3. Abra a pasta extraída e dê dois cliques em **`c-onversor.exe`**.
4. Opcional: clique com o botão direito em `c-onversor.exe` → **Mostrar mais opções** →
   **Enviar para** → **Área de trabalho (criar atalho)**, ou fixe-o na barra de tarefas.

O executável é **`C-onversor\c-onversor.exe`**, dentro da pasta extraída. Ele precisa da pasta
**`ui\`** ao lado: mova sempre a pasta `C-onversor` inteira, nunca o `.exe` sozinho.

```
C-onversor\
├── c-onversor.exe       ← o aplicativo (abra este)
├── c-onversor-cli.exe   ← ferramenta de linha de comando (opcional)
└── ui\                  ← interface (obrigatória, não apague)
```

**Aviso do Windows (SmartScreen):** o executável ainda não é assinado digitalmente, então na
primeira execução o Windows pode mostrar "O Windows protegeu o computador". Clique em
**Mais informações** → **Executar assim mesmo**.

### Requisitos

- Windows 11 ou Windows 10 versão 1903 ou mais nova, 64 bits.
- Microsoft Edge WebView2 Runtime: já vem no Windows 11. No Windows 10, se o app avisar que falta,
  instale pelo site da Microsoft.
- Opcional: [LibreOffice](https://www.libreoffice.org/) instalado, apenas para converter
  documentos do Office (DOCX, XLSX, PPTX…) em PDF.

### Menu de contexto do Explorer

Em **Configurações**, ative "Mostrar 'Converter com C-onversor' no menu do Explorer". No Windows 11
a opção aparece em **Mostrar mais opções**. Se você mover a pasta do app depois, desative e ative de
novo para atualizar o caminho.

### Atualizar

Feche o app, baixe o zip novo e extraia por cima da pasta antiga (substituindo os arquivos).
As configurações são mantidas.

### Desinstalar

1. Em **Configurações**, desative o menu de contexto (ou rode `c-onversor.exe --unregister-context-menu`).
2. Apague a pasta do app.
3. Opcional: apague `%APPDATA%\C-onversor` (configurações) e `%LOCALAPPDATA%\C-onversor` (cache do WebView2).

## Para desenvolvedores

- Arquitetura: `docs/architecture.md`
- Contrato IPC: `docs/ipc-contract.md` + `ui/src/ipc/contract.ts`
- Código nativo: `native/` — interface: `ui/`

### Gerar o executável a partir do código

Requer VS 2022 Build Tools (MSVC), vcpkg em `C:\vcpkg` e Node 24.

```powershell
cd ui; npm ci; npm run build; cd ..
powershell -ExecutionPolicy Bypass -File native\scripts\build.ps1
powershell -ExecutionPolicy Bypass -File native\scripts\package.ps1
```

O resultado fica em **`dist\C-onversor\c-onversor.exe`** (com `ui\` ao lado). É essa pasta
`dist\C-onversor` que vai compactada no zip da release.

Para trabalhar na interface com o app real: `npm run dev` em `ui\` e
`dist\C-onversor\c-onversor.exe --dev-url=http://localhost:5173 --debug`.
