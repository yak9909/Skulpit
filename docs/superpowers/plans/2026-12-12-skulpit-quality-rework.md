# Skulpit 計画1b：品質の作り直し（シフト・分離・検出）

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** お試しの音の「ロボット・ガラガラ・和音のよう」を解消する。シフトを Signalsmith Stretch に置き換え、周波数マスクでの分離をやめて時間での切り替えにし、検出を細かく・安定させる。

**Architecture:** 検出（SwiftF0 → 近傍の細かい測り直し → 平滑化とヒステリシス）→ 目標 → 比率 → **全帯域を Signalsmith Stretch でシフト（L/R まとめて）** → 有声の度合いで「シフトした音」と「元の音（遅らせたもの）」を時間方向になめらかに切り替える。Separator（周波数マスク）と NoiseBlender は Engine から外す（コードは残すが使わない）。

**Tech Stack:** 計画1と同じ（C++20、CMake、VS2022、Catch2、dr_wav、ONNX Runtime、SwiftF0）。追加：Signalsmith Stretch（MIT、FetchContent で取得）。

**Spec:** `docs/superpowers/specs/2026-12-12-skulpit-realtime-design.md`
**根拠:** `docs/research/2026-12-12-pitch-shift-study.md`、`docs/research/2026-12-12-pitch-detection-study.md`、`docs/research/2026-12-12-voice-separation-study.md`、ユーザーの聞き比べ（HANDOFF.md に原文）、ブランチのレビュー（`.superpowers/sdd/2026-12-12-skulpit-core-and-cli/progress.md` の Final review）。

## ユーザーの聞き比べからの決定（2026-12-12）

- 周波数マスクの分離は、声の輪郭がノイズ側に残り、シフトした声と重なって和音のようになる（1・2・3・5）。→ やめる。
- ノイズを周期で震わせる処理は外すとスムーズ（4）。→ 外す。
- 自前のシフトは左右の広がりがおかしい（6・7）。→ 使わない。
- Signalsmith の補正なし（9）が最も元の音に近い。補正あり（8）は声はきれいだが劣化がある。→ Signalsmith を土台にし、フォルマントは聞き比べで決める。

## Global Constraints

- 計画1の Global Constraints をすべて引き継ぐ（名前、AGPLv3、test-audio は git に入れない、process 内で確保・ロック・ファイル入出力・例外を出さない、CPU のみ、44.1/48/96 kHz、±12 半音、L/R 同じ F0）。
- 依存を足すときは `THIRD_PARTY.md` にライセンスを書く。Signalsmith Stretch は MIT。
- ビルドは VS2022 BuildTools 付属の cmake（`C:/Program Files (x86)/Microsoft Visual Studio/2022/BuildTools/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin`）。
- 作業ブランチは `feat/core-cli` を続ける。テストが通り、ユーザーがお試しの音を聞いて了承したら `main` にマージする。
- 音質はテストだけで判断しない。Task 6 で必ずユーザーに聞いてもらう。

## Review Focus

1. **時間での切り替え目**：有声→無声の境目で、シフトした音と元の音の切り替えがクリックや二重の音にならないこと → Task 3 の `engine_voicing_crossfade_no_double`。
2. **小さいバッファ**：DAW が 64 サンプルずつ渡しても、1 回の呼び出しが重くならないこと → Task 5 の `engine_worst_case_call_time`。
3. **低い声**：100 Hz 前後の声でも、検出と切り替えが安定すること → Task 4 の `refine_low_voice`。
4. **出力の大きさ**：元の音が 0 dBFS 近くでも、出力が大きく上回らないこと → Task 5 の `engine_output_level_bounded`。
5. **シーク**：reset 後に前の状態を引きずらないこと（計画1の `engine_reset_clears_state` を維持）。

---

### Task 1：Signalsmith Stretch でのシフト部品

**Files:** Create `core/include/skulpit/StretchShifter.h`, `core/src/StretchShifter.cpp`, `tests/test_stretch_shifter.cpp`; Modify `CMakeLists.txt`（FetchContent: `https://github.com/Signalsmith-Audio/signalsmith-stretch`、タグは最新のリリースを固定）、`core/CMakeLists.txt`、`THIRD_PARTY.md`

