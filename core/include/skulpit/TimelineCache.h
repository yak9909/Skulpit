#pragma once
#include <array>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include "skulpit/Types.h"

namespace skulpit {

// 曲の位置ごとに元の音と MIDI を録音し、高品質の仕上がりを裏で作って、遅れなしで取り出す。
// 届いた音が録音と違う所は「変更あり」にするだけで、上書きは録音のときにしかしない。
//
// 「音声」の関数は音声スレッドだけが呼ぶ。prepare・clear は、音声を止めてから呼ぶ。
class TimelineCache {
public:
  static constexpr int kSeg = 128, kSegs = 64, kPage = kSeg * kSegs;  // 1 ページは約 0.17 秒
  static constexpr int kSpread = 5;  // 変更の影響が及ぶとみなす、前後のページ数（約 0.9 秒）
  static constexpr int kJoin = kSeg * 4;  // つなぎ目をぼかす長さ（約 11 ms）
  enum class State : uint8_t { Empty, Waiting, Ready, Changed };  // 未録音、作っている途中、使える、変更あり

  TimelineCache();
  ~TimelineCache();

  // サンプルレートかチャンネル数が変わったら、中身を消す
  void prepare(double sr, int channels, const std::filesystem::path& model);
  void setActive(bool on);  // 裏の処理を動かすか
  bool active() const { return thread_.joinable(); }
  void clear();

  // 音声：いまの設定。変わったら、裏で作り直す
  void setParams(const Params& p);
  // 音声：次の process に含まれる MIDI（offset は先頭から）。時刻の順に呼ぶ
  void event(int offset, const NoteEvent& e);
  // 音声：n 個の入力を、曲の位置 position の音として受け取る。録音と比べ、record なら書き込む。
  // 戻り値は、録音に合わせて補正した位置（止まっているときは -1）
  int64_t process(const float* const* in, int n, bool playing, int64_t position, bool record);
  // 音声：仕上がりを取り出す。ok[i] は、その標本が使えるか。使えない所も、古い音があれば入れる（つなぎ目をぼかすため）
  void read(float* const* out, int64_t position, int n, bool* ok) const;

  // 画面
  State state(int64_t page) const;
  int64_t firstPage() const { return first_; }
  int64_t lastPage() const { return last_; }  // 録音が無ければ -1
  int64_t playhead() const { return playhead_; }
  bool full() const { return full_; }
  double sampleRate() const { return sr_; }
  bool idle() const;  // 作るものが残っていない（試験用）

private:
  struct Event { uint8_t at = 0, type = 0, note = 0; int16_t bend = 0; };
  struct Midi {
    std::array<uint64_t, 2> held{};  // 区切りの終わりで押されているノート
    int16_t bend = 0;
    uint8_t count = 0;
    std::array<Event, 16> list{};
  };
  struct Segment {
    uint8_t from = 0, to = 0;  // 録音のある範囲
    bool changed = false;
    Midi midi;
  };
  struct Page {
    std::array<std::array<float, kPage>, 2> in{};
    std::array<Segment, kSegs> segs{};
    std::atomic<uint32_t> revision{0};  // 録音が変わるたびに増える
    std::atomic<int> changed{0};        // 変更ありの区切りの数
    // 仕上がり。key が今の状態と合うときだけ使える
    std::atomic<uint64_t> key{0};
    std::atomic<bool> made{false};
    uint32_t job = 0;
    bool hasLead = false, hasTail = false;
    std::array<std::array<float, kPage>, 2> out{};
    // 別々に作ったページとのつなぎ目用：このページの直前の音と、直後の音
    std::array<std::array<float, kJoin>, 2> lead{}, tail{};
  };

  Page* page(int64_t index) const;
  Page* take(int64_t index);  // 無ければ、用意してあるページを置く
  uint64_t keyOf(int64_t index) const;
  bool changedNear(int64_t index) const;
  bool usable(int64_t index, const Page* p) const;
  bool same(const float* const* in, int at, int len, const Page& p, int offset) const;
  bool loudEnough(const float* const* in, int at, int len) const;
  int findShift(const float* const* in, int at, int len, int64_t position) const;
  void note(const NoteEvent& e, bool settling);
  void write(const float* const* in, int at, int len, int64_t position);
  void mark(Page& p, Segment& s, bool changed);

  void work();
  bool nextJob(int64_t& from, int& count) const;
  bool render(int64_t from, int count);

  double sr_ = 0;
  int channels_ = 0;
  std::filesystem::path model_;
  std::vector<std::atomic<Page*>> table_;
  // 裏のスレッドが用意し、音声スレッドが使う空のページ
  static constexpr int kSpare = 16;
  std::array<std::atomic<Page*>, kSpare> spare_{};
  std::atomic<int64_t> first_{0}, last_{-1}, playhead_{-1}, writing_{-1};
  std::atomic<int64_t> wroteAt_{0};  // 最後に書いた時刻（ミリ秒）
  std::atomic<bool> full_{false};
  std::atomic<int> pages_{0};

  // 音声スレッドの状態
  struct Pending { int offset = 0; NoteEvent event; };
  std::array<Pending, 512> pending_{};
  int pendingCount_ = 0;
  Midi now_;                           // いま押されているノートと、いまの区切りで起きた出来事
  std::array<uint64_t, 2> assumed_{};  // 途中から再生したので、録音のとおり押されているとみなしているノート
  bool assumedBend_ = false;
  bool running_ = false, shiftKnown_ = false, fresh_ = false;
  int64_t expected_ = 0, settle_ = 0, shift_ = 0;
  int midiWrong_ = 0;
  bool segmentWhole_ = false, segmentBad_ = false, segmentWritten_ = false;

  // 設定の受け渡し
  std::mutex paramsLock_;
  Params params_;
  std::atomic<uint32_t> paramsRevision_{1};
  std::atomic<int64_t> paramsAt_{0};

  // 裏のスレッド
  std::thread thread_;
  std::mutex wakeLock_;
  std::condition_variable wake_;
  std::atomic<bool> quit_{false}, busy_{false};
  uint32_t jobs_ = 0;
  struct Renderer;
  std::unique_ptr<Renderer> renderer_;
};

} // namespace skulpit
