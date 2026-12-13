#include "skulpit/TimelineCache.h"

#include <algorithm>
#include <chrono>
#include <cmath>

#include "skulpit/Engine.h"

namespace skulpit {

namespace {
constexpr double kMaxMinutes = 15.0;           // 録音できる長さの合計
constexpr double kMaxPositionMinutes = 240.0;  // 扱える曲の位置の上限
constexpr int kJobPages = 96;                  // 1 回に作る長さ（約 16 秒）
constexpr int kWarmPages = 12;                 // 作り始める前に聞かせる長さ（約 2 秒）
constexpr int kJitter = 32;                    // 位置の報告がこれだけ揺れても、続いているとみなす
constexpr int kMaxShift = 64;                  // 再生を始めたときの、録音とのずれを探す範囲
constexpr int64_t kSettleMs = 400;             // つまみや録音が落ち着いたとみなすまでの時間
constexpr float kBendScale = 8191.f;

int64_t nowMs() {
  return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}
using Mask = std::array<uint64_t, 2>;
bool has(const Mask& m, int n) { return (m[static_cast<size_t>(n >> 6)] >> (n & 63) & 1) != 0; }
void put(Mask& m, int n, bool on) {
  const uint64_t bit = uint64_t{1} << (n & 63);
  auto& w = m[static_cast<size_t>(n >> 6)];
  w = on ? w | bit : w & ~bit;
}
int16_t packBend(float v) { return static_cast<int16_t>(std::lround(std::clamp(v, -1.f, 1.f) * kBendScale)); }
} // namespace

struct TimelineCache::Renderer { Engine engine; };

TimelineCache::TimelineCache() = default;
TimelineCache::~TimelineCache() {
  setActive(false);
  clear();
}

TimelineCache::Page* TimelineCache::page(int64_t i) const {
  return i >= 0 && i < static_cast<int64_t>(table_.size()) ? table_[static_cast<size_t>(i)].load(std::memory_order_acquire) : nullptr;
}

void TimelineCache::prepare(double sr, int channels, const std::filesystem::path& model) {
  channels = std::clamp(channels, 1, 2);
  running_ = false;
  pendingCount_ = 0;
  if (sr == sr_ && channels == channels_ && model == model_) return;
  const bool on = active();
  setActive(false);
  clear();
  sr_ = sr;
  channels_ = channels;
  model_ = model;
  renderer_.reset();
  table_ = std::vector<std::atomic<Page*>>(static_cast<size_t>(kMaxPositionMinutes * 60 * sr / kPage) + 1);
  setActive(on);
}

void TimelineCache::setActive(bool on) {
  if (on == active()) return;
  if (on) {
    quit_ = false;
    thread_ = std::thread([this] { work(); });
  } else {
    quit_ = true;
    wake_.notify_one();
    thread_.join();
  }
}

void TimelineCache::clear() {
  const bool on = active();
  setActive(false);
  for (int64_t i = first_; i <= last_; ++i) delete table_[static_cast<size_t>(i)].exchange(nullptr);
  for (auto& s : spare_) delete s.exchange(nullptr);
  first_ = 0;
  last_ = -1;
  playhead_ = writing_ = -1;
  pages_ = 0;
  full_ = running_ = false;
  pendingCount_ = 0;
  setActive(on);
}

// ---- 音声スレッド ----

void TimelineCache::setParams(const Params& p) {
  const std::unique_lock lock(paramsLock_, std::try_to_lock);  // 待たない。取れなければ次の呼び出しで渡す
  if (!lock || p == params_) return;
  params_ = p;
  paramsAt_ = nowMs();
  ++paramsRevision_;
}

void TimelineCache::event(int offset, const NoteEvent& e) {
  if (pendingCount_ < static_cast<int>(pending_.size())) pending_[static_cast<size_t>(pendingCount_++)] = {offset, e};
}

// settling：再生を始めた直後。DAW が念のために送る「全部離す」で、途中から鳴っているノートを消さない
void TimelineCache::note(const NoteEvent& e, bool settling) {
  const int n = e.note & 127;
  switch (e.type) {
    case NoteEvent::Type::On:
      put(now_.held, n, true);
      put(assumed_, n, false);
      break;
    case NoteEvent::Type::Off:
      if (settling && has(assumed_, n)) break;
      put(now_.held, n, false);
      put(assumed_, n, false);
      break;
    case NoteEvent::Type::AllOff:
      if (settling) {
        now_.held = assumed_;
        break;
      }
      now_.held = assumed_ = {};
      break;
    case NoteEvent::Type::Bend:
      now_.bend = packBend(e.value);
      assumedBend_ = false;
      break;
  }
}

// 録音との差が、音の -60 dB か -90 dBFS より小さければ同じとみなす
bool TimelineCache::same(const float* const* in, int at, int len, const Page& p, int offset) const {
  float d = 0.f, e = 0.f;
  for (int c = 0; c < channels_; ++c) {
    const float *a = in[c] + at, *b = p.in[static_cast<size_t>(c)].data() + offset;
    for (int i = 0; i < len; ++i) {
      d += (a[i] - b[i]) * (a[i] - b[i]);
      e += a[i] * a[i] + b[i] * b[i];
    }
  }
  return d <= std::max(0.5e-6f * e, 1e-9f * static_cast<float>(len * channels_));
}

bool TimelineCache::loudEnough(const float* const* in, int at, int len) const {
  float e = 0.f;
  for (int i = 0; i < len; ++i) e += in[0][at + i] * in[0][at + i];
  return len >= 32 && e > 1e-5f * static_cast<float>(len);
}

// 再生の始まりで、録音とぴったり合うずれを探す。見つからなければ 0
int TimelineCache::findShift(const float* const* in, int at, int len, int64_t position) const {
  float e = 0.f;
  for (int i = 0; i < len; ++i) e += in[0][at + i] * in[0][at + i];
  for (int d = 1; d <= kMaxShift; ++d)
    for (int s : {d, -d}) {
      float diff = 0.f;
      for (int i = 0; i < len && diff <= 1e-6f * e; ++i) {
        const int64_t q = position + s + i;
        const Page* p = q >= 0 ? page(q / kPage) : nullptr;
        const float v = p ? p->in[0][static_cast<size_t>(q % kPage)] : 0.f;
        diff += (in[0][at + i] - v) * (in[0][at + i] - v);
      }
      if (diff <= 1e-6f * e) return s;
    }
  return 0;
}

TimelineCache::Page* TimelineCache::take(int64_t index) {
  if (index < 0 || index >= static_cast<int64_t>(table_.size())) return nullptr;
  if (Page* p = page(index)) return p;
  if (pages_ * static_cast<double>(kPage) > kMaxMinutes * 60 * sr_) {
    full_ = true;
    return nullptr;
  }
  for (auto& s : spare_)
    if (Page* p = s.exchange(nullptr, std::memory_order_acq_rel)) {
      table_[static_cast<size_t>(index)].store(p, std::memory_order_release);
      ++pages_;
      first_ = last_ < 0 ? index : std::min<int64_t>(first_, index);
      last_ = std::max<int64_t>(last_, index);
      return p;
    }
  return nullptr;  // 用意が間に合わなければ、この部分は未録音のまま
}

void TimelineCache::write(const float* const* in, int at, int len, int64_t position) {
  Page* p = take(position / kPage);
  if (!p) return;
  const int offset = static_cast<int>(position % kPage), begin = offset % kSeg;
  Segment& s = p->segs[static_cast<size_t>(offset / kSeg)];
  for (int c = 0; c < channels_; ++c) std::copy(in[c] + at, in[c] + at + len, p->in[static_cast<size_t>(c)].begin() + offset);
  if (s.to == s.from || begin > s.to || begin + len < s.from) {  // 新しく書くか、離れた所なら、ここから
    s.from = static_cast<uint8_t>(begin);
    s.to = static_cast<uint8_t>(begin + len);
  } else {
    s.from = static_cast<uint8_t>(std::min<int>(s.from, begin));
    s.to = static_cast<uint8_t>(std::max<int>(s.to, begin + len));
  }
}

void TimelineCache::mark(Page& p, Segment& s, bool changed) {
  if (s.changed == changed) return;
  s.changed = changed;
  p.changed += changed ? 1 : -1;
}

int64_t TimelineCache::process(const float* const* in, int n, bool playing, int64_t position, bool record) {
  if (!playing || position < 0 || table_.empty()) {
    for (int i = 0; i < pendingCount_; ++i) note(pending_[static_cast<size_t>(i)].event, false);
    pendingCount_ = 0;
    running_ = false;
    playhead_ = -1;
    return -1;
  }
  if (!running_ || std::abs(position + shift_ - expected_) > kJitter) {  // 始まったか、位置が飛んだ
    running_ = fresh_ = true;
    shiftKnown_ = false;
    shift_ = 0;
    midiWrong_ = 0;
    segmentWhole_ = segmentBad_ = segmentWritten_ = false;
    now_.count = 0;
    assumed_ = {};
    assumedBend_ = false;
    settle_ = position + static_cast<int64_t>(0.02 * sr_);
    expected_ = position;
  }
  int64_t start = expected_;
  int next = 0;
  for (int at = 0; at < n;) {
    const int64_t pos = start + at;
    const int offset = static_cast<int>(pos % kPage), begin = offset % kSeg, len = std::min(n - at, kSeg - begin);
    const int64_t index = pos / kPage;
    const size_t k = static_cast<size_t>(offset / kSeg);
    Page* p = page(index);
    Segment* s = p ? &p->segs[k] : nullptr;
    const bool known = s && s->from <= begin && s->to >= begin + len;
    const bool match = known && same(in, at, len, *p, offset);
    if (known && !shiftKnown_ && loudEnough(in, at, len)) {
      shiftKnown_ = true;
      const int d = match ? 0 : findShift(in, at, len, pos);
      if (d != 0 && pos + d >= 0) {
        start += d;
        shift_ += d;
        continue;
      }
    }
    if (fresh_) {
      // 途中から始まったので、録音のとおりノートが押されているとみなす（DAW は途中のノートを送り直さないことがある）
      if (known) {
        now_.held = assumed_ = s->midi.held;
        now_.bend = s->midi.bend;
        assumedBend_ = true;
        // この区切りの中で始まるノートは、まだ押されていない
        for (int i = 0; i < s->midi.count; ++i)
          if (const Event& e = s->midi.list[static_cast<size_t>(i)]; e.at >= begin && static_cast<NoteEvent::Type>(e.type) == NoteEvent::Type::On) {
            put(now_.held, e.note, false);
            put(assumed_, e.note, false);
          }
      }
      fresh_ = false;
    }
    if (begin == 0) {
      now_.count = 0;
      segmentWhole_ = true;
      segmentBad_ = segmentWritten_ = false;
    }

    for (; next < pendingCount_ && pending_[static_cast<size_t>(next)].offset < at + len; ++next) {
      const Pending& e = pending_[static_cast<size_t>(next)];
      note(e.event, pos < settle_);
      if (now_.count < now_.list.size())
        now_.list[now_.count++] = {static_cast<uint8_t>(begin + std::clamp(e.offset - at, 0, len - 1)), static_cast<uint8_t>(e.event.type),
                                   static_cast<uint8_t>(e.event.note & 127), packBend(e.event.value)};
    }
    const bool ends = begin + len == kSeg;
    bool midiDiffers = false;
    if (known && ends) {
      // みなしで押しているノートは、録音で離されたら一緒に離す
      for (size_t w = 0; w < 2; ++w) {
        now_.held[w] = (now_.held[w] & ~assumed_[w]) | (assumed_[w] & s->midi.held[w]);
        assumed_[w] &= s->midi.held[w];
      }
      if (assumedBend_) now_.bend = s->midi.bend;
      midiDiffers = now_.held != s->midi.held || std::abs(now_.bend - s->midi.bend) > 2;
      midiWrong_ = midiDiffers ? midiWrong_ + 1 : 0;
    }

    const bool unsure = !shiftKnown_;  // ずれを確かめるまでは、違うと決めつけない
    if (record && (!known || (!match && !unsure))) {
      write(in, at, len, pos);
      segmentWritten_ = true;
      if (!page(index)) segmentWritten_ = false;
    } else if (record && known && !match) {
      write(in, at, len, pos);
      segmentWritten_ = true;
    }
    if (known && !match && !unsure) segmentBad_ = true;

    if (record) {
      if (segmentWritten_ || midiDiffers) {
        p = page(index);
        Segment& t = p->segs[k];
        t.midi = now_;
        mark(*p, t, false);
        p->revision.fetch_add(1, std::memory_order_acq_rel);
        writing_ = index;
        wroteAt_ = nowMs();
      } else if (known && ends && segmentWhole_) {
        mark(*p, *s, false);
      }
    } else if (known) {
      if (segmentBad_ || midiWrong_ >= 2) mark(*p, *s, true);  // MIDI の 1 区切りだけの食い違いは、時刻の揺れとみなす
      else if (ends && segmentWhole_ && midiWrong_ == 0) mark(*p, *s, false);
    }
    at += len;
  }
  for (; next < pendingCount_; ++next) note(pending_[static_cast<size_t>(next)].event, false);
  pendingCount_ = 0;
  expected_ = start + n;
  playhead_ = start;
  return start;
}

uint64_t TimelineCache::keyOf(int64_t index) const {
  uint64_t sum = 0;
  for (int64_t i = index - kSpread; i <= index + kSpread; ++i)
    if (const Page* p = page(i)) sum += p->revision.load(std::memory_order_acquire);
  return static_cast<uint64_t>(paramsRevision_.load(std::memory_order_acquire)) << 40 | (sum & ((uint64_t{1} << 40) - 1));
}

bool TimelineCache::changedNear(int64_t index) const {
  for (int64_t i = index - kSpread; i <= index + kSpread; ++i)
    if (const Page* p = page(i); p && p->changed > 0) return true;
  return false;
}

bool TimelineCache::usable(int64_t index, const Page* p) const {
  return p && p->key.load(std::memory_order_acquire) == keyOf(index) && !changedNear(index);
}

void TimelineCache::read(float* const* out, int64_t position, int n, bool* ok) const {
  for (int at = 0; at < n;) {
    const int64_t pos = position + at;
    if (pos < 0) {
      for (int c = 0; c < channels_; ++c) out[c][at] = 0.f;
      ok[at++] = false;
      continue;
    }
    const int64_t index = pos / kPage;
    const int offset = static_cast<int>(pos % kPage), len = std::min(n - at, kSeg - offset % kSeg);
    const Page* p = page(index);
    const bool good = usable(index, p), any = p && p->made.load(std::memory_order_acquire);
    const Segment* s = p ? &p->segs[static_cast<size_t>(offset / kSeg)] : nullptr;
    // 別々に作ったページとのつなぎ目は、片方の余分に作った音を使って、重ねながら移る
    const Page* q = good ? page(index + 1) : nullptr;
    const bool join = q && q->job != p->job && q->hasLead && usable(index + 1, q);
    const Page* before = good ? page(index - 1) : nullptr;
    const bool follow = before && before->job != p->job && !p->hasLead && before->hasTail && usable(index - 1, before);
    for (int i = 0; i < len; ++i) {
      const int o = offset + i, b = o % kSeg;
      ok[at + i] = good && b >= s->from && b < s->to;
      for (int c = 0; c < channels_; ++c) {
        const size_t ch = static_cast<size_t>(c);
        float v = any ? p->out[ch][static_cast<size_t>(o)] : 0.f;
        if (join && o >= kPage - kJoin) {
          const int d = o - (kPage - kJoin);
          v += (static_cast<float>(d) + 0.5f) / kJoin * (q->lead[ch][static_cast<size_t>(d)] - v);
        }
        if (follow && o < kJoin) v += (1.f - (static_cast<float>(o) + 0.5f) / kJoin) * (before->tail[ch][static_cast<size_t>(o)] - v);
        out[c][at + i] = v;
      }
    }
    at += len;
  }
}

// ---- 画面 ----

TimelineCache::State TimelineCache::state(int64_t index) const {
  const Page* p = page(index);
  if (!p || p->revision == 0) return State::Empty;
  if (changedNear(index)) return State::Changed;
  return usable(index, p) ? State::Ready : State::Waiting;
}

bool TimelineCache::idle() const {
  if (busy_) return false;
  for (int64_t i = first_; i <= last_; ++i)
    if (const Page* p = page(i); p && p->revision > 0 && p->key != keyOf(i)) return false;
  return true;
}

// ---- 裏のスレッド ----

void TimelineCache::work() {
  while (!quit_) {
    for (auto& s : spare_)
      if (!s.load(std::memory_order_acquire)) s.store(new Page, std::memory_order_release);
    int64_t from = 0;
    int count = 0;
    if (nextJob(from, count)) {
      busy_ = true;
      render(from, count);
      busy_ = false;
      continue;
    }
    std::unique_lock lock(wakeLock_);
    wake_.wait_for(lock, std::chrono::milliseconds(30), [this] { return quit_.load(); });
  }
}

bool TimelineCache::nextJob(int64_t& from, int& count) const {
  const int64_t now = nowMs();
  if (last_ < 0 || now - paramsAt_ < kSettleMs) return false;
  const int64_t first = first_, last = last_, writing = now - wroteAt_ < kSettleMs ? writing_.load() : -1;
  auto needs = [&](int64_t i) {
    const Page* p = page(i);
    if (!p || p->revision == 0 || p->key == keyOf(i)) return false;
    return writing < 0 || i < writing - kSpread - 1 || i > writing + kSpread + 1;  // 録音している所の近くは、まだ変わる
  };
  // 再生している所から先を優先する
  const int64_t head = std::clamp<int64_t>(playhead_ / kPage, first, last), size = last - first + 1;
  int64_t at = -1;
  for (int64_t k = 0; k < size && at < 0; ++k)
    if (const int64_t i = first + (head - first + k) % size; needs(i)) at = i;
  if (at < 0) return false;
  from = at;
  count = 1;
  while (count < kJobPages && needs(from + count)) ++count;
  // 録音を追いかけているときは、細切れにならないようまとめて作る
  return writing < 0 || count >= kJobPages / 2 || from + count < writing - 2 * kSpread - 4;
}

bool TimelineCache::render(int64_t from, int count) {
  if (!renderer_) {
    renderer_ = std::make_unique<Renderer>();
    renderer_->engine.prepare(sr_, kSeg, channels_, model_);
    renderer_->engine.target().setSource(TargetSource::Midi);
  }
  Engine& e = renderer_->engine;
  uint32_t params = 0;
  {
    const std::lock_guard lock(paramsLock_);
    e.setParams(params_);
    params = paramsRevision_;
  }
  e.reset();
  std::vector<uint64_t> keys(static_cast<size_t>(count));
  for (int i = 0; i < count; ++i) keys[static_cast<size_t>(i)] = keyOf(from + i);
  ++jobs_;

  const int64_t begin = std::max<int64_t>(0, from - kWarmPages) * kPage, target = from * kPage, end = (from + count) * kPage;
  const int latency = e.latencySamples();
  std::array<std::array<float, kSeg>, 2> block{};
  std::array<std::array<float, kJoin>, 2> lead{};
  Page* const final = page(from + count - 1);
  Mask held{};
  int16_t bend = 0;
  auto send = [&](int at, NoteEvent n) {
    e.addEvent(at, n);
    switch (n.type) {
      case NoteEvent::Type::On: put(held, n.note, true); break;
      case NoteEvent::Type::Off: put(held, n.note, false); break;
      case NoteEvent::Type::AllOff: held = {}; break;
      case NoteEvent::Type::Bend: bend = packBend(n.value); break;
    }
  };
  bool started = false;
  for (int64_t pos = begin; pos < end + kJoin + latency; pos += kSeg) {
    if (quit_ || paramsRevision_ != params) return false;
    const Page* p = page(pos / kPage);
    const size_t offset = static_cast<size_t>(pos % kPage);
    const Segment* s = p ? &p->segs[offset / kSeg] : nullptr;
    for (auto& b : block) b.fill(0.f);
    if (s && s->to > s->from) {
      for (size_t c = 0; c < static_cast<size_t>(channels_); ++c)
        std::copy(p->in[c].begin() + static_cast<long>(offset) + s->from, p->in[c].begin() + static_cast<long>(offset) + s->to, block[c].begin() + s->from);
      const Midi m = s->midi;
      if (started)
        for (int i = 0; i < std::min<int>(m.count, static_cast<int>(m.list.size())); ++i) {
          const Event& v = m.list[static_cast<size_t>(i)];
          send(v.at, {static_cast<NoteEvent::Type>(v.type), v.note, static_cast<float>(v.bend) / kBendScale});
        }
      // 途中から作るときや、抜けた所の後では、録音してある状態に合わせる
      const int at = started ? kSeg - 1 : 0;
      for (int k = 0; k < 128; ++k)
        if (has(m.held, k) != has(held, k)) send(at, {has(m.held, k) ? NoteEvent::Type::On : NoteEvent::Type::Off, k});
      if (m.bend != bend) send(at, {NoteEvent::Type::Bend, 0, static_cast<float>(m.bend) / kBendScale});
      started = true;
    }
    float* ch[2] = {block[0].data(), block[static_cast<size_t>(channels_ - 1)].data()};
    e.process(ch, channels_, kSeg);

    for (int i = 0; i < kSeg; ++i) {
      const int64_t t = pos + i - latency;
      if (t < target - kJoin || t >= end + kJoin || t < begin) continue;
      if (t >= end) {
        for (size_t c = 0; c < static_cast<size_t>(channels_); ++c) final->tail[c][static_cast<size_t>(t - end)] = block[c][static_cast<size_t>(i)];
        continue;
      }
      if (t < target) {
        for (size_t c = 0; c < static_cast<size_t>(channels_); ++c) lead[c][static_cast<size_t>(t - target + kJoin)] = block[c][static_cast<size_t>(i)];
        continue;
      }
      Page* q = page(t / kPage);
      if (!q) continue;
      const size_t o = static_cast<size_t>(t % kPage);
      if (o == 0) {
        q->key.store(0, std::memory_order_release);
        q->job = jobs_;
        q->hasLead = t == target && begin < target;
        if (q->hasLead) q->lead = lead;
      }
      for (size_t c = 0; c < static_cast<size_t>(channels_); ++c) q->out[c][o] = block[c][static_cast<size_t>(i)];
      if (o == kPage - 1) {
        q->hasTail = q == final;
        q->made.store(true, std::memory_order_release);
        if (q != final) q->key.store(keys[static_cast<size_t>(t / kPage - from)], std::memory_order_release);
      }
    }
  }
  final->key.store(keys.back(), std::memory_order_release);  // 直後の音までそろってから、使えるようにする
  return true;
}

} // namespace skulpit
