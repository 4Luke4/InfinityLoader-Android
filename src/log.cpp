// SPDX-License-Identifier: LicenseRef-InfinityLoader-Android-Source-Available
//
// log.cpp - logcat on Android, stderr everywhere else.
#include "infinityloader/log.h"

#include <cstdarg>
#include <cstdio>

// IL_LOG_STDERR forces the stderr path on Android too (static qemu test builds, see
// CMakeLists.txt).
#if defined(__ANDROID__) && !defined(IL_LOG_STDERR)
#include <android/log.h>
#endif

namespace il {

namespace {
constexpr const char* kTag = "InfinityLoader";
}  // namespace

void log(LogLevel level, const char* fmt, ...) noexcept {
    va_list args;
    va_start(args, fmt);
#if defined(__ANDROID__) && !defined(IL_LOG_STDERR)
    // Map our levels onto Android's priorities. logcat filters by these, so
    // `adb logcat InfinityLoader:W *:S` shows only warnings and errors.
    int priority = ANDROID_LOG_INFO;
    switch (level) {
        case LogLevel::Debug:
            priority = ANDROID_LOG_DEBUG;
            break;
        case LogLevel::Info:
            priority = ANDROID_LOG_INFO;
            break;
        case LogLevel::Warn:
            priority = ANDROID_LOG_WARN;
            break;
        case LogLevel::Error:
            priority = ANDROID_LOG_ERROR;
            break;
    }
    __android_log_vprint(priority, kTag, fmt, args);
#else
    const char* label = "I";
    switch (level) {
        case LogLevel::Debug:
            label = "D";
            break;
        case LogLevel::Info:
            label = "I";
            break;
        case LogLevel::Warn:
            label = "W";
            break;
        case LogLevel::Error:
            label = "E";
            break;
    }
    std::fprintf(stderr, "%s/%s: ", label, kTag);
    std::vfprintf(stderr, fmt, args);
    std::fputc('\n', stderr);
#endif
    va_end(args);
}

}  // namespace il
