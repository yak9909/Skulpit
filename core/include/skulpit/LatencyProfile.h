#pragma once

namespace skulpit {

// 遅れと品質の釣り合い。Engine::prepare の前に選ぶ（処理の途中では変えられない）
enum class LatencyMode { Quality, Low, Live };

// 先読みの長さの一覧。長いほど高さの読み間違いや声の取りこぼしが減り、遅れが増える
struct LatencyProfile {
  // 検出（AI）。1 フレームは 16 ms
  bool model = true;         // false なら AI を使わず、YIN だけで検出する
  int batch = 8;             // 1 回の推論で確定させるフレーム数。小さいほど遅れが減り、計算が増える
  int left = 11;             // モデルに見せる、前のフレーム数。小さいほど計算が減る
  int right = 10;            // モデルに見せる、確定させるフレームより先のフレーム数
  int look = 8;              // 高さの道筋を決める前に見る、先のフレーム数
  bool widen = true;         // 声の端を 1 フレーム広げる（さらに 1 フレーム待つ）
  double slackSec = 0.040;   // 推論が終わるのを待てる時間
  double yinLookSec = 0.060; // YIN を使うときの先読み
  double liveSec = 0.0;      // 0 より大きければ、その場の検出（LiveTracker）を使い、音をこれだけ遅らせる。AI は後から正す役
  // ならし（1 hop = 128 サンプル）
  int smootherLook = 28;     // 先読み
  int maxGap = 24;           // これ未満の途切れは声として補う
  int minVoiced = 4;         // これ未満の声は無視する
  // シフト
  bool stretch = true;       // Stretch 方式も使えるようにする（遅れが約 0.33 秒になる）
  bool world = true;         // World 方式も使えるようにする（遅れが約 0.1 秒以上になる）
  double shiftSec = 0.0;     // PSOLA の遅れ。ほかの方式がもっと要るなら、そちらに合わせる
  double anchorSec = 0.10;   // PSOLA で、声の頭の基準を決めるまでに待つ長さ
};

LatencyProfile profileFor(LatencyMode mode);

} // namespace skulpit
