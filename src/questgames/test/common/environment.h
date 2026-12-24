#pragma once
#include <cstdlib>
namespace venture::environment {
inline const char* getenv(const char* name) { return std::getenv(name); }
}
