# Skulpit 計画2：VST3 プラグイン

> **For agentic workers:** REQUIRED SUB-SKILL: Use superpowers:subagent-driven-development (recommended) or superpowers:executing-plans to implement this plan task-by-task. Steps use checkbox (`- [ ]`) syntax for tracking.

**Goal:** できあがったコア（`Engine`）を JUCE で包み、REAPER と FL Studio で使える VST3 プラグイン「Skulpit」にする。

**Architecture:** `plugin/` に JUCE の層を置き、`core/` は JUCE に依存しないまま保つ。プラグイン固有の処理（パラメータ、MIDI、バイパス、状態の保存、画面）は `plugin/` に、音の時刻と結びつく処理（MIDI の遅れ合わせ、声の判定の強さ、音量）は `core/` に入れ、CLI とプラグインで同じ結果になるようにする。

**Tech Stack:** C++20、CMake、VS2022、JUCE 9.0.7（AGPLv3）、ONNX Runtime 1.32.0、Catch2、pluginval 1.0.4（検査ツール）。

**Spec:** `docs/superpowers/specs/2026-12-12-skulpit-realtime-design.md`

## Global Constraints

- 製品名は **Skulpit**、会社名は `yak9909`。プロジェクト全体は AGPLv3。依存を足すときは `THIRD_PARTY.md` に書く。
- 形式は VST3、Windows x64 だけ。GUI に JUCE の WebView は使わない（`JUCE_WEB_BROWSER=0`、`JUCE_USE_CURL=0`）。
- 音声スレッドでは、メモリの確保、ロック、ファイル入出力、ほかのスレッドを待つことをしない（書き出し中の検出待ちだけは例外）。
- CPU のみ。同時に 4 本挿して音が途切れないこと。44.1／48／96 kHz。
- 3 つのシフト方式（PSOLA＝既定、Stretch、World）を全部選べるようにする。質感の追従の既定は 0。
- `test-audio/`、他社製品の解析データは git に入れない。
- 画面の文字は日本語。専門用語を避ける。
- ブランチは `feat/plugin`。テストは `.superpowers/sdd/2026-12-12-skulpit-quality-rework/bt.sh`（終了コードで判断する）。
- パラメータの初期値のままなら、CLI の出力は計画1b の完了時（40f11e7）と同じであること。Task 3 の推論のまとめ方の変更による差だけを例外とする。

## 設計書からの変更（この計画での判断）

1. **JUCE は 8 でなく 9.0.7**：現在の版。ライセンスは同じ AGPLv3。
2. **再生位置が飛んでも、再生中は内部の状態を消さない**：設計書 6.7 は「飛んだら消す」としたが、Skulpit の遅れは約 0.9 秒ある。ループのたびに消すと、ループの終わりの約 0.9 秒が毎回無音になる。消すのは、DAW が `reset()` を呼んだときと、停止から再生に変わったときだけにする。
3. **「フォルマントの保ち方」の 4 つの方式は作らない**：その後の聞き比べで、シフト方式 3 つと質感の追従 0〜100% を選べる形に変わった。質感のずらし（半音）は入れる。
4. **「周期になじませる量」は作らない**：雑音を震わせる処理は、聞き比べで外すと決まった。

## Review Focus

1. **ループ再生**：ループの継ぎ目で音が欠けない → Task 5 `plugin_loop_keeps_tail`。
2. **ほかのプラグインや Windows が持つ別の版の `onnxruntime.dll`**：こちらの版を確実に使い、読めなければ予備の検出で動く → Task 2 `onnx_uses_own_runtime`、`onnx_missing_runtime_falls_back`。
3. **MIDI ノートが素材の頭と同時に始まる**：検出の遅れに関係なく、ノートの位置どおりに高さが変わる → Task 4 `engine_note_timing`。
4. **再生中のつまみ操作と方式の切り替え**：プチッという音が出ない → Task 6 `engine_gain_change_no_click`、既存の方式切り替えの試験。
5. **古い、または壊れた保存データ**：落ちずに初期値で開く → Task 5 `plugin_bad_state_safe`。

## ファイルの構成