**Interfaces:**
- Produces: `class StretchShifter { public: void prepare(double sr, int numChannels, int maxBlock); void reset(); /* ratio は block 全体に使う（Engine は kHop ごとに呼ぶ） */ void process(float* const* in, float* const* out, int numChannels, int n, float ratio, bool formantCompensate, float formantSemis); int latencySamples() const; /* inputLatency + outputLatency */ };`
  - 中で `signalsmith::stretch::SignalsmithStretch<float>` を 1 つ持ち、`presetDefault(numChannels, sr)` を使う（L/R をまとめて処理する）。比率は `setTransposeFactor(ratio, tonalityLimit)`、`tonalityLimit = 8000/sr`（付属コマンドの既定）。フォルマントは `setFormantFactor(2^(formantSemis/12), formantCompensate)`、`setFormantBase(0)`（自動）。
  - 確保は prepare で済ませる（Signalsmith の作業領域も prepare で作る）。

- [ ] Step 1：失敗するテストを書く
  - `stretch_ratio_accuracy`：合成母音 200 Hz を ratio 0.5、0.75、1.5、2.0 → 遅れを除いた後半の `estimateF0` が 200×ratio の ±1%。
  - `stretch_stereo_identical`：L=R → 出力の L と R の差の最大 < 1e-6。
  - `stretch_latency`：ratio 1 でインパルス → 出力の山の位置 − 入力 == `latencySamples()`（±2）。
  - `stretch_ratio_glide_no_click`：ratio を 1.0→1.5 へ 1 回で切り替え → 隣り合うサンプルの差の最大が入力の 4 倍以内。
- [ ] Step 2：失敗を確かめる。
- [ ] Step 3：実装する。ライセンスを `THIRD_PARTY.md` に書く。
- [ ] Step 4：テストが通ることを確かめる。
- [ ] Step 5：コミット（`feat: Signalsmith Stretch based shifter`）。

### Task 2：検出の細かい測り直し

**Files:** Create `core/include/skulpit/PitchRefiner.h`, `core/src/PitchRefiner.cpp`, `tests/test_refiner.cpp`; Modify `core/src/OnnxDetector.cpp`

**Interfaces:**
- Produces: `class PitchRefiner { public: void prepare(double sr, float minHz = 65.f, float maxHz = 1000.f); int frameLength() const; /* frame は frameLength() 個、中心が検出フレームの中心。coarseHz の ±6% だけを差分関数で探し、放物線補間した F0 を返す。見つからなければ coarseHz */ float refine(const float* frame, float coarseHz); };`
- Modify: `OnnxDetector` の `kFrameCenter16` を、ステップ状に高さが変わる合成信号での試験で確かめた値にする（調査報告の指摘：128 ではなく 0 の可能性）。

- [ ] Step 1：失敗するテストを書く
  - `refine_precision`：合成母音 150、220、330 Hz、coarse を真値の ±4% ずらして渡す → 返り値が真値の ±5 セント以内。
  - `refine_low_voice`：合成母音 95 Hz → ±5 セント以内。
  - `refine_noisy`：SNR 10 dB の合成母音 180 Hz → ±10 セント以内。
  - `onnx_step_alignment`：200 Hz → 300 Hz に切り替わる合成母音 → 検出の切り替わりの時刻が真の時刻の ±1 hop（128 サンプル）以内。
- [ ] Step 2：失敗を確かめる。
- [ ] Step 3：実装する。
- [ ] Step 4：テストが通ることを確かめる。
- [ ] Step 5：コミット（`feat: pitch refiner and detector alignment fix`）。

### Task 3：検出の平滑化と有声判定、時間での切り替え（Engine の作り直し）

**Files:** Create `core/include/skulpit/PitchSmoother.h`, `core/src/PitchSmoother.cpp`, `tests/test_smoother.cpp`; Modify `core/include/skulpit/Engine.h`, `core/src/Engine.cpp`, `tests/test_engine.cpp`

