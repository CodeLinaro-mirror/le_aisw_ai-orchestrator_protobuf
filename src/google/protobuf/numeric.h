// Protocol Buffers - Google's data interchange format
// Copyright 2026 Google Inc.  All rights reserved.
//
// Use of this source code is governed by a BSD-style
// license that can be found in the LICENSE file or at
// https://developers.google.com/open-source/licenses/bsd

#ifndef GOOGLE_PROTOBUF_NUMERIC_H__
#define GOOGLE_PROTOBUF_NUMERIC_H__

#include <cstdint>
#include <limits>
#include <optional>
#include <type_traits>

#include "absl/base/config.h"
#include "absl/numeric/bits.h"
#include "absl/numeric/int128.h"
#include "google/protobuf/port.h"

// Must be included last.
#include "google/protobuf/port_def.inc"

namespace google {
namespace protobuf {
namespace internal {

// Overflow-safe, UB-free signed/non-negative 64-bit integer wrapper for
// non-hot-path resource, size, offset, and index arithmetic on untrusted or
// mixed-signedness integer inputs.
//
// Use the `Integer` (`[-INT64_MAX, INT64_MAX]`) or `UInteger` (`[0,
// INT64_MAX]`) aliases below. Both reserve `INT64_MIN` as the sticky overflow
// sentinel (`Overflow()`). Values can only be extracted via fallible
// range-checked casts (`TryAs<T>()` / `FitsIn<T>()`).
//
// Relational operators (`<`, `>`, `==`, etc.) are intentionally omitted so
// callers cannot accidentally bypass an error check on an overflowed value.
//
// Review note: look out for arithmetic performed on raw integers *before*
// entering `Integer` / `UInteger`. These compile silently and bypass overflow
// checking:
//   Integer x = a * b;                // Bad: `a * b` can overflow as int.
//   total += n * sizeof(T);           // Bad: `n * sizeof(T)` is unchecked.
//   Integer x = Integer(a) * b;       // Good: checked multiplication.
//   total += UInteger(n) * sizeof(T); // Good: checked multiplication and add.
template <bool kAllowNegative>
class BasicInteger {
 private:
  template <bool>
  friend class BasicInteger;

  template <typename T>
  using EnableIfIntegral =
      std::enable_if_t<std::is_integral_v<std::decay_t<T>> &&
                       !std::is_same_v<std::remove_cv_t<T>, bool>>;

 public:
  constexpr BasicInteger() = default;

  template <typename T, typename = EnableIfIntegral<T>>
  constexpr BasicInteger(T value) {  // NOLINT(google-explicit-constructor)
    static_assert(sizeof(T) <= 8);
    const std::optional<int64_t> v = TryNarrow<int64_t>(value);
    value_ = (!v.has_value() || (!kAllowNegative && *v < 0)) ? kOverflow : *v;
  }

  // Explicit widening conversion: UInteger -> Integer is always lossless.
  template <bool kOther, std::enable_if_t<kAllowNegative && !kOther, int> = 0>
  constexpr explicit BasicInteger(BasicInteger<kOther> other)
      : value_(other.value_) {}

  // Explicit narrowing conversion: Integer -> UInteger rejects negatives.
  template <bool kOther,
            std::enable_if_t<!kAllowNegative && kOther, int64_t> = 0>
  constexpr explicit BasicInteger(BasicInteger<kOther> other)
      : value_(other.value_ < 0 ? kOverflow : other.value_) {}

  static constexpr BasicInteger Overflow() { return BasicInteger(kOverflow); }

  template <typename T, typename = EnableIfIntegral<T>>
  [[nodiscard]] constexpr std::optional<T> TryAs() const {
    if (IsOverflow()) return std::nullopt;
    return TryNarrow<T>(value_);
  }

  template <typename T, typename = EnableIfIntegral<T>>
  [[nodiscard]] constexpr bool FitsIn() const {
    return TryAs<T>().has_value();
  }

  constexpr BasicInteger operator+() const { return *this; }

  constexpr BasicInteger operator-() const {
    static_assert(kAllowNegative,
                  "Unary minus is not supported on UInteger; convert to "
                  "Integer first.");
    return IsOverflow() ? Overflow() : BasicInteger(-value_);
  }

  constexpr BasicInteger& operator+=(BasicInteger rhs) {
    if (AnyOverflow(*this, rhs)) {
      value_ = kOverflow;
      return *this;
    }
#if ABSL_HAVE_BUILTIN(__builtin_add_overflow)
    if (__builtin_add_overflow(value_, rhs.value_, &value_)) {
      value_ = kOverflow;
    }
#else
    AssignChecked(absl::int128(value_) + rhs.value_);
#endif
    return *this;
  }

  constexpr BasicInteger& operator-=(BasicInteger rhs) {
    if (AnyOverflow(*this, rhs)) {
      value_ = kOverflow;
      return *this;
    }
    if constexpr (!kAllowNegative) {
      // Both operands are in [0, INT64_MAX], so signed overflow is impossible.
      value_ = value_ < rhs.value_ ? kOverflow : value_ - rhs.value_;
    } else {
#if ABSL_HAVE_BUILTIN(__builtin_sub_overflow)
      if (__builtin_sub_overflow(value_, rhs.value_, &value_)) {
        value_ = kOverflow;
      }
#else
      AssignChecked(absl::int128(value_) - rhs.value_);
#endif
    }
    return *this;
  }

