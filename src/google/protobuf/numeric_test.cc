// Protocol Buffers - Google's data interchange format
// Copyright 2026 Google Inc.  All rights reserved.
//
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file or at
// https://developers.google.com/open-source/licenses/bsd

#include "google/protobuf/numeric.h"

#include <cstddef>
#include <cstdint>
#include <limits>
#include <optional>
#include <type_traits>

#include <gmock/gmock.h>
#include <gtest/gtest.h>
#include "absl/numeric/int128.h"

// Must be included last.
#include "google/protobuf/port_def.inc"

namespace google {
namespace protobuf {
namespace internal {
namespace {

using ::testing::Eq;

template <bool kAllowNegative>
bool IsOverflow(BasicInteger<kAllowNegative> x) {
  return !x.template FitsIn<int64_t>();
}

TEST(NumericTest, Traits) {
  EXPECT_EQ(sizeof(Integer), sizeof(int64_t));
  EXPECT_TRUE(std::is_trivially_copyable_v<Integer>);
  EXPECT_TRUE(std::is_trivially_destructible_v<Integer>);
  EXPECT_TRUE((std::is_constructible_v<Integer, int>));
  EXPECT_TRUE((std::is_constructible_v<Integer, uint64_t>));
  EXPECT_FALSE((std::is_constructible_v<Integer, bool>));
  EXPECT_TRUE((std::is_convertible_v<int, Integer>));
  EXPECT_TRUE((std::is_convertible_v<uint64_t, Integer>));
}

TEST(NumericTest, DefaultAndOverflow) {
  constexpr Integer def;
  EXPECT_FALSE(IsOverflow(def));
  EXPECT_THAT(def.TryAs<int>(), Eq(0));

  constexpr Integer ovf = Integer::Overflow();
  EXPECT_TRUE(IsOverflow(ovf));
  EXPECT_FALSE(ovf.FitsIn<int64_t>());
  EXPECT_THAT(ovf.TryAs<int64_t>(), Eq(std::nullopt));
  EXPECT_THAT((ovf + 1).TryAs<int64_t>(), Eq(std::nullopt));
  EXPECT_THAT((1 + ovf).TryAs<int64_t>(), Eq(std::nullopt));
  EXPECT_THAT((ovf * 0).TryAs<int64_t>(), Eq(std::nullopt));
  EXPECT_THAT((-ovf).TryAs<int64_t>(), Eq(std::nullopt));
}

TEST(NumericTest, ConstructionAndTryAs) {
  constexpr int64_t i64_min = std::numeric_limits<int64_t>::min();
  constexpr int64_t i64_max = std::numeric_limits<int64_t>::max();
  constexpr uint64_t u64_max = std::numeric_limits<uint64_t>::max();

  EXPECT_TRUE(IsOverflow(Integer(i64_min)));
  EXPECT_THAT(Integer(i64_min).TryAs<int64_t>(), Eq(std::nullopt));
  EXPECT_THAT(Integer(i64_min).TryAs<int32_t>(), Eq(std::nullopt));
  EXPECT_THAT(Integer(i64_min).TryAs<uint64_t>(), Eq(std::nullopt));

  EXPECT_THAT(Integer(-i64_max).TryAs<int64_t>(), Eq(-i64_max));
  EXPECT_THAT(Integer(-i64_max).TryAs<int32_t>(), Eq(std::nullopt));
  EXPECT_THAT(Integer(-i64_max).TryAs<uint64_t>(), Eq(std::nullopt));

  EXPECT_THAT(Integer(i64_max).TryAs<int64_t>(), Eq(i64_max));
  EXPECT_THAT(Integer(i64_max).TryAs<uint64_t>(),
              Eq(static_cast<uint64_t>(i64_max)));

  EXPECT_THAT(Integer(static_cast<uint64_t>(i64_max)).TryAs<int64_t>(),
              Eq(i64_max));
  EXPECT_TRUE(IsOverflow(Integer(static_cast<uint64_t>(i64_max) + 1)));
  EXPECT_TRUE(IsOverflow(Integer(u64_max)));
  EXPECT_TRUE(IsOverflow(Integer(std::numeric_limits<size_t>::max())));
  EXPECT_THAT(Integer(u64_max).TryAs<uint64_t>(), Eq(std::nullopt));

  EXPECT_THAT(Integer(255).TryAs<uint8_t>(), Eq(uint8_t{255}));
  EXPECT_THAT(Integer(256).TryAs<uint8_t>(), Eq(std::nullopt));
  EXPECT_THAT(Integer(-1).TryAs<uint8_t>(), Eq(std::nullopt));
  EXPECT_THAT(Integer(-128).TryAs<int8_t>(), Eq(int8_t{-128}));
  EXPECT_THAT(Integer(-129).TryAs<int8_t>(), Eq(std::nullopt));
  EXPECT_THAT(Integer(127).TryAs<int8_t>(), Eq(int8_t{127}));
  EXPECT_THAT(Integer(128).TryAs<int8_t>(), Eq(std::nullopt));
}

TEST(NumericTest, ConstexprArithmetic) {
  constexpr Integer expr =
      RoundUpTo(Integer(10) + 20 - 5, 8) / 4;  // 32 / 4 = 8
  constexpr std::optional<int> result = expr.TryAs<int>();
  EXPECT_THAT(result, Eq(8));

  constexpr Integer ovf = Integer(std::numeric_limits<int64_t>::max()) + 1;
  EXPECT_TRUE(IsOverflow(ovf));
}

TEST(NumericTest, AdditionAndSubtraction) {
  constexpr int64_t i64_min = std::numeric_limits<int64_t>::min();
  constexpr int64_t i64_max = std::numeric_limits<int64_t>::max();

  EXPECT_THAT((Integer(i64_max) + 0).TryAs<int64_t>(), Eq(i64_max));
  EXPECT_TRUE(IsOverflow(Integer(i64_max) + 1));
  EXPECT_TRUE(IsOverflow(1 + Integer(i64_max)));
  EXPECT_THAT((Integer(i64_max) + -1).TryAs<int64_t>(), Eq(i64_max - 1));

  EXPECT_THAT((Integer(-i64_max) + 0).TryAs<int64_t>(), Eq(-i64_max));
  EXPECT_TRUE(IsOverflow(Integer(-i64_max) + -1));
  EXPECT_THAT((Integer(-i64_max) + 1).TryAs<int64_t>(), Eq(-i64_max + 1));

  EXPECT_TRUE(IsOverflow(Integer(-i64_max) - 1));
  EXPECT_TRUE(IsOverflow(Integer(i64_max) - -1));
  EXPECT_TRUE(IsOverflow(Integer(-1) - i64_min));
  EXPECT_TRUE(IsOverflow(Integer(0) - i64_min));
  EXPECT_TRUE(IsOverflow(Integer(i64_min) - i64_min));
  EXPECT_THAT((10 - Integer(3)).TryAs<int>(), Eq(7));
}

TEST(NumericTest, UnaryNegation) {
  constexpr int64_t i64_min = std::numeric_limits<int64_t>::min();
  constexpr int64_t i64_max = std::numeric_limits<int64_t>::max();

  EXPECT_THAT((-Integer(0)).TryAs<int>(), Eq(0));
  EXPECT_THAT((-Integer(42)).TryAs<int>(), Eq(-42));
  EXPECT_THAT((-Integer(i64_max)).TryAs<int64_t>(), Eq(-i64_max));
  EXPECT_THAT((-Integer(-i64_max)).TryAs<int64_t>(), Eq(i64_max));
  EXPECT_TRUE(IsOverflow(-Integer(i64_min)));
  EXPECT_THAT((-Integer(std::numeric_limits<int32_t>::min())).TryAs<int64_t>(),
              Eq(int64_t{std::numeric_limits<int32_t>::max()} + 1));
  EXPECT_THAT((-Integer(std::numeric_limits<int32_t>::min())).TryAs<int32_t>(),
              Eq(std::nullopt));
}

TEST(NumericTest, Multiplication) {
  constexpr int64_t i64_min = std::numeric_limits<int64_t>::min();
  constexpr int64_t i64_max = std::numeric_limits<int64_t>::max();

  EXPECT_THAT((Integer(i64_max) * 1).TryAs<int64_t>(), Eq(i64_max));
  EXPECT_THAT((Integer(i64_max) * -1).TryAs<int64_t>(), Eq(-i64_max));
  EXPECT_THAT((Integer(i64_max) * 0).TryAs<int64_t>(), Eq(0));
  EXPECT_TRUE(IsOverflow(Integer(i64_max) * 2));

  EXPECT_THAT((Integer(-i64_max) * -1).TryAs<int64_t>(), Eq(i64_max));
  EXPECT_TRUE(IsOverflow(Integer(i64_min) * 1));
  EXPECT_TRUE(IsOverflow(Integer(i64_min) * 0));
  EXPECT_TRUE(IsOverflow(Integer(-i64_max) * 2));

  EXPECT_THAT((Integer(1LL << 31) * (1LL << 31)).TryAs<int64_t>(),
              Eq(int64_t{1} << 62));
  EXPECT_TRUE(IsOverflow(Integer(1LL << 32) * (1LL << 31)));
  EXPECT_TRUE(IsOverflow(Integer(1LL << 32) * -(1LL << 31)));
  EXPECT_THAT((Integer(1LL << 32) * -(1LL << 30)).TryAs<int64_t>(),
              Eq(-(int64_t{1} << 62)));
}

TEST(NumericTest, DivisionAndModulo) {
  constexpr int64_t i64_min = std::numeric_limits<int64_t>::min();

  EXPECT_THAT((Integer(42) / 5).TryAs<int>(), Eq(8));
  EXPECT_THAT((Integer(42) % 5).TryAs<int>(), Eq(2));
  EXPECT_THAT((100 / Integer(4)).TryAs<int>(), Eq(25));
  EXPECT_THAT((100 % Integer(7)).TryAs<int>(), Eq(2));

  EXPECT_TRUE(IsOverflow(Integer(42) / 0));
  EXPECT_TRUE(IsOverflow(Integer(42) % 0));
  EXPECT_TRUE(IsOverflow(Integer(i64_min) / -1));
  EXPECT_TRUE(IsOverflow(Integer(i64_min) % -1));
  EXPECT_TRUE(IsOverflow(Integer(i64_min) / 2));
  EXPECT_THAT(
      (Integer(-std::numeric_limits<int64_t>::max()) / -1).TryAs<int64_t>(),
      Eq(std::numeric_limits<int64_t>::max()));
}

TEST(NumericTest, CompoundAssignment) {
  Integer x(10);
  x += 5;
  x -= 3;
  x *= Integer(4);
  x /= 6;
  x %= 5;
  EXPECT_THAT(x.TryAs<int>(), Eq(3));

  x += std::numeric_limits<int64_t>::max();
  EXPECT_TRUE(IsOverflow(x));
  x -= 1;
  EXPECT_TRUE(IsOverflow(x));
}

TEST(NumericTest, RoundUpToAndMinMax) {
  constexpr int64_t i64_max = std::numeric_limits<int64_t>::max();

  EXPECT_THAT(RoundUpTo(Integer(0), 8).TryAs<int>(), Eq(0));
  EXPECT_THAT(RoundUpTo(Integer(1), 8).TryAs<int>(), Eq(8));
  EXPECT_THAT(RoundUpTo(Integer(8), 8).TryAs<int>(), Eq(8));
  EXPECT_THAT(RoundUpTo(Integer(9), 8).TryAs<int>(), Eq(16));
  EXPECT_TRUE(IsOverflow(RoundUpTo(Integer(-1), 8)));
  EXPECT_TRUE(IsOverflow(RoundUpTo(Integer(1), 0)));
  EXPECT_TRUE(IsOverflow(RoundUpTo(Integer(1), 3)));
  EXPECT_TRUE(IsOverflow(RoundUpTo(Integer(i64_max), 8)));
  EXPECT_THAT(RoundUpTo(Integer(i64_max - 7), 8).TryAs<int64_t>(),
              Eq(i64_max - 7));

  EXPECT_THAT(Min(Integer(5), Integer(-2)).TryAs<int>(), Eq(-2));
  EXPECT_THAT(Max(Integer(5), Integer(-2)).TryAs<int>(), Eq(5));
  EXPECT_TRUE(IsOverflow(Min(Integer(5), Integer::Overflow())));
  EXPECT_TRUE(IsOverflow(Max(Integer::Overflow(), Integer(5))));
}


}  // namespace
}  // namespace internal
}  // namespace protobuf
}  // namespace google

#include "google/protobuf/port_undef.inc"
