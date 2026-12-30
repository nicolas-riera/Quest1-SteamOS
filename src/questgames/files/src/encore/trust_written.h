// trust_written.h: whether the certificates of trust_roots.h are all there. The Java code that writes them says in the log alone that it could not.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

namespace encore {
// Each certificate of the bundle has two files in the folder: OpenSSL's name for it, and the name that it had before OpenSSL 1.
inline bool trust_written(const std::filesystem::path& bundle, const std::filesystem::path& folder) {
  std::ifstream in(bundle);
  std::ptrdiff_t certificates = 0;
  for (std::string line; std::getline(in, line);) certificates += line == "-----END CERTIFICATE-----";
  std::error_code ec;
  std::filesystem::directory_iterator files(folder, ec);
  if (ec || !certificates) return false;
  const auto whole = std::count_if(begin(files), end(files), [](const auto& f) {
    std::error_code no;
    return f.is_regular_file(no) && f.file_size(no) > 0 && !no;
  });
  return whole == 2 * certificates;
}
}  // namespace encore
