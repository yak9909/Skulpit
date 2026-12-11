#include "AllocGuard.h"

#include <atomic>
#include <cstdlib>
#include <new>

namespace {
std::atomic<int> gActive{0};
std::atomic<long> gCount{0};
} // namespace

AllocGuard::AllocGuard() { gCount = 0; ++gActive; }
AllocGuard::~AllocGuard() { --gActive; }
long AllocGuard::count() const { return gCount.load(); }

// テストのバイナリ全体で operator new を置き換え、AllocGuard の生きている間の確保を数える
void* operator new(std::size_t n) {
  if (gActive.load() > 0) ++gCount;
  if (void* p = std::malloc(n ? n : 1)) return p;
  throw std::bad_alloc();
}
void* operator new[](std::size_t n) { return ::operator new(n); }
void operator delete(void* p) noexcept { std::free(p); }
void operator delete[](void* p) noexcept { std::free(p); }
void operator delete(void* p, std::size_t) noexcept { std::free(p); }
void operator delete[](void* p, std::size_t) noexcept { std::free(p); }