**Interfaces:**
- Produces: `class PitchSmoother { public: void prepare(int lookaheadFrames); void reset(); /* 1 フレームを入れ、lookaheadFrames 前のフレームを返す */ PitchFrame push(const PitchFrame& raw); int latencyFrames() const; };`
  - 有声判定：入る基準 confidence ≥ 0.5、出る基準 < 0.35（ヒステリシス）。有声が 4 フレーム（約 11 ms）未満の短い区間は無声に、無声が 24 フレーム（約 64 ms）未満の短い途切れは有声として前後の F0 を対数で補間する。
  - F0：対数で 5 フレームの中央値のあと、前後対称の 3 フレームの平均。4 半音を超える跳びは平滑化の対象外（本物の跳びとして残す）。
  - これらの数値は調査報告での設計値。Task 6 の聞き比べで調整してよい。
- Engine の変更：
  - 検出：`OnnxDetector`（または YIN）→ `PitchRefiner`（ONNX の F0 を測り直す。refine 用の音声は検出フレームの中心に合わせて遅らせる）→ `PitchTracker` は使わず `PitchSmoother` に置き換える。
  - シフト：`StretchShifter` で全帯域（L/R まとめて）をシフト。比率は kHop ごとに、そのとき処理する音声の時刻の F0 と目標から作る（シフトに入れる音声を `pitchLatency` だけ遅らせて時刻をそろえる）。
  - 切り替え：有声の度合い g（0..1、有声判定から 10 ms でなめらかに動かす）で `out = g × シフト後 + (1−g) × 元の音（シフトの遅れに合わせて遅らせたもの）`。無声の区間は元の音そのもの。
  - `Separator` と `NoiseBlender` は Engine から外す。Params の `voiceStrength`・`noiseSync` は残すが使わない（計画2の GUI で外すか決める）。
- [ ] Step 1：失敗するテストを書く
  - `smoother_single_dip_stays_voiced`：confidence が 1 フレームだけ 0.4 → 有声のまま。
  - `smoother_bridges_short_gap`：16 フレームの無声の途切れ → 有声として補間され、F0 は前後の間の値。
  - `smoother_keeps_real_jump`：200→300 Hz の跳び → 2 フレーム以内に追従。
  - `smoother_reduces_jitter`：真値 200 Hz に ±30 セントの乱数の揺れ → 出力の揺れの標準偏差が入力の半分以下。
  - `engine_no_original_pitch_left`：合成母音 150 Hz を Fixed（+7 半音）→ 出力の後半で、元の倍音（150 Hz の倍数）の位置のエネルギーが、新しい倍音の位置より 30 dB 以上小さい。
  - `engine_voicing_crossfade_no_double`：母音 0.5 秒 → 白色雑音 0.5 秒 → 母音 → 境目の前後 20 ms を除き、雑音の区間は元の雑音と相関 > 0.99、母音の区間は元の倍音の位置のエネルギーが −30 dB 以下。
  - 計画1の engine テスト（遅れ・ブロック長・固定の目標・サイン波の目標・ステレオ・確保なし・無音と DC・reset・実時間）を新しい構成で通す。
- [ ] Step 2：失敗を確かめる。
- [ ] Step 3：実装する。
- [ ] Step 4：テストが通ることを確かめる。
- [ ] Step 5：コミット（`feat: rebuild Engine around full-band shifting and time-domain voicing switch`）。

### Task 4：検出の測り方（客観試験）

**Files:** Create `tests/test_detection_quality.cpp`; Modify `tests/TestSignals.h/.cpp`

**Interfaces:**
- Produces（テスト用）：`std::vector<float> vowelContour(double sr, const std::vector<float>& f0PerMs, std::array<double,3> formants = {700,1220,2600});`（1 ms ごとの F0 の並びから合成母音を作る）

