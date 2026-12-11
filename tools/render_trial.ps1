# お試しの音を書き出す：test-audio の素材の音の高さを、サイン波でゆっくりうねらせる。
# 使い方：pwsh tools/render_trial.ps1   （先に Release でビルドしておく）
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$cli = Join-Path $root 'build/cli/Release/skulpit-cli.exe'
$inDir = Join-Path $root 'test-audio'
$outDir = Join-Path $inDir 'out'
New-Item -ItemType Directory -Force $outDir | Out-Null

foreach ($name in 'test_A', 'test_B') {
  $in = Join-Path $inDir "$name.wav"
  if (-not (Test-Path $in)) { Write-Warning "$in がありません"; continue }
  foreach ($depth in 12, 5) {
    $out = Join-Path $outDir "${name}_sine$depth.wav"
    & $cli --in $in --out $out --target sine --sine-center auto --sine-depth $depth --sine-period 4 --formant true
    if ($LASTEXITCODE -ne 0) { throw "skulpit-cli が失敗しました: $name depth $depth" }
    Write-Host "書き出し: $out"
  }
}
