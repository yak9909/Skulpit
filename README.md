# Skulpit

音MAD 向けのピッチ補正 VST3 プラグイン（開発中）。

もともと音程のない話し声を、MIDI ノートや音階で指定した高さへ合わせることを一番の目的にしています。歯擦音・息・雑音は声から分けて、高さを動かさずに通します。

- 設計書：[docs/superpowers/specs/2026-12-12-skulpit-realtime-design.md](docs/superpowers/specs/2026-12-12-skulpit-realtime-design.md)
- 対象の DAW：REAPER、FL Studio（Windows）
- ライセンス：AGPLv3（[LICENSE](LICENSE)）

## ビルド

Windows、Visual Studio 2022（Build Tools 可）、CMake 3.25 以上。依存（Catch2、dr_libs、ONNX Runtime、Signalsmith Stretch、JUCE）は CMake が取ってきます。

```sh
cmake -S . -B build -G "Visual Studio 17 2022" -A x64
cmake --build build --config Release
ctest --test-dir build -C Release --output-on-failure
```

プラグインは `build/plugin/Skulpit_artefacts/Release/VST3/Skulpit.vst3` にできます。入れ方と、REAPER・FL Studio での MIDI のつなぎ方は [tools/使い方.txt](tools/使い方.txt) にあります。`pwsh tools/package.ps1` で配布用の zip を作れます。プラグインが要らなければ `-DSKULPIT_BUILD_PLUGIN=OFF` を付けると JUCE を取ってきません。

## コマンドラインツール（skulpit-cli）

WAV を読み込んで補正し、WAV（16 bit）で書き出します。`build/cli/Release/skulpit-cli.exe` の横に `onnxruntime.dll` と `swift_f0.onnx` が置かれます。

```sh
skulpit-cli --in in.wav --out out.wav [--target sine|fixed|scale|midi]
            [--sine-center auto|<MIDI ノート>] [--sine-depth 12] [--sine-period 4]
            [--note <MIDI ノート>] [--midi <file.mid>]
            [--shift psola|stretch|world] [--formant-follow 0..1]
            [--formant none|true] [--keep-inflection 0..1] [--voice-strength 0..1]
            [--voice-gain <dB>] [--residual-gain <dB>] [--latency quality|low|live]
            [--overlap chord|last]
            [--vibrato <半音>] [--vibrato-rate <Hz>] [--vibrato-delay <ms>]
            [--scoop <半音>] [--scoop-time <ms>] [--sibilance-gain <dB>]
            [--block 512] [--model <onnx>]
```

- `--target sine`：音の高さを、中心の音から ±`sine-depth` 半音、`sine-period` 秒周期でうねらせます。`--sine-center auto` は素材の声の高さの中央値に最も近い音を中心にします。
- `--target fixed --note 60`：すべてを指定した音（60 = C4）に合わせます。
- `--target midi --midi melody.mid`：MIDI ファイルのノートに合わせます。
- `--shift`：高さの動かし方。`psola`（既定）は声の波を 1 周期ずつ並べ直し、`stretch` は周波数に分けて動かし、`world` は声を測って新しく作り直します（雑音の多い素材ではざらつきます）。
- `--formant-follow`：声の質感を高さと一緒に動かす割合。0（既定）で元の質感を保ち、1 で高さと同じだけ動きます。`--formant none` は 1 と同じです。
- `--voice-strength`：どこまでを声として動かすか。0.5（既定）が標準で、上げるほど多くを声として動かし、下げるほど多くを元の音のまま通します。
- `--voice-gain`・`--residual-gain`：動かした声と、それ以外（サ行・息・雑音）の音量。
- `--latency`：先読みの長さ。`quality`（既定、約 0.9 秒）、`low`（約 0.3 秒、`stretch` は使えない）、`live`（約 0.04 秒、`psola` だけ。声の出だしで元の声が残りやすい）。
- `--overlap`：ボイスモード。`poly`（既定）は重なったノートを和音で鳴らし（16 ボイスまで）、`mono` は最後に押したノートだけ、`legato` は `mono` と同じで、ノートが重なって移るときはしゃくりとビブラートをかけ直しません。MIDI ファイルのピッチベンドは読みません（プラグインでは効きます）。
- `--vibrato`・`--scoop`：ビブラートの深さと、しゃくり（ノートの頭を下からすくい上げる）の深さ。0（既定）で使いません。
- `--sibilance-gain`：サ行などの高い雑音だけの音量。
- 出力が 0 dBFS を超える場合は、割れないよう全体の音量を下げて書き出します（下げた量を表示します）。

`tools/render_trial.ps1` は、`test-audio/` の素材からお試しの音を `test-audio/out/` に書き出します。
