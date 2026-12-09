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
    limits.context = non_negative_int(limit.get("context"));
    limits.input = non_negative_int(limit.get("input"));
    limits.output = non_negative_int(limit.get("output"));
    if (limits.context == 0) limits.context = non_negative_int(model.get("context_window"));
    if (limits.context == 0) limits.context = non_negative_int(model.get("context"));
    if (limits.input == 0) limits.input = non_negative_int(model.get("input_tokens"));
    if (limits.input == 0) limits.input = non_negative_int(model.get("input"));
    if (limits.output == 0) limits.output = non_negative_int(model.get("max_output_tokens"));
    if (limits.output == 0) limits.output = non_negative_int(model.get("output"));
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

const std::map<std::string, std::string>& builtin_default_models() {
    static const std::map<std::string, std::string> defaults = {
        {"google", "gemini-flash-lite-latest"},
        {"openai", "gpt-4o-mini"},
        {"anthropic", "claude-3-5-haiku-20241022"},
        {"groq", "llama-3.3-70b-versatile"},
        {"deepseek", "deepseek-chat"},
        {"ollama", "llama3.2"},
        {"openrouter", "openai/gpt-4o-mini"},
        {"custom", "gpt-4o-mini"},
    };
    return defaults;
}

const std::map<std::string, std::string>& builtin_default_endpoints() {
    static const std::map<std::string, std::string> endpoints = {
        {"google", "https://generativelanguage.googleapis.com/v1beta"},
        {"openai", "https://api.openai.com/v1"},
        {"anthropic", "https://api.anthropic.com/v1"},
        {"groq", "https://api.groq.com/openai/v1"},
        {"deepseek", "https://api.deepseek.com/v1"},
        {"ollama", "http://localhost:11434/v1"},
        {"openrouter", "https://openrouter.ai/api/v1"},
        {"custom", "https://api.openai.com/v1"},
    };
    return endpoints;
}

bool is_builtin_provider_key(const std::string& name) {
    return builtin_default_models().count(name) != 0;
}

std::string builtin_default_model(const std::string& name) {
    auto it = builtin_default_models().find(name);
    return it != builtin_default_models().end() ? it->second : "";
}

void add_flat_limits(Json& target, const ModelLimits& limits) {
    if (limits.context > 0) target["context_window"] = limits.context;
    if (limits.input > 0) target["input_tokens"] = limits.input;
    if (limits.output > 0) target["max_output_tokens"] = limits.output;
}

Json simple_model_fields(const Json& model) {
    Json out = Json::object();
    add_flat_limits(out, parse_model_limits(model));
    const Json& options = model.get("options");
    if (options.is_object() && !options.obj_val_.empty()) out["options"] = options;
    return out;
}

Json simple_model_to_internal(const Json& model) {
    Json out = Json::object();
    ModelLimits limits = parse_model_limits(model);
    Json limit = Json::object();
    if (limits.context > 0) limit["context"] = limits.context;
    if (limits.input > 0) limit["input"] = limits.input;
    if (limits.output > 0) limit["output"] = limits.output;
    if (!limit.obj_val_.empty()) out["limit"] = limit;
    const Json& options = model.get("options");
    if (options.is_object() && !options.obj_val_.empty()) out["options"] = options;
    return out;
}

void merge_provider_options(Json& target, const Json& source) {
    if (!source.is_object()) return;
    if (!target.is_object()) target = Json::object();
    for (const auto& [key, value] : source.obj_val_) {
        if (key == "baseURL" || key == "base_url" || key == "endpoint" ||
            key == "headers" || key == "apiKey" || key == "api_key") {
            continue;
        }
        if (!target.has(key)) target[key] = value;
    }
}

void store_loaded_key(Config& config, const std::string& name, const std::string& raw, bool custom) {
    std::string key = utils::trim(raw);
    if (key.empty()) return;
    if (utils::starts_with(key, "{env:") && utils::ends_with(key, "}")) {
        if (!custom) return;
        Json& definition = config.custom_providers[name];
        if (!definition.is_object()) definition = Json::object();
        if (!definition.get("options").is_object()) definition["options"] = Json::object();
        definition["options"]["apiKey"] = key;
        return;
    }
    config.api_keys[name] = crypto::is_encrypted(key) ? key : crypto::encrypt_key(key);
}

