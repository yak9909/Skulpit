#include <catch2/catch_test_macros.hpp>
#include <cmath>

#include "TestSignals.h"

TEST_CASE("signals_vowel_f0") {
  auto x = testsig::vowel(48000, 220, 1.0);
  double f0 = testsig::estimateF0(x, 48000, 12000, 4800);
  REQUIRE(std::abs(f0 - 220.0) <= 1.0);
}
