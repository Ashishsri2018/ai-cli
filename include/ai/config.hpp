#pragma once

#include <string>
#include <map>
#include <set>
#include <optional>
#include <vector>
#include "ai/json.hpp"
#include "ai/types.hpp"

namespace ai {

struct Config {
    std::string default_provider{"google"};
    std::map<std::string, std::string> default_models;
    std::map<std::string, std::string> api_keys;
    std::map<std::string, std::string> custom_endpoints;
    std::string system_prompt{""};
    std::string user_agent{""};
    double temperature{0.7};
    int max_tokens{4096};
    int max_history{50};
    Json custom_providers{JsonType::Object};
};

class ConfigManager {
public:
    ConfigManager();
    explicit ConfigManager(std::string config_path);

    bool load();
    bool save();

    void set_api_key(const std::string& provider, const std::string& key);
    bool delete_api_key(const std::string& provider);
    std::optional<std::string> get_api_key(const std::string& provider) const;
    bool had_decrypt_failure(const std::string& provider) const;

    void set_default_provider(const std::string& provider);
    std::string get_default_provider() const;

    void set_default_model(const std::string& provider, const std::string& model);
    std::string get_default_model(const std::string& provider) const;

    void set_custom_endpoint(const std::string& provider, const std::string& url);
    std::optional<std::string> get_custom_endpoint(const std::string& provider) const;

    bool is_custom_provider(const std::string& provider) const;
    void set_custom_provider(const std::string& provider, const std::string& base_url,
                             const std::string& default_model, const ModelLimits& limits = {});
    bool delete_custom_provider(const std::string& provider);
    std::vector<std::string> get_custom_provider_names() const;
    std::vector<std::string> get_configured_providers() const;
    std::optional<std::string> get_custom_provider_base_url(const std::string& provider) const;
    std::string get_custom_provider_default_model(const std::string& provider) const;
    std::map<std::string, Json> get_custom_provider_model_options(const std::string& provider) const;
    std::map<std::string, ModelLimits> get_custom_provider_model_limits(const std::string& provider) const;
    ModelLimits get_custom_provider_model_limits(const std::string& provider, const std::string& model) const;
    std::map<std::string, std::string> get_custom_provider_headers(const std::string& provider) const;
    std::optional<std::string> get_custom_provider_api_key(const std::string& provider) const;

    void set_system_prompt(const std::string& prompt);
    std::string get_system_prompt() const;

    void set_user_agent(const std::string& user_agent);
    std::string get_user_agent() const;

    void set_temperature(double temp);
    double get_temperature() const;

    void set_max_tokens(int value);
    int get_max_tokens() const;
    void set_max_history(int value);
    int get_max_history() const;

    const Config& get_config() const { return config_; }
    bool load_ok() const { return load_ok_; }
    const std::string& load_error() const { return load_error_; }
    static std::string normalize_provider(const std::string& provider);

private:
    std::string config_path_;
    Config config_;
    bool load_ok_{true};
    std::string load_error_;
    mutable std::map<std::string, std::string> decrypted_keys_;
    mutable std::set<std::string> decrypt_failures_;
    void init_defaults();
};

} // namespace ai