| ファイル | 役割 |
|---|---|
| `plugin/CMakeLists.txt` | JUCE の取得とプラグインのビルド、DLL の同梱 |
| `plugin/Parameters.h/.cpp` | パラメータの一覧と、`skulpit::Params` への変換 |
| `plugin/PluginProcessor.h/.cpp` | DAW とのやり取り、MIDI、バイパス、状態の保存 |
| `plugin/PluginEditor.h/.cpp` | つまみの並んだ画面 |
| `plugin/PitchGraph.h/.cpp` | 高さの流れるグラフ |
| `core/include/skulpit/HistoryFifo.h` | 音声スレッドから画面へ、解析結果を渡す待ち行列 |
| `core/include/skulpit/OnnxRuntime.h`、`core/src/OnnxRuntime.cpp` | 自分の `onnxruntime.dll` を場所を指定して読む |
| `tests/plugin/*.cpp` | プラグイン層の試験（別の実行ファイル `skulpit-plugin-tests`） |

---

### Task 1：DAW で動く最小の形と、FL Studio での MIDI の確認

**Files:** Create `plugin/CMakeLists.txt`, `plugin/PluginProcessor.h/.cpp`; Modify `CMakeLists.txt`, `THIRD_PARTY.md`

**Interfaces:**
- Produces: CMake のターゲット `Skulpit`（VST3 は `Skulpit_VST3`）、`class SkulpitProcessor : public juce::AudioProcessor`。

- [ ] Step 1：`juce_add_plugin(Skulpit ...)` を書く。値は `COMPANY_NAME yak9909`、`PLUGIN_MANUFACTURER_CODE Yak9`、`PLUGIN_CODE Sklp`、`FORMATS VST3`、`IS_SYNTH FALSE`、`NEEDS_MIDI_INPUT TRUE`、`NEEDS_MIDI_OUTPUT FALSE`、`IS_MIDI_EFFECT FALSE`、`VST3_CATEGORIES Fx "Pitch Shift"`、`COPY_PLUGIN_AFTER_BUILD FALSE`。コードの 2 つの識別子と製品名は、公開後に変えると DAW のプロジェクトが開けなくなるので、以後変えない。
- [ ] Step 2：試作の `SkulpitProcessor` を書く。音は素通しし、ノートが押されている間だけ音量を 1/4 に下げ、画面に「受け取ったノートの数」と「最後のノート番号」を出す。入出力は mono→mono と stereo→stereo だけを認める（`isBusesLayoutSupported`）。
- [ ] Step 3：`cmake --build build --config Release --target Skulpit_VST3` が通り、`pluginval --strictness-level 5 --validate <vst3>` が `SUCCESS` で終わることを確かめる。
- [ ] Step 4：ユーザーに、FL Studio 2026 と REAPER 7 で試してもらう。FL Studio では、ミキサーに Skulpit を挿し、歯車の画面で MIDI の入力ポートを 1 にし、チャンネルラックに MIDI Out を足して同じポート 1 にし、ピアノロールで鳴らす。手順は画面の名前を書いた番号つきの短い文で渡す。
- [ ] Step 5：結果で分ける。
  - 届いた：エフェクト形式で進める。手順を `README.md` に書く。
  - 届かない：ここで止め、ユーザーに「楽器の形にして、素材の音はサイドチェーンで受ける」案を相談する。Task 2〜4 と 6 はどちらの形でも使えるので、返事を待つ間に進めてよい。
- [ ] Step 6：コミット（`feat: minimal VST3 shell with MIDI input probe`）。

### Task 2：自分の ONNX Runtime とモデルを確実に使う

Windows 自身が `System32\onnxruntime.dll` を持ち、ほかのプラグインも同じ名前の DLL を読み込む。ふつうにリンクすると、別の版が使われて落ちることがある。

**Files:** Create `core/include/skulpit/OnnxRuntime.h`, `core/src/OnnxRuntime.cpp`; Modify `core/CMakeLists.txt`, `core/src/OnnxDetector.cpp`, `core/include/skulpit/OnnxDetector.h`, `core/include/skulpit/Engine.h`, `core/src/Engine.cpp`, `cli/CliApp.cpp`, `tests/test_onnx.cpp`, `tests/CMakeLists.txt`

