# Skulpit 計画1：コアとコマンドラインツール（お試しの音まで）

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** JUCE に依存しない信号処理コア `skulpit-core` と、それを使って WAV を補正するコマンドラインツール `skulpit-cli` を作る。ユーザーの素材の音の高さをサイン波でゆっくりうねらせた「お試しの音」を書き出せるようにする。

**Architecture:** 処理は「検出 → 追跡（オクターブ補正）→ 分離（声／声以外）→ 目標 F0 → シフト＋フォルマント → 声以外を戻す」の流れ。これを `Engine` がまとめる。`Engine` は任意のブロック長で少しずつ処理し、遅延（先読み）を固定値で報告する。プラグイン（計画2）も CLI も同じ `Engine` を使う。

**Tech Stack:** C++20、CMake 3.25 以上、Visual Studio 2022（MSVC, x64）、Catch2 v3（テスト）、dr_wav（WAV 入出力。CLI とテストだけ）、ONNX Runtime（CPU、Task 5 から）、FFT は pffft（BSD 系）。依存は CMake の FetchContent で取る。

**Spec:** `docs/superpowers/specs/2026-12-12-skulpit-realtime-design.md`

**計画2（別の文書、後で書く）:** JUCE プラグインの外側。最初に FL Studio で VST3 エフェクトが MIDI を受け取れるかの試作を行い、続いてパラメータ、MIDI、遅延の報告、GUI（WebView は使わない）、REAPER と FL Studio での確認を行う。

## Global Constraints

- 名前は Skulpit。ライブラリは `skulpit-core`、CLI は `skulpit-cli`、名前空間は `skulpit`。
- ライセンスは AGPLv3。依存を足す前にライセンスを確かめ、AGPLv3 と両立し、再配布できるものだけを使う。確かめた結果は `THIRD_PARTY.md` に1行ずつ書く。
- `test-audio/` の中身（ユーザーの素材と書き出した音）は git に入れない（`.gitignore` 済み）。
- `Engine::process` と、そこから呼ばれる関数の中では、メモリの確保・ロック・ファイル入出力をしない。確保は `prepare` で済ませる。
- GPU は使わない。CPU だけで動かす。
- 対応するサンプルレートは 44100、48000、96000 Hz。素材は 44.1 kHz と 48 kHz のステレオ（16 bit）。
- 品質を約束する範囲は ±12 半音。オクターブ移動は ±2 まで受け付ける。
- L/R は同じ F0・同じマスクで動かす。検出と分離は L/R を混ぜた信号で行う。
- ビルド：`cmake -S . -B build -G "Visual Studio 17 2022" -A x64`、`cmake --build build --config Release`。テスト：`ctest --test-dir build -C Release --output-on-failure`。
- コミットメッセージの末尾に次の2行を付ける：`Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>` と `Claude-Session: https://claude.ai/code/session_01VyTYoNZHtykg3tC7BJL7S2`。
- 作業は `feat/core-cli` ブランチで行う。全タスクが終わり、テストが通り、お試しの音を書き出せたら `main` にマージして push する（マージの判断は任されている）。

## Review Focus

1. **ブロック長の違い**：DAW は 1〜4096 サンプルの任意の長さ、毎回違う長さで渡してくる。どの分け方でも出力が同じになること → Task 10 の `engine_block_size_invariance`。
2. **無音とごく小さい音**：無音、−90 dBFS の雑音、DC（直流のずれ）で NaN・Inf や大きな音が出ないこと → Task 10 の `engine_silence_and_dc_are_safe`。
3. **再生位置の飛び**：`reset()` のあとにクリック音が出ず、前の状態を引きずらないこと → Task 10 の `engine_reset_clears_state`。
4. **極端な高さ**：検出範囲（50〜1000 Hz）の外の音、±24 半音の指定で暴走しないこと（品質は問わず、出力の振幅が入力の +6 dB 以内）→ Task 8 の `shifter_extreme_ratio_is_bounded`。
5. **サンプルレートの違い**：44.1 kHz と 48 kHz と 96 kHz のどれでも、目標どおりの高さになり、遅延のサンプル数が正しいこと → Task 10 の `engine_latency_matches_measured` を 3 つのレートで回す。

