<#
Build the DrawCAD Windows installer.

Requirements on the build machine: uv, Inno Setup 6 (ISCC.exe).
Output: build\windows\DrawCAD-Setup-<version>.exe

  powershell -ExecutionPolicy Bypass -File packaging\windows\build.ps1
#>
param(
    [string]$Version = "",
    [string]$PythonVersion = "3.12"
)
$ErrorActionPreference = "Stop"
$root = (Resolve-Path "$PSScriptRoot\..\..").Path
$build = Join-Path $root "build\windows"
$stage = Join-Path $build "stage"

if (-not $Version) {
    $Version = (Select-String -Path "$root\src\drawcad\__init__.py" -Pattern '^__version__ = "(.+)"').Matches[0].Groups[1].Value
}
Write-Host "Building DrawCAD $Version"

if (Test-Path $build) { Remove-Item -Recurse -Force $build }
New-Item -ItemType Directory -Force $stage | Out-Null

# 1. A self-contained Python runtime (python-build-standalone, installed by uv)
uv python install $PythonVersion --install-dir "$build\python"
if ($LASTEXITCODE -ne 0) { throw "uv python install failed" }
$pythonDir = Get-ChildItem "$build\python" -Directory | Where-Object { $_.Name -like "cpython-$PythonVersion*" } | Select-Object -First 1
if (-not $pythonDir) { throw "Python runtime not found" }
Copy-Item -Recurse $pythonDir.FullName "$stage\runtime"
$python = "$stage\runtime\python.exe"

# 2. DrawCAD and its dependencies into that runtime (not editable)
uv build --wheel --out-dir "$build\dist" $root
if ($LASTEXITCODE -ne 0) { throw "wheel build failed" }
$wheel = Get-ChildItem "$build\dist\drawcad-*.whl" | Select-Object -First 1
uv pip install --python $python --break-system-packages --no-cache "$($wheel.FullName)[app]"
if ($LASTEXITCODE -ne 0) { throw "dependency install failed" }

# 3. Smoke test: imports and one real build in the worker
& $python -I -c "import drawcad, drawcad_kit, build123d, vtk, PySide6, pymupdf, mcp; print('imports ok')"
if ($LASTEXITCODE -ne 0) { throw "import smoke test failed" }
& $python -I -m drawcad.cad.worker --model "$root\tests\fixtures\bracket\model.py" --analysis "$root\tests\fixtures\bracket\analysis.json" --out "$build\smoke"
$result = Get-Content "$build\smoke\result.json" | ConvertFrom-Json
if (-not $result.ok) { throw "worker smoke test failed: $($result.error)" }
Write-Host "worker smoke test ok"

# marks this runtime as an installed DrawCAD (enables the update check)
Set-Content -Path "$stage\runtime\DRAWCAD_INSTALLED" -Value $Version -Encoding ascii

# 4. Installer
$iscc = @(
    "${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe",
    "$env:ProgramFiles\Inno Setup 6\ISCC.exe",
    "$env:LOCALAPPDATA\Programs\Inno Setup 6\ISCC.exe"
) | Where-Object { Test-Path $_ } | Select-Object -First 1
if (-not $iscc) { throw "Inno Setup 6 (ISCC.exe) not found" }
& $iscc "/DAppVersion=$Version" "/DStageDir=$stage" "/DSourceRoot=$root" "/O$build" "$PSScriptRoot\drawcad.iss"
if ($LASTEXITCODE -ne 0) { throw "ISCC failed" }
$exe = "$build\DrawCAD-Setup-$Version.exe"
$hash = (Get-FileHash -Algorithm SHA256 $exe).Hash.ToLower()
Set-Content -Path "$exe.sha256" -Value "$hash  DrawCAD-Setup-$Version.exe" -Encoding ascii

# 5. Quick update: DrawCAD's own wheel plus the fingerprint of the bundled libraries.
#    An installed app with the same fingerprint only swaps its code (see drawcad/app/updater.py).
Copy-Item $wheel.FullName $build
$fingerprint = (& $python -I -m drawcad.app.updater --fingerprint).Trim()
if ($LASTEXITCODE -ne 0 -or -not $fingerprint) { throw "runtime fingerprint failed" }
$manifest = [ordered]@{
    version      = $Version
    wheel        = $wheel.Name
    wheel_sha256 = (Get-FileHash -Algorithm SHA256 $wheel.FullName).Hash.ToLower()
    runtime      = $fingerprint
}
$manifest | ConvertTo-Json | Set-Content -Path "$build\DrawCAD-update-$Version.json" -Encoding utf8
Write-Host "Done: $exe"

