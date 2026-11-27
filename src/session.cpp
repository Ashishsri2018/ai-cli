#include "ai/session.hpp"
#include "ai/json.hpp"
#include <algorithm>

namespace ai {

ChatSession::ChatSession(std::string system_prompt)
    : system_prompt_(std::move(system_prompt)) {}

void ChatSession::set_system_prompt(const std::string& prompt) {
    system_prompt_ = prompt;
}

const std::string& ChatSession::get_system_prompt() const {
    return system_prompt_;
}

void ChatSession::add_user_message(const std::string& content) {
    messages_.push_back({Role::User, content});
}

void ChatSession::add_assistant_message(const std::string& content) {
    messages_.push_back({Role::Assistant, content});
}

void ChatSession::add_message(Role role, const std::string& content) {
    if (role == Role::System) {
        system_prompt_ = content;
    } else {
        messages_.push_back({role, content});
    }
}

const std::vector<ChatMessage>& ChatSession::get_messages() const {
    return messages_;
}

void ChatSession::set_messages(const std::vector<ChatMessage>& messages) {
    messages_ = messages;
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
        if ((role != "user" && role != "assistant" && role != "system") || content.empty()) {
            error = "invalid session file: bad message at index " + std::to_string(i);
            return session;
        }
        parsed.push_back({string_to_role(role), content});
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
