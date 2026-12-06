#include "ai/query_runner.hpp"
#include "ai/provider.hpp"
#include "ai/terminal.hpp"
#include "ai/utils.hpp"
#include <iostream>
#include <cmath>
#include <sys/stat.h>
#include <algorithm>

namespace ai {

namespace {

bool save_or_error(ConfigManager& cm) {
    if (cm.save()) return true;
    term::print_error("Could not write configuration ('" + utils::get_config_file_path() + "'). Changes were not saved.");
    return false;
}

bool parse_temperature(const std::string& text, double& out) {
    try {
        size_t consumed = 0;
        double value = std::stod(text, &consumed);
        if (consumed != text.size() || !std::isfinite(value) || value < 0.0 || value > 2.0) return false;
        out = value;
        return true;
    } catch (...) {
        return false;
    }
}

bool parse_int_arg(const std::string& text, int& out, int min_value, int max_value) {
    try {
        size_t consumed = 0;
        long value = std::stol(text, &consumed);
        if (consumed != text.size() || value < min_value || value > max_value) return false;
        out = static_cast<int>(value);
        return true;
    } catch (...) {
        return false;
    }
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

    std::cout << "\n" << term::colorize("Configured API Keys:", term::Color::Yellow) << "\n";
    if (cfg.api_keys.empty()) std::cout << "  (none)\n";
    for (const auto& [prov, key] : cfg.api_keys) {
        std::cout << "  - " << prov << ": " << term::colorize(key.empty() ? "(invalid)" : "<encrypted>", term::Color::Dim) << "\n";
    }

    std::cout << "\n" << term::colorize("Default Models:", term::Color::Yellow) << "\n";
    for (const auto& [prov, model] : cfg.default_models) {
        std::cout << "  - " << prov << ": " << model << "\n";
    }

    if (!cfg.custom_endpoints.empty()) {
        std::cout << "\n" << term::colorize("Custom Endpoints:", term::Color::Yellow) << "\n";
        for (const auto& [prov, url] : cfg.custom_endpoints) {
            std::cout << "  - " << prov << ": " << utils::redact_secrets(url) << "\n";
        }
    }

    auto custom_providers = cm.get_custom_provider_names();
    if (!custom_providers.empty()) {
        std::cout << "\n" << term::colorize("Custom Providers:", term::Color::Yellow) << "\n";
        for (const auto& name : custom_providers) {
            auto base_url = cm.get_custom_provider_base_url(name);
            std::cout << "  - " << name << ": "
                      << (base_url ? utils::redact_secrets(*base_url) : "(no baseURL)") << "\n";
            auto model_limits = cm.get_custom_provider_model_limits(name);
            for (const auto& entry : model_limits) {
                std::cout << "      model: " << entry.first;
                const ModelLimits& limits = entry.second;
                if (!limits.empty()) {
                    std::cout << " (";
                    if (limits.context > 0) std::cout << "context=" << limits.context;
                    if (limits.input > 0) std::cout << (limits.context > 0 ? ", " : "") << "input=" << limits.input;
                    if (limits.output > 0) {
                        std::cout << (limits.context > 0 || limits.input > 0 ? ", " : "")
                                  << "output=" << limits.output;
                    }
                    std::cout << ")";
                }
                std::cout << "\n";
            }
        }
    }
}

void handle_set_config(ConfigManager& cm, const CliArgs& args, IHttpClient& http_client) {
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
        if (!save_or_error(cm)) return;
        term::print_success("Saved API key for provider '" + ConfigManager::normalize_provider(prov) + "'");
    } else if ((sub == "default-provider" || sub == "provider") && !args.config_args.empty()) {
        std::string prov = ConfigManager::normalize_provider(args.config_args[0]);
        if (!QueryRunner::ensure_working_key(cm, http_client, prov)) return;
        cm.set_default_provider(prov);
        if (!save_or_error(cm)) return;
        term::print_success("Updated default provider to '" + prov + "'");
    } else if ((sub == "default-model" || sub == "model") && !args.config_args.empty()) {
        std::string model = args.config_args[0];
        std::string prov = (args.config_args.size() > 1) ? args.config_args[1] : cm.get_default_provider();
        cm.set_default_model(prov, model);
        if (!save_or_error(cm)) return;
        term::print_success("Updated default model for '" + prov + "' to '" + model + "'");
    } else if ((sub == "system" || sub == "prompt") && !args.config_args.empty()) {
        cm.set_system_prompt(args.config_args[0]);
        if (!save_or_error(cm)) return;
        term::print_success("Updated default system prompt to: \"" + args.config_args[0] + "\"");
    } else if ((sub == "temperature" || sub == "temp") && !args.config_args.empty()) {
        double value = 0.0;
        if (!parse_temperature(args.config_args[0], value)) {
            term::print_error("Invalid temperature. Use a number between 0 and 2.");
            return;
        }
        cm.set_temperature(value);
        if (!save_or_error(cm)) return;
        term::print_success("Updated default temperature to " + std::to_string(value));
    } else if ((sub == "max-tokens" || sub == "max_tokens") && !args.config_args.empty()) {
        int value = 0;
        if (!parse_int_arg(args.config_args[0], value, 1, 1000000)) {
            term::print_error("Invalid max-tokens. Use a number between 1 and 1000000.");
            return;
        }
        cm.set_max_tokens(value);
        if (!save_or_error(cm)) return;
        term::print_success("Updated max tokens to " + std::to_string(value));
    } else if ((sub == "max-history" || sub == "max_history") && !args.config_args.empty()) {
        int value = 0;
        if (!parse_int_arg(args.config_args[0], value, 1, 10000)) {
            term::print_error("Invalid max-history. Use a number between 1 and 10000.");
            return;
        }
        cm.set_max_history(value);
        if (!save_or_error(cm)) return;
        term::print_success("Updated history limit to " + std::to_string(value));
    } else if (sub == "endpoint" && args.config_args.size() >= 2) {
        cm.set_custom_endpoint(args.config_args[0], args.config_args[1]);
        if (!save_or_error(cm)) return;
        term::print_success("Updated custom endpoint for '" + args.config_args[0] + "'");
    } else {
        term::print_error("Usage: ai --set api <key> <provider> | ai --set model <name> [provider] | ai --set provider <name> | ai --set system <prompt> | ai --set temp <val> | ai --set max-tokens <n> | ai --set max-history <n> | ai --set endpoint <url> <provider>");
    }
}

void handle_del_config(ConfigManager& cm, const CliArgs& args) {
    std::string sub = args.config_subcommand;
    if (sub == "api" && !args.config_args.empty()) {
        if (cm.delete_api_key(args.config_args[0])) {
            if (!save_or_error(cm)) return;
            term::print_success("Deleted API key for provider '" + args.config_args[0] + "'");
        } else {
            term::print_error("No API key found for provider '" + args.config_args[0] + "'");
        }
    } else if (sub == "system" || sub == "prompt") {
        cm.set_system_prompt("");
        if (!save_or_error(cm)) return;
        term::print_success("Cleared default system prompt.");
    } else if (sub == "endpoint" && !args.config_args.empty()) {
        cm.set_custom_endpoint(args.config_args[0], "");
        if (!save_or_error(cm)) return;
        term::print_success("Cleared custom endpoint for '" + args.config_args[0] + "'");
    } else {
        term::print_error("Usage: ai --del api <provider> | ai --del system | ai --del endpoint <provider>");
    }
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

    std::cout << term::colorize("Enter an API key for " + prov + " (blank to cancel): ", term::Color::Cyan);
    std::cout.flush();
    std::string key;
    if (!std::getline(in, key)) {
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

void QueryRunner::handle_config_command(ConfigManager& cm, const CliArgs& args, IHttpClient& http_client) {
    if (args.mode == CliMode::ListConfig) {
        handle_list_config(cm);
    } else if (args.mode == CliMode::SetConfig) {
        handle_set_config(cm, args, http_client);
    } else if (args.mode == CliMode::DelConfig) {
        handle_del_config(cm, args);
    } else if (args.mode == CliMode::ShowSystemPrompt) {
        std::string sp = cm.get_system_prompt();
        if (sp.empty()) std::cout << "Current System Prompt: " << term::colorize("(none)", term::Color::Dim) << "\n";
        else std::cout << "Current System Prompt: " << term::colorize("\"" + sp + "\"", term::Color::Green) << "\n";
    } else if (args.mode == CliMode::SetSystemPrompt) {
        cm.set_system_prompt(args.system_prompt);
        if (!save_or_error(cm)) return;
        term::print_success("Saved default system prompt: \"" + args.system_prompt + "\"");
    } else if (args.mode == CliMode::ShowTemperature) {
        std::cout << "Current Temperature: " << term::colorize(std::to_string(cm.get_temperature()), term::Color::Cyan) << "\n";
    } else if (args.mode == CliMode::ShowUserAgent) {
        std::cout << "Current User-Agent: " << term::colorize(cm.get_user_agent(), term::Color::Cyan)
                  << (cm.get_config().user_agent.empty() ? term::colorize(" (default)", term::Color::Dim) : "") << "\n";
    } else if (args.mode == CliMode::SetTemperature) {
        cm.set_temperature(args.temperature);
        if (!save_or_error(cm)) return;
        term::print_success("Saved default temperature: " + std::to_string(args.temperature));
    }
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
