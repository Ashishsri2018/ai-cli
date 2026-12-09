#pragma once

#include <string>
#include <vector>
#include <optional>

namespace ai {

enum class CliMode {
    Query,
    Chat,
    SetConfig,
    DelConfig,
    ListConfig,
    ListModels,
    ListProviders,
    ShowSystemPrompt,
    SetSystemPrompt,
    ShowTemperature,
    SetTemperature,
    ShowUserAgent,
    SetUserAgent,
    AddProvider,
    CheckQuota,
    Doctor,
    Completion,
    Help,
    Version,
    Error
};

struct CliArgs {
    CliMode mode{CliMode::Query};
    std::string query;
    std::string stdin_content;
    std::string provider;
    std::string model;
    std::string system_prompt;
    bool has_system_prompt{false};
    std::string user_agent;
    bool has_user_agent{false};
    double temperature{0.7};
    bool has_temperature{false};
    bool stream{true};
    bool color{true};
    bool markdown{true};
    bool show_usage{false};
    std::string file_path;
    std::vector<std::string> image_paths;
    std::string output_path;
    std::string session_name;
    std::string completion_shell;
    int timeout_sec{0};
    int max_tokens{0};
    bool json_output{false};
    bool dry_run{false};
    bool concise{false};

    std::string config_subcommand;
    std::vector<std::string> config_args;
    std::string error_message;
};

class CliParser {
public:
    static CliArgs parse(int argc, char* argv[]);
    static std::string concise_system_prompt();
};

} // namespace ai