void load_v2_providers(Config& config, const Json& providers) {
    for (const auto& [raw_name, definition] : providers.obj_val_) {
        if (!definition.is_object()) continue;
        std::string name = ConfigManager::normalize_provider(raw_name);
        if (name.empty()) continue;

        std::string base_url = definition.get("base_url").as_string();
        if (base_url.empty()) base_url = definition.get("baseURL").as_string();
        if (base_url.empty()) base_url = definition.get("endpoint").as_string();
        base_url = utils::trim(base_url);

        std::string model = definition.get("model").as_string();
        if (model.empty()) model = definition.get("default_model").as_string();
        model = utils::trim(model);

        const Json& models = definition.get("models");
        bool has_models = models.is_object() && !models.obj_val_.empty();
        if (model.empty() && has_models) model = models.obj_val_.begin()->first;

        if (!base_url.empty()) config.custom_endpoints[name] = base_url;
        if (!model.empty()) config.default_models[name] = model;

        bool custom = !is_builtin_provider_key(name);
        if (custom) {
            Json internal = Json::object();
            Json options = Json::object();
            if (!base_url.empty()) options["baseURL"] = base_url;
            const Json& headers = definition.get("headers");
            if (headers.is_object() && !headers.obj_val_.empty()) options["headers"] = headers;
            if (!options.obj_val_.empty()) internal["options"] = options;

            Json internal_models = Json::object();
            if (has_models) {
                const Json& provider_options = definition.get("options");
                for (const auto& [model_name, model_definition] : models.obj_val_) {
                    Json converted = model_definition.is_object()
                        ? simple_model_to_internal(model_definition) : Json::object();
                    if (provider_options.is_object() && !provider_options.obj_val_.empty()) {
                        merge_provider_options(converted["options"], provider_options);
                    }
                    internal_models[model_name] = converted;
                }
            } else if (!model.empty()) {
                internal_models[model] = simple_model_to_internal(definition);
            }
            if (!internal_models.obj_val_.empty()) internal["models"] = internal_models;
            if (!internal.obj_val_.empty()) config.custom_providers[name] = internal;
        }

        std::string key = definition.get("api_key").as_string();
        if (key.empty()) key = definition.get("apiKey").as_string();
        if (!key.empty()) store_loaded_key(config, name, key, custom);
    }
}

void load_legacy_config(Config& config, const Json& root) {
    if (root.get("default_models").is_object()) {
        for (const auto& [raw_name, value] : root.get("default_models").obj_val_) {
            std::string name = ConfigManager::normalize_provider(raw_name);
            std::string model = utils::trim(value.as_string());
            if (name.empty() || model.empty()) continue;
            if (is_builtin_provider_key(name) && model == builtin_default_model(name)) continue;
            config.default_models[name] = model;
        }
    }
    if (root.get("api_keys").is_object()) {
        for (const auto& [raw_name, value] : root.get("api_keys").obj_val_) {
            std::string name = ConfigManager::normalize_provider(raw_name);
            std::string key = utils::trim(value.as_string());
            if (!name.empty() && !key.empty()) config.api_keys[name] = key;
        }
    }
    if (root.get("custom_endpoints").is_object()) {
        for (const auto& [raw_name, value] : root.get("custom_endpoints").obj_val_) {
            std::string name = ConfigManager::normalize_provider(raw_name);
            std::string url = utils::trim(value.as_string());
            if (name.empty() || url.empty()) continue;
            auto builtin = builtin_default_endpoints().find(name);
            if (builtin != builtin_default_endpoints().end() && url == builtin->second) continue;
            config.custom_endpoints[name] = url;
        }
    }

    const Json* definitions = nullptr;
    if (root.get("provider").is_object()) definitions = &root.get("provider");
    else if (root.get("providers").is_object()) definitions = &root.get("providers");
    if (!definitions) return;

    for (const auto& [raw_name, definition] : definitions->obj_val_) {
        if (!definition.is_object()) continue;
        std::string name = utils::to_lower(utils::trim(raw_name));
        if (name.empty()) continue;
        config.custom_providers[name] = definition;
        std::string key = provider_option_string(definition, "apiKey");
        if (key.empty()) key = provider_option_string(definition, "api_key");
        if (!key.empty()) store_loaded_key(config, name, key, true);
    }
}

