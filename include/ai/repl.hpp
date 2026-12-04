#pragma once

#include <string>
#include <memory>
#include "ai/config.hpp"
#include "ai/session.hpp"
#include "ai/provider.hpp"
#include "ai/http_client.hpp"

namespace ai {

class ReplSession {
public:
    ReplSession(ConfigManager& config_mgr, IHttpClient& http_client, RequestOptions options,
                std::string session_name = "", int timeout_sec = 0);
    void run();

private:
    bool handle_command(const std::string& input);
    void send_turn(const std::string& user_input);
    bool check_and_update_provider();
    void apply_model_limits();
    std::string session_path() const;
    bool save_session(const std::string& name) const;
    bool load_session(const std::string& name);
    void print_session_preview(const std::string& name) const;
    void start_new_chat(const std::string& name);

    ConfigManager& config_mgr_;
    IHttpClient& http_client_;
    RequestOptions options_;
    std::string current_provider_name_;
    std::unique_ptr<LLMProvider> provider_;
    ChatSession session_;
    UsageInfo session_total_usage_;
    UsageInfo last_turn_usage_;
    std::string session_name_;
    std::string pending_file_;
    std::vector<Attachment> pending_images_;
    int timeout_sec_{0};
    int base_max_tokens_{4096};
};

} // namespace ai