---

## ファイル構成

```
CMakeLists.txt                 全体（core / tests / cli を add_subdirectory）
THIRD_PARTY.md                 依存とライセンスの一覧
core/CMakeLists.txt
core/include/skulpit/
  Types.h                      PitchFrame, PitchCandidate, Params, FormantMode など共通の型
  Fft.h / Spectrum.h           FFT の薄い包み（pffft）、窓関数
  YinDetector.h                学習なしの検出（基準と予備）
  OnnxDetector.h               学習済みモデルでの検出
  PitchTracker.h               先読みとオクターブ補正（Viterbi）
  TargetPitch.h                音階・MIDI・サイン波から目標 F0 を作る
  Separator.h                  声／声以外の分離
  Envelope.h                   スペクトル包絡（ケプストラム／LPC／True Envelope）
  Shifter.h                    声のシフト＋フォルマント
  NoiseBlender.h               声以外を周期になじませて戻す
  Engine.h                     全体をまとめる
core/src/*.cpp                 上と同名
tests/CMakeLists.txt
tests/TestSignals.h/.cpp       試験用の信号（サイン、合成母音、雑音、グライド）
tests/test_*.cpp               部品ごとのテスト
tests/AllocGuard.h/.cpp        process 中の new を数える
cli/CMakeLists.txt
cli/main.cpp                   引数の解釈と WAV の読み書き
cli/MidiFile.h/.cpp            標準 MIDI ファイルの読み込み（ノートとテンポだけ）
models/                        ONNX モデル（ライセンスが再配布を許す場合だけ置く）
tools/render_trial.ps1         お試しの音を書き出すスクリプト
```

## 共通の型（Task 1 で定義し、全タスクで使う）

```cpp
namespace skulpit {
struct PitchCandidate { float f0Hz; float score; };          // score: 0..1, 大きいほどもっともらしい
struct PitchFrame { float f0Hz; float voicedProb; float confidence; }; // f0Hz=0 は無声
enum class FormantMode { None, Cepstrum, Lpc, TrueEnvelope };
enum class NoMidiMode { Scale, Bypass };
enum class TargetSource { Midi, Scale, Sine, Fixed };
struct Params {
  float voiceStrength = 0.5f;      // 0..1 声として扱う強さ
  float keepInflection = 0.0f;     // 0..1 抑揚を残す量
  float retuneMs = 20.0f;          // 目標へ移る時間
  int   octaveShift = 0;           // -2..+2
  FormantMode formantMode = FormantMode::TrueEnvelope;
  float formantShiftSemis = 0.0f;  // -12..+12
  float formantFollow = 0.0f;      // 0..1 F0 に少し追従させる量
  float noiseSync = 0.7f;          // 0..1 声以外を周期になじませる量
  float voiceGainDb = 0.0f, residualGainDb = 0.0f;
  NoMidiMode noMidiMode = NoMidiMode::Scale;
  int   scaleRoot = 0;             // 0=C
  uint16_t scaleMask = 0x0FFF;     // 12 ビット。0x0FFF=クロマチック, 0x0AB5=メジャー
  float pitchBendRangeSemis = 2.0f;
};
constexpr int kHop = 128;          // 解析の刻み（サンプル、内部 16 kHz 換算ではなく入力レート）
}
```

`kHop` は入力レートでの解析の刻み。フレーム長・先読みの長さは各部品の `latencySamples()` から `Engine` が合計する。

---

### Task 1：土台（CMake・テスト・WAV・試験用の信号）

**Files:**
- Create: `CMakeLists.txt`, `core/CMakeLists.txt`, `core/include/skulpit/Types.h`, `core/include/skulpit/Fft.h`, `core/src/Fft.cpp`, `tests/CMakeLists.txt`, `tests/TestSignals.h`, `tests/TestSignals.cpp`, `tests/test_fft.cpp`, `tests/test_signals.cpp`, `THIRD_PARTY.md`
- Branch: `git switch -c feat/core-cli`

