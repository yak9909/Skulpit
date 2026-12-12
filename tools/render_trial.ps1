# お試しの音を書き出す：test-audio の素材の音の高さを、サイン波でゆっくりうねらせる。
# 使い方：pwsh tools/render_trial.ps1 [-Name v4]   （先に Release でビルドしておく）
# 聞き比べで差が出ないよう、平均の音量は全ファイルでそろえる。
param([string]$Name = 'trial')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$cli = Join-Path $root 'build/cli/Release/skulpit-cli.exe'
$inDir = Join-Path $root 'test-audio'
$outDir = Join-Path $inDir "out/$Name"
New-Item -ItemType Directory -Force $outDir | Out-Null

foreach ($file in 'test_A', 'test_B') {
  $in = Join-Path $inDir "$file.wav"
  if (-not (Test-Path $in)) { Write-Warning "$in がありません"; continue }
  foreach ($depth in 12, 5) {
    foreach ($formant in 'none', 'true') {
      $out = Join-Path $outDir "${file}_sine${depth}_formant-$formant.wav"
      & $cli --in $in --out $out --target sine --sine-center auto --sine-depth $depth --sine-period 4 --formant $formant --level -23
      if ($LASTEXITCODE -ne 0) { throw "skulpit-cli が失敗しました: $file depth $depth" }
      Write-Host "書き出し: $out"
    }
  }
}
