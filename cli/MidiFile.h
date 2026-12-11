#pragma once
#include <filesystem>
#include <vector>

namespace skulpit {

struct MidiNoteEvent { double timeSec; int note; bool on; };

// 標準 MIDI ファイル（形式 0 と 1）からノートだけを読む。テンポの変更に対応。時刻順に並べて返す。
// 読めなければ空を返す。
std::vector<MidiNoteEvent> readMidiFile(const std::filesystem::path& path);

} // namespace skulpit