**Interfaces:**
- Produces:
  - `Types.h` の型（上の「共通の型」）
  - `class Fft { public: explicit Fft(int n); void forward(const float* in, std::complex<float>* out); void inverse(const std::complex<float>* in, float* out); int size() const; };`（n は 2 の冪。inverse は 1/n で正規化済み）
  - `std::vector<float> hann(int n);`
  - テスト用：`std::vector<float> sine(double sr, double hz, double sec, float amp=0.5f);` `std::vector<float> vowel(double sr, double f0Hz, double sec, std::array<double,3> formantsHz = {700,1220,2600});`（パルス列を3つの共振で色付け） `std::vector<float> glide(double sr, double hz0, double hz1, double sec);` `std::vector<float> whiteNoise(int n, float amp, uint32_t seed);` `double estimateF0(const std::vector<float>&, double sr, int start, int len);`（自己相関による試験用の推定）

- [ ] **Step 1：依存のライセンスを確かめて `THIRD_PARTY.md` に書く**（pffft、Catch2、dr_wav）。AGPLv3 と両立しないものがあれば止めて報告する。
- [ ] **Step 2：失敗するテストを書く**
  - `fft_roundtrip`：n=1024 の乱数を forward→inverse して誤差 < 1e-5。
  - `fft_sine_peak`：48 kHz、1000 Hz のサイン、n=4096 で、最大の bin が `round(1000*4096/48000)`。
  - `signals_vowel_f0`：`vowel(48000, 220, 1.0)` に `estimateF0` を掛けて 220±1 Hz。
- [ ] **Step 3：ビルドしてテストが失敗することを確かめる**（Fft 未実装でリンクエラー）。
- [ ] **Step 4：`Fft` と試験用の信号を実装する。**
- [ ] **Step 5：ビルドとテストが通ることを確かめる**（Global Constraints のコマンド。3 テスト PASS）。
- [ ] **Step 6：コミット**（`feat: scaffold core, tests and FFT`）。

### Task 2：YIN 検出（学習なし・候補つき）

**Files:** Create `core/include/skulpit/YinDetector.h`, `core/src/YinDetector.cpp`, `tests/test_yin.cpp`

**Interfaces:**
- Consumes: `Types.h`
- Produces: `class YinDetector { public: void prepare(double sr, float minHz = 50.f, float maxHz = 1000.f); int frameLength() const; /* 2 周期分 = ceil(2*sr/minHz) */ void analyze(const float* frame, PitchCandidate* out, int maxCandidates, int& count, float& aperiodicity); };`
  - 差分関数の谷を最大 `maxCandidates` 個（最大 5）返す。`score = 1 - 谷の深さ（CMNDF 値）` を 0..1 に切る。放物線補間で f0 を細かく合わせる。`aperiodicity` は最も深い谷の CMNDF 値。

- [ ] **Step 1：失敗するテストを書く**
  - `yin_sine_220`：48 kHz の 220 Hz サイン → 最上位の候補が 220±0.5 Hz、score > 0.9。
  - `yin_vowel_range`：合成母音の 80、150、300、600 Hz → それぞれ ±1% 以内。
  - `yin_noise_unvoiced`：白色雑音 → `aperiodicity > 0.5`。
  - `yin_has_octave_candidate`：合成母音 150 Hz → 候補に 75 Hz または 300 Hz 付近も含まれる（追跡で使うため）。
- [ ] **Step 2：失敗を確かめる。**
- [ ] **Step 3：実装する。**
- [ ] **Step 4：テストが通ることを確かめる。**
- [ ] **Step 5：コミット**（`feat: YIN detector with candidates`）。

### Task 3：追跡（先読みとオクターブ補正）

**Files:** Create `core/include/skulpit/PitchTracker.h`, `core/src/PitchTracker.cpp`, `tests/test_tracker.cpp`

