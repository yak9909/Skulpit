#include "skulpit/LatencyProfile.h"

namespace skulpit {

// 値は test_A・test_B で測って決めた。高品質との差が小さい範囲で、先読みを削ってある
LatencyProfile profileFor(LatencyMode mode) {
  LatencyProfile p;
  if (mode == LatencyMode::Quality) return p;
  p.stretch = false;  // Stretch だけで約 0.33 秒の遅れが要る
  p.maxGap = 0;
  if (mode == LatencyMode::Low) {
    p.left = 7;
    p.batch = 2;
    p.right = 4;
    p.look = 3;
    p.smootherLook = 3;
    p.minVoiced = 2;
    p.shiftSec = 0.06;
    p.anchorSec = 0.02;
  } else {
    p.liveSec = 0.008;
    p.left = 4;
    p.batch = 1;
    p.right = 1;
    p.look = 0;
    p.widen = false;
    p.slackSec = 0.015;
    p.smootherLook = 0;
    p.minVoiced = 1;
    p.world = false;
    p.shiftSec = 0.025;
    p.anchorSec = 0.005;
  }
  return p;
}

} // namespace skulpit
