#pragma once
#include <array>
#include <cstdint>
#include <vector>

#include "skulpit/Types.h"

namespace skulpit {

// 音の高さの移動（時間の波形のまま行う方式）。
// 声の波を 1 周期ごとに切り出し、目標の周期の間隔で並べ直して重ねる（PSOLA：Moulines & Charpentier 1990、
// 切り出した波の伸び縮みで声の質感も動かす型：Lent 1989）。
// 1 周期の波の形を保つので声の質感が残り、短い遅れで済む。声でない区間では無音を返す。
class PsolaShifter {
public:
  static constexpr float kMinHz = 60.f, kMaxHz = 1000.f;
  // 和音の声どうしで、周期の位置を探した結果を共有する（同じ音・同じ時刻なら結果も同じ）。
  // 共有する声は、一緒に reset し、同じ回数だけ process を呼ぶこと。reset のときに clear する
  struct Memo {
    struct Entry { int64_t hop = -1; double from = 0, step = 0, result = 0; };
    std::array<Entry, 64> entries{};
    size_t next = 0;
    void clear() { entries.fill({}); next = 0; }
  };
  void setMemo(Memo* m) { memo_ = m; }

  // latency：出力の遅れ（サンプル）。minLatency(sr) 以上なら、どんな声でも先の音が足りる。
  // それより短いと、低い声や声の頭では、少し前の周期の音を使い回す。
  // anchorSec：声の頭で、波の基準の位置を決めるまでに待つ長さ
  void prepare(double sr, int numChannels, int latency, double anchorSec = 0.10);
  void reset();
  // ちょうど kHop サンプル。control は in の時刻のもの
  void process(const float* const* in, float* const* out, const ShiftControl& control);
  int latencySamples() const { return latency_; }
  static int minLatency(double sr);

private:
  struct Hop { float f0 = 0.f, ratio = 1.f, stretch = 1.f; bool voiced = false; };
  struct Segment { int64_t first = 0, last = -1; };  // 声の区間（hop の番号）。last < 0 は続いている途中
  struct Mark { double t = 0.0; int64_t segment = -1; };
  static constexpr int kHops = 1024, kMarks = 4096, kSegments = 256;

  Hop& hop(int64_t h) { return hops_[static_cast<size_t>(h & (kHops - 1))]; }
  Mark& mark(int64_t m) { return marks_[static_cast<size_t>(m & (kMarks - 1))]; }
  Segment& segment(int64_t s) { return segments_[static_cast<size_t>(s & (kSegments - 1))]; }
  const Hop& inside(int64_t seg, double t);      // 区間からはみ出した時刻は端の値を使う
  double period(int64_t seg, double t);          // 元の声の 1 周期（サンプル）
  double follow(double from, double step);       // 隣の周期の、最もよく重なる位置
  void trackMarks();
  bool startSegment();
  void synthesize();
  void addGrain(double at, double source, double radius, double stretch, float gain);

  Memo* memo_ = nullptr;
  double sr_ = 48000, anchorSec_ = 0.10;
  int channels_ = 1, latency_ = 0, guard_ = 0;
  size_t mask_ = 0;
  std::vector<std::vector<float>> in_, out_;
  std::vector<float> low_, backward_;
  std::vector<double> backMarks_;
  std::array<float, 10> filter_{};  // 帯域を絞るフィルタの係数と状態
  std::vector<Hop> hops_;
  std::vector<Mark> marks_;
  std::vector<Segment> segments_;
  int64_t hopCount_ = 0, segmentCount_ = 0, trackSeg_ = 0, markCount_ = 0, synthSeg_ = 0, synthMark_ = 0;
  bool tracking_ = false, placing_ = false;
  bool tight_ = false;  // 遅れが minLatency より短い
  double last_ = 0.0, next_ = 0.0;
};

} // namespace skulpit