**Interfaces:**
- Produces: `bool initOnnxRuntime(const std::filesystem::path& dll);`（最初の 1 回だけ読む。成功なら true。失敗後にもう一度呼べば読み直す）
- Produces: `std::filesystem::path moduleFolder();`（このコードが入っている exe か vst3 のあるフォルダ。`GetModuleHandleExW` の `FROM_ADDRESS` で求める）
- `Engine::prepare` の引数は変えない。既定では `moduleFolder() / "onnxruntime.dll"` を使う。

- 方式：`ORT_API_MANUAL_INIT` を定義し、`LoadLibraryExW(絶対パス, LOAD_WITH_ALTERED_SEARCH_PATH)` → `OrtGetApiBase` → `Ort::InitApi`。`onnxruntime.lib` はリンクしない。`Impl` の `Ort::MemoryInfo` は、初期化の前に作られないよう `std::optional` にして `load` で作る。
- [ ] Step 1：失敗するテストを書く
  - `onnx_uses_own_runtime`：先に `System32\onnxruntime.dll` を `LoadLibraryW` で読み込む（無ければ飛ばす）→ `OnnxDetector::load` が true になり、`GetModuleFileNameW` で見た使用中の DLL がテストの exe の隣のもの。
  - `onnx_missing_runtime_falls_back`：存在しないパスで `initOnnxRuntime` → false。落ちない。
  - `engine_prepare_reuses_model`：同じモデルで `Engine::prepare` を 2 回 → 2 回目の後も `usingModel()` が true で、`OnnxDetector::loadCount()`（読み込んだ回数）が 1。
- [ ] Step 2：失敗を確かめる。
- [ ] Step 3：実装する。`OnnxDetector::load` は、同じパスを読み込み済みなら何もせず true を返す。
- [ ] Step 4：全テストが通ることを確かめる。`dumpbin /dependents` で、CLI の exe が `onnxruntime.dll` に直接依存していないことも見る。
- [ ] Step 5：コミット（`feat: load our own ONNX Runtime by full path`）。

### Task 3：軽くする

測定（48 kHz、ステレオ、10 秒の母音、2026-12-13）：検出の推論 903 ms、測り直し 174 ms、シフトは PSOLA 105／Stretch 441／World 1038 ms、全体は PSOLA で 1132 ms。いまは 25 コマの窓で 4 コマずつしか進まないので、同じ計算を約 6 回くり返している。

**Files:** Modify `core/src/OnnxDetector.cpp`, `core/include/skulpit/OnnxDetector.h`, `core/src/Engine.cpp`, `tests/test_onnx.cpp`, `tests/test_engine.cpp`

**Interfaces:**
- Produces: `bool OnnxDetector::tryReset()`（推論スレッドが休んでいれば消して true。動いていれば何もせず false）。`OnnxDetector::reset()` は今のまま（待つ。`prepare` と書き出し用）。

- [ ] Step 1：失敗するテストを書く
  - `onnx_silence_skips_model`：無音 5 秒 → `OnnxDetector::runCount()`（推論した回数）が 2 以下で、その後の母音は検出できる。
  - `engine_reset_does_not_wait`：`setWaitForDetector(false)` で推論の最中に `reset()` を 200 回 → 1 回の最大が 1 ms 未満で、その後に母音を入れると目標の高さ（±2%）になる。
  - `engine_realtime_budget` の上限を、10 秒のステレオあたり PSOLA 0.9 秒、Stretch 1.2 秒、World 1.8 秒に下げる（方式ごとに分ける）。
- [ ] Step 2：失敗を確かめる。
- [ ] Step 3：実装する。
  - `kBatch` を 4 → 8（計算は約 4 割減る見込み。遅れは約 64 ms 増える）。
  - 窓の全体が −70 dBFS 未満なら、推論せずに「声でない」結果を `kBatch` 個入れる。`PitchPath` には、全部の段が等しい `logits` と確信度 0 を渡して時刻をそろえる。
  - `Engine::reset()` は、待たない設定のとき `tryReset()` を使う。false なら印を付け、`processHop` の頭でもう一度試す。成功するまでは検出の結果を「声でない」とし、検出器に音を渡さない。
- [ ] Step 4：全テストが通ることを確かめる。test_A・test_B を変更前後で書き出し、`--f0-csv` の高さが、声のあるコマの 99% 以上で ±5 セント以内に一致することを確かめる。外れたら `kBatch` を 4 に戻し、原因を調べる。
- [ ] Step 5：コミット（`perf: fewer model runs, skip silence, non-blocking reset`）。

