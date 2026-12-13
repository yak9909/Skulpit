#include "CliApp.h"

#define DR_WAV_IMPLEMENTATION
#include <dr_wav.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <filesystem>
#include <map>
#include <sstream>
#include <string>
#include <vector>

#include "MidiFile.h"
#include "skulpit/Engine.h"
#include "skulpit/OnnxRuntime.h"
#include "skulpit/Shifter.h"

namespace skulpit {

namespace {

const char* kUsage =
    "usage: skulpit-cli --in <wav> --out <wav>\n"
    "  [--target sine|fixed|scale|midi] [--sine-center auto|<midi note>] [--sine-depth 12]\n"
    "  [--sine-period 4] [--note <midi note>] [--midi <file.mid>]\n"
    "  [--shift psola|stretch|world] [--formant-follow 0..1]\n"
    "  [--formant none|true] [--keep-inflection 0..1] [--voice-strength 0..1]\n"
    "  [--voice-gain <dB>] [--residual-gain <dB>] [--latency quality|low|live]\n"
    "  [--overlap poly|mono|legato]\n"
    "  [--vibrato <semitones>] [--vibrato-rate <Hz>] [--vibrato-delay <ms>] [--scoop <semitones>] [--scoop-time <ms>]\n"
    "  [--sibilance-gain <dB>]\n"
    "  [--level <rms dB>] [--block 512] [--model <onnx>]\n";

struct Wav { unsigned channels = 0; unsigned sr = 0; std::vector<float> data; };  // インターリーブ

bool readWav(const std::string& path, Wav& w) {
  drwav_uint64 frames = 0;
  float* p = drwav_open_file_and_read_pcm_frames_f32(path.c_str(), &w.channels, &w.sr, &frames, nullptr);
  if (!p) return false;
  w.data.assign(p, p + frames * w.channels);
  drwav_free(p, nullptr);
  return true;
}

bool writeWav16(const std::string& path, const Wav& w) {
  drwav_data_format fmt{};
  fmt.container = drwav_container_riff;
  fmt.format = DR_WAVE_FORMAT_PCM;
  fmt.channels = w.channels;
  fmt.sampleRate = w.sr;
  fmt.bitsPerSample = 16;
  drwav wav;
  if (!drwav_init_file_write(&wav, path.c_str(), &fmt, nullptr)) return false;
  std::vector<drwav_int16> pcm(w.data.size());
  for (size_t i = 0; i < pcm.size(); ++i)
    pcm[i] = static_cast<drwav_int16>(std::lround(std::clamp(w.data[i], -1.f, 1.f) * 32767.f));
  const drwav_uint64 n = drwav_write_pcm_frames(&wav, pcm.size() / w.channels, pcm.data());
  drwav_uninit(&wav);
  return n == pcm.size() / w.channels;
}

// 実行ファイルと同じ場所の swift_f0.onnx
std::filesystem::path defaultModel() { return moduleFolder() / "swift_f0.onnx"; }

// Engine に通す
std::vector<std::vector<float>> render(const Wav& in, const Params& p, TargetSource src, float fixedNote,
                                       float sineCenter, float sineDepth, float sinePeriod,
                                       const std::vector<MidiNoteEvent>& notes, int block,
                                       const std::filesystem::path& model, std::vector<float>* detected,
                                       const LatencyProfile& profile, std::FILE* csv = nullptr) {
  const int nc = static_cast<int>(std::min(in.channels, 2u));
  Engine e;
  e.setProfile(profile);
  e.prepare(in.sr, block, nc, model);
  e.setParams(p);
  e.target().setSource(src);
  e.target().setFixedNote(fixedNote);
  e.target().setSine(sineCenter, sineDepth, sinePeriod);
  const size_t frames = in.data.size() / in.channels;
  const int lat = e.latencySamples();
  std::fprintf(stderr, "latency %.0f ms\n", 1000.0 * lat / in.sr);
  const size_t total = frames + lat;
  std::vector<std::vector<float>> ch(nc, std::vector<float>(total, 0.f));
  for (size_t i = 0; i < frames; ++i)
    for (int c = 0; c < nc; ++c) ch[c][i] = in.data[i * in.channels + c];
  size_t nextNote = 0;
  for (size_t pos = 0; pos < total; pos += block) {
    const int n = static_cast<int>(std::min<size_t>(block, total - pos));
    for (; nextNote < notes.size(); ++nextNote) {
      const double at = notes[nextNote].timeSec * in.sr;
      if (at >= static_cast<double>(pos + n)) break;
      e.addEvent(static_cast<int>(at - static_cast<double>(pos)),
                 {notes[nextNote].on ? NoteEvent::Type::On : NoteEvent::Type::Off, notes[nextNote].note});
    }
    float* ptrs[2] = {ch[0].data() + pos, ch[nc - 1].data() + pos};
    e.process(ptrs, nc, n);
    if (csv) {
      const PitchFrame f = e.lastDetected();
      std::fprintf(csv, "%.4f,%.2f,%.3f,%.2f,%d\n", (static_cast<double>(pos + n) - e.pitchLatencySamples()) / in.sr,
                   f.f0Hz, f.voicedProb, e.lastTargetHz(), e.lastLowOnly() ? 1 : 0);
    }
    if (detected) {
      const PitchFrame f = e.lastDetected();
      if (f.f0Hz > 0.f && f.voicedProb > 0.5f) detected->push_back(f.f0Hz);
    }
  }
  for (auto& c : ch) c.erase(c.begin(), c.begin() + lat);
  return ch;
}

} // namespace

int runCli(const std::vector<std::string>& args) {
  std::map<std::string, std::string> a;
  for (size_t i = 0; i + 1 < args.size(); i += 2) {
    if (args[i].rfind("--", 0) != 0) { std::fputs(kUsage, stderr); return 2; }
    a[args[i].substr(2)] = args[i + 1];
  }
  if (args.size() % 2 != 0 || !a.count("in") || !a.count("out")) { std::fputs(kUsage, stderr); return 2; }
  auto get = [&](const char* k, const std::string& def) { return a.count(k) ? a[k] : def; };

  Wav in;
  if (!readWav(a["in"], in) || in.channels == 0) { std::fprintf(stderr, "cannot read %s\n", a["in"].c_str()); return 1; }

  Params p;
  const std::string formant = get("formant", "true");
  p.formantMode = formant == "none" ? FormantMode::None : formant == "cepstrum" ? FormantMode::Cepstrum
                : formant == "lpc" ? FormantMode::Lpc : FormantMode::TrueEnvelope;
  const std::string shift = get("shift", "psola");
  if (shift != "psola" && shift != "stretch" && shift != "world") { std::fputs(kUsage, stderr); return 2; }
  p.shiftMode = shift == "stretch" ? ShiftMode::Stretch : shift == "world" ? ShiftMode::World : ShiftMode::Psola;
  p.formantFollow = std::clamp(std::stof(get("formant-follow", "0")), 0.f, 1.f);
  p.keepInflection = std::stof(get("keep-inflection", "0"));
  p.voiceStrength = std::clamp(std::stof(get("voice-strength", "0.5")), 0.f, 1.f);
  p.vibratoSemis = std::stof(get("vibrato", "0"));
  p.vibratoHz = std::stof(get("vibrato-rate", "5.5"));
  p.vibratoDelayMs = std::stof(get("vibrato-delay", "300"));
  p.scoopSemis = std::stof(get("scoop", "0"));
  p.scoopMs = std::stof(get("scoop-time", "120"));
  p.sibilanceGainDb = std::stof(get("sibilance-gain", "0"));
  const std::string overlap = get("overlap", "poly");  // chord・last は以前の名前
  p.chords = overlap == "poly" || overlap == "chord";
  p.legato = overlap == "legato";
  p.voiceGainDb = std::stof(get("voice-gain", "0"));
  p.residualGainDb = std::stof(get("residual-gain", "0"));
  const int block = std::max(1, std::stoi(get("block", "512")));
  const std::filesystem::path model = a.count("model") ? std::filesystem::path(a["model"]) : defaultModel();

  // 切り分け用：--shift-only <半音>。検出も分離も使わず、全体を一定量だけ動かす
  if (a.count("shift-only")) {
    const float ratio = std::exp2(std::stof(a["shift-only"]) / 12.f);
    Wav out = in;
    const size_t frames = in.data.size() / in.channels;
    int n = 2048;
    Shifter sh;
    sh.prepare(in.sr, n, n / 4);
    const int lat = sh.latencySamples(), hop = n / 4;
    for (unsigned c = 0; c < in.channels; ++c) {
      sh.reset();
      std::vector<float> x(frames + lat + hop, 0.f), y(x.size(), 0.f);
      for (size_t i = 0; i < frames; ++i) x[i] = in.data[i * in.channels + c];
      for (size_t i = 0; i + hop <= x.size(); i += hop) sh.process(x.data() + i, ratio, p.formantMode, 1.f, 0.f, y.data() + i);
      for (size_t i = 0; i < frames; ++i) out.data[i * in.channels + c] = y[i + lat];
    }
    float peak = 0.f;
    for (float v : out.data) peak = std::max(peak, std::abs(v));
    if (peak > 0.999f) for (float& v : out.data) v *= 0.98f / peak;
    return writeWav16(a["out"], out) ? 0 : 1;
  }

  const std::string latency = get("latency", "quality");
  if (latency != "quality" && latency != "low" && latency != "live") { std::fputs(kUsage, stderr); return 2; }
  LatencyProfile profile = profileFor(latency == "low" ? LatencyMode::Low : latency == "live" ? LatencyMode::Live : LatencyMode::Quality);
  // 調整用：--tune "batch=2,right=5" のように、先読みの長さを上書きする
  std::stringstream tune(get("tune", ""));
  for (std::string kv; std::getline(tune, kv, ',');) {
    const size_t eq = kv.find('=');
    if (eq == std::string::npos) continue;
    const std::string key = kv.substr(0, eq);
    const double v = std::stod(kv.substr(eq + 1));
    auto n = [&](const char* name, auto& field) { if (key == name) field = static_cast<std::decay_t<decltype(field)>>(v); };
    n("model", profile.model); n("batch", profile.batch); n("left", profile.left); n("right", profile.right); n("look", profile.look); n("widen", profile.widen);
    n("slack", profile.slackSec); n("yinlook", profile.yinLookSec); n("smooth", profile.smootherLook); n("gap", profile.maxGap);
    n("minvoiced", profile.minVoiced); n("stretch", profile.stretch); n("world", profile.world); n("shift", profile.shiftSec);
    n("anchor", profile.anchorSec); n("live", profile.liveSec);
  }

  const std::string target = get("target", "sine");
  TargetSource src = target == "fixed" ? TargetSource::Fixed : target == "scale" ? TargetSource::Scale
                   : target == "midi" ? TargetSource::Midi : TargetSource::Sine;
  std::vector<MidiNoteEvent> notes;
  if (src == TargetSource::Midi) {
    notes = readMidiFile(get("midi", ""));
    if (notes.empty()) { std::fprintf(stderr, "cannot read MIDI notes from %s\n", get("midi", "").c_str()); return 1; }
  }
  const float fixedNote = std::stof(get("note", "60"));
  float sineCenter = 60.f;
  const float sineDepth = std::stof(get("sine-depth", "12"));
  const float sinePeriod = std::stof(get("sine-period", "4"));
  const std::string center = get("sine-center", "auto");
  if (src == TargetSource::Sine && center == "auto") {
    // 1 回目：検出だけ（補正なし）を回し、有声のフレームの F0 の中央値に最も近い音を中心にする
    Params bypass = p;
    bypass.noMidiMode = NoMidiMode::Bypass;
    std::vector<float> f0;
    render(in, bypass, TargetSource::Midi, 60, 60, 0, 4, {}, block, model, &f0, {});
    if (!f0.empty()) {
      std::nth_element(f0.begin(), f0.begin() + f0.size() / 2, f0.end());
      sineCenter = std::round(hzToMidi(f0[f0.size() / 2]));
    }
    std::fprintf(stderr, "sine center: MIDI %.0f (%zu voiced frames)\n", sineCenter, f0.size());
  } else if (src == TargetSource::Sine) {
    sineCenter = std::stof(center);
  }

  std::FILE* csv = a.count("f0-csv") ? std::fopen(a["f0-csv"].c_str(), "w") : nullptr;
  if (csv) std::fputs("time_sec,f0_hz,voiced,target_hz,low_only\n", csv);
  auto ch = render(in, p, src, fixedNote, sineCenter, sineDepth, sinePeriod, notes, block, model, nullptr, profile, csv);
  if (csv) std::fclose(csv);
  Wav out;
  out.channels = in.channels;
  out.sr = in.sr;
  const size_t frames = in.data.size() / in.channels;
  out.data.resize(frames * in.channels);
  for (size_t i = 0; i < frames; ++i)
    for (unsigned c = 0; c < in.channels; ++c) out.data[i * in.channels + c] = ch[std::min<size_t>(c, ch.size() - 1)][i];
  // 元の素材が 0 dBFS 近くまで大きいと、補正後に 1.0 を超えて割れる。超えたら全体を下げる。
  // --level <dB>：平均の大きさ（RMS）をそろえる。聞き比べで音量の差に引きずられないため
  if (a.count("level")) {
    double e = 0;
    for (float v : out.data) e += static_cast<double>(v) * v;
    const float g = std::pow(10.f, std::stof(a["level"]) / 20.f) / static_cast<float>(std::sqrt(e / out.data.size() + 1e-20));
    for (float& v : out.data) v *= g;
  }
  float peak = 0.f;
  size_t peakAt = 0;
  for (size_t i = 0; i < out.data.size(); ++i)
    if (std::abs(out.data[i]) > peak) { peak = std::abs(out.data[i]); peakAt = i; }
  std::fprintf(stderr, "peak %.2f dBFS at %.3f s\n", 20 * std::log10(peak + 1e-9f), static_cast<double>(peakAt / out.channels) / out.sr);
  if (peak > 0.999f) {
    const float g = 0.98f / peak;
    for (float& v : out.data) v *= g;
    std::fprintf(stderr, "output peak %.2f dBFS; lowered by %.2f dB to avoid clipping\n", 20 * std::log10(peak), -20 * std::log10(g));
  }
  if (!writeWav16(a["out"], out)) { std::fprintf(stderr, "cannot write %s\n", a["out"].c_str()); return 1; }
  return 0;
}

} // namespace skulpit
