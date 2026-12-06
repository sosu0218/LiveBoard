# LiveBoard — build.ps1
# `qpm s build` から呼ばれる。CMake で libliveboard.so を作るだけ。
# HelloSos の build.ps1 と同じ (名前だけ変えた)。
$ErrorActionPreference = "Stop"

$ndk = $null
if (Test-Path "./ndkpath.txt") {
    $ndk = (Get-Content "./ndkpath.txt" -First 1).Trim()
}
if (-not $ndk) { $ndk = $env:ANDROID_NDK_HOME }
if (-not $ndk) { $ndk = $env:ANDROID_NDK_LATEST_HOME }
if (-not $ndk) {
    throw "NDK が見つかりません。ndkpath.txt か ANDROID_NDK_HOME が必要です。"
}

$toolchain = Join-Path $ndk "build/cmake/android.toolchain.cmake"
if (-not (Test-Path $toolchain)) {
    throw "Android toolchain が見つかりません: $toolchain"
}

cmake -B build -G Ninja `
    "-DCMAKE_TOOLCHAIN_FILE=$toolchain" `
    -DANDROID_ABI=arm64-v8a `
    -DANDROID_PLATFORM=android-29 `
    -DCMAKE_BUILD_TYPE=Release
if ($LASTEXITCODE -ne 0) { throw "cmake の設定に失敗しました。" }

cmake --build build --config Release
if ($LASTEXITCODE -ne 0) { throw "ビルドに失敗しました。" }

Write-Host "build/libliveboard.so ができました。"