- [ ] Step 1：テストを書く
  - `detect_contour_accuracy`：ビブラート（5 Hz、±50 セント）つきの 120〜300 Hz の合成母音、SNR 20 dB → Engine の検出（refine と平滑化の後）の誤差の中央値 < 5 セント、95% 点 < 20 セント。
  - `detect_low_quality`：同じ信号を 300〜3400 Hz の帯域に絞り、SNR 5 dB → 95% 点 < 40 セント、オクターブの誤りは 0。
  - `refine_low_voice`（Review Focus 3）：95 Hz の合成母音で有声判定が途切れない（有声の割合 > 95%）。
- [ ] Step 2：実行し、通らなければ Task 2・3 の数値を調整する（調整した値は ledger に Ruling として書く）。
- [ ] Step 3：コミット（`test: objective detection quality tests`）。

### Task 5：レビューの指摘の修正

**Files:** Modify `core/src/OnnxDetector.cpp`, `core/include/skulpit/OnnxDetector.h`, `core/src/Engine.cpp`, `cli/MidiFile.cpp`, `cli/CliApp.cpp`, `tests/test_engine.cpp`, `tests/test_midifile.cpp`

- C1：ONNX の推論を別スレッドに移す。音声スレッドは 16 kHz の音を lock-free の単一生産者・単一消費者のリングに書き、推論スレッドが結果を lock-free で返す。結果が間に合わなければ前の値を保つ（検出の遅れの中に十分な余裕がある）。
- I3：推論の例外は推論スレッドで捕まえ、失敗したら YIN に切り替える。
- I4：`process` に渡されたチャンネル数が 0 なら何もしない。prepare より多ければ、余ったチャンネルは無音にする。
- I5：MidiFile の全ての読み込みに範囲の確かめを入れる。division が 0 なら空を返す。
- M2：入力に NaN・Inf があれば 0 に置き換える。
- I2：Engine の出力に、入力のピークを大きく超えないための安全な上限（ソフトリミッター、しきい値 −1 dBFS、先読みなし、聞こえない程度の短いリリース）を Params で切り替えられる形で入れる（既定は有効）。
- [ ] Step 1：失敗するテストを書く
  - `engine_worst_case_call_time`（Release）：48 kHz ステレオを 64 サンプルずつ 10 秒 → 1 回の呼び出しの最大時間が 64/48000 秒の 50% 未満。
  - `engine_output_level_bounded`：0 dBFS 近くまでリミットした合成母音 → 出力のピーク ≤ 0 dBFS。
  - `engine_zero_channels_safe`、`engine_more_channels_than_prepared`、`engine_nan_input_safe`。
  - `midi_truncated_safe`：途中で切れた MTrk、division 0 → クラッシュせず空か途中までを返す。
  - `engine_onnx_failure_falls_back`：推論が失敗する状態（わざと壊したモデルの読み込み）→ YIN で動き続ける。
- [ ] Step 2：失敗を確かめる。
- [ ] Step 3：実装する。
- [ ] Step 4：テストが通ることを確かめる。
- [ ] Step 5：コミット（`fix: review findings (worker-thread inference, safety, MIDI bounds)`）。

### Task 6：お試しの音と聞き比べ

**Files:** Modify `tools/render_trial.ps1`, `cli/CliApp.cpp`, `README.md`

- CLI の `--formant` を `none|signalsmith` に変える（`signalsmith` は Signalsmith のフォルマント補正）。自前の包絡（Envelope.h）での補正は今回は使わない。
- [ ] Step 1：`render_trial.ps1` を、test_A と test_B それぞれについて次の 4 つを書き出す形にする：上下 5 半音・上下 12 半音 × フォルマント none・signalsmith（`test-audio/out/<名前>_sine<振れ幅>_<formant>.wav`）。
- [ ] Step 2：全テストを通し、スクリプトを実行して 8 つのファイルを書き出す。長さが入力と同じことを確かめる。
- [ ] Step 3：コミットして push（`feat: trial renders for rework`）。
- [ ] Step 4：ユーザーに聞いてもらう。聞き比べの観点：和音のような二重の声が消えたか、ガラガラが減ったか、サ行や息が自然か、フォルマント none と signalsmith のどちらが良いか。
- [ ] Step 5：ユーザーが了承したら、ブランチ全体のレビューを一度行い、`main` にマージして push する。了承されなければ、感想をもとに次の手を相談する。