### Task 4：MIDI を音の時刻に合わせる

目標の高さは、入力より `pitchLatencySamples()` だけ前の音について決まる。ノートをそのまま渡すと、約 0.5 秒早く効いてしまう。いまは CLI がブロック単位で合わせているので、コアに移してサンプル単位にする。

**Files:** Modify `core/include/skulpit/Engine.h`, `core/src/Engine.cpp`, `cli/CliApp.cpp`, `tests/test_engine.cpp`

**Interfaces:**
- Produces: `struct NoteEvent { enum class Type { On, Off, AllOff, Bend }; Type type; int note = 0; float value = 0.f; };`（`Types.h`。`value` はベンド −1..1）
- Produces: `void Engine::addEvent(int sampleOffset, const NoteEvent& e);`（次の `process` の先頭から数えた位置。`process` の前に、時刻の順に呼ぶ）

- 音のフレーム j に効くのは、時刻が `j * kHop + kHop / 2` 以下のイベント。待ち行列は固定長 2048。あふれたら、いちばん古いものを先に適用する（ノートオフを失わないため）。`reset()` で待ち行列と押されているノートを消す。
- [ ] Step 1：失敗するテストを書く
  - `engine_note_timing`：150 Hz の母音 3 秒に、1.0 秒でノート 60 オン、2.0 秒でノート 64 オン、`noMidiMode = Bypass` → 遅れを除いた出力が、0.97 秒までは入力と同じ、1.05〜1.95 秒は 261.6 Hz ±2%、2.05 秒以降は 329.6 Hz ±2%。
  - `engine_note_timing_block_invariant`：同じイベントを、ブロック 32、512、4096 で渡す → 出力が完全に一致。
  - `engine_event_overflow_safe`：1 ブロックに 5000 イベント（最後は AllOff）→ 落ちず、確保せず、最後はノートなしになる。
- [ ] Step 2：失敗を確かめる。
- [ ] Step 3：実装し、CLI も `addEvent` を使う形に直す。
- [ ] Step 4：全テストが通ることを確かめる。
- [ ] Step 5：コミット（`feat: sample-accurate note events in the engine`）。

### Task 5：プロセッサの本体

**Files:** Create `plugin/Parameters.h/.cpp`, `tests/plugin/CMakeLists.txt`, `tests/plugin/test_processor.cpp`; Modify `plugin/PluginProcessor.h/.cpp`, `CMakeLists.txt`

**Interfaces:**
- Consumes: Task 4 の `Engine::addEvent`、`Engine::setWaitForDetector`、`Engine::latencySamples`。
- Produces: `juce::AudioProcessorValueTreeState::ParameterLayout createLayout();`、`skulpit::Params readParams(const juce::AudioProcessorValueTreeState&);`

パラメータ（ID は以後変えない。バージョン番号は 1）：

| ID | 画面の名前 | 範囲 | 初期値 |
|---|---|---|---|
| `shiftMode` | 動かし方 | 波を並べ直す（PSOLA）／周波数で動かす（Stretch）／声を作り直す（World） | PSOLA |
| `formantFollow` | 声の質感の追従 | 0〜100% | 0 |
| `formantShift` | 声の質感のずらし | −12〜+12 半音 | 0 |
| `voiceStrength` | 声として扱う強さ | 0〜100% | 50 |
| `keepInflection` | 抑揚を残す量 | 0〜100% | 0 |
| `retune` | 移る速さ | 0〜500 ms | 20 |
| `octave` | オクターブ移動 | −2〜+2 | 0 |
| `noMidi` | ノートがないとき | 音階に合わせる／そのまま通す | 音階に合わせる |
| `scaleRoot` | キー | C〜B | C |
| `scaleType` | 音階 | クロマチック 0x0FFF／メジャー 0x0AB5／マイナー 0x05AD／メジャーペンタ 0x0295／マイナーペンタ 0x04A9 | クロマチック |
| `bendRange` | ベンドの幅 | 0〜24 半音 | 2 |
| `voiceGain` | 声の音量 | −24〜+12 dB | 0 |
| `residualGain` | 声以外の音量 | −24〜+12 dB | 0 |
| `limiter` | 音割れ防止 | 入／切 | 入 |
| `bypass` | バイパス | 入／切（`getBypassParameter` で返す） | 切 |

