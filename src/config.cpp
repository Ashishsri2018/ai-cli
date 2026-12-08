#include "ai/config.hpp"
#include "ai/utils.hpp"
#include "ai/crypto.hpp"
#include "ai/version.hpp"
#include <cctype>
#include <cmath>

namespace ai {

namespace {

const Json* find_custom_provider(const Json& providers, const std::string& name) {
    if (!providers.is_object()) return nullptr;
    auto it = providers.obj_val_.find(name);
    if (it != providers.obj_val_.end()) return &it->second;
    std::string norm = utils::to_lower(utils::trim(name));
    for (const auto& [key, value] : providers.obj_val_) {
        if (utils::to_lower(utils::trim(key)) == norm) return &value;
    }
    return nullptr;
}

std::string resolve_env_placeholder(const std::string& value) {
    if (utils::starts_with(value, "{env:") && utils::ends_with(value, "}")) {
        std::string var = value.substr(5, value.size() - 6);
        return utils::get_env(var).value_or("");
    }
    return value;
}

std::string custom_api_key_env_var(const std::string& provider) {
    std::string name;
    for (char c : utils::to_lower(utils::trim(provider))) {
        name += (std::isalnum(static_cast<unsigned char>(c)) ? static_cast<char>(std::toupper(static_cast<unsigned char>(c))) : '_');
    }
    return name + "_API_KEY";
}

std::string provider_option_string(const Json& provider, const char* key) {
    std::string value = provider.get("options").get(key).as_string();
    if (value.empty()) value = provider.get(key).as_string();
    return value;
}

int non_negative_int(const Json& value) {
    int parsed = value.as_int();
    return parsed > 0 ? parsed : 0;
}

ModelLimits parse_model_limits(const Json& model) {
    ModelLimits limits;
    const Json& limit = model.get("limit");
    if (!limit.is_object()) return limits;
    limits.context = non_negative_int(limit.get("context"));
    limits.input = non_negative_int(limit.get("input"));
    limits.output = non_negative_int(limit.get("output"));
    return limits;
}

const Json* find_custom_model(const Json& models, const std::string& name) {
    if (!models.is_object()) return nullptr;
    auto it = models.obj_val_.find(name);
    if (it != models.obj_val_.end()) return &it->second;
    std::string norm = utils::to_lower(utils::trim(name));
    for (const auto& [key, value] : models.obj_val_) {
        if (utils::to_lower(utils::trim(key)) == norm) return &value;
    }
    return nullptr;
}

} // namespace

std::string ConfigManager::normalize_provider(const std::string& name) {
    std::string p = utils::to_lower(utils::trim(name));
    if (p == "gemini" || p == "google") return "google";
    if (p == "openai" || p == "chatgpt") return "openai";
    if (p == "claude" || p == "anthropic") return "anthropic";
    return p;
}

void ConfigManager::init_defaults() {
    config_.default_provider = "google";
    config_.default_models["google"] = "gemini-flash-lite-latest";
    config_.default_models["openai"] = "gpt-4o-mini";
    config_.default_models["anthropic"] = "claude-3-5-haiku-20241022";
    config_.default_models["groq"] = "llama-3.3-70b-versatile";
    config_.default_models["deepseek"] = "deepseek-chat";
    config_.default_models["ollama"] = "llama3.2";
    config_.custom_endpoints["ollama"] = "http://localhost:11434/v1";
    config_.system_prompt = "";
    config_.user_agent = "";
    config_.temperature = 0.7;
    config_.max_tokens = 4096;
    config_.max_history = 50;
    config_.custom_providers = Json::object();
}

ConfigManager::ConfigManager() : config_path_(utils::get_config_file_path()) { init_defaults(); load(); }
ConfigManager::ConfigManager(std::string path) : config_path_(std::move(path)) { init_defaults(); load(); }

bool ConfigManager::load() {
    std::string content, err;
    if (!utils::read_file(config_path_, content)) return false;
    Json root = Json::parse(content, err);
    if (!err.empty() || !root.is_object()) {
        load_ok_ = false;
        load_error_ = err.empty() ? "configuration root must be a JSON object" : err;
        return false;
    }

    if (root.has("default_provider")) config_.default_provider = root["default_provider"].as_string("google");
    if (root.has("default_models") && root["default_models"].is_object()) {
        for (const auto& [k, v] : root["default_models"].obj_val_) config_.default_models[k] = v.as_string("");
    }
    if (root.has("api_keys") && root["api_keys"].is_object()) {
        for (const auto& [k, v] : root["api_keys"].obj_val_) config_.api_keys[k] = v.as_string("");
    }
    if (root.has("custom_endpoints") && root["custom_endpoints"].is_object()) {
        for (const auto& [k, v] : root["custom_endpoints"].obj_val_) config_.custom_endpoints[k] = v.as_string("");
    }
    config_.custom_providers = Json::object();
    if (root.has("provider") && root["provider"].is_object()) {
        config_.custom_providers = root["provider"];
    } else if (root.has("providers") && root["providers"].is_object()) {
        config_.custom_providers = root["providers"];
    }
    if (root.has("system_prompt")) config_.system_prompt = root["system_prompt"].as_string("");
    if (root.has("user_agent")) config_.user_agent = utils::trim(root["user_agent"].as_string(""));
    if (root.has("temperature")) {
        double temp = root["temperature"].as_number(0.7);
        if (std::isfinite(temp) && temp >= 0.0 && temp <= 2.0) config_.temperature = temp;
    }
    if (root.has("max_tokens")) {
        int value = root["max_tokens"].as_int();
        if (value > 0) config_.max_tokens = value;
    }
    if (root.has("max_history")) {
        int value = root["max_history"].as_int();
        if (value > 0) config_.max_history = value;
    }
    decrypted_keys_.clear();
    decrypt_failures_.clear();
    return true;
}

bool ConfigManager::save() {
    if (!load_ok_) return false;
    Json root = Json::object();
    root["default_provider"] = config_.default_provider;
    Json dm = Json::object(), ak = Json::object(), ce = Json::object();
    for (const auto& [k, v] : config_.default_models) dm[k] = v;
    for (const auto& [k, v] : config_.api_keys) {
        if (v.empty()) continue;
        ak[k] = crypto::upgrade_encryption(crypto::is_encrypted(v) ? v : crypto::encrypt_key(v));
    }
    for (const auto& [k, v] : config_.custom_endpoints) ce[k] = v;
    root["default_models"] = dm; root["api_keys"] = ak; root["custom_endpoints"] = ce;
    if (config_.custom_providers.is_object() && !config_.custom_providers.obj_val_.empty()) {
        root["provider"] = config_.custom_providers;
    }
    root["system_prompt"] = config_.system_prompt;
    if (!config_.user_agent.empty()) root["user_agent"] = config_.user_agent;
    root["temperature"] = config_.temperature;
    root["max_tokens"] = config_.max_tokens;
    root["max_history"] = config_.max_history;
    return utils::write_file(config_path_, root.dump(2), true);
}

void ConfigManager::set_api_key(const std::string& provider, const std::string& key) {
    auto norm = normalize_provider(provider);
    config_.api_keys[norm] = crypto::encrypt_key(utils::trim(key));
    decrypted_keys_[norm] = utils::trim(key);
    decrypt_failures_.erase(norm);
}

bool ConfigManager::delete_api_key(const std::string& provider) {
    auto norm = normalize_provider(provider);
    auto it = config_.api_keys.find(norm);
    decrypted_keys_.erase(norm);
    decrypt_failures_.erase(norm);
    if (it != config_.api_keys.end()) { config_.api_keys.erase(it); return true; }
    return false;
}

std::optional<std::string> ConfigManager::get_api_key(const std::string& provider) const {
    auto norm = normalize_provider(provider);
    auto cached = decrypted_keys_.find(norm);
    if (cached != decrypted_keys_.end() && !cached->second.empty()) return cached->second;

    auto it = config_.api_keys.find(norm);
    if (it != config_.api_keys.end() && !it->second.empty()) {
        std::string decrypted = crypto::decrypt_key(it->second);
        if (!decrypted.empty()) {
            decrypted_keys_[norm] = decrypted;
            return decrypted;
        }
        decrypt_failures_.insert(norm);
    }
    std::optional<std::string> env;
    if (norm == "google") {
        if (env = utils::get_env("GEMINI_API_KEY"); !env) env = utils::get_env("GOOGLE_API_KEY");
    } else if (norm == "openai") {
        env = utils::get_env("OPENAI_API_KEY");
    } else if (norm == "anthropic") {
        env = utils::get_env("ANTHROPIC_API_KEY");
    } else if (norm == "groq") {
        env = utils::get_env("GROQ_API_KEY");
    } else if (norm == "deepseek") {
        env = utils::get_env("DEEPSEEK_API_KEY");
    }
    if (!env && is_custom_provider(norm)) {
        auto configured = get_custom_provider_api_key(norm);
        if (configured && !configured->empty()) env = configured;
        if (!env) env = utils::get_env(custom_api_key_env_var(norm));
    }
    if (env) decrypted_keys_[norm] = *env;
    return env;
}

bool ConfigManager::had_decrypt_failure(const std::string& provider) const {
    return decrypt_failures_.count(normalize_provider(provider)) != 0;
}

void ConfigManager::set_default_provider(const std::string& p) { config_.default_provider = normalize_provider(p); }
std::string ConfigManager::get_default_provider() const { return config_.default_provider; }

void ConfigManager::set_default_model(const std::string& p, const std::string& m) {
    config_.default_models[normalize_provider(p)] = utils::trim(m);
}

std::string ConfigManager::get_default_model(const std::string& p) const {
    auto norm = normalize_provider(p);
    auto it = config_.default_models.find(norm);
    if (it != config_.default_models.end() && !it->second.empty()) return it->second;
    if (is_custom_provider(norm)) return get_custom_provider_default_model(norm);
    return "default";
}

void ConfigManager::set_custom_endpoint(const std::string& p, const std::string& u) {
    config_.custom_endpoints[normalize_provider(p)] = utils::trim(u);
}

std::optional<std::string> ConfigManager::get_custom_endpoint(const std::string& p) const {
    auto norm = normalize_provider(p);
    auto it = config_.custom_endpoints.find(norm);
    if (it != config_.custom_endpoints.end() && !it->second.empty()) return it->second;
    return std::nullopt;
}

bool ConfigManager::is_custom_provider(const std::string& provider) const {
    return find_custom_provider(config_.custom_providers, provider) != nullptr;
}

std::vector<std::string> ConfigManager::get_custom_provider_names() const {
    std::vector<std::string> names;
    if (!config_.custom_providers.is_object()) return names;
    for (const auto& [name, def] : config_.custom_providers.obj_val_) {
        if (def.is_object()) names.push_back(name);
    }
    return names;
}

std::optional<std::string> ConfigManager::get_custom_provider_base_url(const std::string& provider) const {
    const Json* config = find_custom_provider(config_.custom_providers, provider);
    if (!config) return std::nullopt;
    std::string url = provider_option_string(*config, "baseURL");
    if (url.empty()) url = provider_option_string(*config, "base_url");
    if (url.empty()) url = provider_option_string(*config, "endpoint");
    if (url.empty()) return std::nullopt;
    return url;
}

std::string ConfigManager::get_custom_provider_default_model(const std::string& provider) const {
    const Json* config = find_custom_provider(config_.custom_providers, provider);
    if (!config) return "default";
    const Json& models = config->get("models");
    if (models.is_object() && !models.obj_val_.empty()) return models.obj_val_.begin()->first;
    return "default";
}

std::map<std::string, Json> ConfigManager::get_custom_provider_model_options(const std::string& provider) const {
    std::map<std::string, Json> options;
    const Json* config = find_custom_provider(config_.custom_providers, provider);
    if (!config) return options;
    const Json& models = config->get("models");
    if (!models.is_object()) return options;
    for (const auto& [model, definition] : models.obj_val_) {
        const Json& model_options = definition.get("options");
        if (model_options.is_object()) options[model] = model_options;
    }
    return options;
}

std::map<std::string, ModelLimits> ConfigManager::get_custom_provider_model_limits(const std::string& provider) const {
    std::map<std::string, ModelLimits> limits;
    const Json* config = find_custom_provider(config_.custom_providers, provider);
    if (!config) return limits;
    const Json& models = config->get("models");
    if (!models.is_object()) return limits;
    for (const auto& [model, definition] : models.obj_val_) {
        limits[model] = parse_model_limits(definition);
    }
    return limits;
}

ModelLimits ConfigManager::get_custom_provider_model_limits(const std::string& provider, const std::string& model) const {
    ModelLimits limits;
    const Json* config = find_custom_provider(config_.custom_providers, provider);
    if (!config) return limits;
    const Json* definition = find_custom_model(config->get("models"), model);
    return definition ? parse_model_limits(*definition) : limits;
}

std::map<std::string, std::string> ConfigManager::get_custom_provider_headers(const std::string& provider) const {
    std::map<std::string, std::string> headers;
    const Json* config = find_custom_provider(config_.custom_providers, provider);
    if (!config) return headers;
    for (const Json* source : {&config->get("options").get("headers"), &config->get("headers")}) {
        if (!source->is_object()) continue;
        for (const auto& [name, value] : source->obj_val_) {
            if (!value.is_string() || name.empty()) continue;
            headers[name] = resolve_env_placeholder(value.as_string());
        }
    }
    return headers;
}

std::optional<std::string> ConfigManager::get_custom_provider_api_key(const std::string& provider) const {
    const Json* config = find_custom_provider(config_.custom_providers, provider);
    if (!config) return std::nullopt;
    std::string key = provider_option_string(*config, "apiKey");
    if (key.empty()) key = provider_option_string(*config, "api_key");
    key = resolve_env_placeholder(key);
    if (key.empty()) return std::nullopt;
    return key;
}

void ConfigManager::set_system_prompt(const std::string& prompt) { config_.system_prompt = utils::trim(prompt); }
std::string ConfigManager::get_system_prompt() const { return config_.system_prompt; }

void ConfigManager::set_user_agent(const std::string& user_agent) { config_.user_agent = utils::trim(user_agent); }
std::string ConfigManager::get_user_agent() const {
    return config_.user_agent.empty() ? default_user_agent() : config_.user_agent;
}

void ConfigManager::set_temperature(double temp) {
    config_.temperature = (std::isfinite(temp) && temp >= 0.0 && temp <= 2.0) ? temp : 0.7;
}
double ConfigManager::get_temperature() const { return config_.temperature; }

void ConfigManager::set_max_tokens(int value) {
    config_.max_tokens = (value > 0 && value <= 1000000) ? value : 4096;
}
int ConfigManager::get_max_tokens() const { return config_.max_tokens; }

void ConfigManager::set_max_history(int value) {
    config_.max_history = (value > 0 && value <= 10000) ? value : 50;
}
int ConfigManager::get_max_history() const { return config_.max_history; }

} // namespace ai
