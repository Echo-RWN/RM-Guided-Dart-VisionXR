#pragma once

#include <type_traits>

#if defined(__GLIBCXX__) && !defined(_GLIBCXX_VISIONXR_BIT_CAST)
namespace std
{
template <typename To, typename From>
constexpr To bit_cast(const From& from) noexcept
{
  static_assert(sizeof(To) == sizeof(From), "bit_cast size mismatch");
  static_assert(is_trivially_copyable_v<To>, "bit_cast To must be trivially copyable");
  static_assert(is_trivially_copyable_v<From>, "bit_cast From must be trivially copyable");
  return __builtin_bit_cast(To, from);
}
}  // namespace std
#define _GLIBCXX_VISIONXR_BIT_CAST 1
#endif