- 目標の出どころは常に `TargetSource::Midi`。ノートがないときの動きは `noMidi` で決まる。
- `prepareToPlay`：`Engine::prepare` → `setLatencySamples`。モデルは `moduleFolder() / "swift_f0.onnx"`。VST3 のフォルダの `Contents/x86_64-win` に、DLL とモデルをビルドの最後に置く。
- `processBlock`：`juce::ScopedNoDenormals`。`setWaitForDetector(isNonRealtime())`。MIDI のノートオン・オフ、ピッチベンド、CC 120・123 を `addEvent` に渡す。`prepareToPlay` で告げられた長さより大きいブロックでも動くこと。
- バイパス：入力を遅れの分だけ遅らせた音と、10 ms で切り替える。バイパス中も Engine は動かし続ける。
- 状態を消すのは、`reset()` と、停止から再生に変わったブロックの頭（イベントを渡す前）だけ。消した直後は、直前に出した最後の値から 5 ms で 0 へ下げてつなぐ。
- [ ] Step 1：失敗するテストを書く（`juce::AudioPlayHead` は試験用の偽物を使う）
  - `plugin_matches_engine`：同じ音と MIDI を `processBlock` と `Engine` に直接入れる → 完全に一致。
  - `plugin_loop_keeps_tail`：再生中に位置が 4.0 秒から 0.0 秒へ飛ぶ → 出力は、位置が飛ばない場合と完全に一致。
  - `plugin_restart_clears_old_audio`：声を 2 秒再生 → 停止 → 無音を入れて再生 → 最初の 5 ms より後は無音。隣り合うサンプルの差が、直前の出力の最大値の 5% を超えない。
  - `plugin_bypass_is_delayed_input`：バイパスの切り替えから 10 ms 後の出力が、`getLatencySamples()` だけ遅れた入力と完全に一致。
  - `plugin_state_roundtrip`：全パラメータを初期値以外にして保存 → 新しいインスタンスで読む → 全部一致。
  - `plugin_bad_state_safe`：空、乱数 1 KB、知らない ID を含む XML を読ませる → 落ちず、すべて範囲内の値。
  - `plugin_no_allocation`：`processBlock`（MIDI とパラメータの変更を含む 2 秒）で確保が 0 回（既存の `AllocGuard`）。
  - `plugin_big_block_safe`：512 で準備して 8192 を渡す → 512 ずつの結果と一致。
- [ ] Step 2：失敗を確かめる。
- [ ] Step 3：実装する。
- [ ] Step 4：全テストが通り、`pluginval --strictness-level 8` が `SUCCESS` になることを確かめる。
- [ ] Step 5：コミット（`feat: plugin processor with parameters, MIDI, bypass and state`）。

### Task 6：「声として扱う強さ」と音量のつまみ

**Files:** Modify `core/include/skulpit/PitchPath.h`, `core/src/PitchPath.cpp`, `core/include/skulpit/OnnxDetector.h`, `core/src/OnnxDetector.cpp`, `core/src/Engine.cpp`, `core/include/skulpit/Types.h`, `cli/CliApp.cpp`, `README.md`, `tests/test_pitch_path.cpp`, `tests/test_engine.cpp`

**Interfaces:**
- Produces: `void PitchPath::setVoicing(float strength);`、`void OnnxDetector::setVoicing(float strength);`（0..1。推論スレッドへは atomic で渡す）

強さ s による境目（s = 0.5 で今と同じ値になること）：

| 場所 | 今の値 | 新しい値 |
|---|---|---|
| `PitchPath` の「声でない」得点（−55 dB 以上の音だけ） | `uv` | `uv − 8 × (s − 0.5)` |
| `Engine` の `kEdgeMismatch` | 0.4 | `min(0.8 × s, 0.6)` |
| `Engine` の `kHissMismatch` | 0.65 | `0.65 + 0.5 × (s − 0.5)` |

