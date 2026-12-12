#include "MidiFile.h"

#include <algorithm>
#include <cstdint>
#include <fstream>
#include <iterator>
#include <map>

namespace skulpit {

namespace {
struct Raw { uint64_t tick; int order; int kind; int note; uint32_t tempo; };  // kind: 0=off 1=on 2=tempo

// 可変長の数。end を越えては読まない
uint32_t varLen(const std::vector<uint8_t>& d, size_t& p, size_t end) {
  uint32_t v = 0;
  while (p < end) {
    const uint8_t b = d[p++];
    v = (v << 7) | (b & 0x7F);
    if (!(b & 0x80)) break;
  }
  return v;
}

uint32_t be(const std::vector<uint8_t>& d, size_t p, int n) {
  uint32_t v = 0;
  for (int i = 0; i < n; ++i) v = (v << 8) | d[p + i];
  return v;
}
} // namespace

std::vector<MidiNoteEvent> readMidiFile(const std::filesystem::path& path) {
  std::ifstream f(path, std::ios::binary);
  std::vector<uint8_t> d((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
  if (d.size() < 14 || be(d, 0, 4) != 0x4D546864) return {};  // "MThd"
  const uint32_t hdrLen = be(d, 4, 4);
  const int ntrk = static_cast<int>(be(d, 10, 2));
  const uint32_t division = be(d, 12, 2);
  if (division == 0 || (division & 0x8000)) return {};  // SMPTE の時間単位には対応しない
  std::vector<Raw> raw;
  size_t p = size_t{8} + hdrLen;
  int order = 0;
  for (int t = 0; t < ntrk && p + 8 <= d.size(); ++t) {
    if (be(d, p, 4) != 0x4D54726B) break;  // "MTrk"
    const size_t end = std::min(d.size(), p + 8 + be(d, p + 4, 4));
    p += 8;
    uint64_t tick = 0;
    uint8_t status = 0;
    while (p < end) {
      tick += varLen(d, p, end);
      if (p >= end) break;
      uint8_t b = d[p];
      if (b & 0x80) { status = b; ++p; }
      if (status == 0xFF) {
        if (p >= end) break;
        const uint8_t type = d[p++];
        const uint32_t len = varLen(d, p, end);
        if (len > end - p) break;
        if (type == 0x51 && len == 3) raw.push_back({tick, order++, 2, 0, be(d, p, 3)});
        p += len;
        status = 0;
      } else if (status == 0xF0 || status == 0xF7) {
        const uint32_t len = varLen(d, p, end);
        if (len > end - p) break;
        p += len;
        status = 0;
      } else {
        if (!(status & 0x80)) break;  // 種類の分からないデータ
        const int hi = status & 0xF0;
        const int nData = (hi == 0xC0 || hi == 0xD0) ? 1 : 2;
        if (p + nData > end) break;
        if (hi == 0x90 || hi == 0x80) {
          const int note = d[p], vel = d[p + 1];
          raw.push_back({tick, order++, (hi == 0x90 && vel > 0) ? 1 : 0, note, 0});
        }
        p += nData;
      }
    }
    p = end;
  }
  // 同じ tick では、テンポ → ノートオフ → ノートオン の順にする
  std::sort(raw.begin(), raw.end(), [](const Raw& a, const Raw& b) {
    if (a.tick != b.tick) return a.tick < b.tick;
    const int ka = a.kind == 2 ? -1 : a.kind, kb = b.kind == 2 ? -1 : b.kind;
    if (ka != kb) return ka < kb;
    return a.order < b.order;
  });
  std::vector<MidiNoteEvent> out;
  double sec = 0.0, tempo = 500000.0;
  uint64_t lastTick = 0;
  for (const Raw& r : raw) {
    sec += static_cast<double>(r.tick - lastTick) * tempo / 1e6 / division;
    lastTick = r.tick;
    if (r.kind == 2) tempo = r.tempo;
    else out.push_back({sec, r.note, r.kind == 1});
  }
  return out;
}

} // namespace skulpit
