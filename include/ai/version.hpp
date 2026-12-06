#pragma once

#include <string>

namespace ai {

inline constexpr const char* kVersion = "1.7.0";

inline std::string default_user_agent() {
    return std::string("ai-cli/") + kVersion;
}

} // namespace ai
