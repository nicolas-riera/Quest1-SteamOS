#pragma once
#include <cstdio>
#include <format>
namespace venture::log {
template <class... A>
void info(const char* area, std::format_string<A...> f, A&&... a) {
  std::printf("%s: %s\n", area, std::format(f, std::forward<A>(a)...).c_str());
}
template <class... A>
void warn(const char* area, std::format_string<A...> f, A&&... a) {
  std::printf("%s: WARNING %s\n", area, std::format(f, std::forward<A>(a)...).c_str());
}
}  // namespace venture::log