**Interfaces:**
- Consumes: `PitchCandidate`, `PitchFrame`
- Produces: `class PitchTracker { public: void prepare(int lookaheadFrames, int maxCandidates); void reset(); /* 1 フレームの候補を入れ、lookaheadFrames 前のフレームの決定を返す。先読みがたまるまでは f0Hz=0 */ PitchFrame push(const PitchCandidate* c, int count, float aperiodicity); int latencyFrames() const; };`
  - 状態＝各候補＋「無声」。遷移の罰は `|log2(f1/f0)|` に比例し、1 オクターブの跳びには追加で大きな罰を与える。有声↔無声の切り替わりには一定の罰を与える。先読みの窓の中で Viterbi をとり、窓の先頭のフレームを確定させる。`voicedProb = 1 - aperiodicity` をなめらかにした値。`lookaheadFrames` は Engine で `ceil(0.06*sr/kHop)`（約 60 ms）とする。

- [ ] **Step 1：失敗するテストを書く**
  - `tracker_fixes_single_octave_error`：200 Hz が 30 フレーム続く中の 1 フレームだけ、最上位の候補が 400 Hz（200 Hz は 2 位）→ 出力はすべて 200±1 Hz。
  - `tracker_follows_real_jump`：200 Hz が 30 フレーム、そのあと 300 Hz が 30 フレーム → 後半は 300 Hz に移る（切り替わりのずれは 2 フレーム以内）。
  - `tracker_latency`：`latencyFrames() == lookaheadFrames`。
  - `tracker_reset`：`reset()` のあと、最初の `lookaheadFrames` 個は f0Hz=0。
- [ ] **Step 2：失敗を確かめる。**
- [ ] **Step 3：実装する。**
- [ ] **Step 4：テストが通ることを確かめる。**
- [ ] **Step 5：コミット**（`feat: Viterbi pitch tracker with lookahead`）。

### Task 4：目標 F0

**Files:** Create `core/include/skulpit/TargetPitch.h`, `core/src/TargetPitch.cpp`, `tests/test_target.cpp`

**Interfaces:**
- Consumes: `Params`, `TargetSource`
- Produces:
  - `float snapToScale(float midiNote, int root, uint16_t mask);`（いちばん近い、mask に含まれる音。同じ距離なら下）
  - `class TargetPitch { public: void prepare(double sr, int hop); void reset(); void setSource(TargetSource); void setFixedNote(float midiNote); void setSine(float centerNote, float depthSemis, float periodSec); void noteOn(int note); void noteOff(int note); void pitchBend(float normalized /* -1..1 */); /* 1 フレーム進め、目標 F0 を返す。srcHz=0 か Bypass なら 0（動かさない） */ float next(float srcHz, const Params&); };`
  - 抑揚：`target = 中心 + keepInflection * (src_semis - 中心のなめらかな値)`。中心のなめらかな値は src の 150 ms 移動平均（半音）。移る速さ：目標が変わったら `retuneMs` の一次遅れで移る。`octaveShift` を 12 半音単位で足す。MIDI は最後に押したノート。全ノートが離れたら `noMidiMode` に従う。

- [ ] **Step 1：失敗するテストを書く**
  - `snap_major`：root=0、mask=0x0AB5 で 61.4（C#）→ 60 か 62 のうち近い方（61.4 → 62）、60.4 → 60。
  - `target_fixed_flat`：Fixed 69（440 Hz）、keepInflection=0、retuneMs=0 → src が 200〜300 Hz で揺れても常に 440±0.01 Hz。
  - `target_keep_inflection`：keepInflection=1 → 目標と src の半音差の時間変化が、src の揺れと同じ（中心だけ移る）。
  - `target_sine`：Sine（中心 60、振れ幅 12、周期 4 s）→ 0 s で 60、1 s で 72、3 s で 48（±0.05 半音、retuneMs=0）。
  - `target_midi_last_note`：noteOn(60)→noteOn(64)→noteOff(64) → 64 のあと 60 に戻る。全部離したら Scale に従う。
  - `target_unvoiced_zero`：srcHz=0 → 0。
  - `target_octave_shift`：octaveShift=-1 → Fixed 69 は 220 Hz。
- [ ] **Step 2：失敗を確かめる。**
- [ ] **Step 3：実装する。**
- [ ] **Step 4：テストが通ることを確かめる。**
- [ ] **Step 5：コミット**（`feat: target pitch from scale, MIDI and sine`）。

