# Zkouška hotového instalátoru na čistém Windows (běží v release.yml): aktualizace
# z předchozí verze, otevření ukázkových souborů, zavření a odinstalace. Selže při
# pádu, chybějící knihovně nebo nezobrazeném obrázku. Pracuje se skutečným profilem
# uživatele, proto je určena jen pro jednorázový počítač v CI.
param(
    [Parameter(Mandatory)] [string] $Installer,
    [Parameter(Mandatory)] [string] $PreviousInstaller,
    [Parameter(Mandatory)] [string] $OutputDir
)
$ErrorActionPreference = 'Stop'
Add-Type -AssemblyName System.Drawing, System.Windows.Forms

$appDir     = Join-Path $env:LOCALAPPDATA 'Programs\PictureViewer'
$configDir  = Join-Path $env:LOCALAPPDATA 'JiriKrejci\PictureViewer'
$samples    = Join-Path $env:RUNNER_TEMP 'samples'
$OutputDir  = (New-Item -ItemType Directory -Force $OutputDir).FullName
$Installer, $PreviousInstaller = $Installer, $PreviousInstaller | Resolve-Path | ForEach-Object Path
$silent     = '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART'

# Ukázky mají jednu výraznou barvu, kterou aplikace sama nepoužívá — podle ní se
# na snímku obrazovky pozná, že se obsah opravdu vykreslil.
$color = [System.Drawing.Color]::FromArgb(200, 30, 150)

