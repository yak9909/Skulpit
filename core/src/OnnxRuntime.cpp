#include "skulpit/OnnxRuntime.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <onnxruntime_cxx_api.h>
#include <xmmintrin.h>

#include <mutex>
#include <string>

namespace skulpit {

namespace {
std::mutex gMutex;
HMODULE gDll = nullptr;

std::filesystem::path pathOf(HMODULE m) {
  std::wstring buf(32768, L'\0');
  buf.resize(GetModuleFileNameW(m, buf.data(), static_cast<DWORD>(buf.size())));
  return buf;
}
} // namespace

bool initOnnxRuntime(const std::filesystem::path& dll) {
  const std::lock_guard lock(gMutex);
  if (gDll) return true;
  std::error_code ec;
  const auto full = std::filesystem::absolute(dll, ec);
  if (ec || !std::filesystem::is_regular_file(full, ec)) return false;
  const HMODULE m = LoadLibraryExW(full.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
  if (!m) return false;
  using GetBase = const OrtApiBase*(ORT_API_CALL*)();
  const auto getBase = reinterpret_cast<GetBase>(reinterpret_cast<void*>(GetProcAddress(m, "OrtGetApiBase")));
  const OrtApi* api = getBase ? getBase()->GetApi(ORT_API_VERSION) : nullptr;  // 古い版なら nullptr
  if (!api) {
    FreeLibrary(m);
    return false;
  }
  Ort::InitApi(api);
  gDll = m;  // 読み込んだままにする（推論の後始末が終わる前に外れると落ちるため）
  return true;
}

std::filesystem::path onnxRuntimePath() {
  const std::lock_guard lock(gMutex);
  return gDll ? pathOf(gDll) : std::filesystem::path{};
}

void setupWorkerThread(bool background) {
  _mm_setcsr(_mm_getcsr() | 0x8040);  // FTZ と DAZ：ごく小さい数を 0 として扱う（無音に近い所で計算が極端に遅くなるのを防ぐ）
  if (background) SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_LOWEST);
}

std::filesystem::path moduleFolder() {
  HMODULE m = nullptr;
  GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                     reinterpret_cast<LPCWSTR>(&moduleFolder), &m);
  return pathOf(m).parent_path();
}

} // namespace skulpit
