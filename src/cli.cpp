#include "ai/cli.hpp"
#include "ai/terminal.hpp"
#include "ai/utils.hpp"
#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <iostream>
#include <poll.h>
#include <unistd.h>
#include <vector>

namespace ai {

namespace {

bool is_known_flag(const std::string& arg) {
    static const std::vector<std::string> flags = {
        "-h", "--help", "-v", "--version", "-l", "--list", "-p", "--provider",
        "-m", "--model", "--models", "--list-models", "-s", "--system", "-t",
        "--temperature", "--ua", "--user-agent", "-q", "--quota", "--balance", "-u", "--usage", "-c",
        "--chat", "--no-stream", "--raw", "--no-color", "--set", "--del",
        "--file", "--image", "--out", "--session", "--timeout", "--max-tokens",
        "--json", "--dry-run", "--doctor", "--concise", "--completion", "--"
    };
    return std::find(flags.begin(), flags.end(), arg) != flags.end();
}

bool parse_number(const std::string& text, double& out, double min_value, double max_value) {
    if (text.empty()) return false;
    char* end = nullptr;
    errno = 0;
    double value = std::strtod(text.c_str(), &end);
    if (end != text.c_str() + text.size() || errno == ERANGE ||
        !std::isfinite(value) || value < min_value || value > max_value) {
        return false;
    }
    out = value;
    return true;
}

bool parse_int(const std::string& text, int& out, int min_value, int max_value) {
    if (text.empty()) return false;
    char* end = nullptr;
    errno = 0;
    long value = std::strtol(text.c_str(), &end, 10);
    if (end != text.c_str() + text.size() || errno == ERANGE ||
        value < min_value || value > max_value) {
        return false;
    }
    out = static_cast<int>(value);
    return true;
}

void append_query(CliArgs& args, const std::string& arg) {
    if (!args.query.empty()) args.query += " ";
    args.query += arg;
}

void read_stdin_if_piped(CliArgs& args) {
    if (term::is_stdin_tty()) return;

    constexpr size_t kMaxStdinBytes = 1024 * 1024;
    constexpr int kStdinWaitMs = 10000;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(kStdinWaitMs);
    char buffer[8192];
    pollfd pfd{STDIN_FILENO, POLLIN, 0};
    while (args.stdin_content.size() < kMaxStdinBytes) {
        const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
            deadline - std::chrono::steady_clock::now()).count();
        if (remaining <= 0) break;
        const int ready = ::poll(&pfd, 1, static_cast<int>(remaining));
        if (ready < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (ready == 0) break;
        const size_t capacity = std::min(sizeof(buffer), kMaxStdinBytes - args.stdin_content.size());
        ssize_t count = ::read(STDIN_FILENO, buffer, capacity);
        if (count < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (count == 0) break;
        args.stdin_content.append(buffer, static_cast<size_t>(count));
    }
}

void parse_set_flag(int argc, char* argv[], int& i, CliArgs& args) {
    args.mode = CliMode::SetConfig;
    if (i + 1 < argc && !is_known_flag(argv[i + 1])) {
        args.config_subcommand = argv[++i];
        while (i + 1 < argc && !is_known_flag(argv[i + 1])) {
            args.config_args.push_back(argv[++i]);
        }
    }
}

void parse_del_flag(int argc, char* argv[], int& i, CliArgs& args) {
    args.mode = CliMode::DelConfig;
    if (i + 1 < argc && !is_known_flag(argv[i + 1])) {
        args.config_subcommand = argv[++i];
        while (i + 1 < argc && !is_known_flag(argv[i + 1])) {
            args.config_args.push_back(argv[++i]);
        }
    }
}

bool has_value(int argc, char* argv[], int i) {
    return i + 1 < argc && !is_known_flag(argv[i + 1]);
}

} // namespace

CliArgs CliParser::parse(int argc, char* argv[]) {
    CliArgs args;
    bool force_chat = false;
    bool list_providers = false;
    bool list_models = false;
    bool show_system = false;
    bool show_temperature = false;
    bool show_user_agent = false;
    bool end_of_options = false;

    for (int i = 1; i < argc; ++i) {
        std::string arg = argv[i];
        if (end_of_options) {
            append_query(args, arg);
            continue;
        }
        if (arg == "--") { end_of_options = true; continue; }

        if (arg == "-h" || arg == "--help") { args.mode = CliMode::Help; return args; }
        if (arg == "-v" || arg == "--version") { args.mode = CliMode::Version; return args; }
        if (arg == "-l" || arg == "--list") { args.mode = CliMode::ListConfig; return args; }
        if (arg == "--set") { parse_set_flag(argc, argv, i, args); return args; }
        if (arg == "--del") { parse_del_flag(argc, argv, i, args); return args; }

        if (arg == "--models" || arg == "--list-models" ||
            (arg == "models" && argc == 2)) {
            list_models = true;
            if (has_value(argc, argv, i)) args.provider = argv[++i];
            continue;
        }
        if (arg == "-p" || arg == "--provider") {
            if (has_value(argc, argv, i)) args.provider = argv[++i];
            else list_providers = true;
            continue;
        }
        if (arg == "-m" || arg == "--model") {
            if (has_value(argc, argv, i)) args.model = argv[++i];
            else list_models = true;
            continue;
        }
        if (arg == "-s" || arg == "--system") {
            if (has_value(argc, argv, i)) {
                args.system_prompt = argv[++i];
                args.has_system_prompt = true;
            } else show_system = true;
            continue;
        }
        if (arg == "-t" || arg == "--temperature") {
            if (has_value(argc, argv, i)) {
                std::string value = argv[++i];
                if (!parse_number(value, args.temperature, 0.0, 2.0)) {
                    args.error_message = "Invalid temperature '" + value + "'. Use a number between 0 and 2.";
                    args.mode = CliMode::Error;
                    return args;
                }
                args.has_temperature = true;
            } else show_temperature = true;
            continue;
        }
        if (arg == "--ua" || arg == "--user-agent") {
            if (has_value(argc, argv, i)) {
                args.user_agent = argv[++i];
                args.has_user_agent = true;
            } else show_user_agent = true;
            continue;
        }
        if (arg == "-q" || arg == "--quota" || arg == "--balance") {
            args.mode = CliMode::CheckQuota;
            if (has_value(argc, argv, i)) args.provider = argv[++i];
            continue;
        }
        if (arg == "--doctor") { args.mode = CliMode::Doctor; continue; }
        if (arg == "-u" || arg == "--usage") { args.show_usage = true; continue; }
        if (arg == "--json") { args.json_output = true; continue; }
        if (arg == "--dry-run") { args.dry_run = true; continue; }
        if (arg == "--concise") { args.concise = true; continue; }
        if (arg == "-c" || arg == "--chat") { force_chat = true; continue; }
        if (arg == "--no-stream") { args.stream = false; continue; }
        if (arg == "--raw") { args.color = false; args.markdown = false; continue; }
        if (arg == "--no-color") { args.color = false; continue; }
        if (arg == "--file") {
            if (!has_value(argc, argv, i)) {
                args.error_message = "--file requires a path.";
                args.mode = CliMode::Error;
                return args;
            }
            args.file_path = argv[++i];
            continue;
        }
        if (arg == "--image") {
            if (!has_value(argc, argv, i)) {
                args.error_message = "--image requires a path.";
                args.mode = CliMode::Error;
                return args;
            }
            args.image_paths.push_back(argv[++i]);
            continue;
        }
        if (arg == "--out") {
            if (!has_value(argc, argv, i)) {
                args.error_message = "--out requires a file path.";
                args.mode = CliMode::Error;
                return args;
            }
            args.output_path = argv[++i];
            continue;
        }
        if (arg == "--max-tokens") {
            if (!has_value(argc, argv, i)) {
                args.error_message = "--max-tokens requires a number.";
                args.mode = CliMode::Error;
                return args;
            }
            std::string value = argv[++i];
            if (!parse_int(value, args.max_tokens, 1, 1000000)) {
                args.error_message = "Invalid max-tokens '" + value + "'. Use 1..1000000.";
                args.mode = CliMode::Error;
                return args;
            }
            continue;
        }
        if (arg == "--session") {
            if (!has_value(argc, argv, i)) {
                args.error_message = "--session requires a name.";
                args.mode = CliMode::Error;
                return args;
            }
            args.session_name = argv[++i];
            continue;
        }
        if (arg == "--timeout") {
            if (!has_value(argc, argv, i)) {
                args.error_message = "--timeout requires a number of seconds.";
                args.mode = CliMode::Error;
                return args;
            }
            std::string value = argv[++i];
            double seconds = 0.0;
            if (!parse_number(value, seconds, 1.0, 86400.0)) {
                args.error_message = "Invalid timeout '" + value + "'. Use a number between 1 and 86400.";
                args.mode = CliMode::Error;
                return args;
            }
            args.timeout_sec = static_cast<int>(seconds);
            continue;
        }
        if (arg == "--completion") {
            if (!has_value(argc, argv, i)) {
                args.error_message = "--completion requires bash, zsh or fish.";
                args.mode = CliMode::Error;
                return args;
            }
            args.completion_shell = utils::to_lower(argv[++i]);
            continue;
        }

        if (!arg.empty() && arg[0] == '-') {
            args.error_message = "Unknown option: " + arg + " (use -- to pass arguments starting with '-')";
            args.mode = CliMode::Error;
            return args;
        }
        append_query(args, arg);
    }

    if (!args.completion_shell.empty()) {
        if (args.completion_shell != "bash" && args.completion_shell != "zsh" && args.completion_shell != "fish") {
            args.error_message = "Unsupported shell '" + args.completion_shell + "'. Use bash, zsh or fish.";
            args.mode = CliMode::Error;
        } else {
            args.mode = CliMode::Completion;
        }
        return args;
    }

    if (list_providers) { args.mode = CliMode::ListProviders; return args; }
    if (list_models) { args.mode = CliMode::ListModels; return args; }
    if (show_system) { args.mode = CliMode::ShowSystemPrompt; return args; }
    if (show_temperature) { args.mode = CliMode::ShowTemperature; return args; }
    if (show_user_agent) { args.mode = CliMode::ShowUserAgent; return args; }
    if (args.mode == CliMode::CheckQuota || args.mode == CliMode::Doctor) return args;

    if (!force_chat && args.session_name.empty()) read_stdin_if_piped(args);

    if (args.query.empty() && args.stdin_content.empty() && args.file_path.empty()) {
        if (args.has_system_prompt) args.mode = CliMode::SetSystemPrompt;
        else if (args.has_temperature) args.mode = CliMode::SetTemperature;
        else if (args.has_user_agent) args.mode = CliMode::SetUserAgent;
        else args.mode = CliMode::Chat;
    } else {
        args.mode = CliMode::Query;
    }
    return args;
}

std::string CliParser::concise_system_prompt() {
    return "Answer concisely and directly. No greetings, filler, or restating the question. "
           "Give the shortest complete answer; use bullets only when they add clarity.";
}

} // namespace ai
