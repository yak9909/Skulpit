#pragma once
#include <array>

#include "skulpit/Types.h"

namespace skulpit {

// いちばん近い、mask に含まれる音。同じ距離なら下。
float snapToScale(float midiNote, int root, uint16_t mask);

// 目標 F0 を 1 フレームずつ作る。
class TargetPitch {
public:
  void prepare(double sr, int hop);
  void reset();
  void setSource(TargetSource s) { source_ = s; }
  TargetSource source() const { return source_; }
  void setFixedNote(float midiNote) { fixedNote_ = midiNote; }
  void setSine(float centerNote, float depthSemis, float periodSec);
  void noteOn(int note);
  void noteOff(int note);
  void allNotesOff() { held_ = 0; }
  void pitchBend(float normalized) { bend_ = normalized; }  // -1..1
  // 1 フレーム進め、目標 F0 を返す。srcHz = 0 か Bypass なら 0（動かさない）。
  float next(float srcHz, const Params& p);

private:
  double frameSec_ = kHop / 48000.0;
  TargetSource source_ = TargetSource::Scale;
  float fixedNote_ = 60.f;
  float sineCenter_ = 60.f, sineDepth_ = 0.f, sinePeriod_ = 4.f;
  double time_ = 0.0;
  std::array<int, 16> stack_{};  // 押されているノート（押した順）
  int held_ = 0;
  float bend_ = 0.f;
  float center_ = 0.f;   // src の半音のなめらかな値
  float current_ = 0.f;  // 一次遅れで動く基準の音
  bool voicedPrev_ = false;
};

} // namespace skulpit
