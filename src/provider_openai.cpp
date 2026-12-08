#include "ai/provider_openai.hpp"
#include "ai/utils.hpp"
#include <algorithm>
#include <iomanip>
#include <sstream>

namespace ai {

namespace {

ModelLimits find_model_limits(const std::map<std::string, ModelLimits>& limits, const std::string& model) {
    auto it = limits.find(model);
    if (it != limits.end()) return it->second;
    std::string norm = utils::to_lower(utils::trim(model));
    for (const auto& [name, value] : limits) {
        if (utils::to_lower(utils::trim(name)) == norm) return value;
    }
    return ModelLimits{};
}

std::string text_from_json(const Json& root) {
    if (!root.is_object()) return "";
    const auto& choices = root.get("choices");
    if (!choices.is_array() || choices.size() == 0) return "";
    const auto& choice = choices[0];
    if (choice.has("message") && choice.get("message").has("content")) {
        return choice.get("message").get("content").as_string();
    }
    if (choice.has("delta") && choice.get("delta").has("content")) {
        return choice.get("delta").get("content").as_string();
    }
    return "";
}

UsageInfo usage_from_json(const Json& root) {
    UsageInfo usage;
    if (!root.is_object()) return usage;
    const auto& u = root.get("usage");
    if (u.is_object()) {
        usage.prompt_tokens = u.get("prompt_tokens").as_int();
        usage.completion_tokens = u.get("completion_tokens").as_int();
        usage.total_tokens = u.get("total_tokens").as_int();
        if (usage.total_tokens == 0 && (usage.prompt_tokens > 0 || usage.completion_tokens > 0)) {
            usage.total_tokens = usage.prompt_tokens + usage.completion_tokens;
        }
        const auto& details = u.get("prompt_tokens_details");
        if (details.is_object()) {
            usage.cached_tokens = details.get("cached_tokens").as_int();
        }
        usage.has_usage = true;
    }
    return usage;
}

} // namespace

OpenAIProvider::OpenAIProvider(std::string name, std::string default_model, std::string base_url,
                               std::map<std::string, Json> model_options,
                               std::map<std::string, std::string> extra_headers,
                               std::map<std::string, ModelLimits> model_limits)
    : name_(std::move(name)), default_model_(std::move(default_model)), base_url_(std::move(base_url)),
      model_options_(std::move(model_options)), extra_headers_(std::move(extra_headers)),
      model_limits_(std::move(model_limits)) {}

ModelLimits OpenAIProvider::get_model_limits(const std::string& model) const {
    return find_model_limits(model_limits_, model);
}

std::string OpenAIProvider::get_endpoint(const std::string&, const std::string&, bool) const {
    if (utils::ends_with(base_url_, "/chat/completions")) return base_url_;
    if (utils::ends_with(base_url_, "/")) return base_url_ + "chat/completions";
    return base_url_ + "/chat/completions";
}

std::vector<std::string> OpenAIProvider::get_headers(const std::string& api_key) const {
    std::vector<std::string> headers = {"Content-Type: application/json"};
    if (!api_key.empty()) {
        headers.push_back("Authorization: Bearer " + api_key);
    }
    for (const auto& [name, value] : extra_headers_) {
        std::string safe = utils::replace_all(utils::replace_all(value, "\r", ""), "\n", "");
        headers.push_back(name + ": " + safe);
    }
    return headers;
}

std::string OpenAIProvider::build_request_body(const ChatSession& session, const RequestOptions& options) const {
    Json root = Json::object();
    root["model"] = options.model.empty() ? default_model_ : options.model;
    std::string model = options.model.empty() ? default_model_ : options.model;
    bool reasoning = model.find("o1") == 0 || model.find("o3") == 0 ||
                     model.find("o4") == 0 || model.find("gpt-5") == 0;
    if (!reasoning) root["temperature"] = options.temperature;
    root["stream"] = options.stream;

    if (options.stream && name_ == "openai") {
        Json stream_options = Json::object();
        stream_options["include_usage"] = true;
        root["stream_options"] = stream_options;
    }

    ModelLimits limits = get_model_limits(model);
    if (limits.output > 0 || options.max_tokens_explicit) {
        int max_output = resolve_output_tokens(options.max_tokens, options.max_tokens_explicit, limits);
        root[reasoning ? "max_completion_tokens" : "max_tokens"] = max_output;
    }

    Json messages = Json::array();
    std::string sys = !options.system_prompt.empty() ? options.system_prompt : session.get_system_prompt();
    if (!sys.empty()) {
        Json s_msg = Json::object();
        s_msg["role"] = "system";
        s_msg["content"] = sys;
        messages.push_back(s_msg);
    }
    for (const auto& msg : session.get_messages()) {
        Json m = Json::object();
        m["role"] = role_to_string(msg.role);
        if (msg.attachments.empty()) {
            m["content"] = msg.content;
        } else {
            Json content = Json::array();
            Json text = Json::object();
            text["type"] = "text";
            text["text"] = msg.content;
            content.push_back(text);
            for (const auto& attachment : msg.attachments) {
                Json image = Json::object();
                image["url"] = "data:" + attachment.mime_type + ";base64," + attachment.base64_data;
                Json part = Json::object();
                part["type"] = "image_url";
                part["image_url"] = image;
                content.push_back(part);
            }
            m["content"] = content;
        }
        messages.push_back(m);
    }
    root["messages"] = messages;

    auto model_options = model_options_.find(model);
    if (model_options != model_options_.end() && model_options->second.is_object()) {
        for (const auto& [key, value] : model_options->second.obj_val_) root[key] = value;
    }
    return root.dump();
}

std::string OpenAIProvider::extract_response_text(const std::string& response_json) const {
    std::string err;
    Json root = Json::parse(response_json, err);
    if (!err.empty()) return "";
    return text_from_json(root);
}

UsageInfo OpenAIProvider::extract_usage(const std::string& response_json) const {
    std::string err;
    Json root = Json::parse(response_json, err);
    if (!err.empty()) return UsageInfo{};
    return usage_from_json(root);
}

ParsedResponse OpenAIProvider::parse_response(const std::string& response_json) const {
    ParsedResponse parsed;
    std::string err;
    Json root = Json::parse(response_json, err);
    if (!err.empty()) return parsed;
    parsed.text = text_from_json(root);
    parsed.usage = usage_from_json(root);
    return parsed;
}

void OpenAIProvider::process_stream_chunk(const std::string& raw_chunk, std::string& line_buffer, StreamCallback callback, UsageCallback usage_callback) {
    line_buffer += raw_chunk;
    utils::consume_sse_lines(line_buffer, [&](const std::string& raw_line) {
        std::string line = utils::trim(raw_line);
        if (line.empty() || !utils::starts_with(line, "data:")) return;
        std::string data = utils::trim(line.substr(5));
        if (data.empty() || data == "[DONE]") return;

        std::string err;
        Json root = Json::parse(data, err);
        if (!err.empty()) return;

        std::string token = text_from_json(root);
        if (!token.empty() && callback) callback(token);

        if (usage_callback) {
            UsageInfo usage = usage_from_json(root);
            if (usage.has_usage) usage_callback(usage);
        }
    });
}

std::vector<std::string> OpenAIProvider::list_models(IHttpClient& client, const std::string& api_key) {
    std::vector<std::string> models;
    std::string base = base_url_;
    if (utils::ends_with(base, "/chat/completions")) {
        base = base.substr(0, base.size() - 17);
    }
    if (utils::ends_with(base, "/")) base.pop_back();
    std::string url = base + "/models";

    auto headers = get_headers(api_key);
    HttpResponse resp = client.get(url, headers);
    if (!resp.success) return models;

    std::string err;
    Json root = Json::parse(resp.body, err);
    if (!err.empty() || !root.is_object()) return models;

    const auto& arr = root.get("data");
    if (!arr.is_array()) return models;

    for (size_t i = 0; i < arr.size(); ++i) {
        std::string id = arr[i].get("id").as_string();
        if (!id.empty()) models.push_back(id);
    }
    return models;
}

QuotaInfo OpenAIProvider::check_quota(IHttpClient& client, const std::string& api_key) {
    QuotaInfo q;
    q.provider = name_;

    if (name_ == "ollama") {
        q.supported = true;
        q.success = true;
        q.status = "Local";
        q.info_message = "Local model runner (no API quota or credit limit).";
        return q;
    }

    if (api_key.empty()) {
        q.success = false;
        q.error_message = "No API key configured for provider '" + name_ + "'.";
        return q;
    }

    auto headers = get_headers(api_key);

    if (name_ == "deepseek") {
        q.console_url = "https://platform.deepseek.com/top_up";
        std::string url = utils::ends_with(base_url_, "/v1")
                              ? base_url_.substr(0, base_url_.size() - 3) + "/user/balance"
                              : "https://api.deepseek.com/user/balance";
        HttpResponse resp = client.get(url, headers);
        if (resp.success) {
            std::string err;
            Json root = Json::parse(resp.body, err);
            if (err.empty() && root.is_object()) {
                q.supported = true;
                q.success = true;
                bool is_avail = root.get("is_available").as_bool(true);
                q.status = is_avail ? "Active" : "Unavailable / Low Balance";
                const auto& arr = root.get("balance_infos");
                if (arr.is_array() && arr.size() > 0) {
                    const auto& info = arr[0];
                    q.currency = info.get("currency").as_string("USD");
                    q.total_balance = info.get("total_balance").as_string();
                    q.granted_balance = info.get("granted_balance").as_string();
                    q.topped_up_balance = info.get("topped_up_balance").as_string();
                }
                return q;
            }
        }
        q.success = false;
        q.error_message = !resp.error.empty() ? resp.error : ("HTTP " + std::to_string(resp.status_code) + " - " + resp.body);
        return q;
    }

    if (name_ == "openrouter" || base_url_.find("openrouter.ai") != std::string::npos) {
        q.console_url = "https://openrouter.ai/credits";
        std::string url = base_url_.find("openrouter.ai") != std::string::npos
                              ? (utils::ends_with(base_url_, "/") ? base_url_ : base_url_ + "/") + "credits"
                              : "https://openrouter.ai/api/v1/credits";
        HttpResponse resp = client.get(url, headers);
        if (resp.success) {
            std::string err;
            Json root = Json::parse(resp.body, err);
            if (err.empty() && root.is_object() && root.has("data")) {
                q.supported = true;
                q.success = true;
                q.status = "Active";
                q.currency = "USD";
                const auto& data = root.get("data");
                double credits = data.get("total_credits").as_number(0.0);
                double usage = data.get("total_usage").as_number(0.0);
                double remaining = credits - usage;
                std::ostringstream ss_bal, ss_use;
                ss_bal << std::fixed << std::setprecision(4) << remaining;
                ss_use << std::fixed << std::setprecision(4) << usage;
                q.total_balance = ss_bal.str();
                q.total_usage = ss_use.str();
                return q;
            }
        }
        q.success = false;
        q.error_message = !resp.error.empty() ? resp.error : ("HTTP " + std::to_string(resp.status_code) + " - " + resp.body);
        return q;
    }

    if (name_ == "groq") {
        q.console_url = "https://console.groq.com/settings/limits";
        auto models = list_models(client, api_key);
        if (!models.empty()) {
            q.supported = true;
            q.success = true;
            q.status = "Active";
            q.info_message = "Standard API key verified. Groq manages rate limits (RPM/TPM) per tier in the Groq console.";
        } else {
            q.success = false;
            q.error_message = "Authentication or connection failed for Groq.";
        }
        return q;
    }

    // Default OpenAI & custom endpoints
    q.console_url = "https://platform.openai.com/usage";
    auto models = list_models(client, api_key);
    if (!models.empty()) {
        q.supported = true;
        q.success = true;
        q.status = "Active";
        q.info_message = "Standard API key verified. OpenAI project keys (sk-...) do not expose billing endpoints. View account balance & costs in the OpenAI usage dashboard.";
    } else {
        q.success = false;
        q.error_message = "Authentication or connection failed for provider '" + name_ + "'.";
    }
    return q;
}

} // namespace ai
