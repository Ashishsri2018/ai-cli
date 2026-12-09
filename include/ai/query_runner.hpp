#pragma once

#include <iostream>
#include <optional>
#include <string>
#include "ai/cli.hpp"
#include "ai/config.hpp"
#include "ai/http_client.hpp"

namespace ai {

class QueryRunner {
public:
    static bool run_single_query(ConfigManager& cm, IHttpClient& http_client, const CliArgs& args);
    static bool doctor(const ConfigManager& cm);
    static bool handle_config_command(ConfigManager& cm, const CliArgs& args, IHttpClient& http_client);
    static bool ensure_working_key(ConfigManager& cm, IHttpClient& http_client,
                                   const std::string& provider_arg, std::istream& in = std::cin);
    static std::optional<std::string> add_custom_provider_interactive(
        ConfigManager& cm, IHttpClient& http_client, std::istream& in = std::cin);
    static void list_provider_models(ConfigManager& cm, IHttpClient& http_client, const std::string& provider_arg);
    static void list_supported_providers(const ConfigManager& cm);
    static void check_provider_quota(ConfigManager& cm, IHttpClient& http_client, const std::string& provider_arg);
};

} // namespace ai