bool looks_like_v2_providers(const Json& providers) {
    if (!providers.is_object() || providers.obj_val_.empty()) return true;
    for (const auto& [name, definition] : providers.obj_val_) {
        (void)name;
        if (!definition.is_object()) continue;
        if (definition.has("base_url") || definition.has("api_key") || definition.has("model") ||
            definition.has("default_model") || definition.has("context_window") ||
            definition.has("input_tokens") || definition.has("max_output_tokens")) {
            return true;
        }
        if (definition.get("options").has("baseURL") || definition.has("npm")) return false;
    }
    return false;
}

Json build_provider_entry(const Config& config, const std::string& name) {
    Json entry = Json::object();
    const Json* definition = find_custom_provider(config.custom_providers, name);
    bool custom = definition != nullptr;

    std::string model;
    auto default_model = config.default_models.find(name);
    if (default_model != config.default_models.end() && !default_model->second.empty()) {
        model = default_model->second;
    } else if (custom) {
        const Json& models = definition->get("models");
        if (models.is_object() && !models.obj_val_.empty()) model = models.obj_val_.begin()->first;
    }
    if (model.empty()) model = builtin_default_model(name);

    std::string base_url;
    auto endpoint = config.custom_endpoints.find(name);
    if (endpoint != config.custom_endpoints.end() && !endpoint->second.empty()) base_url = endpoint->second;
    if (base_url.empty() && custom) {
        base_url = provider_option_string(*definition, "baseURL");
        if (base_url.empty()) base_url = provider_option_string(*definition, "base_url");
        if (base_url.empty()) base_url = provider_option_string(*definition, "endpoint");
    }

    if (!base_url.empty()) entry["base_url"] = base_url;
    if (!model.empty()) entry["model"] = model;

    if (custom) {
        const Json& models = definition->get("models");
        if (models.is_object() && !models.obj_val_.empty()) {
            if (models.obj_val_.size() == 1 &&
                (model.empty() || model == models.obj_val_.begin()->first)) {
                const auto& [model_name, model_definition] = *models.obj_val_.begin();
                if (model.empty()) entry["model"] = model_name;
                add_flat_limits(entry, parse_model_limits(model_definition));
                const Json& options = model_definition.get("options");
                if (options.is_object() && !options.obj_val_.empty()) entry["options"] = options;
            } else {
                Json simple_models = Json::object();
                for (const auto& [model_name, model_definition] : models.obj_val_) {
                    simple_models[model_name] = simple_model_fields(model_definition);
                }
                entry["models"] = simple_models;
            }
        }

        Json headers = Json::object();
        for (const Json* source : {&definition->get("options").get("headers"), &definition->get("headers")}) {
            if (!source->is_object()) continue;
            for (const auto& [header_name, value] : source->obj_val_) {
                if (!value.is_string() || header_name.empty()) continue;
                headers[header_name] = value.as_string();
            }
        }
        if (!headers.obj_val_.empty()) entry["headers"] = headers;
    }

    auto stored_key = config.api_keys.find(name);
    if (stored_key != config.api_keys.end() && !stored_key->second.empty()) {
        entry["api_key"] = crypto::upgrade_encryption(
            crypto::is_encrypted(stored_key->second) ? stored_key->second
                                                     : crypto::encrypt_key(stored_key->second));
    } else if (custom) {
        std::string raw_key = provider_option_string(*definition, "apiKey");
        if (raw_key.empty()) raw_key = provider_option_string(*definition, "api_key");
        if (!raw_key.empty()) entry["api_key"] = raw_key;
    }
    return entry;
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
    config_ = Config{};
    config_.default_provider = "google";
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

    init_defaults();

    bool load_v2 = root.has("config_version") && root["config_version"].as_int() >= 2;
    if (!load_v2 && !root.has("provider") && root.has("providers")) {
        load_v2 = looks_like_v2_providers(root["providers"]);
    }
    if (load_v2 && root.has("providers") && root["providers"].is_object()) {
        load_v2_providers(config_, root["providers"]);
    } else {
        load_legacy_config(config_, root);
    }

    if (root.has("default_provider")) {
        config_.default_provider = normalize_provider(root["default_provider"].as_string("google"));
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
    load_ok_ = true;
    load_error_.clear();
    return true;
}

bool ConfigManager::save() {
    if (!load_ok_) return false;
    Json root = Json::object();
    root["config_version"] = 2;
    root["default_provider"] = config_.default_provider;
    root["system_prompt"] = config_.system_prompt;
    if (!config_.user_agent.empty()) root["user_agent"] = config_.user_agent;
    root["temperature"] = config_.temperature;
    root["max_tokens"] = config_.max_tokens;
    root["max_history"] = config_.max_history;

    Json providers = Json::object();
    for (const auto& name : get_configured_providers()) {
        Json entry = build_provider_entry(config_, name);
        if (!entry.obj_val_.empty()) providers[name] = entry;
    }
    root["providers"] = providers;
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
    std::string builtin = builtin_default_model(norm);
    return builtin.empty() ? "default" : builtin;
}

void ConfigManager::set_custom_endpoint(const std::string& p, const std::string& u) {
    auto norm = normalize_provider(p);
    std::string url = utils::trim(u);
    config_.custom_endpoints[norm] = url;
    if (!config_.custom_providers.is_object()) return;
    for (auto& [name, definition] : config_.custom_providers.obj_val_) {
        if (normalize_provider(name) != norm || !definition.is_object()) continue;
        if (!definition.get("options").is_object()) definition["options"] = Json::object();
        definition["options"]["baseURL"] = url;
        break;
    }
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

void ConfigManager::set_custom_provider(const std::string& provider, const std::string& base_url,
                                        const std::string& default_model, const ModelLimits& limits) {
    std::string name = normalize_provider(provider);
    if (name.empty()) return;

    std::string model = utils::trim(default_model);
    std::string url = utils::trim(base_url);
    if (model.empty()) {
        config_.default_models.erase(name);
    } else {
        config_.default_models[name] = model;
    }
    config_.custom_endpoints[name] = url;

    Json definition = Json::object();
    Json options = Json::object();
    options["baseURL"] = url;
    definition["options"] = options;

    if (!model.empty()) {
        Json model_definition = Json::object();
        Json limit = Json::object();
        if (limits.context > 0) limit["context"] = limits.context;
        if (limits.input > 0) limit["input"] = limits.input;
        if (limits.output > 0) limit["output"] = limits.output;
        if (!limit.obj_val_.empty()) model_definition["limit"] = limit;

        Json models = Json::object();
        models[model] = model_definition;
        definition["models"] = models;
    }

    config_.custom_providers[name] = definition;
}

bool ConfigManager::delete_custom_provider(const std::string& provider) {
    std::string name = normalize_provider(provider);
    if (!config_.custom_providers.is_object()) return false;
    auto it = config_.custom_providers.obj_val_.find(name);
    if (it == config_.custom_providers.obj_val_.end()) {
        for (auto candidate = config_.custom_providers.obj_val_.begin();
             candidate != config_.custom_providers.obj_val_.end(); ++candidate) {
            if (normalize_provider(candidate->first) == name) {
                it = candidate;
                break;
            }
        }
    }
    if (it == config_.custom_providers.obj_val_.end()) return false;
    config_.custom_providers.obj_val_.erase(it);
    config_.default_models.erase(name);
    config_.custom_endpoints.erase(name);
    config_.api_keys.erase(name);
    decrypted_keys_.erase(name);
    decrypt_failures_.erase(name);
    return true;
}

std::vector<std::string> ConfigManager::get_custom_provider_names() const {
    std::vector<std::string> names;
    if (!config_.custom_providers.is_object()) return names;
    for (const auto& [name, def] : config_.custom_providers.obj_val_) {
        if (def.is_object()) names.push_back(name);
    }
    return names;
}

std::vector<std::string> ConfigManager::get_configured_providers() const {
    std::set<std::string> names;
    for (const auto& [name, value] : config_.api_keys) {
        if (!value.empty()) names.insert(normalize_provider(name));
    }
    for (const auto& [name, value] : config_.default_models) {
        if (!value.empty()) names.insert(normalize_provider(name));
    }
    for (const auto& [name, value] : config_.custom_endpoints) {
        if (!value.empty()) names.insert(normalize_provider(name));
    }
    for (const auto& name : get_custom_provider_names()) names.insert(normalize_provider(name));
    return std::vector<std::string>(names.begin(), names.end());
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
