#pragma once

#include <string>
#include <vector>
#include <memory>
#include <optional>
#include <algorithm>
#include "ai/types.hpp"
#include "ai/session.hpp"
#include "ai/json.hpp"
#include "ai/http_client.hpp"

namespace ai {

class ConfigManager;

struct ParsedResponse {
    std::string text;
    UsageInfo usage;
};

inline int resolve_output_tokens(int requested, bool explicit_limit, const ModelLimits& limits) {
    if (limits.output <= 0) return requested;
    if (!explicit_limit || requested <= 0) return limits.output;
    return std::min(requested, limits.output);
}

inline size_t resolve_prompt_budget(const ModelLimits& limits, int output_tokens) {
    int budget = limits.context;
    if (budget > 0 && output_tokens > 0 && output_tokens < budget) budget -= output_tokens;
    if (limits.input > 0 && (budget <= 0 || limits.input < budget)) budget = limits.input;
    return budget > 0 ? static_cast<size_t>(budget) : 0;
}

class LLMProvider {
public:
    virtual ~LLMProvider() = default;
    virtual std::string get_name() const = 0;
    virtual std::string get_default_model() const = 0;
    virtual ModelLimits get_model_limits(const std::string& /*model*/) const { return ModelLimits{}; }
    virtual std::string get_endpoint(const std::string& model, const std::string& api_key, bool stream) const = 0;
    virtual std::vector<std::string> get_headers(const std::string& api_key) const = 0;
    virtual std::string build_request_body(const ChatSession& session, const RequestOptions& options) const = 0;
    virtual std::string extract_response_text(const std::string& response_json) const = 0;
    virtual UsageInfo extract_usage(const std::string& /*response_json*/) const { return UsageInfo{}; }
    virtual ParsedResponse parse_response(const std::string& response_json) const {
        ParsedResponse parsed;
        parsed.text = extract_response_text(response_json);
        parsed.usage = extract_usage(response_json);
        return parsed;
    }
    virtual void process_stream_chunk(const std::string& raw_chunk, std::string& line_buffer, StreamCallback callback, UsageCallback usage_callback = nullptr) = 0;
    virtual void reset_stream_state() {}
    virtual std::vector<std::string> list_models(IHttpClient& client, const std::string& api_key) = 0;
    virtual QuotaInfo check_quota(IHttpClient& /*client*/, const std::string& /*api_key*/) {
        QuotaInfo q;
        q.provider = get_name();
        q.supported = false;
        q.info_message = "Account balance API is not exposed for standard API keys. Check your provider console.";
        return q;
    }
};

class ProviderFactory {
public:
    static std::unique_ptr<LLMProvider> create(const std::string& name, const std::optional<std::string>& custom_endpoint = std::nullopt);
    static std::unique_ptr<LLMProvider> create(const ConfigManager& config, const std::string& name);
    static std::vector<std::string> get_supported_providers();
    static std::vector<std::string> get_supported_providers(const ConfigManager& config);
};

} // namespace ai
