#include "ai/provider.hpp"
#include "ai/provider_gemini.hpp"
#include "ai/provider_openai.hpp"
#include "ai/provider_anthropic.hpp"
#include "ai/config.hpp"
#include "ai/utils.hpp"
#include <algorithm>

namespace ai {

std::unique_ptr<LLMProvider> ProviderFactory::create(const std::string& raw_name, const std::optional<std::string>& custom_endpoint) {
    std::string name = utils::to_lower(utils::trim(raw_name));

    if (name == "google" || name == "gemini") {
        return std::make_unique<GoogleGeminiProvider>(custom_endpoint.value_or("https://generativelanguage.googleapis.com/v1beta"));
    }
    if (name == "anthropic" || name == "claude") {
        return std::make_unique<AnthropicProvider>(custom_endpoint.value_or("https://api.anthropic.com/v1"));
    }
    if (name == "groq") {
        std::string url = custom_endpoint.value_or("https://api.groq.com/openai/v1");
        return std::make_unique<OpenAIProvider>("groq", "llama-3.3-70b-versatile", url);
    }
    if (name == "deepseek") {
        std::string url = custom_endpoint.value_or("https://api.deepseek.com/v1");
        return std::make_unique<OpenAIProvider>("deepseek", "deepseek-chat", url);
    }
    if (name == "ollama") {
        std::string url = custom_endpoint.value_or("http://localhost:11434/v1");
        return std::make_unique<OpenAIProvider>("ollama", "llama3.2", url);
    }
    if (name == "openrouter") {
        std::string url = custom_endpoint.value_or("https://openrouter.ai/api/v1");
        return std::make_unique<OpenAIProvider>("openrouter", "openai/gpt-4o-mini", url);
    }
    if (name == "openai" || name == "custom") {
        std::string url = custom_endpoint.value_or("https://api.openai.com/v1");
        return std::make_unique<OpenAIProvider>(name, "gpt-4o-mini", url);
    }
    if (custom_endpoint) {
        return std::make_unique<OpenAIProvider>(name, "default", *custom_endpoint);
    }
    return nullptr;
}

std::unique_ptr<LLMProvider> ProviderFactory::create(const ConfigManager& config, const std::string& raw_name) {
    std::string name = utils::to_lower(utils::trim(raw_name));
    if (!config.is_custom_provider(name)) {
        return create(name, config.get_custom_endpoint(name));
    }

    auto base_url = config.get_custom_endpoint(name);
    if (!base_url) base_url = config.get_custom_provider_base_url(name);
    if (!base_url || base_url->empty()) return nullptr;

    return std::make_unique<OpenAIProvider>(
        name,
        config.get_custom_provider_default_model(name),
        *base_url,
        config.get_custom_provider_model_options(name),
        config.get_custom_provider_headers(name),
        config.get_custom_provider_model_limits(name));
}

std::vector<std::string> ProviderFactory::get_supported_providers() {
    return {"google", "openai", "anthropic", "groq", "deepseek", "ollama", "openrouter", "custom"};
}

std::vector<std::string> ProviderFactory::get_supported_providers(const ConfigManager& config) {
    auto providers = get_supported_providers();
    for (const auto& name : config.get_custom_provider_names()) {
        if (std::find(providers.begin(), providers.end(), name) == providers.end()) {
            providers.push_back(name);
        }
    }
    return providers;
}

} // namespace ai
