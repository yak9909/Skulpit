# 配布用の zip を build/dist に作る。使い方：pwsh tools/package.ps1 （先に Release でビルドしておく）
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$version = [regex]::Match((Get-Content -Raw (Join-Path $root 'CMakeLists.txt')), 'project\(Skulpit VERSION ([\d.]+)').Groups[1].Value
$vst = Join-Path $root 'build/plugin/Skulpit_artefacts/Release/VST3/Skulpit.vst3'
foreach ($f in 'Skulpit.vst3', 'onnxruntime.dll', 'swift_f0.onnx') {
  if (-not (Test-Path (Join-Path $vst "Contents/x86_64-win/$f"))) { throw "$f がありません。先に Release でビルドしてください" }
}
$name = "Skulpit-$version-win64"
$stage = Join-Path $root "build/dist/$name"
if (Test-Path $stage) { Remove-Item -Recurse -Force $stage }
New-Item -ItemType Directory -Force (Join-Path $stage 'licenses') | Out-Null
Copy-Item -Recurse $vst $stage
Copy-Item (Join-Path $root 'LICENSE'), (Join-Path $root 'THIRD_PARTY.md'), (Join-Path $PSScriptRoot '使い方.txt') $stage
$ort = Join-Path $root 'build/_deps/onnxruntime-src'
Copy-Item (Join-Path $ort 'LICENSE') (Join-Path $stage 'licenses/ONNXRuntime-LICENSE.txt')
Copy-Item (Join-Path $ort 'ThirdPartyNotices.txt') (Join-Path $stage 'licenses/ONNXRuntime-ThirdPartyNotices.txt')
Copy-Item (Join-Path $root 'models/swift_f0.LICENSE') (Join-Path $stage 'licenses/SwiftF0-LICENSE.txt')
Copy-Item (Join-Path $root 'build/_deps/signalsmith-stretch-src/LICENSE.txt') (Join-Path $stage 'licenses/SignalsmithStretch-LICENSE.txt')
Copy-Item (Join-Path $root 'build/_deps/juce-src/LICENSE.md') (Join-Path $stage 'licenses/JUCE-LICENSE.md')
Copy-Item (Join-Path $root 'build/_deps/juce-src/JUCE.spdx.json') (Join-Path $stage 'licenses/JUCE.spdx.json')
Compress-Archive -Path "$stage/*" -DestinationPath "$stage.zip" -Force
Write-Host "できました: $stage.zip"
