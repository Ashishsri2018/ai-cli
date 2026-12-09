#include "ai/query_runner.hpp"
#include "ai/provider.hpp"
#include "ai/terminal.hpp"
#include "ai/utils.hpp"
#include <iostream>
#include <cmath>
#include <cctype>
#include <sys/stat.h>
#include <algorithm>

namespace ai {

namespace {

bool valid_custom_provider_name(const std::string& name) {
    if (name.empty()) return false;
    for (char c : name) {
        unsigned char value = static_cast<unsigned char>(c);
        if (!std::isalnum(value) && c != '-' && c != '_' && c != '.') return false;
    }
    return true;
}

bool reserved_provider_name(const std::string& name) {
    static const std::vector<std::string> builtins = {
        "google", "openai", "anthropic", "groq", "deepseek", "ollama", "openrouter", "custom"
    };
    std::string normalized = ConfigManager::normalize_provider(name);
    return std::find(builtins.begin(), builtins.end(), normalized) != builtins.end();
}

bool read_answer(std::istream& in, const std::string& prompt, std::string& out, bool secret = false) {
    if (&in == &std::cin) {
        if (!term::is_stdin_tty()) {
            std::cout << prompt;
            std::cout.flush();
            return static_cast<bool>(std::getline(in, out));
        }
        return secret ? term::read_secret_line(prompt, out) : term::read_line(prompt, out);
    }
    std::cout << prompt;
    std::cout.flush();
    return static_cast<bool>(std::getline(in, out));
}

bool read_optional_limit(std::istream& in, const std::string& prompt, int& out, bool& cancelled) {
    std::string text;
    while (true) {
        if (!read_answer(in, prompt, text)) {
            cancelled = true;
            return false;
        }
        text = utils::trim(text);
        if (text.empty()) {
            out = 0;
            return true;
        }
        if (utils::parse_int(text, out, 1, 10000000)) return true;
        term::print_error("Enter a whole number between 1 and 10000000, or leave blank.");
    }
}

bool save_or_error(ConfigManager& cm) {
    if (cm.save()) return true;
    term::print_error("Could not write configuration ('" + utils::get_config_file_path() + "'). Changes were not saved.");
    return false;
}

void handle_list_config(const ConfigManager& cm) {
    const auto& cfg = cm.get_config();
    std::cout << term::colorize("=== AI CLI Configuration ===", term::Color::Bold) << "\n";
    std::cout << "Config File      : " << term::colorize(utils::get_config_file_path(), term::Color::Dim) << "\n";
    std::cout << "Default Provider : " << term::colorize(cfg.default_provider, term::Color::Cyan) << "\n";
    std::cout << "Default System Prompt: " << (cfg.system_prompt.empty() ? term::colorize("(none)", term::Color::Dim) : term::colorize("\"" + cfg.system_prompt + "\"", term::Color::Green)) << "\n";
    std::cout << "User-Agent      : " << term::colorize(cm.get_user_agent(), term::Color::Cyan)
              << (cfg.user_agent.empty() ? term::colorize(" (default)", term::Color::Dim) : "") << "\n";
    std::cout << "Default Temperature: " << term::colorize(std::to_string(cfg.temperature), term::Color::Cyan) << "\n";
    std::cout << "Max Tokens      : " << term::colorize(std::to_string(cfg.max_tokens), term::Color::Cyan) << "\n";
    std::cout << "Max History     : " << term::colorize(std::to_string(cfg.max_history), term::Color::Cyan) << "\n";

    auto providers = cm.get_configured_providers();
    std::cout << "\n" << term::colorize("Providers:", term::Color::Yellow) << "\n";
    if (providers.empty()) {
        std::cout << "  (none configured; add one with "
                  << term::colorize("ai --add-provider", term::Color::Cyan) << ")\n";
    }
    for (const auto& name : providers) {
        bool is_default = name == cfg.default_provider;
        bool is_custom = cm.is_custom_provider(name);
        std::string line = is_default ? "* " : "- ";
        line += name;
        if (is_custom) line += " (custom)";
        std::string model = cm.get_default_model(name);
        if (!model.empty() && model != "default") line += ", model=" + model;
        auto endpoint = cm.get_custom_endpoint(name);
        if (!endpoint) endpoint = cm.get_custom_provider_base_url(name);
        if (endpoint && !endpoint->empty()) line += ", base_url=" + utils::redact_secrets(*endpoint);
        auto key_it = cfg.api_keys.find(name);
        bool has_key = key_it != cfg.api_keys.end() && !key_it->second.empty();
        line += has_key ? ", key=<encrypted>" : ", key=(none)";
        if (is_default) line += " (default)";
        std::cout << term::colorize(line, is_default ? term::Color::Green : term::Color::Default) << "\n";

        auto model_limits = cm.get_custom_provider_model_limits(name);
        for (const auto& [model_name, limits] : model_limits) {
            if (limits.empty()) continue;
            std::cout << "      limits[" << model_name << "]:";
            bool first = true;
            auto add_limit = [&](const char* label, int value) {
                if (value <= 0) return;
                std::cout << (first ? " " : ", ") << label << "=" << value;
                first = false;
            };
            add_limit("context", limits.context);
            add_limit("input", limits.input);
            add_limit("output", limits.output);
            std::cout << "\n";
        }
    }
    std::cout << "\n" << term::colorize("Edit providers in config.json; keys stay encrypted. "
                                        "Environment variables are still used when no key is stored.",
                                        term::Color::Dim) << "\n";
}

bool handle_set_config(ConfigManager& cm, const CliArgs& args, IHttpClient& http_client) {
    std::string sub = args.config_subcommand;
    if (sub == "api" && args.config_args.size() >= 2) {
        std::string a1 = args.config_args[0], a2 = args.config_args[1], key, prov;
        auto is_prov = [&cm](const std::string& s) {
            for (const auto& p : ProviderFactory::get_supported_providers(cm)) {
                if (utils::to_lower(p) == utils::to_lower(s)) return true;
            }
            return false;
        };
        if (is_prov(a2) && !is_prov(a1)) { key = a1; prov = a2; }
        else if (is_prov(a1) && !is_prov(a2)) { prov = a1; key = a2; }
        else if (a1.find("sk-") == 0 || a1.find("AIza") == 0 || a1.size() > 20) { key = a1; prov = a2; }
        else { prov = a1; key = a2; }
        cm.set_api_key(prov, key);
        if (!save_or_error(cm)) return false;
        term::print_success("Saved API key for provider '" + ConfigManager::normalize_provider(prov) + "'");
    } else if ((sub == "default-provider" || sub == "provider") && !args.config_args.empty()) {
        std::string prov = ConfigManager::normalize_provider(args.config_args[0]);
        if (!QueryRunner::ensure_working_key(cm, http_client, prov)) return false;
        cm.set_default_provider(prov);
        if (!save_or_error(cm)) return false;
        term::print_success("Updated default provider to '" + prov + "'");
    } else if ((sub == "default-model" || sub == "model") && !args.config_args.empty()) {
        std::string model = args.config_args[0];
        std::string prov = (args.config_args.size() > 1) ? args.config_args[1] : cm.get_default_provider();
        cm.set_default_model(prov, model);
        if (!save_or_error(cm)) return false;
        term::print_success("Updated default model for '" + prov + "' to '" + model + "'");
    } else if ((sub == "system" || sub == "prompt") && !args.config_args.empty()) {
        cm.set_system_prompt(args.config_args[0]);
        if (!save_or_error(cm)) return false;
        term::print_success("Updated default system prompt to: \"" + args.config_args[0] + "\"");
    } else if ((sub == "temperature" || sub == "temp") && !args.config_args.empty()) {
        double value = 0.0;
        if (!utils::parse_double(args.config_args[0], value, 0.0, 2.0)) {
            term::print_error("Invalid temperature. Use a number between 0 and 2.");
            return false;
        }
        cm.set_temperature(value);
        if (!save_or_error(cm)) return false;
        term::print_success("Updated default temperature to " + std::to_string(value));
    } else if ((sub == "max-tokens" || sub == "max_tokens") && !args.config_args.empty()) {
        int value = 0;
        if (!utils::parse_int(args.config_args[0], value, 1, 1000000)) {
            term::print_error("Invalid max-tokens. Use a number between 1 and 1000000.");
            return false;
        }
        cm.set_max_tokens(value);
        if (!save_or_error(cm)) return false;
        term::print_success("Updated max tokens to " + std::to_string(value));
    } else if ((sub == "max-history" || sub == "max_history") && !args.config_args.empty()) {
        int value = 0;
        if (!utils::parse_int(args.config_args[0], value, 1, 10000)) {
            term::print_error("Invalid max-history. Use a number between 1 and 10000.");
            return false;
        }
        cm.set_max_history(value);
        if (!save_or_error(cm)) return false;
        term::print_success("Updated history limit to " + std::to_string(value));
    } else if (sub == "endpoint" && args.config_args.size() >= 2) {
        cm.set_custom_endpoint(args.config_args[0], args.config_args[1]);
        if (!save_or_error(cm)) return false;
        term::print_success("Updated custom endpoint for '" + args.config_args[0] + "'");
    } else {
        term::print_error("Usage: ai --set api <key> <provider> | ai --set model <name> [provider] | ai --set provider <name> | ai --set system <prompt> | ai --set temp <val> | ai --set max-tokens <n> | ai --set max-history <n> | ai --set endpoint <url> <provider>");
        return false;
    }
    return true;
}

bool handle_del_config(ConfigManager& cm, const CliArgs& args) {
    std::string sub = args.config_subcommand;
    if (sub == "api" && !args.config_args.empty()) {
        if (cm.delete_api_key(args.config_args[0])) {
            if (!save_or_error(cm)) return false;
            term::print_success("Deleted API key for provider '" + args.config_args[0] + "'");
        } else {
            term::print_error("No API key found for provider '" + args.config_args[0] + "'");
            return false;
        }
    } else if (sub == "system" || sub == "prompt") {
        cm.set_system_prompt("");
        if (!save_or_error(cm)) return false;
        term::print_success("Cleared default system prompt.");
    } else if (sub == "endpoint" && !args.config_args.empty()) {
        cm.set_custom_endpoint(args.config_args[0], "");
        if (!save_or_error(cm)) return false;
        term::print_success("Cleared custom endpoint for '" + args.config_args[0] + "'");
    } else if (sub == "provider" && !args.config_args.empty()) {
        std::string prov = ConfigManager::normalize_provider(args.config_args[0]);
        if (!cm.delete_custom_provider(prov)) {
            term::print_error("No custom provider named '" + prov + "'");
            return false;
        }
        if (!save_or_error(cm)) return false;
        term::print_success("Deleted custom provider '" + prov + "'");
    } else {
        term::print_error("Usage: ai --del api <provider> | ai --del system | ai --del endpoint <provider> | ai --del provider <name>");
        return false;
    }
    return true;
}

} // namespace

bool QueryRunner::ensure_working_key(ConfigManager& cm, IHttpClient& http_client,
                                     const std::string& provider_arg, std::istream& in) {
    const std::string prov = ConfigManager::normalize_provider(provider_arg);
    auto verify = [&](const std::string& key) {
        auto probe = ProviderFactory::create(cm, prov);
        return probe && probe->check_quota(http_client, key).success;
    };

    if (!ProviderFactory::create(cm, prov)) {
        term::print_error("Unsupported provider: " + prov);
        return false;
    }

    if (cm.is_custom_provider(prov)) {
        if (!cm.get_api_key(prov)) {
            term::print_info("Custom provider '" + prov + "' has no API key; keyless endpoints are allowed.");
        }
        return true;
    }

    auto stored = cm.get_api_key(prov);
    if (!stored && prov == "ollama" && verify("")) return true;
    if (stored && !stored->empty() && verify(*stored)) return true;
    if (stored && !stored->empty()) term::print_info("Stored API key for '" + prov + "' is not working.");
    else term::print_info("No stored API key for '" + prov + "'.");

    std::string key;
    bool read_ok = false;
    if (&in == &std::cin) {
        read_ok = term::read_secret_line("Enter an API key for " + prov + " (blank to cancel): ", key);
    } else {
        std::cout << term::colorize("Enter an API key for " + prov + " (blank to cancel): ", term::Color::Cyan);
        std::cout.flush();
        read_ok = static_cast<bool>(std::getline(in, key));
    }
    if (!read_ok) {
        term::print_info("Provider unchanged.");
        return false;
    }
    key = utils::trim(key);
    if (key.empty()) {
        term::print_info("Provider unchanged.");
        return false;
    }
    if (!verify(key)) {
        term::print_error("API key for '" + prov + "' could not be verified. Provider unchanged.");
        return false;
    }

    cm.set_api_key(prov, key);
    if (!cm.save()) {
        term::print_error("Could not save API key for '" + prov + "'. Provider unchanged.");
        return false;
    }
    term::print_success("Saved and verified API key for '" + prov + "'.");
    return true;
}

std::optional<std::string> QueryRunner::add_custom_provider_interactive(
    ConfigManager& cm, IHttpClient& /*http_client*/, std::istream& in) {
    if (!cm.load_ok()) {
        term::print_error("Configuration is invalid; fix or remove " +
                          utils::get_config_file_path() + " first.");
        return std::nullopt;
    }

    auto cancel = []() -> std::optional<std::string> {
        term::print_info("Cancelled; no changes saved.");
        return std::nullopt;
    };

    std::cout << "\n" << term::colorize("Add OpenAI-compatible provider", term::Color::Bold) << "\n"
              << term::colorize("Press Ctrl-D at any prompt to cancel.", term::Color::Dim) << "\n";

    std::string name;
    while (true) {
        std::string raw;
        if (!read_answer(in, term::colorize("Provider name: ", term::Color::Cyan), raw)) return cancel();
        name = utils::to_lower(utils::trim(raw));
        if (name.empty()) {
            term::print_error("Provider name is required.");
            continue;
        }
        if (!valid_custom_provider_name(name)) {
            term::print_error("Use only letters, digits, '.', '-' and '_'.");
            continue;
        }
        if (reserved_provider_name(name)) {
            term::print_error("'" + name + "' is a built-in provider name; choose another.");
            continue;
        }
        if (cm.is_custom_provider(name)) {
            std::string answer;
            if (!read_answer(in, term::colorize("Provider '" + name + "' already exists. Overwrite? [y/N]: ",
                                                term::Color::Cyan), answer)) {
                return cancel();
            }
            std::string lower = utils::to_lower(utils::trim(answer));
            if (lower != "y" && lower != "yes") {
                term::print_info("Provider unchanged.");
                return std::nullopt;
            }
        }
        break;
    }

    std::string base_url;
    while (true) {
        if (!read_answer(in, term::colorize("Base URL (e.g. https://api.example.com/v1): ",
                                            term::Color::Cyan), base_url)) {
            return cancel();
        }
        base_url = utils::trim(base_url);
        if (base_url.empty()) {
            term::print_error("Base URL is required.");
        } else if (!utils::starts_with(base_url, "http://") && !utils::starts_with(base_url, "https://")) {
            term::print_error("Base URL must start with http:// or https://.");
        } else if (base_url.find_first_of(" \t\r\n") != std::string::npos) {
            term::print_error("Base URL cannot contain whitespace.");
        } else {
            break;
        }
    }

    auto stored_key = cm.get_api_key(name);
    bool keep_existing = stored_key && !stored_key->empty();
    std::string api_key;
    std::string key_prompt = keep_existing ? "API key (blank keeps the stored key): "
                                           : "API key (optional; blank for keyless): ";
    if (!read_answer(in, term::colorize(key_prompt, term::Color::Cyan), api_key, true)) return cancel();
    api_key = utils::trim(api_key);

    std::string model;
    while (true) {
        if (!read_answer(in, term::colorize("Default model (optional, blank to set later): ",
                                            term::Color::Cyan), model)) {
            return cancel();
        }
        model = utils::trim(model);
        if (model.find_first_of(" \t\r\n") != std::string::npos) {
            term::print_error("Model name cannot contain whitespace.");
        } else {
            break;
        }
    }

    int context = 0;
    int output = 0;
    bool cancelled = false;
    if (!model.empty()) {
        if (!read_optional_limit(in, term::colorize("Context window in tokens (optional, blank to skip): ",
                                                    term::Color::Cyan), context, cancelled)) {
            return cancel();
        }
        if (!read_optional_limit(in, term::colorize("Max output tokens (optional, blank to skip): ",
                                                    term::Color::Cyan), output, cancelled)) {
            return cancel();
        }
    }

    std::string default_answer;
    if (!read_answer(in, term::colorize("Set '" + name + "' as the default provider? [y/N]: ",
                                        term::Color::Cyan), default_answer)) {
        return cancel();
    }
    std::string default_lower = utils::to_lower(utils::trim(default_answer));
    bool make_default = default_lower == "y" || default_lower == "yes";

    std::cout << "\n" << term::colorize("Provider summary", term::Color::Bold) << "\n"
              << "  Name        : " << name << "\n"
              << "  Base URL    : " << utils::redact_secrets(base_url) << "\n"
              << "  API key     : " << (api_key.empty()
                    ? (keep_existing ? "keep stored key" : "none (keyless)")
                    : "provided (will be encrypted)") << "\n"
              << "  Model       : " << (model.empty() ? "(not set)" : model) << "\n"
              << "  Context     : " << (context > 0 ? std::to_string(context) : std::string("(not set)")) << "\n"
              << "  Max output  : " << (output > 0 ? std::to_string(output) : std::string("(not set)")) << "\n"
              << "  Default     : " << (make_default ? "yes" : "no") << "\n";

    ModelLimits limits;
    limits.context = context;
    limits.output = output;
    cm.set_custom_provider(name, base_url, model, limits);
    if (!api_key.empty()) cm.set_api_key(name, api_key);
    if (make_default) cm.set_default_provider(name);

    if (!cm.save()) {
        term::print_error("Could not write configuration ('" + utils::get_config_file_path() +
                          "'). Changes were not saved.");
        return std::nullopt;
    }

    term::print_success("Saved custom provider '" + name + "'.");
    if (model.empty()) {
        std::cout << "  " << term::colorize("No model set yet. ", term::Color::Dim)
                  << "List models with: ai -m " << name << "\n"
                  << "  " << term::colorize("Then set one:   ", term::Color::Dim)
                  << "ai --set model <model> " << name << "\n";
    } else {
        std::cout << "  " << term::colorize("Use it: ", term::Color::Dim)
                  << "ai -p " << name << " -m " << model << " \"hello\"" << "\n";
    }
    return name;
}

bool QueryRunner::handle_config_command(ConfigManager& cm, const CliArgs& args, IHttpClient& http_client) {
    if (args.mode == CliMode::ListConfig) {
        handle_list_config(cm);
        return true;
    }
    if (args.mode == CliMode::SetConfig) return handle_set_config(cm, args, http_client);
    if (args.mode == CliMode::DelConfig) return handle_del_config(cm, args);
    if (args.mode == CliMode::ShowSystemPrompt) {
        std::string sp = cm.get_system_prompt();
        if (sp.empty()) std::cout << "Current System Prompt: " << term::colorize("(none)", term::Color::Dim) << "\n";
        else std::cout << "Current System Prompt: " << term::colorize("\"" + sp + "\"", term::Color::Green) << "\n";
        return true;
    }
    if (args.mode == CliMode::SetSystemPrompt) {
        cm.set_system_prompt(args.system_prompt);
        if (!save_or_error(cm)) return false;
        term::print_success("Saved default system prompt: \"" + args.system_prompt + "\"");
        return true;
    }
    if (args.mode == CliMode::ShowTemperature) {
        std::cout << "Current Temperature: " << term::colorize(std::to_string(cm.get_temperature()), term::Color::Cyan) << "\n";
        return true;
    }
    if (args.mode == CliMode::ShowUserAgent) {
        std::cout << "Current User-Agent: " << term::colorize(cm.get_user_agent(), term::Color::Cyan)
                  << (cm.get_config().user_agent.empty() ? term::colorize(" (default)", term::Color::Dim) : "") << "\n";
        return true;
    }
    if (args.mode == CliMode::SetTemperature) {
        cm.set_temperature(args.temperature);
        if (!save_or_error(cm)) return false;
        term::print_success("Saved default temperature: " + std::to_string(args.temperature));
        return true;
    }
    return true;
}

bool QueryRunner::doctor(const ConfigManager& cm) {
    bool healthy = true;
    std::cout << term::colorize("=== AI CLI Health Check ===", term::Color::Bold) << "\n";

    if (!cm.load_ok()) {
        term::print_error("Configuration invalid: " + cm.load_error());
        healthy = false;
    } else {
        term::print_success("Configuration parses cleanly.");
    }

    struct stat st{};
    std::string path = utils::get_config_file_path();
    if (::stat(path.c_str(), &st) != 0) {
        term::print_error("No config file yet at " + path);
        healthy = false;
    } else if ((st.st_mode & 0777) != 0600) {
        term::print_error("Config file permissions are " + std::to_string(st.st_mode & 0777) + " (expected 600): " + path);
        healthy = false;
    } else {
        term::print_success("Config file permissions are 0600.");
    }

    std::string provider = ConfigManager::normalize_provider(cm.get_default_provider());
    const auto providers = ProviderFactory::get_supported_providers(cm);
    if (std::find(providers.begin(), providers.end(), provider) == providers.end()) {
        term::print_error("Unknown default provider: " + provider);
        healthy = false;
    } else {
        term::print_success("Default provider is supported: " + provider);
    }

    bool custom = cm.is_custom_provider(provider);
    if (custom && !cm.get_custom_provider_base_url(provider)) {
        term::print_error("Custom provider " + provider + " has no baseURL.");
        healthy = false;
    }
    if (provider == "ollama" || custom || cm.get_api_key(provider)) {
        term::print_success("API key is optional or available for " + provider + ".");
    } else {
        term::print_error("No API key for " + provider + ". Set one with: ai --set api <key> " + provider);
        healthy = false;
    }

    std::string model = cm.get_default_model(provider);
    if (model.empty() || model == "default") {
        term::print_error("No default model configured for " + provider + ".");
        healthy = false;
    } else {
        term::print_success("Default model: " + model);
    }

    int max_history = cm.get_max_history();
    int max_tokens = cm.get_max_tokens();
    term::print_info("Limits: max_tokens=" + std::to_string(max_tokens) +
                     ", max_history=" + std::to_string(max_history));

    if (healthy) term::print_success("All local checks passed.");
    else term::print_error("Issues found; see above.");
    return healthy;
}

} // namespace ai
