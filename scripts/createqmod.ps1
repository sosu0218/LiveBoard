# LiveBoard — createqmod.ps1
# `qpm s qmod` から呼ばれる。ビルドして、mod.json と libliveboard.so を
# zip にまとめて LiveBoard.qmod を作る (.qmod は中身が zip のファイル)。
# HelloSos の createqmod.ps1 と同じ (名前だけ変えた)。
$ErrorActionPreference = "Stop"

& pwsh ./scripts/build.ps1
if ($LASTEXITCODE -ne 0) { throw "ビルドに失敗しました。" }

$so = "./build/libliveboard.so"
if (-not (Test-Path $so)) { throw "$so がありません。" }
if (-not (Test-Path "./mod.json")) { throw "mod.json がありません。" }

$qmod = "./LiveBoard.qmod"
if (Test-Path $qmod) { Remove-Item $qmod -Force }

# .qmod は zip。ルートに mod.json と libliveboard.so を入れる。
Add-Type -AssemblyName System.IO.Compression.FileSystem
if ($env:TMPDIR) {
    $tmp = Join-Path $env:TMPDIR "liveboard-qmod"
} else {
    $tmp = Join-Path ([System.IO.Path]::GetTempPath()) "liveboard-qmod"
}
if (Test-Path $tmp) { Remove-Item $tmp -Recurse -Force }
New-Item -ItemType Directory -Path $tmp | Out-Null
Copy-Item "./mod.json" (Join-Path $tmp "mod.json")
Copy-Item $so (Join-Path $tmp "libliveboard.so")
[System.IO.Compression.ZipFile]::CreateFromDirectory(
    (Resolve-Path $tmp).Path,
    (Join-Path (Resolve-Path ".").Path "LiveBoard.qmod"))
Remove-Item $tmp -Recurse -Force

Write-Host "LiveBoard.qmod ができました。"