- 声以外の音量：混ぜる前の元の音に、なめらかに動く倍率を掛ける。倍率の目標は、無声のコマと「低域だけ動かす」コマでは `residualGainDb`、それ以外（ノートがなくてそのまま通す声を含む）は 1。10 ms で移る。上限（`ceil_`）は倍率を掛けた後の音で測る。
- 声の音量と声以外の音量の変化は、1 hop の中で直線でつなぐ。
- [ ] Step 1：失敗するテストを書く
  - `path_strength_monotonic`：確信度 0.1〜0.6 の並びで、s = 0、0.25、0.5、0.75、1 の声のコマ数が減らず、0 と 1 で差がある。
  - `engine_default_strength_unchanged`：s = 0.5 の出力が、`setVoicing` を呼ばない場合と完全に一致。
  - `engine_residual_gain`：母音→雑音→母音で、声以外 −12 dB → 雑音の中央の RMS が −12 dB ±0.5、母音の RMS は変わらない（±0.1 dB）。
  - `engine_bypassed_voice_ignores_residual_gain`：ノートなし・そのまま通す・声以外 −24 dB → 母音の中央は入力と同じ。
  - `engine_gain_change_no_click`：母音の途中で声の音量を 0 → −24 dB → 隣り合うサンプルの差の最大が、変更前の最大を超えない。
- [ ] Step 2：失敗を確かめる。
- [ ] Step 3：実装する。CLI に `--voice-strength`、`--voice-gain`、`--residual-gain` を足し、README に書く。
- [ ] Step 4：全テストが通ることを確かめる。test_B を強さ 0、50、100% で書き出し、50% が変更前と完全に一致することを確かめる。
- [ ] Step 5：コミット（`feat: voicing strength and dry gain`）。

### Task 7：画面

**Files:** Create `core/include/skulpit/HistoryFifo.h`, `plugin/PluginEditor.h/.cpp`, `plugin/PitchGraph.h/.cpp`, `tests/test_history_fifo.cpp`; Modify `core/include/skulpit/Engine.h`, `core/src/Engine.cpp`, `plugin/PluginProcessor.h/.cpp`

**Interfaces:**
- Produces: `struct HistoryPoint { float srcHz, targetHz; bool voiced, lowOnly; };`、`class HistoryFifo { public: void push(const HistoryPoint&); int pop(HistoryPoint* out, int max); };`（1 対 1、ロックなし、固定長 4096。いっぱいなら新しいものを捨てる）
- Produces: `HistoryFifo& Engine::history();`（1 hop に 1 点。いま出力している音の時刻のもの）

- 大きさは 720×480。上半分がグラフ、下半分が 4 つの枠：「高さ」（オクターブ、移る速さ、抑揚、ノートがないとき、キー、音階、ベンドの幅）、「動かし方」（方式、質感の追従、質感のずらし）、「声の判定」（強さ）、「音量」（声、声以外、音割れ防止）。
- グラフは横が直近 4 秒、縦が C2〜C6 で、半音ごとの薄い線と C の名前を出す。元の高さは灰色、目標は橙色、低域だけ動かすコマの目標は破線。声以外のコマは何も描かない。30 fps。
- モデルを読めず予備の検出で動いているときは、上に「検出モデルを読み込めないため、簡易検出で動いています」と出す。
- つまみの上にマウスを置くと、1 文の説明を出す。
- [ ] Step 1：失敗するテストを書く
  - `history_fifo_order`：2 つのスレッドで 10 万点を受け渡す → 取り出した並びの順が正しい。
  - `history_fifo_full_drops_new`：4096 点より多く入れる → 落ちず、先に入れた分が残る。
  - `engine_history_matches_output_time`：無音 1 秒 → 母音 → 履歴で声が始まる点の番号 × `kHop` が、出力で声が始まる位置の ±2 hop。
- [ ] Step 2：失敗を確かめる。
- [ ] Step 3：実装する。
- [ ] Step 4：全テストが通ることを確かめる。画面を PNG に書き出す試験（`createComponentSnapshot`。100% と 150%）を作り、文字の欠けや重なりがないかを目で見る。
- [ ] Step 5：コミット（`feat: editor with pitch graph`）。

### Task 8：DAW での確認と、ユーザーの試用

**Files:** Create `tools/package.ps1`; Modify `README.md`, `THIRD_PARTY.md`