### Task 5：学習済みモデルでの検出（ONNX）

**Files:** Create `core/include/skulpit/OnnxDetector.h`, `core/src/OnnxDetector.cpp`, `tests/test_onnx.cpp`, `models/README.md`; Modify `core/CMakeLists.txt`, `THIRD_PARTY.md`

**Interfaces:**
- Consumes: `PitchCandidate`
- Produces: `class OnnxDetector { public: bool load(const std::filesystem::path& model); /* 失敗なら false。そのときは Engine が YinDetector を使う */ void prepare(double sr); int frameLength() const; void analyze(const float* frame, PitchCandidate* out, int maxCandidates, int& count, float& aperiodicity); };`（YinDetector と同じ形。内部で 16 kHz に変換する。推論の入出力バッファは prepare で確保する）

- [ ] **Step 1：候補モデルのライセンスを確かめる**：SwiftF0、FCPE、PESTO、RMVPE の重みとコード。AGPLv3 と両立して再配布できるものだけを残し、結果を `THIRD_PARTY.md` に書く。ONNX Runtime（CPU 版）も同じく確かめる。
- [ ] **Step 2：残った候補のうち軽いもの（SwiftF0 を第一候補）を ONNX で用意し、`models/` に置く。** 変換の手順を `models/README.md` に書く。残る候補がなければ、このタスクは YIN だけで先へ進む、とユーザーに報告して止める。
- [ ] **Step 3：失敗するテストを書く**
  - `onnx_vowel`：合成母音 100、200、400 Hz → ±2% 以内。
  - `onnx_noisy_vowel_beats_yin`：合成母音 150 Hz に SNR 5 dB の白色雑音 → 100 フレームでの大きな誤り（±20% を外れる）の数が YinDetector 以下。
  - `onnx_frame_time`：1 フレームの推論が平均 `kHop/sr` 秒の 25% 未満（Release）。
- [ ] **Step 4：失敗を確かめる。**
- [ ] **Step 5：実装する。** ONNX Runtime の推論は、`prepare` で作ったセッションと入出力のテンソルを使い回す。
- [ ] **Step 6：テストが通ることを確かめる。**
- [ ] **Step 7：コミット**（`feat: ONNX pitch detector`）。

### Task 6：分離（声／声以外）

**Files:** Create `core/include/skulpit/Separator.h`, `core/src/Separator.cpp`, `tests/test_separator.cpp`

**Interfaces:**
- Consumes: `Fft`, `hann`, `PitchFrame`
- Produces: `class Separator { public: void prepare(double sr, int fftSize /* 2048 @48k、レートに比例して2の冪 */, int hop, int numChannels); void reset(); /* L/R を混ぜた 1 hop 分からマスクを作る */ void analyze(const float* monoIn, const PitchFrame& f, float strength); /* 直前の analyze のマスクをチャンネル ch の 1 hop 分に掛ける。voice + residual は入力を latencySamples() 遅らせたものと一致する */ void apply(int ch, const float* in, float* voiceOut, float* residualOut); int latencySamples() const; const float* lastMask() const; /* bin ごとの声らしさ 0..1（GUI 用） */ };`
  - マスク＝（F0 の倍音の近くか）×（voicedProb）×（高域の割合が小さいほど大きい）。`strength` は境目を動かす。0 なら全部 residual、1 なら有声フレームの倍音の近くは全部 voice。residual は `入力 − voice` で作り、和が入力に戻るようにする。時間方向にマスクをなめらかにしてクリック音を防ぐ。

- [ ] **Step 1：失敗するテストを書く**
  - `sep_reconstruction`：任意の信号で `voice + residual` が遅らせた入力と誤差 < 1e-4。
  - `sep_vowel_is_voice`：合成母音（strength=0.5）→ voice のエネルギーが全体の 90% 以上。
  - `sep_noise_is_residual`：白色雑音（f0=0）→ residual のエネルギーが 95% 以上。
  - `sep_sibilant_is_residual`：4〜10 kHz の帯域雑音（「スー」の代わり）を母音と同時に鳴らす → 4 kHz 以上の residual のエネルギーが、4 kHz 以上の全体の 80% 以上。
  - `sep_strength_extremes`：strength=0 → voice ≈ 0。
