#pragma once

#include <vector>
#include <string>
#include <cstddef>
#include "ai/types.hpp"

namespace ai {

inline constexpr size_t kMaxSessionFileBytes = 64 * 1024 * 1024;

class ChatSession {
public:
    ChatSession() = default;
    explicit ChatSession(std::string system_prompt);

    void set_system_prompt(const std::string& prompt);
    const std::string& get_system_prompt() const;

    void add_user_message(const std::string& content);
    void add_user_message(const std::string& content, const std::vector<Attachment>& attachments);
    void add_assistant_message(const std::string& content);
    void add_message(Role role, const std::string& content);

    const std::vector<ChatMessage>& get_messages() const;
    void set_messages(const std::vector<ChatMessage>& messages);
    void trim(size_t max_messages);
    void pop_back();
    size_t estimated_tokens() const;
    bool trim_to_token_budget(size_t max_tokens);
    std::string to_json() const;
    static ChatSession from_json(const std::string& json, std::string& error);
    void clear();
    size_t size() const;
    bool empty() const;

private:
    std::string system_prompt_;
    std::vector<ChatMessage> messages_;
};

} // namespace ai
