#pragma once
#include <array>
#include <atomic>
#include <cstdint>

#include "skulpit/Types.h"

namespace skulpit {

// 画面に出すための、1 hop ぶんの解析結果
struct HistoryPoint {
  float srcHz = 0.f, targetHz = 0.f;  // 元の高さと目標。0 は無し
  bool voiced = false, lowOnly = false;  // 動かしているか、低域だけを動かしているか
  std::array<float, kVoices - 1> more{};  // 和音の、ほかの声の目標。0 は無し
};

// 音声スレッド（push）から画面のスレッド（pop）への待ち行列。ロックも確保もしない。
// いっぱいのときは新しいものを捨てる（画面を閉じている間など）
class HistoryFifo {
public:
  static constexpr int kSize = 4096;
  void push(const HistoryPoint& p) {
    const int64_t w = write_.load(std::memory_order_relaxed);
    if (w - read_.load(std::memory_order_acquire) >= kSize) return;
    ring_[static_cast<size_t>(w % kSize)] = p;
    write_.store(w + 1, std::memory_order_release);
  }
  int pop(HistoryPoint* out, int max) {
    const int64_t r = read_.load(std::memory_order_relaxed);
    const int64_t left = write_.load(std::memory_order_acquire) - r;
    const int n = static_cast<int>(left < max ? left : max);
    for (int i = 0; i < n; ++i) out[i] = ring_[static_cast<size_t>((r + i) % kSize)];
    read_.store(r + n, std::memory_order_release);
    return n;
  }

private:
  std::array<HistoryPoint, kSize> ring_{};
  std::atomic<int64_t> write_{0}, read_{0};
};

} // namespace skulpit