- [ ] **Step 2：失敗を確かめる。**
- [ ] **Step 3：実装する。**
- [ ] **Step 4：テストが通ることを確かめる。**
- [ ] **Step 5：コミット**（`feat: harmonic/residual separator`）。

### Task 7：スペクトル包絡（3 方式）

**Files:** Create `core/include/skulpit/Envelope.h`, `core/src/Envelope.cpp`, `tests/test_envelope.cpp`

**Interfaces:**
- Consumes: `FormantMode`, `Fft`
- Produces: `class EnvelopeEstimator { public: void prepare(int fftSize, double sr); /* logMag: fftSize/2+1 個の対数振幅。envOut に同じ長さの対数包絡 */ void estimate(FormantMode, const float* logMag, float f0Hz, float* envOut); };`
  - Cepstrum：ケプストラムを `0.5*sr/f0` 次で切る（f0=0 なら 30 次）。Lpc：次数 `round(sr/1000)+2` の自己相関法。TrueEnvelope：Röbel & Rodet 2005 の反復（ケプストラムを繰り返し、元の振幅を下回らないよう持ち上げる。最大 20 回、閾値 0.1 dB）。None のときは何もしない（呼ばれない）。

- [ ] **Step 1：失敗するテストを書く**
  - `env_finds_formants_<mode>`（3 方式それぞれ）：合成母音（f0=150、フォルマント 700/1220/2600 Hz）の包絡の山が、各フォルマントの ±10% 以内にある。
  - `env_true_envelope_above_peaks`：TrueEnvelope の包絡が、倍音の山の振幅を 1 dB 以上下回らない。
- [ ] **Step 2：失敗を確かめる。**
- [ ] **Step 3：実装する。**
- [ ] **Step 4：テストが通ることを確かめる。**
- [ ] **Step 5：コミット**（`feat: spectral envelope estimators`）。

### Task 8：シフト＋フォルマント（位相ボコーダ系）

**Files:** Create `core/include/skulpit/Shifter.h`, `core/src/Shifter.cpp`, `tests/test_shifter.cpp`

**Interfaces:**
- Consumes: `Fft`, `EnvelopeEstimator`, `FormantMode`
- Produces: `class Shifter { public: void prepare(double sr, int fftSize, int hop); void reset(); /* 1 hop 分。ratio=目標F0/元F0（無声なら 1）。formantRatio=フォルマントをずらす倍率 */ void process(const float* voiceIn, float ratio, FormantMode, float formantRatio, float srcF0Hz, float* out); int latencySamples() const; };`
  - 方式：周波数領域で倍音の山ごとに位相をそろえて動かす（Laroche & Dolson の位相ロック）。FormantMode が None 以外なら、元の包絡で割って平らにしてから動かし、`formantRatio` だけずらした包絡を掛け直す。`formantRatio = 2^(formantShiftSemis/12) * ratio^formantFollow` は Engine が計算する。

- [ ] **Step 1：失敗するテストを書く**
  - `shifter_ratio_accuracy`：合成母音 200 Hz を ratio 0.5、0.75、1.5、2.0 で動かす → `estimateF0` が 200×ratio の ±1%。
  - `shifter_unity_is_transparent`：ratio=1、None → 出力が遅らせた入力と相関 > 0.99。
  - `shifter_formant_preserved`：ratio=2、TrueEnvelope → 出力の包絡の第1・第2フォルマントが元の ±10% 以内。None なら約 2 倍に動く。
  - `shifter_extreme_ratio_is_bounded`：ratio 0.25 と 4.0 → NaN なし、出力のピークが入力のピークの +6 dB 以内。
  - `shifter_ratio_change_no_click`：ratio を 1.0→1.5 へ 1 フレームで切り替えても、出力の隣り合うサンプルの差の最大が入力のそれの 4 倍以内。
