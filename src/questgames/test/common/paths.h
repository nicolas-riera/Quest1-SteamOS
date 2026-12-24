#pragma once
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <string_view>
namespace venture::paths {
inline std::filesystem::path data_dir() { return std::getenv("DATA"); }
inline void atomic_write(const std::filesystem::path& file, std::string_view bytes) { std::ofstream(file) << bytes; }
}  // namespace venture::paths
