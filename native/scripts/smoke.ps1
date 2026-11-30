# End-to-end smoke test for c-onversor-cli. Copies samples to a temp dir; exits non-zero on any failure.
param(
    [string]$Build = "",
    [string]$Samples = ""
)
$ErrorActionPreference = "Stop"
$root = Resolve-Path "$PSScriptRoot\..\.."
if (-not $Build)   { $Build = Join-Path $root "native\build\release" }
if (-not $Samples) { $Samples = Join-Path $root "samples" }
$cli = Join-Path $Build "c-onversor-cli.exe"
if (-not (Test-Path $cli)) { Write-Host "missing $cli"; exit 2 }

$tmp = Join-Path ([IO.Path]::GetTempPath()) ("c-onversor-smoke-" + [guid]::NewGuid().ToString("N"))
New-Item -ItemType Directory -Path $tmp | Out-Null
Copy-Item -Path (Join-Path $Samples "*") -Destination $tmp -Recurse
$out = Join-Path $tmp "out"
New-Item -ItemType Directory -Path $out | Out-Null
[Console]::OutputEncoding = [Text.Encoding]::UTF8
Add-Type -AssemblyName System.IO.Compression.FileSystem

$script:fail = 0
function Check([string]$name, [bool]$ok, [string]$detail = "") {
    if ($ok) { Write-Host ("PASS  " + $name) } else { Write-Host ("FAIL  " + $name + "  " + $detail); $script:fail++ }
}
# Runs the CLI; returns @{code; lines; json (parsed last line)}
function Invoke-Cvt([string[]]$cliArgs) {
    $quoted = $cliArgs | ForEach-Object { if ($_ -match '[\s"]') { '"' + ($_ -replace '"', '\"') + '"' } else { $_ } }
    $psi = New-Object Diagnostics.ProcessStartInfo
    $psi.FileName = $cli
    $psi.Arguments = ($quoted -join " ")
    $psi.UseShellExecute = $false
    $psi.RedirectStandardOutput = $true
    $psi.RedirectStandardError = $true
    $psi.StandardOutputEncoding = [Text.Encoding]::UTF8
    $psi.WorkingDirectory = $tmp
    $p = [Diagnostics.Process]::Start($psi)
    $stdout = $p.StandardOutput.ReadToEnd()
    $null = $p.StandardError.ReadToEnd()
    $p.WaitForExit()
    $lines = @($stdout -split "`r?`n" | Where-Object { $_ -ne "" })
    $j = $null
    if ($lines.Count -gt 0) { try { $j = $lines[-1] | ConvertFrom-Json } catch { } }
    return @{ code = $p.ExitCode; lines = $lines; json = $j }
}
function Bytes([string]$p) { return [IO.File]::ReadAllBytes($p) }
function Latin1([string]$p) { return [Text.Encoding]::GetEncoding(28591).GetString((Bytes $p)) }
function Utf8([string]$p) { return [IO.File]::ReadAllText($p, [Text.Encoding]::UTF8) }
function Convert-To([string]$target, [string]$file, [string[]]$extra = @()) {
    return Invoke-Cvt (@("convert", "--to", $target, "--out", $out) + $extra + @((Join-Path $tmp $file)))
}

