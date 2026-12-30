// trust_roots.h: the certificates that a game's own OpenSSL trusts, written once (patches/59-trust-once.patch, docs/quest-games.md, "What a game's
// Java costs at its start").
//
// Venture's Java half writes them for each start: it reads Java's 118 certificates three times, one by one, and writes 237 files, in Java code that
// has just started and is not compiled yet: 2 to 3.5 s (2026-12-28). encore-setup.py gives that method another name (ONCE there) and puts a native
// one in its place, this one: the work is done by the other when Java's certificates or the engine have changed, or the game has removed a file.
// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <jni.h>

#include <filesystem>
#include <string>

#include "encore/trust_written.h"
#include "common/log.h"
#include "common/paths.h"
#include "core/process.h"
#include "encore/known_answer.h"
#include "java/support_files.h"

namespace encore {
class TrustRoots {
 public:
  // Before RuntimeEnvironment.configure(). Another Java half, without the change: it does the work each time, as Venture does.
  static void once(JNIEnv* env, jclass runtime) {
    if (!env->GetStaticMethodID(runtime, kWork, kKind)) return env->ExceptionClear();
    const JNINativeMethod method{const_cast<char*>("installNativeOpenSslCaBundle"), const_cast<char*>(kKind), reinterpret_cast<void*>(&install)};
    if (env->RegisterNatives(runtime, &method, 1) != JNI_OK) env->ExceptionClear();
  }

 private:
  static constexpr const char* kWork = "encoreWriteTrust";
  static constexpr const char* kKind = "(Lcom/venture/runtime/RuntimeEnvironment;)V";
  static void JNICALL install(JNIEnv* env, jclass runtime, jobject environment) {
    namespace paths = venture::paths;
    const auto& c = venture::process_config();
    const auto java = venture::java::support_files();
    const auto bundle = paths::utf8(c.guest_cache_dir / "venture-ca-bundle.pem"), folder = paths::utf8(c.guest_cache_dir / "venture-native-cacerts");
    const auto guest = "/data/data/" + c.package + "/cache/venture-ca-bundle.pem";
    const KnownAnswer known(c.cache_dir / "java" / "encore-known-trust", c.package,
                            {paths::utf8(java.framework), paths::utf8(java.home / "lib/security/cacerts")});
    if (known.answer()) {
      const auto os = env->FindClass("android/system/Os");
      const auto set = os ? env->GetStaticMethodID(os, "setenv", "(Ljava/lang/String;Ljava/lang/String;Z)V") : nullptr;
      const auto name = set ? env->NewStringUTF("SSL_CERT_FILE") : nullptr;
      const auto value = name ? env->NewStringUTF(guest.c_str()) : nullptr;
      if (value) env->CallStaticVoidMethod(os, set, name, value, JNI_TRUE);
      if (!env->ExceptionCheck()) return venture::log::info("java", "Native TLS trust: as it was written for an earlier start");
      env->ExceptionClear();
    }
    env->CallStaticVoidMethod(runtime, env->GetStaticMethodID(runtime, kWork, kKind), environment);
    if (!env->ExceptionCheck() && trust_written(bundle, folder)) known.keep({0, {}}, bundle, folder);
  }
};
}  // namespace encore
