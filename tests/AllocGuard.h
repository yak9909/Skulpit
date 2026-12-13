#pragma once

// 生きている間の operator new の回数を数える
class AllocGuard {
public:
  // thisThreadOnly：ほかのスレッドの確保は数えない
  explicit AllocGuard(bool thisThreadOnly = false);
  ~AllocGuard();
  long count() const;
};