- [ ] **Step 2：失敗を確かめる。**
- [ ] **Step 3：実装する。**
- [ ] **Step 4：テストが通ることを確かめる。**
- [ ] **Step 5：コミット**（`feat: phase-locked vocoder shifter with formant modes`）。

PSOLA 系との比較は、お試しの音をユーザーに聞いてもらったあとに、必要なら別の計画で行う（Shifter は差し替えられる形にしておく）。

### Task 9：声以外を戻す

**Files:** Create `core/include/skulpit/NoiseBlender.h`, `core/src/NoiseBlender.cpp`, `tests/test_noise_blender.cpp`

**Interfaces:**
- Produces: `class NoiseBlender { public: void prepare(double sr, int hop); void reset(); /* residual に、動かした後の F0 の周期に同期した時間包絡を amount だけ掛ける。エネルギーは保つ */ void process(const float* residualIn, float outF0Hz, float voicedProb, float amount, float* out); };`
  - 包絡：周期の位相 φ に対し `1 + depth*cos(2πφ)` を正規化して掛ける（depth = amount × voicedProb）。位相はサンプルごとに積分してつなぐ（F0 が変わってもとぎれない）。

- [ ] **Step 1：失敗するテストを書く**
  - `blend_amount_zero_is_identity`：amount=0 → 入力と一致。
  - `blend_energy_preserved`：amount=1、白色雑音、200 Hz → 出力と入力の RMS の比が 0.95〜1.05。
  - `blend_is_periodic`：amount=1、200 Hz → 出力の二乗の自己相関が、周期 sr/200 のところに山を持つ。
  - `blend_unvoiced_is_identity`：voicedProb=0 → 入力と一致。
- [ ] **Step 2：失敗を確かめる。**
- [ ] **Step 3：実装する。**
- [ ] **Step 4：テストが通ることを確かめる。**
- [ ] **Step 5：コミット**（`feat: pitch-synchronous residual blender`）。

### Task 10：Engine（全体をまとめる）

**Files:** Create `core/include/skulpit/Engine.h`, `core/src/Engine.cpp`, `tests/test_engine.cpp`, `tests/AllocGuard.h`, `tests/AllocGuard.cpp`

**Interfaces:**
- Consumes: Task 2〜9 のすべて
- Produces:
```cpp
class Engine {
public:
  void prepare(double sr, int maxBlock, int numChannels /*1 or 2*/, const std::filesystem::path& modelPath = {});
  void reset();
  void setParams(const Params&);            // process と同じスレッドから呼ぶ
  TargetPitch& target();                     // setSource / noteOn などを呼ぶ
  void process(float* const* channels, int numChannels, int numSamples); // その場で書き換える
  int latencySamples() const;                // prepare 後は固定
  // GUI 用（最新の 1 フレーム）
  PitchFrame lastDetected() const; float lastTargetHz() const;
};
```
  - 内部では入力を hop 単位にためて処理する（任意のブロック長に対応）。L/R を混ぜて検出・分離のマスクを作り、マスクを L/R それぞれに掛けて、同じ ratio で動かす。`latencySamples()` は検出の先読み（Tracker）・分離・シフトの遅れの合計。モデルを読めなかったら YinDetector を使う。

- [ ] **Step 1：`AllocGuard` を書く**：テストのバイナリで `operator new` を置き換え、`AllocGuard g;` の生きている間の確保の回数を数える。
- [ ] **Step 2：失敗するテストを書く**
  - `engine_latency_matches_measured`（44100／48000／96000 で）：Bypass、ratio 1 で単発のインパルスを入れ、出力の山の位置 − 入力の位置 == `latencySamples()`（±1）。
  - `engine_block_size_invariance`：同じ入力を、ブロック長 64 と、1〜4096 の乱数の長さに分けて処理 → 出力の差の最大 < 1e-5。
  - `engine_hits_fixed_target`：合成母音 150 Hz（48 kHz、2 秒）、Fixed 60（261.6 Hz）、keepInflection=0 → 遅れを除いた後半 1 秒の `estimateF0` が 261.6±2%。
  - `engine_sine_target`：同じ素材を Sine（中心 60、振れ幅 12、周期 4 s）→ 0.25 s ごとの推定 F0 が目標の ±50 セント以内（有声の区間で 90% 以上）。
  - `engine_stereo_identical`：L=R の入力 → 出力の L と R が一致。
  - `engine_no_alloc_in_process`：prepare のあと、AllocGuard の中で 100 ブロックを process → 確保 0 回。
  - `engine_silence_and_dc_are_safe`：無音、−90 dBFS の雑音、+0.5 の DC → NaN・Inf なし、出力のピーク ≤ 入力のピーク + 6 dB。
  - `engine_reset_clears_state`：母音を処理 → reset → 無音を処理 → 出力の最大の絶対値 < 1e-6。
  - `engine_realtime_budget`（Release のみ）：48 kHz ステレオの 10 秒を処理する時間が 2.5 秒未満（4 本同時に挿す目安）。
