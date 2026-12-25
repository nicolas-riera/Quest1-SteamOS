// Whether this headset keeps our logs: its one switch, `quest1-log on|off` and "Logs" on SteamVR's "Oculus Quest" page (device/q1-log.py).
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once

#include <fstream>
#include <sstream>
#include <string>

namespace encore {
// false only when the last "log=" line says off, as our Vulkan layer reads it (src/vklayer-steamvr/quest1_logcap.h)
inline bool logs_wanted(const char* conf = "/etc/quest1/log.conf") {
  std::ifstream in(conf);
  bool on = true;
  for (std::string line; std::getline(in, line);) {
    const auto equals = line.find('=');
    if (equals == line.npos) continue;
    std::string key, value;
    std::istringstream(line.substr(0, equals)) >> key;
    std::istringstream(line.substr(equals + 1)) >> value;
    if (key == "log") on = value != "off";
  }
  return on;
}
}  // namespace encore
