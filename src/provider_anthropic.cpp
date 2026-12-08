#include "ai/provider_anthropic.hpp"
#include "ai/utils.hpp"
#include <algorithm>

namespace ai {

namespace {

std::string text_from_json(const Json& root) {
    if (!root.is_object()) return "";

    if (root.get("type").as_string("") == "content_block_delta") {
        const auto& delta = root.get("delta");
        if (delta.get("type").as_string("") == "text_delta") {
            return delta.get("text").as_string("");
        }
        return "";
    }

    const auto& content = root.get("content");
    if (!content.is_array()) return "";
    std::string text;
    for (size_t i = 0; i < content.size(); ++i) {
        if (content[i].get("type").as_string("text") != "text") continue;
        text += content[i].get("text").as_string("");
    }
    return text;
}

UsageInfo usage_from_json(const Json& root) {
    UsageInfo usage;
    if (!root.is_object()) return usage;

    if (root.get("type").as_string("") == "message_start") {
        const auto& msg = root.get("message");
        if (msg.is_object() && msg.has("usage")) {
            const auto& u = msg.get("usage");
            usage.prompt_tokens = u.get("input_tokens").as_int();
            usage.completion_tokens = u.get("output_tokens").as_int();
            usage.total_tokens = usage.prompt_tokens + usage.completion_tokens;
            usage.cached_tokens = u.get("cache_read_input_tokens").as_int();
            usage.has_usage = true;
        }
        return usage;
    }

    if (root.get("type").as_string("") == "message_delta" && root.has("usage")) {
        const auto& u = root.get("usage");
        usage.completion_tokens = u.get("output_tokens").as_int();
        usage.has_usage = true;
        return usage;
    }

    const auto& u = root.get("usage");
    if (u.is_object()) {
        usage.prompt_tokens = u.get("input_tokens").as_int();
        usage.completion_tokens = u.get("output_tokens").as_int();
        usage.total_tokens = usage.prompt_tokens + usage.completion_tokens;
        usage.cached_tokens = u.get("cache_read_input_tokens").as_int();
        usage.has_usage = true;
    }
    return usage;
}

} // namespace

std::string AnthropicProvider::get_endpoint(const std::string&, const std::string&, bool) const {
    return utils::join_url(base_url_, "/messages");
}

std::vector<std::string> AnthropicProvider::get_headers(const std::string& api_key) const {
    return {
        "x-api-key: " + api_key,
        "anthropic-version: 2023-06-01",
        "Content-Type: application/json"
    };
}

std::string AnthropicProvider::build_request_body(const ChatSession& session, const RequestOptions& options) const {
    Json root = Json::object();
    root["model"] = options.model.empty() ? get_default_model() : options.model;
    root["max_tokens"] = options.max_tokens > 0 ? options.max_tokens : 4096;
    if (options.temperature > 0.0) root["temperature"] = std::min(options.temperature, 1.0);
    root["stream"] = options.stream;

    std::string sys = !options.system_prompt.empty() ? options.system_prompt : session.get_system_prompt();
    if (!sys.empty()) root["system"] = sys;

    Json messages = Json::array();
    for (const auto& msg : session.get_messages()) {
        if (msg.role == Role::System) continue;
        Json m = Json::object();
        m["role"] = (msg.role == Role::Assistant) ? "assistant" : "user";
        if (msg.attachments.empty()) {
            m["content"] = msg.content;
        } else {
            Json content = Json::array();
            Json text = Json::object();
            text["type"] = "text";
            text["text"] = msg.content;
            content.push_back(text);
            for (const auto& attachment : msg.attachments) {
                Json source = Json::object();
                source["type"] = "base64";
                source["media_type"] = attachment.mime_type;
                source["data"] = attachment.base64_data;
                Json image = Json::object();
                image["type"] = "image";
                image["source"] = source;
                content.push_back(image);
            }
            m["content"] = content;
        }
        messages.push_back(m);
    }
    root["messages"] = messages;
    return root.dump();
}

std::string AnthropicProvider::extract_response_text(const std::string& response_json) const {
    std::string err;
    Json root = Json::parse(response_json, err);
    if (!err.empty()) return "";
    return text_from_json(root);
}

UsageInfo AnthropicProvider::extract_usage(const std::string& response_json) const {
    std::string err;
    Json root = Json::parse(response_json, err);
    if (!err.empty()) return UsageInfo{};
    return usage_from_json(root);
}

ParsedResponse AnthropicProvider::parse_response(const std::string& response_json) const {
    ParsedResponse parsed;
    std::string err;
    Json root = Json::parse(response_json, err);
    if (!err.empty()) return parsed;
    parsed.text = text_from_json(root);
    parsed.usage = usage_from_json(root);
    return parsed;
}

void AnthropicProvider::process_stream_chunk(const std::string& raw_chunk, std::string& line_buffer,
                                             StreamCallback callback, UsageCallback usage_callback) {
    line_buffer += raw_chunk;
    utils::consume_sse_lines(line_buffer, [&](const std::string& raw_line) {
        std::string line = utils::trim(raw_line);
        if (line.empty() || !utils::starts_with(line, "data:")) return;
        std::string data = utils::trim(line.substr(5));
        if (data.empty() || data == "[DONE]") return;

        std::string err;
        Json root = Json::parse(data, err);
        if (!err.empty() || !root.is_object()) return;

        std::string token = text_from_json(root);
        if (!token.empty() && callback) callback(token);

        if (!usage_callback) return;
        std::string type = root.get("type").as_string("");
        if (type == "message_start") {
            stream_usage_ = UsageInfo{};
            const auto& msg = root.get("message");
            if (msg.is_object() && msg.has("usage")) {
                const auto& u = msg.get("usage");
                stream_usage_.prompt_tokens = u.get("input_tokens").as_int();
                stream_usage_.cached_tokens = u.get("cache_read_input_tokens").as_int();
                stream_usage_.has_usage = true;
            }
        } else if (type == "message_delta") {
            if (root.has("usage")) {
                const auto& u = root.get("usage");
                stream_usage_.completion_tokens = u.get("output_tokens").as_int();
                stream_usage_.total_tokens = stream_usage_.prompt_tokens + stream_usage_.completion_tokens;
                stream_usage_.has_usage = true;
                usage_callback(stream_usage_);
            }
        } else if (type == "message_stop" && stream_usage_.has_usage) {
            usage_callback(stream_usage_);
        }
    });
}

std::vector<std::string> AnthropicProvider::list_models(IHttpClient& client, const std::string& api_key) {
    std::vector<std::string> models;
    HttpResponse resp = client.get(utils::join_url(base_url_, "/models"), get_headers(api_key));
    if (!resp.success) return models;

    std::string err;
    Json root = Json::parse(resp.body, err);
    if (!err.empty() || !root.is_object()) return models;
    const auto& arr = root.get("data");
    if (!arr.is_array()) return models;

    for (size_t i = 0; i < arr.size(); ++i) {
        std::string id = arr[i].get("id").as_string("");
        if (!id.empty()) models.push_back(id);
    }
    return models;
}

QuotaInfo AnthropicProvider::check_quota(IHttpClient& client, const std::string& api_key) {
    QuotaInfo q;
    q.provider = "anthropic";
    q.console_url = "https://console.anthropic.com/settings/billing";

    if (api_key.empty()) {
        q.success = false;
        q.error_message = "No API key configured for Anthropic.";
        return q;
    }

    HttpResponse resp = client.get(utils::join_url(base_url_, "/models"), get_headers(api_key));
    if (resp.success && resp.status_code == 200) {
        q.supported = true;
        q.success = true;
        q.status = "Active";
        q.info_message = "Standard API key verified. Anthropic Claude manages prepaid credit balance & rate limits in the Anthropic Console.";
    } else {
        q.success = false;
        q.status = "Error / Inactive";
        q.error_message = !resp.error.empty() ? resp.error : ("HTTP " + std::to_string(resp.status_code) + " - " + resp.body);
    }
    return q;
}

} // namespace ai