- [ ] **Step 3：失敗を確かめる。**
- [ ] **Step 4：実装する。**
- [ ] **Step 5：テストが通ることを確かめる。**
- [ ] **Step 6：コミット**（`feat: streaming Engine`）。

### Task 11：コマンドラインツールとお試しの音

**Files:** Create `cli/CMakeLists.txt`, `cli/main.cpp`, `cli/MidiFile.h`, `cli/MidiFile.cpp`, `tests/test_midifile.cpp`, `tools/render_trial.ps1`; Modify `CMakeLists.txt`, `README.md`

**Interfaces:**
- Consumes: `Engine`, `TargetPitch`
- Produces:
  - `struct MidiNoteEvent { double timeSec; int note; bool on; }; std::vector<MidiNoteEvent> readMidiFile(const std::filesystem::path&);`（形式 0 と 1、テンポ変更に対応。ノート以外は読み飛ばす）
  - CLI：`skulpit-cli --in <wav> --out <wav> [--target sine|fixed|scale|midi] [--sine-center auto|<note>] [--sine-depth 12] [--sine-period 4] [--note <midi>] [--midi <file.mid>] [--formant none|cepstrum|lpc|true] [--keep-inflection 0..1] [--voice-strength 0..1] [--block 512] [--model <onnx>]`
  - `--sine-center auto`：1 回目の走査で Engine の検出だけを回し、有声フレームの F0 の中央値に最も近い MIDI ノートを中心にする。出力は入力と同じサンプルレート・同じチャンネル数・16 bit。遅延分は先頭を切り詰め、末尾に遅延分の無音を足して処理しきる（入力と同じ長さにする）。

- [ ] **Step 1：失敗するテストを書く**
  - `midi_reads_notes`：テストの中で作った形式 1 の MIDI（テンポ 120、4 分音符で 60→64）→ 0.0 s on60、0.5 s off60、0.5 s on64、1.0 s off64。
  - `cli_roundtrip_length`（ctest にコマンドとして登録）：合成母音の WAV（テストで書き出す）を `--target fixed --note 60` で処理 → 出力の長さ・レート・チャンネル数が入力と同じ。
- [ ] **Step 2：失敗を確かめる。**
- [ ] **Step 3：`MidiFile` と CLI を実装する。**
- [ ] **Step 4：テストが通ることを確かめる。**
- [ ] **Step 5：`tools/render_trial.ps1` を書く**：`test-audio/test_A.wav` と `test-audio/test_B.wav` を `--target sine --sine-center auto --sine-depth 12 --sine-period 4 --formant true` で処理し、`test-audio/out/<名前>_sine12.wav` に書き出す。同じものを `--sine-depth 5` でも書き出す（`_sine5.wav`）。
- [ ] **Step 6：スクリプトを実行し、4 つのファイルができ、長さが入力と同じことを確かめる**（`ffprobe` の Duration を比べる）。
- [ ] **Step 7：README に CLI の使い方を足す。コミット**（`feat: CLI and trial render script`）。
- [ ] **Step 8：全テストを Release で通し、`feat/core-cli` を `main` にマージして push する。**
- [ ] **Step 9：書き出したお試しの音のパスをユーザーに伝え、聞いてもらう。** 感想を受けて、シフト方式（PSOLA 系との比較）や分離の調整が要るかを決める。