  constexpr BasicInteger& operator*=(BasicInteger rhs) {
    if (AnyOverflow(*this, rhs)) {
      value_ = kOverflow;
      return *this;
    }
#if ABSL_HAVE_BUILTIN(__builtin_mul_overflow)
    if (__builtin_mul_overflow(value_, rhs.value_, &value_)) {
      value_ = kOverflow;
    }
#else
    // Max product magnitude is (2^63 - 1)^2 < 2^126 < INT128_MAX.
    AssignChecked(absl::int128(value_) * rhs.value_);
#endif
    return *this;
  }

  constexpr BasicInteger& operator/=(BasicInteger rhs) {
    if (AnyOverflow(*this, rhs) || rhs.value_ == 0) {
      value_ = kOverflow;
      return *this;
    }
    value_ /= rhs.value_;
    return *this;
  }

  constexpr BasicInteger& operator%=(BasicInteger rhs) {
    if (AnyOverflow(*this, rhs) || rhs.value_ == 0) {
      value_ = kOverflow;
      return *this;
    }
    value_ %= rhs.value_;
    return *this;
  }

  friend constexpr BasicInteger operator+(BasicInteger lhs, BasicInteger rhs) {
    return lhs += rhs;
  }
  friend constexpr BasicInteger operator-(BasicInteger lhs, BasicInteger rhs) {
    return lhs -= rhs;
  }
  friend constexpr BasicInteger operator*(BasicInteger lhs, BasicInteger rhs) {
    return lhs *= rhs;
  }
  friend constexpr BasicInteger operator/(BasicInteger lhs, BasicInteger rhs) {
    return lhs /= rhs;
  }
  friend constexpr BasicInteger operator%(BasicInteger lhs, BasicInteger rhs) {
    return lhs %= rhs;
  }

 private:
  static constexpr int64_t kOverflow = std::numeric_limits<int64_t>::min();

  [[nodiscard]] constexpr bool IsOverflow() const {
    if constexpr (!kAllowNegative) {
      return value_ < 0;
    } else {
      return value_ == kOverflow;
    }
  }

  static constexpr bool AnyOverflow(BasicInteger a, BasicInteger b) {
    if constexpr (!kAllowNegative) {
      return (a.value_ | b.value_) < 0;
    } else {
      return a.IsOverflow() || b.IsOverflow();
    }
  }

  constexpr void AssignChecked(absl::int128 v) {
    constexpr int64_t kMin = kAllowNegative ? kOverflow + 1 : 0;
    if (v < kMin || v > std::numeric_limits<int64_t>::max()) {
      value_ = kOverflow;
    } else {
      value_ = static_cast<int64_t>(v);
    }
  }

  int64_t value_ = 0;
};

using Integer = BasicInteger<true>;
using UInteger = BasicInteger<false>;

// Rounds non-negative `n` up to a multiple of `align` (must be a positive power
// of 2). Returns an overflowed value if `n` is negative, `align` is not a
// positive power of 2, or the rounded value overflows.
template <bool kAllowNegative>
constexpr BasicInteger<kAllowNegative> RoundUpTo(BasicInteger<kAllowNegative> n,
                                                 UInteger align) {
  const std::optional<uint64_t> val = n.template TryAs<uint64_t>();
  const std::optional<uint64_t> a = align.TryAs<uint64_t>();
  if (!val.has_value() || !a.has_value() || !absl::has_single_bit(*a)) {
    return BasicInteger<kAllowNegative>::Overflow();
  }
  // Both `val` and `mask` are <= INT64_MAX, so `(*val + mask)` cannot overflow
  // uint64_t; BasicInteger(uint64_t) rejects results > INT64_MAX.
  const uint64_t mask = *a - 1;
  return BasicInteger<kAllowNegative>((*val + mask) & ~mask);
}

// Returns the minimum of `a` and `b`, or overflow if either is overflowed.
template <bool kAllowNegative>
constexpr BasicInteger<kAllowNegative> Min(BasicInteger<kAllowNegative> a,
                                           BasicInteger<kAllowNegative> b) {
  using Result = BasicInteger<kAllowNegative>;
  const std::optional<int64_t> va = a.template TryAs<int64_t>();
  const std::optional<int64_t> vb = b.template TryAs<int64_t>();
  if (!va.has_value() || !vb.has_value()) {
    return Result::Overflow();
  }
  return Result(*va < *vb ? *va : *vb);
}

// Returns the maximum of `a` and `b`, or overflow if either is overflowed.
template <bool kAllowNegative>
constexpr BasicInteger<kAllowNegative> Max(BasicInteger<kAllowNegative> a,
                                           BasicInteger<kAllowNegative> b) {
  using Result = BasicInteger<kAllowNegative>;
  const std::optional<int64_t> va = a.template TryAs<int64_t>();
  const std::optional<int64_t> vb = b.template TryAs<int64_t>();
  if (!va.has_value() || !vb.has_value()) {
    return Result::Overflow();
  }
  return Result(*va > *vb ? *va : *vb);
}

}  // namespace internal
}  // namespace protobuf
}  // namespace google

#include "google/protobuf/port_undef.inc"

#endif  // GOOGLE_PROTOBUF_NUMERIC_H__
