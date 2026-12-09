// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// log.h - tiny printf-style logger.
//
// On Android the messages go to logcat (`adb logcat -s InfinityLoader`), which is
// the only reliable diagnostic channel inside a game process. On the host (unit
// tests, CI) they go to stderr so test failures are readable.
#pragma once

namespace il {

enum class LogLevel { Debug, Info, Warn, Error };

/// printf-style logging. The format attribute lets the compiler type-check
/// every call site (-Wformat), which matters because a wrong specifier in a
/// logger running inside a hook can crash the game.
void log(LogLevel level, const char* fmt, ...) noexcept __attribute__((format(printf, 2, 3)));

}  // namespace il

#define IL_LOGD(...) ::il::log(::il::LogLevel::Debug, __VA_ARGS__)
#define IL_LOGI(...) ::il::log(::il::LogLevel::Info, __VA_ARGS__)
#define IL_LOGW(...) ::il::log(::il::LogLevel::Warn, __VA_ARGS__)
#define IL_LOGE(...) ::il::log(::il::LogLevel::Error, __VA_ARGS__)
