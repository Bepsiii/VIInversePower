param(
    [switch]$Install,
    [switch]$Package,
    [string]$Version = "2.5.0",
    [string]$VodkaDir = ""
)

$ErrorActionPreference = "Stop"

$projDir = $PSScriptRoot
$outDir  = Join-Path $projDir "build"
New-Item -ItemType Directory -Force -Path $outDir | Out-Null

$vcvarsCandidates = @(
    "C:\Program Files\Microsoft Visual Studio\18\Insiders\VC\Auxiliary\Build\vcvars64.bat",
    "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat",
    "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
)
$vcvars = $vcvarsCandidates | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $vcvars) {
    throw "Could not find vcvars64.bat"
}

Write-Host "Using MSVC environment: $vcvars"

$outAsi = Join-Path $outDir "VIInversePower.asi"
$sdkInc = Join-Path $projDir "sdk\vise"
$srcDir = Join-Path $projDir "src"

$cmd = @"
call "$vcvars" >nul
rc.exe /nologo /fo "$outDir\version.res" "$srcDir\version.rc"
if errorlevel 1 exit /b 1
cl.exe /nologo /std:c++20 /O2 /Oi /Ot /GL /Gw /Gy /DNDEBUG /MT /W4 /WX- /DNOMINMAX /I"$sdkInc" /I"$srcDir" /Fo"$outDir\\" /Fd"$outDir\vc.pdb" /c /EHsc "$srcDir\config.cpp" "$srcDir\inverse_power.cpp" "$srcDir\ui_menu.cpp" "$srcDir\external_overlay.cpp" "$srcDir\plugin_main.cpp"
if errorlevel 1 exit /b 1
link.exe /nologo /DLL /MACHINE:X64 /LTCG /OPT:REF /OPT:ICF /OUT:"$outAsi" "$outDir\config.obj" "$outDir\inverse_power.obj" "$outDir\ui_menu.obj" "$outDir\external_overlay.obj" "$outDir\plugin_main.obj" "$outDir\version.res" kernel32.lib user32.lib gdi32.lib
if errorlevel 1 exit /b 1
"@

$batPath = Join-Path $outDir "compile.cmd"
Set-Content -Path $batPath -Value $cmd -Encoding Ascii
& cmd.exe /c $batPath
if ($LASTEXITCODE -ne 0) {
    throw "Build failed with exit code $LASTEXITCODE"
}

Write-Host "Built successfully: $outAsi"

if ($Install) {
    $runnerDir    = if ($VodkaDir) { $VodkaDir } else { Join-Path $env:LOCALAPPDATA "VODKA" }
    $vodkaPlugins = Join-Path $runnerDir "plugins"
    if (-not (Test-Path $vodkaPlugins)) {
        throw "VODKA plugins directory not found: $vodkaPlugins"
    }
    Copy-Item -Force $outAsi (Join-Path $vodkaPlugins "VIInversePower.asi")
    $dstIni = Join-Path $vodkaPlugins "VIInversePower.ini"
    if (-not (Test-Path $dstIni)) {
        Copy-Item -Force (Join-Path $projDir "dist\VIInversePower.ini") $dstIni
        Write-Host "Installed default INI to: $dstIni"
    }
    Write-Host "Installed to: $(Join-Path $vodkaPlugins 'VIInversePower.asi')"
}

if ($Package) {
    $pkgName  = "VIInversePower-v$Version-windows-x64"
    $relRoot  = Join-Path $projDir "release"
    $stageDir = Join-Path $relRoot $pkgName
    $zipPath  = Join-Path $relRoot "$pkgName.zip"
    $distDir  = Join-Path $projDir "dist"

    if (Test-Path $stageDir) { Remove-Item -Recurse -Force $stageDir }
    if (Test-Path $zipPath)  { Remove-Item -Force $zipPath }

    New-Item -ItemType Directory -Force -Path (Join-Path $stageDir "plugins") | Out-Null

    Copy-Item -Force (Join-Path $distDir "vise.mod.json")               (Join-Path $stageDir "vise.mod.json")
    Copy-Item -Force $outAsi                                            (Join-Path $stageDir "plugins\VIInversePower.asi")
    Copy-Item -Force (Join-Path $distDir "VIInversePower.ini")          (Join-Path $stageDir "plugins\VIInversePower.ini")
    Copy-Item -Force (Join-Path $distDir "Install-VIInversePower.ps1")  (Join-Path $stageDir "Install-VIInversePower.ps1")
    Copy-Item -Force (Join-Path $distDir "Install-VIInversePower.cmd")  (Join-Path $stageDir "Install-VIInversePower.cmd")
    Copy-Item -Force (Join-Path $projDir "README.md")                   (Join-Path $stageDir "README.md")
    Copy-Item -Force (Join-Path $projDir "CHANGELOG.md")                (Join-Path $stageDir "CHANGELOG.md")
    Copy-Item -Force (Join-Path $projDir "LICENSE.txt")                 (Join-Path $stageDir "LICENSE.txt")

    $files = Get-ChildItem -Path $stageDir -Recurse -File | Sort-Object FullName
    $sumLines = New-Object System.Collections.Generic.List[string]
    $sumLines.Add("# VIInversePower v$Version (windows-x64) by Bepsi - SHA-256 Checksums")
    foreach ($f in $files) {
        $hash = (Get-FileHash -Algorithm SHA256 -Path $f.FullName).Hash.ToLowerInvariant()
        $rel  = $f.FullName.Substring($stageDir.Length + 1).Replace('\', '/')
        $sumLines.Add("$hash  $rel")
    }
    Set-Content -Path (Join-Path $stageDir "SHA256SUMS.txt") -Value $sumLines -Encoding Ascii

    Compress-Archive -Path "$stageDir\*" -DestinationPath $zipPath -CompressionLevel Optimal
    $zipSize = (Get-Item $zipPath).Length
    Write-Host "Packaged release folder: $stageDir"
    Write-Host "Packaged release ZIP:    $zipPath ($zipSize bytes)"
}
