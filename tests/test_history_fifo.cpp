#include <catch2/catch_test_macros.hpp>
#include <memory>
#include <thread>
#include <vector>

#include "TestSignals.h"
#include "skulpit/Engine.h"
#include "skulpit/HistoryFifo.h"

using namespace skulpit;

TEST_CASE("history_fifo_order") {
  auto f = std::make_unique<HistoryFifo>();
  constexpr int kCount = 100000;
  std::atomic<bool> done{false};
  std::thread writer([&] {
    for (int i = 1; i <= kCount; ++i) f->push({static_cast<float>(i), static_cast<float>(-i), true, false});
    done = true;
  });
  float last = 0.f;
  bool ok = true;
  int got = 0;
  HistoryPoint buf[64];
  for (;;) {
    const bool end = done;
    const int n = f->pop(buf, 64);
    for (int i = 0; i < n; ++i) { ok = ok && buf[i].srcHz > last && buf[i].targetHz == -buf[i].srcHz; last = buf[i].srcHz; }
    got += n;
    if (end && n == 0) break;
  }
  writer.join();
  CHECK(ok);
  CHECK(got > 0);
}

TEST_CASE("history_fifo_full_drops_new") {
  auto f = std::make_unique<HistoryFifo>();
  for (int i = 0; i < 5000; ++i) f->push({static_cast<float>(i)});
  std::vector<HistoryPoint> out(6000);
  REQUIRE(f->pop(out.data(), 6000) == HistoryFifo::kSize);
  CHECK(out[0].srcHz == 0.f);
  CHECK(out[4095].srcHz == 4095.f);
  f->push({7.f});
  CHECK(f->pop(out.data(), 10) == 1);
  CHECK(out[0].srcHz == 7.f);
}

TEST_CASE("engine_history_matches_output_time") {
  // 画面の線は、いま出ている音と同じ時刻のもの。入力の 1.5 秒で目標を変えると、出力の 1.5 秒＋遅れの所で線が変わる
  Engine e;
  e.prepare(48000, 512, 1, SKULPIT_MODEL_PATH);
  Params p;
  p.retuneMs = 0;
  p.noMidiMode = NoMidiMode::Bypass;
  e.setParams(p);
  e.target().setSource(TargetSource::Midi);
  auto x = testsig::vowel(48000, 150, 3.0);
  x.resize(x.size() + static_cast<size_t>(e.latencySamples()), 0.f);
  std::vector<HistoryPoint> h;
  HistoryPoint buf[256];
  e.addEvent(72000, {NoteEvent::Type::On, 60});
  for (size_t i = 0; i + 512 <= x.size(); i += 512) {
    float* ch[1] = {x.data() + i};
    e.process(ch, 1, 512);
    const int n = e.history().pop(buf, 256);
    h.insert(h.end(), buf, buf + n);
  }
  REQUIRE(h.size() == x.size() / 512 * 4);
  size_t first = 0;
  while (first < h.size() && !h[first].voiced) ++first;
  const double expected = (72000.0 + e.latencySamples()) / kHop;
  INFO("changed at hop " << first << " expected " << expected);
  REQUIRE(first + 100 < h.size());
  CHECK(std::abs(static_cast<double>(first) - expected) <= 4);  // 出力までの 1 hop と、低域を分けるフィルタの分だけ早い（約 7 ms）
  CHECK(std::abs(h[first - 50].srcHz - 150.f) < 2.f);
  CHECK(h[first - 50].targetHz == 0.f);
  CHECK(std::abs(h[first + 100].targetHz - 261.63f) < 1.f);
}
