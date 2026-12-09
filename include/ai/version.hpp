#pragma once

#include <string>

namespace ai {

inline constexpr const char* kVersion = "2.1.1";

inline std::string default_user_agent() {
    return std::string("ai-cli/") + kVersion;
}

} // namespace ai
