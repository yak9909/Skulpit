#pragma once
#include <filesystem>

namespace skulpit {

// onnxruntime.dll を場所を指定して読み込む。Windows 自身やほかのプラグインも同じ名前の DLL を持つので、
// 名前だけで探すと別の版が使われて落ちることがある。
// 読み込み済みなら何もせず true。失敗したら false（もう一度呼べば読み直す）。どのスレッドから呼んでもよい。
bool initOnnxRuntime(const std::filesystem::path& dll);
std::filesystem::path onnxRuntimePath();  // 使っている DLL の場所。まだ読んでいなければ空

// 自前のスレッドの頭で呼ぶ。非正規化数を 0 として扱い、background なら優先度を最も低くする
// （DAW の音の処理や画面を邪魔しないように）
void setupWorkerThread(bool background);

// このコードが入っているファイル（exe か vst3）のあるフォルダ
std::filesystem::path moduleFolder();

} // namespace skulpit