try {
    # 1. png -> jpg
    $r = Convert-To "jpg" "sample.png"
    $o = $r.json.output
    $b = if ($o -and (Test-Path $o)) { Bytes $o } else { @() }
    Check "1a png->jpg exit 0 and FF D8 FF" ($r.code -eq 0 -and $b.Length -gt 3 -and $b[0] -eq 0xFF -and $b[1] -eq 0xD8 -and $b[2] -eq 0xFF) ($r.lines -join " | ")
    $ins = Invoke-Cvt @("inspect", $o)
    Check "1b inspect reports jpg" ($ins.json.files[0].detectedFormat -eq "jpg")

    # 2. other image targets
    $magic = @{
        webp = { param($x) $s = [Text.Encoding]::ASCII.GetString($x, 0, 12); $s.StartsWith("RIFF") -and $s.EndsWith("WEBP") }
        gif  = { param($x) [Text.Encoding]::ASCII.GetString($x, 0, 3) -eq "GIF" }
        ico  = { param($x) $x[0] -eq 0 -and $x[1] -eq 0 -and $x[2] -eq 1 -and $x[3] -eq 0 -and $x[4] -ge 1 }
        bmp  = { param($x) $x[0] -eq 0x42 -and $x[1] -eq 0x4D }
        tiff = { param($x) ($x[0] -eq 0x49 -and $x[1] -eq 0x49 -and $x[2] -eq 0x2A) -or ($x[0] -eq 0x4D -and $x[1] -eq 0x4D) }
    }
    foreach ($t in @("webp", "gif", "ico", "bmp", "tiff")) {
        $r = Convert-To $t "sample.png"
        $ok = $false
        if ($r.code -eq 0 -and $r.json.output -and (Test-Path $r.json.output)) {
            $x = Bytes $r.json.output
            $ok = $x.Length -gt 16 -and (& $magic[$t] $x)
            if ($ok) { $i2 = Invoke-Cvt @("inspect", $r.json.output); $ok = ($i2.json.files.Count -eq 1) }
        }
        Check ("2 png->$t valid file") $ok ($r.lines -join " | ")
    }

    # 3. csv -> json
    $r = Convert-To "json" "sample.csv"
    $rows = $null
    if ($r.json.output) { $rows = (Utf8 $r.json.output) | ConvertFrom-Json }
    $a = [char]0x00E3
    Check "3a csv->json cep string" ($rows[0].cep -is [string] -and $rows[0].cep -eq "01310-100")
    Check "3b valor 1234.5 number" ($rows[0].valor -eq 1234.5 -and $rows[0].valor -isnot [string])
    Check "3c ativo true" ($rows[0].ativo -eq $true)
    Check "3d newline in quotes preserved" ($rows[0].obs -match "linha 1[\r\n]+linha 2")
    Check "3e accents survive" ($rows[0].nome -eq ("Jo" + $a + "o"))
    Check "3f 007 stays string" ($rows[1].cep -is [string] -and $rows[1].cep -eq "007")

    # 4. json -> csv / xlsx
    $r = Convert-To "csv" "sample.json"
    Check "4a json->csv" ($r.code -eq 0 -and (Test-Path $r.json.output)) ($r.lines -join " | ")
    $r = Convert-To "xlsx" "sample.json"
    $ok = $false
    if ($r.code -eq 0 -and (Test-Path $r.json.output)) {
        $z = [IO.Compression.ZipFile]::OpenRead($r.json.output)
        try { $ok = $null -ne ($z.Entries | Where-Object { $_.FullName -eq "xl/worksheets/sheet1.xml" }) } finally { $z.Dispose() }
    }
    Check "4b json->xlsx is a zip with sheet1.xml" $ok ($r.lines -join " | ")
    # xlsx -> csv round trip
    $r2 = Invoke-Cvt @("convert", "--to", "csv", "--out", (Join-Path $out "x2"), $r.json.output)
    Check "4c xlsx->csv" ($r2.code -eq 0 -and (Test-Path $r2.json.output)) ($r2.lines -join " | ")

    # 5. yaml -> json (YAML 1.2 core schema)
    $r = Convert-To "json" "sample.yaml"
    $y = $null
    if ($r.json.output) { $y = (Utf8 $r.json.output) | ConvertFrom-Json }
    Check "5a versao is string 1.0" ($y.versao -is [string] -and $y.versao -eq "1.0")
    Check "5b ativo is string yes" ($y.ativo -is [string] -and $y.ativo -eq "yes")
    Check "5c porta 8080 number" ($y.porta -eq 8080 -and $y.porta -isnot [string])
    Check "5d vazio null" (($y.PSObject.Properties.Name -contains "vazio") -and $null -eq $y.vazio)
    Check "5e merge key resolved" ($y.derivado.cor -eq "azul" -and $y.derivado.nome -eq ("A" + [char]0x00E7 + [char]0x00E3 + "o"))

    # 6. json -> yaml -> json round trip
    $r = Convert-To "yaml" "sample.json"
    $r2 = Invoke-Cvt @("convert", "--to", "json", "--out", (Join-Path $out "rt"), $r.json.output)
    $orig = (Utf8 (Join-Path $tmp "sample.json")) | ConvertFrom-Json | ConvertTo-Json -Depth 20 -Compress
    $back = if ($r2.json.output) { (Utf8 $r2.json.output) | ConvertFrom-Json | ConvertTo-Json -Depth 20 -Compress } else { "" }
    Check "6 json->yaml->json equal" ($orig -eq $back) ("orig=" + $orig + " back=" + $back)

    # 7. text re-encoding
    $opts = '{"text":{"encoding":"utf-8","eol":"lf"}}'
    $r = Convert-To "text" "sample-cp1252.txt" @("--options", $opts)
    $bytes = if ($r.json.output) { Bytes $r.json.output } else { @() }
    $txt = [Text.Encoding]::UTF8.GetString($bytes)
    Check "7a cp1252->utf-8 Ola" ($txt.Contains("Ol" + [char]0x00E1))
    Check "7b euro and em dash" ($txt.Contains([string][char]0x20AC) -and $txt.Contains([string][char]0x2014))
    Check "7c LF endings only" (-not ($bytes -contains 13))
    $opts2 = '{"text":{"encoding":"windows-1252","eol":"keep"}}'
    $r = Convert-To "text" "sample-utf16le.txt" @("--options", $opts2, "--conflict", "overwrite")
    $src = [IO.File]::ReadAllText((Join-Path $tmp "sample-utf16le.txt"), [Text.Encoding]::Unicode)
    $dst = if ($r.json.output) { [IO.File]::ReadAllText($r.json.output, [Text.Encoding]::GetEncoding(1252)) } else { "" }
    Check "7d utf-16le->windows-1252" ($r.code -eq 0 -and $dst.TrimStart([char]0xFEFF) -eq $src.TrimStart([char]0xFEFF)) ($r.lines -join " | ")

    # 8. combined pdf
    $pdfOut = Join-Path $out "pdf"
    $r = Invoke-Cvt @("convert", "--to", "pdf", "--combine", "--out", $pdfOut, (Join-Path $tmp "sample.png"), (Join-Path $tmp "sample.jpg"), (Join-Path $tmp "sample.gif"))
    $ok = $false; $detail = ($r.lines -join " | ")
    if ($r.code -eq 0 -and (Test-Path $r.json.output)) {
        $s = Latin1 $r.json.output
        $pages = ([regex]::Matches($s, "/Type /Page[^s]")).Count
        $m = [regex]::Match($s, "startxref\s+(\d+)\s+%%EOF\s*$")
        $xrefOk = $m.Success -and $s.Substring([int]$m.Groups[1].Value, 4) -eq "xref"
        $ok = $s.StartsWith("%PDF-1.4") -and $pages -eq 3 -and $xrefOk
        $detail = "pages=$pages xref=$xrefOk"
    }
    Check "8 combined pdf 3 pages, valid startxref" $ok $detail

    # 9. docx -> pdf via LibreOffice (<= 120 s)
    $sw = [Diagnostics.Stopwatch]::StartNew()
    $r = Invoke-Cvt @("convert", "--to", "pdf", "--out", (Join-Path $out "office"), (Join-Path $tmp "sample-doc.docx"))
    $sw.Stop()
    $ok = $r.code -eq 0 -and (Test-Path $r.json.output) -and (Latin1 $r.json.output).StartsWith("%PDF") -and $sw.Elapsed.TotalSeconds -le 120
    Check ("9 docx->pdf via LibreOffice (" + [int]$sw.Elapsed.TotalSeconds + " s)") $ok ($r.lines -join " | ")

    # 10. truncated png
    $trunc = Join-Path $tmp "trunc.png"
    $all = Bytes (Join-Path $tmp "sample.png")
    [IO.File]::WriteAllBytes($trunc, $all[0..99])
    $r = Invoke-Cvt @("convert", "--to", "jpg", "--out", $out, $trunc)
    Check "10 truncated png fails cleanly with decode_failed" ($r.code -eq 1 -and $r.json.state -eq "failed" -and $r.json.error.code -eq "decode_failed") ($r.lines -join " | ")

    # 11. rename policy
    $rd = Join-Path $tmp "rename"
    New-Item -ItemType Directory -Path $rd | Out-Null
    Copy-Item (Join-Path $tmp "sample.png") $rd
    $p = Join-Path $rd "sample.png"
    $r1 = Invoke-Cvt @("convert", "--to", "jpg", "--conflict", "rename", $p)
    $r2 = Invoke-Cvt @("convert", "--to", "jpg", "--conflict", "rename", $p)
    Check "11 second conversion becomes 'sample (1).jpg'" ((Split-Path $r1.json.output -Leaf) -eq "sample.jpg" -and (Split-Path $r2.json.output -Leaf) -eq "sample (1).jpg") ($r1.json.output + " / " + $r2.json.output)

    # 12. PDF tools
    $pd = Join-Path $tmp "pdf"
    $pdfOut = Join-Path $tmp "pdfout"
    New-Item -ItemType Directory -Path $pdfOut | Out-Null
    $enc = New-Object Text.UTF8Encoding($false)
    function Pdf-Pages([string]$p) { $i = Invoke-Cvt @("pdf-info", $p); if ($i.code -eq 0) { return [int]$i.json.pageCount } else { return -1 } }
    function Pdf-Run($op) {
        $f = Join-Path $tmp ("op" + [guid]::NewGuid().ToString("N") + ".json")
        [IO.File]::WriteAllText($f, ($op | ConvertTo-Json -Depth 12 -Compress), $enc)
        return Invoke-Cvt @("pdf-run", "--op-file", $f, "--out", $pdfOut)
    }
    $t3 = Join-Path $pd "text-3p.pdf"; $rot = Join-Path $pd "rotated.pdf"
    $expect = @{ "text-3p.pdf" = 3; "rotated.pdf" = 4; "cropbox.pdf" = 1; "scan-ptbr.pdf" = 1; "landscape-mixed.pdf" = 2 }
    foreach ($k in $expect.Keys) {
        Check ("12a pdf-info " + $k) ((Pdf-Pages (Join-Path $pd $k)) -eq $expect[$k])
    }
    $r = Invoke-Cvt @("pdf-info", (Join-Path $pd "encrypted-user.pdf"))
    Check "12b pdf-info encrypted -> pdf_password_required" ($r.code -eq 1 -and $r.json.error.code -eq "pdf_password_required") ($r.lines -join " | ")
    $r = Invoke-Cvt @("pdf-info", (Join-Path $pd "broken.pdf"))
    Check "12c pdf-info broken -> recovered or decode_failed" (($r.code -eq 0) -or ($r.json.error.code -eq "decode_failed")) ($r.lines -join " | ")
    $r = Invoke-Cvt @("inspect", "--purpose", "pdf", $t3)
    Check "12d inspect of a PDF reports kind pdf" ($r.json.files[0].kind -eq "pdf" -and $r.json.files[0].detectedFormat -eq "pdf" -and $r.json.files[0].targets.Count -eq 0) ($r.lines -join " | ")
    $r = Invoke-Cvt @("inspect", $t3)
    Check "12e plain inspect still skips a PDF" ($r.json.files.Count -eq 0 -and $r.json.skipped[0].reason -eq "unsupported_format") ($r.lines -join " | ")
    $r = Invoke-Cvt @("caps")
    Check "12f caps has ocr" ($null -ne $r.json.ocr) ($r.lines -join " | ")

    $r = Pdf-Run @{ tool = "merge"; inputs = @($t3, $rot) }
    Check "12g merge -> 7 pages" ($r.code -eq 0 -and $r.json.tool -eq "merge" -and (Pdf-Pages $r.json.output) -eq 7) ($r.lines -join " | ")
    $r = Pdf-Run @{ tool = "split"; input = $t3; mode = "ranges"; ranges = @(@(0, 1), @(2, 2)) }
    $okn = ($r.code -eq 0 -and $r.json.outputs.Count -eq 2 -and (Pdf-Pages $r.json.outputs[0]) -eq 2 -and (Pdf-Pages $r.json.outputs[1]) -eq 1)
    Check "12h split ranges -> 2 files (2 + 1 pages)" $okn ($r.lines -join " | ")
    $r = Pdf-Run @{ tool = "organize"; inputs = @($t3, $rot); pages = @(@{ file = 1; page = 0 }, @{ file = 0; page = 2; rotate = 90 }, @{ file = 0; page = 2 }) }
    Check "12i organize -> 3 pages" ($r.code -eq 0 -and (Pdf-Pages $r.json.output) -eq 3) ($r.lines -join " | ")
    $r = Pdf-Run @{ tool = "rotate"; input = $t3; rotations = @(@{ page = 0; angle = 90 }) }
    $ri = if ($r.code -eq 0) { (Invoke-Cvt @("pdf-info", $r.json.output)).json } else { $null }
    Check "12j rotate -> page 1 rotation 90" ($ri -and $ri.pageCount -eq 3 -and $ri.pages[0].rotation -eq 90 -and $ri.pages[1].rotation -eq 0) ($r.lines -join " | ")
    $r = Pdf-Run @{ tool = "pageNumbers"; input = $t3; startAt = 1; format = "P" + [char]0xE1 + "gina {n} de {total}"; position = "bottom-center"; marginPt = 24; size = 12; color = "#000000" }
    Check "12k pageNumbers -> 3 pages" ($r.code -eq 0 -and (Pdf-Pages $r.json.output) -eq 3) ($r.lines -join " | ")
    $r = Pdf-Run @{ tool = "crop"; input = $rot; box = @{ x = 0.1; y = 0.1; width = 0.8; height = 0.8 } }
    $ri = if ($r.code -eq 0) { (Invoke-Cvt @("pdf-info", $r.json.output)).json } else { $null }
    Check "12l crop -> 4 pages with a smaller visible area" ($ri -and $ri.pageCount -eq 4 -and [math]::Abs($ri.pages[0].width - 476) -lt 1) ($r.lines -join " | ")
    $png = Join-Path $tmp "sample.png"
    $style = @{ strokeColor = "#ff0000"; strokeWidth = 2; fillColor = "#ffff00"; opacity = 0.8 }
    $items = @(
        @{ type = "text"; page = 0; x = 72; y = 100; lines = @(@{ text = "Ol" + [char]0xE1 + " mundo"; dx = 0 }); font = "helvetica"; bold = $true; italic = $false; size = 24; color = "#0000ff"; opacity = 1 },
        @{ type = "image"; page = 0; x = 300; y = 300; width = 100; height = 100; path = $png; opacity = 1 },
        @{ type = "ink"; page = 0; points = @(@{ x = 10; y = 10 }, @{ x = 50; y = 80 }, @{ x = 90; y = 20 }); strokeWidth = 3; color = "#00aa00"; opacity = 1 },
        (@{ type = "rect"; page = 0; x = 36; y = 36; width = 100; height = 50; rotation = 10 } + $style),
        (@{ type = "ellipse"; page = 1; x = 100; y = 100; width = 200; height = 100 } + $style),
        (@{ type = "line"; page = 1; from = @{ x = 10; y = 10 }; to = @{ x = 200; y = 200 } } + $style),
        (@{ type = "arrow"; page = 1; from = @{ x = 10; y = 300 }; to = @{ x = 200; y = 250 } } + $style),
        (@{ type = "polygon"; page = 2; points = @(@{ x = 10; y = 10 }, @{ x = 100; y = 10 }, @{ x = 60; y = 90 }); closed = $true } + $style)
    )
    $r = Pdf-Run @{ tool = "edit"; input = $t3; items = $items }
    Check "12m edit (one of each item type) -> 3 pages" ($r.code -eq 0 -and (Pdf-Pages $r.json.output) -eq 3) ($r.lines -join " | ")
    $r = Pdf-Run @{ tool = "remove"; input = $t3; pages = @(1) }
    Check "12n remove -> 2 pages" ($r.code -eq 0 -and (Pdf-Pages $r.json.output) -eq 2) ($r.lines -join " | ")
    $r = Pdf-Run @{ tool = "extract"; input = $t3; pages = @(2, 0); separate = $false }
    Check "12o extract -> 2 pages" ($r.code -eq 0 -and (Pdf-Pages $r.json.output) -eq 2) ($r.lines -join " | ")
    $r = Invoke-Cvt @("pdf-run", "--op", '{"tool":"remove","input":"nope.pdf","pages":[0]}', "--out", $pdfOut)
    Check "12p missing input -> failed not_found" ($r.code -eq 1 -and $r.json.error.code -eq "not_found") ($r.lines -join " | ")
    $r = Invoke-Cvt @("pdf-run", "--op", '{"tool":"remove","input":"x.pdf","pages":"a"}')
    Check "12q invalid op -> exit 2" ($r.code -eq 2)
}
finally {
    Remove-Item -Recurse -Force $tmp -ErrorAction SilentlyContinue
}
if ($script:fail -gt 0) { Write-Host ("SMOKE FAILED: " + $script:fail + " check(s)"); exit 1 }
Write-Host "SMOKE OK"
exit 0
