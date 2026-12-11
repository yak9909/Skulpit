#pragma once

// 生きている間の operator new の回数を数える
class AllocGuard {
public:
  AllocGuard();
  ~AllocGuard();
  long count() const;
};