- [ ] Step 1：`tools/package.ps1` を書く。`build/dist/Skulpit-<版>-win64.zip` に、`Skulpit.vst3`、`LICENSE`、`THIRD_PARTY.md`、ONNX Runtime のライセンス文、短い使い方（日本語）を入れる。
- [ ] Step 2：`pluginval --strictness-level 10` が `SUCCESS` になることを確かめる。
- [ ] Step 3：REAPER をコマンドラインで動かし（`-renderproject`）、試験用のプロジェクトを書き出す。確かめること：
  - 補正なし（ノートなし・そのまま通す）で、元の音と位置がずれない（完全に一致）。
  - MIDI ありで、CLI の `--target midi` の結果と一致する（RMS の差が −60 dB 以下）。
  - 4 本同時に挿し、バッファ 512 の実時間再生で途切れが出ない（REAPER の Performance Meter をユーザーに見てもらう）。
- [ ] Step 4：ユーザーに REAPER と FL Studio で試してもらう。見てほしい所：音の質、ループの継ぎ目、ノートと音のタイミング、「声として扱う強さ」の効き方、画面の使いやすさ。zip の置き場所（`C:\Program Files\Common Files\VST3`）も書く。
- [ ] Step 5：感想を反映する。ブランチ全体のレビューをして直し、ユーザーの了承後に `main` へマージして push する。zip の一般公開（GitHub Releases）は、別に確認してから行う。

### Task 9：反応の速さ（ユーザーの依頼、2026-12-13）

FL Studio で試したユーザーの感想「めっちゃ遅延がやばい」（操作への反応が遅い）を受けて追加。先読みの長さを `LatencyProfile` にまとめ、`Quality`（約 0.9 秒、以前と同じ音）、`Low`（約 0.31 秒）、`Live`（約 0.04 秒）から選ぶ。値は、test_A・test_B での高品質との差を測って決める。`Live` は、その場の短い窓での検出（`LiveTracker`）を、少し遅れて届く AI の答えで正す。切り替えは準備のやり直しになるので、オートメーションはできない。

### Task 10：和音とピッチベンド（ユーザーの依頼、2026-12-13）

原文：「あと和音とピッチベンド（±24の範囲、自由に決められる）に対応させてください」

- 同時に押されているノートを、最大 6 声まで全部鳴らす。「重なったノート」のつまみで「和音で鳴らす」（既定）と「最後の音だけ」を選べる。
- ノートは、離すまで同じ声（スロット）に割り当てる。同じ時刻に離したノートと押したノートは同じ声で受け継ぎ、「移る速さ」でつなぐ。
- 声の数が変わるときは 10 ms でなめらかに移し、全体の音量は 1/√(声の数) でそろえる。1 声のときの音は、これまでと完全に同じ。
- 2 声目からは、PSOLA と World はその方式で、Stretch のときは PSOLA で動かす（Stretch は声の数だけ重くなるため）。
- ピッチベンドは全部のノートに効く。幅は 0〜24 半音。大きく曲げても目標に届くよう、動かせる比率を 1/8〜8 倍に広げる。

### Task 11：ビブラート・しゃくり・サ行の音量（ユーザーの依頼、2026-12-13）

初期値はどれも 0（使わない）。ビブラートは、ノートの中で声が始まってから数え、子音で途切れても続ける。しゃくりは 1 ノートに 1 回。サ行の音量は、3 kHz より上が主な無声のコマにだけ掛ける。

### Task 12：タイムラインのキャッシュ（ユーザーの依頼、2026-12-13）

再生中に元の音と MIDI を曲の位置と一緒に録音し、裏で「高品質」の音を作っておく。「キャッシュを再生」に切り替えると、それを遅れなしで鳴らす。

- 届いた音と MIDI を録音と比べ、違う所は「変更あり」にする。**勝手に上書きしない**（ユーザーの意図：小さな変更に気づけなくなるのを防ぐ）。上書きするのは「録音する」のときだけ。
- 変更の影響は前後約 1 秒に及ぶものとして扱う。元の内容が戻れば、キャッシュも戻る。
- キャッシュが無い所の音は「リアルタイムの音」と「無音」から選ぶ。リアルタイムのときは、その遅れ（約 0.04 秒）にキャッシュの音もそろえる。無音のときは遅れ 0。
- つまみを変えたら、録音から裏で作り直す。つまみのオートメーションはキャッシュに反映しない（最後に落ち着いた値で作る）。
- プロジェクトには保存しない。1 トラック 15 分まで。
