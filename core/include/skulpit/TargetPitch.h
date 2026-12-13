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
  // 1 フレーム進め、声ごとの目標 F0 を out に入れる。鳴らさない声は 0。srcHz = 0 か Bypass なら全部 0（動かさない）。
  // ノートは、離すまで同じ声に割り当てる。同じフレームで離した音と押した音は、同じ声で受け継ぐ
  void next(float srcHz, const Params& p, std::array<float, kVoices>& out);
  float next(float srcHz, const Params& p);  // 最後の音だけを使う

private:
  double frameSec_ = kHop / 48000.0;
  TargetSource source_ = TargetSource::Scale;
  float fixedNote_ = 60.f;
  float sineCenter_ = 60.f, sineDepth_ = 0.f, sinePeriod_ = 4.f;
  double time_ = 0.0;
  struct Held { int note = 0; int id = 0; };  // id：押すたびに変わる番号（同じ高さの弾き直しを見分ける）
  std::array<Held, 2 * kVoices> stack_{};  // 押されているノート（押した順）
  int nextId_ = 1;
  int held_ = 0;
  float bend_ = 0.f;
  float center_ = 0.f;   // src の半音のなめらかな値
  struct Voice { bool on = false; int note = -1, id = 0; float current = 0.f; double age = -1.0; };  // current：一次遅れで動く基準の音。note -1 は MIDI 以外。
  // age：ノートの中で声が始まってからの秒数（負ならまだ始まっていない）
  float expression(const Voice& v, const Params& p) const;  // ビブラートとしゃくりで動く量（半音）
  std::array<Voice, kVoices> voices_{};
  bool voicedPrev_ = false;
};

} // namespace skulpit
