#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <vector>

#include <dr_wav.h>

#include "CliApp.h"
#include "MidiFile.h"
#include "TestSignals.h"

using namespace skulpit;

namespace {
std::filesystem::path tempPath(const char* name) { return std::filesystem::temp_directory_path() / name; }
} // namespace

TEST_CASE("midi_reads_notes") {
  // 形式 1、2 トラック（テンポのトラックとノートのトラック）、480 tick/4 分音符、テンポ 120
  std::vector<uint8_t> d = {
      'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 1, 0, 2, 0x01, 0xE0,
      'M', 'T', 'r', 'k', 0, 0, 0, 11, 0x00, 0xFF, 0x51, 0x03, 0x07, 0xA1, 0x20, 0x00, 0xFF, 0x2F, 0x00,
      'M', 'T', 'r', 'k', 0, 0, 0, 20,
      0x00, 0x90, 60, 100,
      0x83, 0x60, 0x80, 60, 0,
      0x00, 0x90, 64, 100,
      0x83, 0x60, 0x90, 64, 0,  // ベロシティ 0 のノートオン＝ノートオフ
      0x00, 0xFF, 0x2F, 0x00};
  const auto path = tempPath("skulpit_test.mid");
  { std::ofstream f(path, std::ios::binary); f.write(reinterpret_cast<const char*>(d.data()), d.size()); }
  auto ev = readMidiFile(path);
  REQUIRE(ev.size() == 4);
  REQUIRE(ev[0].on); REQUIRE(ev[0].note == 60); REQUIRE(std::abs(ev[0].timeSec - 0.0) < 1e-9);
  REQUIRE(!ev[1].on); REQUIRE(ev[1].note == 60); REQUIRE(std::abs(ev[1].timeSec - 0.5) < 1e-9);
  REQUIRE(ev[2].on); REQUIRE(ev[2].note == 64); REQUIRE(std::abs(ev[2].timeSec - 0.5) < 1e-9);
  REQUIRE(!ev[3].on); REQUIRE(ev[3].note == 64); REQUIRE(std::abs(ev[3].timeSec - 1.0) < 1e-9);
}

TEST_CASE("cli_roundtrip_length") {
  const auto inPath = tempPath("skulpit_in.wav"), outPath = tempPath("skulpit_out.wav");
  auto x = testsig::vowel(44100, 160, 1.3);
  std::vector<float> st(x.size() * 2);
  for (size_t i = 0; i < x.size(); ++i) st[2 * i] = st[2 * i + 1] = x[i];
  drwav_data_format fmt{drwav_container_riff, DR_WAVE_FORMAT_IEEE_FLOAT, 2, 44100, 32};
  drwav w;
  REQUIRE(drwav_init_file_write(&w, inPath.string().c_str(), &fmt, nullptr));
  drwav_write_pcm_frames(&w, x.size(), st.data());
  drwav_uninit(&w);

  REQUIRE(runCli({"--in", inPath.string(), "--out", outPath.string(), "--target", "fixed", "--note", "60",
                  "--model", SKULPIT_MODEL_PATH}) == 0);
  unsigned ch = 0, sr = 0;
  drwav_uint64 frames = 0;
  float* y = drwav_open_file_and_read_pcm_frames_f32(outPath.string().c_str(), &ch, &sr, &frames, nullptr);
  REQUIRE(y != nullptr);
  drwav_free(y, nullptr);
  REQUIRE(ch == 2);
  REQUIRE(sr == 44100);
  REQUIRE(frames == x.size());
}
