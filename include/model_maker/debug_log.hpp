#pragma once

#include <cstdio>
#include <cstdlib>

namespace mm {

// Tani gunlukleri (model-maker-*.log) yalnizca MODEL_MAKER_DEBUG_LOG ortam
// degiskeni tanimliysa yazilir. Varsayilan kapali: normal kullanimda her
// tiklamada calisma klasorune dosya yazilmaz.
inline bool debugLogEnabled() noexcept {
    static const bool enabled = std::getenv("MODEL_MAKER_DEBUG_LOG") != nullptr;
    return enabled;
}

inline std::FILE* openDebugLog(const char* path, const char* mode) noexcept {
    return debugLogEnabled() ? std::fopen(path, mode) : nullptr;
}

} // namespace mm