function Install([string] $path, [string] $log) {
    $p = Start-Process $path -ArgumentList ($silent + "/LOG=`"$OutputDir\$log`"") -Wait -PassThru
    if ($p.ExitCode -ne 0) { throw "$path failed with exit code $($p.ExitCode)." }
    if (-not (Test-Path "$appDir\PictureViewer.exe")) { throw "PictureViewer.exe is not in $appDir." }
}

function New-Sample([string] $name, [scriptblock] $write) {
    # Každý soubor ve vlastní složce, ať se do snímku nepletou miniatury ostatních.
    $dir = New-Item -ItemType Directory -Force (Join-Path $samples $name.Replace('.', '-'))
    $path = Join-Path $dir.FullName $name
    & $write $path
    $path
}

function New-Pdf([string] $path) {
    $content = "0.784 0.118 0.588 rg 0 0 400 300 re f"
    $objects = "<</Type/Catalog/Pages 2 0 R>>",
               "<</Type/Pages/Kids[3 0 R]/Count 1>>",
               "<</Type/Page/Parent 2 0 R/MediaBox[0 0 400 300]/Contents 4 0 R>>",
               "<</Length $($content.Length)>>stream`n$content`nendstream"
    $pdf = "%PDF-1.4`n"
    $xref = "xref`n0 5`n0000000000 65535 f `n"
    for ($i = 0; $i -lt $objects.Count; $i++) {
        $xref += '{0:D10} 00000 n ' -f $pdf.Length + "`n"
        $pdf += "$($i + 1) 0 obj`n$($objects[$i])`nendobj`n"
    }
    $start = $pdf.Length
    $pdf += $xref + "trailer<</Size 5/Root 1 0 R>>`nstartxref`n$start`n%%EOF`n"
    [IO.File]::WriteAllText($path, $pdf, [Text.Encoding]::ASCII)
}

# Uloží snímek obrazovky a vrátí podíl bodů v barvě ukázky.
function Save-Screenshot([string] $path) {
    $bounds = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
    $bitmap = [System.Drawing.Bitmap]::new($bounds.Width, $bounds.Height)
    $graphics = [System.Drawing.Graphics]::FromImage($bitmap)
    $graphics.CopyFromScreen($bounds.Location, [System.Drawing.Point]::Empty, $bounds.Size)
    $graphics.Dispose()
    $bitmap.Save($path, [System.Drawing.Imaging.ImageFormat]::Png)
    $hits = 0; $total = 0
    for ($y = 0; $y -lt $bitmap.Height; $y += 8) {
        for ($x = 0; $x -lt $bitmap.Width; $x += 8) {
            $c = $bitmap.GetPixel($x, $y)
            $total++
            if ([Math]::Abs($c.R - $color.R) -lt 40 -and [Math]::Abs($c.G - $color.G) -lt 40 `
                    -and [Math]::Abs($c.B - $color.B) -lt 40) { $hits++ }
        }
    }
    $bitmap.Dispose()
    $hits / $total
}

function Test-File([string] $file) {
    $name = Split-Path $file -Leaf
    $p = Start-Process "$appDir\PictureViewer.exe" -ArgumentList "`"$file`"" -PassThru
    $null = $p.Handle   # bez toho by po ukončení nebyl k dispozici ExitCode
    try {
        $deadline = (Get-Date).AddSeconds(60)
        do {
            Start-Sleep -Milliseconds 500
            $p.Refresh()
            if ($p.HasExited) { throw "${name}: the app ended during startup, exit code $($p.ExitCode)." }
            if ((Get-Date) -gt $deadline) {
                Save-Screenshot "$OutputDir\$name-no-window.png" | Out-Null
                throw "${name}: no window within 60 s."
            }
        } until ($p.MainWindowHandle -ne 0 -and $p.MainWindowTitle -like 'PictureViewer*')

        # Čekat na vykreslení; .txt barvu nemá, tam stačí, že aplikace běží.
        $share = 0
        for ($i = 0; $i -lt 10 -and $share -lt 0.05; $i++) {
            Start-Sleep -Seconds 2
            $share = Save-Screenshot "$OutputDir\$name.png"
        }
        $p.Refresh()
        if ($p.HasExited) { throw "${name}: the app crashed, exit code $($p.ExitCode)." }
        Write-Host ('{0}: running, content covers {1:P0} of the screen' -f $name, $share)
        if ($share -lt 0.05 -and $name -notlike '*.txt') {
            throw "${name}: the picture is not visible on the screenshot."
        }

        [void] $p.CloseMainWindow()
        if (-not $p.WaitForExit(30000)) { throw "${name}: the app did not close within 30 s." }
        if ($p.ExitCode -ne 0) { throw "${name}: exit code $($p.ExitCode) on close." }
    } finally {
        if (-not $p.HasExited) { $p.Kill() }
    }
}

Write-Host '== Upgrade from the previous release'
Install $PreviousInstaller 'install-previous.log'
$stale = "$appDir\Qt6Stale.dll", "$appDir\imageformats\qstale.dll"
$own   = "$appDir\poznamky.txt"
$stale + $own | ForEach-Object { Set-Content $_ 'test' }
Install $Installer 'install.log'
foreach ($file in $stale) { if (Test-Path $file) { throw "Upgrade left a stale library: $file" } }
if (@(Get-ChildItem "$appDir\avcodec-*.dll").Count -ne 1) { throw 'Expected exactly one FFmpeg version.' }
if (-not (Test-Path $own)) { throw 'Upgrade deleted a file it does not own.' }
Remove-Item $own

Write-Host '== Open sample files'
$bitmap = [System.Drawing.Bitmap]::new(640, 480)
$graphics = [System.Drawing.Graphics]::FromImage($bitmap)
$graphics.Clear($color)
$graphics.Dispose()
$webp = 'UklGRjAAAABXRUJQVlA4TCQAAAAvf8J3AAdQjyLXsv8BAUnS//9hRP8z/vOf//znP//5z3/+fwA='
$mp4 = @"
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
ZIf/AAAoIA==
"@
$files = @(
    New-Sample 'sample.jpg'  { param($p) $bitmap.Save($p, [System.Drawing.Imaging.ImageFormat]::Jpeg) }
    New-Sample 'sample.png'  { param($p) $bitmap.Save($p, [System.Drawing.Imaging.ImageFormat]::Png) }
    New-Sample 'sample.tiff' { param($p) $bitmap.Save($p, [System.Drawing.Imaging.ImageFormat]::Tiff) }
    New-Sample 'sample.webp' { param($p) [IO.File]::WriteAllBytes($p, [Convert]::FromBase64String($webp)) }
    New-Sample 'sample.pdf'  { param($p) New-Pdf $p }
    New-Sample 'sample.txt'  { param($p) Set-Content $p 'Příliš žluťoučký kůň úpěl ďábelské ódy.' }
    New-Sample 'sample.mp4'  { param($p) [IO.File]::WriteAllBytes($p, [Convert]::FromBase64String($mp4)) }
    foreach ($video in 'av1-8bit.webm', 'av1-10bit.mp4') {   # runner nemá AV1 v hardwaru
        New-Sample $video { param($p) Copy-Item "$PSScriptRoot\..\tests\video-samples\$video" $p }
    }
)
# Projít všechny soubory i po chybě, ať je z jednoho běhu vidět vše.
$errors = @()
$videosEnabled = $false
foreach ($file in $files) {
    if (-not $videosEnabled -and $file -match '\.(mp4|webm)$') {
        # Videa jsou ve výchozím nastavení vypnutá; konfigurace vznikla prvním spuštěním.
        Get-ChildItem "$configDir\profiles" -Recurse -Filter config.ini |
            ForEach-Object { Add-Content $_.FullName "`r`n[Processing]`r`nenable_videos=true" }
        $videosEnabled = $true
    }
    try { Test-File $file } catch { $errors += "$_"; Write-Host "::error::$_" }
}

Write-Host '== Uninstall'
Start-Process "$appDir\unins000.exe" -ArgumentList $silent -Wait
# Odinstalátor pokračuje z kopie v dočasné složce i po skončení původního procesu.
for ($i = 0; $i -lt 60 -and (Test-Path $appDir); $i++) { Start-Sleep -Seconds 1 }
if (Test-Path $appDir) {
    Get-ChildItem $appDir -Recurse | Select-Object -ExpandProperty FullName | Out-Host
    $errors += 'Uninstall left the application folder behind.'
}
if (-not (Test-Path $configDir)) { $errors += 'Silent uninstall removed the user settings.' }

if ($errors) { throw ($errors -join "`n") }
Write-Host 'Smoke test passed.'
