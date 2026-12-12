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

# シフトの方式。番号は聞き比べ（shift1）と同じ
$methods = @(
  @{ Name = '1_stretch_move'; Args = '--shift', 'stretch', '--formant-follow', '1' }
  @{ Name = '2_psola_keep'; Args = '--shift', 'psola', '--formant-follow', '0' }
  @{ Name = '3_psola_mid'; Args = '--shift', 'psola', '--formant-follow', '0.35' }
  @{ Name = '4_psola_move'; Args = '--shift', 'psola', '--formant-follow', '1' }
  @{ Name = '5_world'; Args = '--shift', 'world', '--formant-follow', '0' }
  @{ Name = '1b_stretch_keep'; Args = '--shift', 'stretch', '--formant-follow', '0' }
)

foreach ($file in 'test_A', 'test_B') {
  $in = Join-Path $inDir "$file.wav"
  if (-not (Test-Path $in)) { Write-Warning "$in がありません"; continue }
  foreach ($depth in 12, 5) {
    foreach ($m in $methods) {
      $out = Join-Path $outDir "$($file.Substring(5))_sine${depth}_$($m.Name).wav"
      & $cli --in $in --out $out --target sine --sine-center auto --sine-depth $depth --sine-period 4 @($m.Args) --level -23
      if ($LASTEXITCODE -ne 0) { throw "skulpit-cli が失敗しました: $file depth $depth" }
      Write-Host "書き出し: $out"
    }
  }
}
