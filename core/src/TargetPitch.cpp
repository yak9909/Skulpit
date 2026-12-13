#include "skulpit/TargetPitch.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace skulpit {

namespace {
constexpr double kVibratoGrowSec = 0.3;  // ビブラートが決めた深さになるまでの時間
} // namespace

float snapToScale(float midiNote, int root, uint16_t mask) {
  if ((mask & 0x0FFF) == 0) return midiNote;
  const int base = static_cast<int>(std::floor(midiNote));
  float best = midiNote;
  float bestDist = 1e9f;
  for (int n = base - 12; n <= base + 13; ++n) {
    const int pc = ((n - root) % 12 + 12) % 12;
    if (!(mask & (1u << pc))) continue;
    const float d = std::abs(static_cast<float>(n) - midiNote);
    if (d < bestDist - 1e-6f) { bestDist = d; best = static_cast<float>(n); }
  }
  return best;
}

void TargetPitch::prepare(double sr, int hop) {
  frameSec_ = hop / sr;
  reset();
}

void TargetPitch::reset() {
  time_ = 0.0;
  held_ = 0;
  bend_ = 0.f;
  voices_.fill({});
  voicedPrev_ = false;
}

void TargetPitch::setSine(float centerNote, float depthSemis, float periodSec) {
  sineCenter_ = centerNote;
  sineDepth_ = depthSemis;
  sinePeriod_ = std::max(0.01f, periodSec);
}

void TargetPitch::noteOn(int note) {
  noteOff(note);
  if (held_ == static_cast<int>(stack_.size())) {
    std::copy(stack_.begin() + 1, stack_.end(), stack_.begin());
    --held_;
  }
  stack_[held_++] = {note, nextId_++};
}

void TargetPitch::noteOff(int note) {
  int w = 0;
  for (int i = 0; i < held_; ++i)
    if (stack_[i].note != note) stack_[w++] = stack_[i];
  held_ = w;
}

float TargetPitch::next(float srcHz, const Params& p) {
  Params q = p;
  q.chords = false;
  std::array<float, kVoices> out;
  next(srcHz, q, out);
  return *std::max_element(out.begin(), out.end());
}

float TargetPitch::expression(const Voice& v, const Params& p) const {
  float off = 0.f;
  if (p.scoopSemis > 0.f && p.scoopMs > 0.f) {
    const float u = std::min(1.f, static_cast<float>(v.age) * 1000.f / p.scoopMs);
    off -= p.scoopSemis * (1.f - u * u * (3.f - 2.f * u));
  }
  const double t = v.age - p.vibratoDelayMs / 1000.0;
  if (p.vibratoSemis > 0.f && t > 0.0) {
    const double grow = std::min(1.0, t / kVibratoGrowSec);  // だんだん深くする
    off += static_cast<float>(p.vibratoSemis * grow * std::sin(2.0 * std::numbers::pi * p.vibratoHz * t));
  }
  return off;
}

void TargetPitch::next(float srcHz, const Params& p, std::array<float, kVoices>& out) {
  out.fill(0.f);
  const double t = time_;
  time_ += frameSec_;
  for (Voice& v : voices_) if (v.on && v.age >= 0.0) v.age += frameSec_;  // 子音で途切れている間も進める
  if (srcHz <= 0.f) { voicedPrev_ = false; return; }

  const float src = hzToMidi(srcHz);
  // src の中心（約 150 ms のなめらかさ）
  const float a = static_cast<float>(1.0 - std::exp(-frameSec_ / 0.15));
  center_ = voicedPrev_ ? center_ + a * (src - center_) : src;

  // 鳴らす音を決める。MIDI 以外では、note が -1 の 1 音だけ
  std::array<Held, kVoices> want;
  int count = 1;
  want[0] = {-1, 0};
  float base = 0.f;
  const bool midi = source_ == TargetSource::Midi && held_ > 0;
  if (midi) {
    count = p.chords ? std::min(held_, kVoices) : 1;  // 多すぎるときは、後から押したほうを残す
    for (int i = 0; i < count; ++i) want[static_cast<size_t>(i)] = stack_[static_cast<size_t>(held_ - count + i)];
  } else if (source_ == TargetSource::Fixed) {
    base = fixedNote_;
  } else if (source_ == TargetSource::Sine) {
    base = sineCenter_ + sineDepth_ * static_cast<float>(std::sin(2.0 * std::numbers::pi * t / sinePeriod_));
  } else if (source_ == TargetSource::Midi && p.noMidiMode == NoMidiMode::Bypass) {
    voicedPrev_ = false;
    return;
  } else {
    base = snapToScale(p.keepInflection > 0.f ? center_ : src, p.scaleRoot, p.scaleMask);
  }

  // 離された音の声を空け、新しい音を割り当てる。いま空いた声を優先して、高さをなめらかに受け継ぐ
  std::array<bool, kVoices> freed{}, fresh{};
  for (size_t v = 0; v < voices_.size(); ++v)
    if (voices_[v].on && std::none_of(want.begin(), want.begin() + count, [&](const Held& h) { return h.note == voices_[v].note; })) {
      voices_[v].on = false;
      freed[v] = true;
    }
  for (int i = 0; i < count; ++i) {
    const Held& h = want[static_cast<size_t>(i)];
    const auto same = std::find_if(voices_.begin(), voices_.end(), [&](const Voice& v) { return v.on && v.note == h.note; });
    if (same != voices_.end()) {
      if (same->id != h.id) { same->id = h.id; same->age = -1.0; }  // 同じ高さの弾き直し
      continue;
    }
    size_t at = voices_.size();
    for (size_t v = voices_.size(); v-- > 0;) if (!voices_[v].on && (at == voices_.size() || freed[v] >= freed[at])) at = v;
    if (at == voices_.size()) continue;
    fresh[at] = !freed[at];
    voices_[at].on = true;
    voices_[at].note = h.note;
    voices_[at].id = h.id;
    // レガート：重なって移ったノートは、しゃくりとビブラートを続ける
    if (!(p.legato && !p.chords && freed[at])) voices_[at].age = -1.0;
  }

  const float r = p.retuneMs > 0.f ? static_cast<float>(1.0 - std::exp(-frameSec_ / (p.retuneMs / 1000.0))) : 1.f;
  for (size_t v = 0; v < voices_.size(); ++v) {
    Voice& o = voices_[v];
    if (!o.on) continue;
    float to = o.note < 0 ? base : static_cast<float>(o.note) + bend_ * p.pitchBendRangeSemis;
    to += 12.f * static_cast<float>(p.octaveShift);
    if (!voicedPrev_ || fresh[v] || p.retuneMs <= 0.f) o.current = to;
    else o.current += r * (to - o.current);
    // MIDI でないときは、声が始まるたびに新しいノートとみなす
    if (o.age < 0.0 || (o.note < 0 && !voicedPrev_)) o.age = 0.0;
    out[v] = midiToHz(o.current + p.keepInflection * (src - center_) + expression(o, p));
  }
  voicedPrev_ = true;
}

} // namespace skulpit
