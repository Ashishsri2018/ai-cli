#include "ai/session.hpp"
#include "ai/json.hpp"
#include <algorithm>

namespace ai {

namespace {

size_t text_tokens(const std::string& text) {
    return (text.size() + 3) / 4;
}

} // namespace

ChatSession::ChatSession(std::string system_prompt)
    : system_prompt_(std::move(system_prompt)) {}

void ChatSession::set_system_prompt(const std::string& prompt) {
    system_prompt_ = prompt;
}

const std::string& ChatSession::get_system_prompt() const {
    return system_prompt_;
}

void ChatSession::add_user_message(const std::string& content) {
    messages_.push_back({Role::User, content, {}});
}

void ChatSession::add_user_message(const std::string& content, const std::vector<Attachment>& attachments) {
    messages_.push_back({Role::User, content, attachments});
}

void ChatSession::add_assistant_message(const std::string& content) {
    messages_.push_back({Role::Assistant, content, {}});
}

void ChatSession::add_message(Role role, const std::string& content) {
    if (role == Role::System) {
        system_prompt_ = content;
    } else {
        messages_.push_back({role, content, {}});
    }
}

const std::vector<ChatMessage>& ChatSession::get_messages() const {
    return messages_;
}

void ChatSession::set_messages(const std::vector<ChatMessage>& messages) {
    messages_ = messages;
}

void ChatSession::trim(size_t max_messages) {
    while (messages_.size() > max_messages && messages_.size() >= 2) {
        messages_.erase(messages_.begin(), messages_.begin() + 2);
    }
}

void ChatSession::pop_back() {
    if (!messages_.empty()) messages_.pop_back();
}

size_t ChatSession::estimated_tokens() const {
    size_t total = text_tokens(system_prompt_);
    for (const auto& msg : messages_) {
        total += 4 + text_tokens(msg.content) + msg.attachments.size() * 1024;
    }
    return total;
}

bool ChatSession::trim_to_token_budget(size_t max_tokens) {
    while (messages_.size() >= 3 && estimated_tokens() > max_tokens) {
        messages_.erase(messages_.begin(), messages_.begin() + 2);
    }
    return estimated_tokens() <= max_tokens;
}

std::string ChatSession::to_json() const {
    Json root = Json::object();
    root["version"] = 1;
    root["system_prompt"] = system_prompt_;
    Json messages = Json::array();
    for (const auto& msg : messages_) {
        Json m = Json::object();
        m["role"] = role_to_string(msg.role);
        m["content"] = msg.content;
        if (!msg.attachments.empty()) {
            Json attachments = Json::array();
            for (const auto& a : msg.attachments) {
                Json item = Json::object();
                item["mime_type"] = a.mime_type;
                item["base64_data"] = a.base64_data;
                attachments.push_back(item);
            }
            m["attachments"] = attachments;
        }
        messages.push_back(m);
    }
    root["messages"] = messages;
    return root.dump(2);
}

ChatSession ChatSession::from_json(const std::string& json, std::string& error) {
    ChatSession session;
    std::string err;
    Json root = Json::parse(json, err);
    if (!err.empty() || !root.is_object()) {
        error = "invalid session file: " + (err.empty() ? "root must be an object" : err);
        return session;
    }
    session.set_system_prompt(root.get("system_prompt").as_string(""));
    const auto& messages = root.get("messages");
    if (!messages.is_array()) {
        error = "invalid session file: missing messages array";
        return session;
    }
    std::vector<ChatMessage> parsed;
    for (size_t i = 0; i < messages.size(); ++i) {
        std::string role = messages[i].get("role").as_string("");
        std::string content = messages[i].get("content").as_string("");
        std::vector<Attachment> attachments;
        const auto& arr = messages[i].get("attachments");
        if (arr.is_array()) {
            for (size_t j = 0; j < arr.size(); ++j) {
                std::string mime = arr[j].get("mime_type").as_string("");
                std::string data = arr[j].get("base64_data").as_string("");
                if (!mime.empty() && !data.empty()) attachments.push_back({mime, data});
            }
        }
        if ((role != "user" && role != "assistant" && role != "system") ||
            (content.empty() && attachments.empty())) {
            error = "invalid session file: bad message at index " + std::to_string(i);
            return session;
        }
        parsed.push_back({string_to_role(role), content, attachments});
    }
    session.set_messages(parsed);
    return session;
}

void ChatSession::clear() {
    messages_.clear();
}

size_t ChatSession::size() const {
    return messages_.size();
}

bool ChatSession::empty() const {
    return messages_.empty();
}

} // namespace ai
