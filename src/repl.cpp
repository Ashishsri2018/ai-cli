#include "ai/repl.hpp"
#include "ai/terminal.hpp"
#include "ai/utils.hpp"
#include <iostream>

namespace ai {

namespace {

std::string command_token(const std::string& cmd) {
    auto parts = utils::split(cmd, ' ');
    return parts.empty() ? "" : parts[0];
}

std::string command_arg(const std::string& cmd) {
    size_t pos = cmd.find(' ');
    return pos == std::string::npos ? "" : utils::trim(cmd.substr(pos + 1));
}

bool attach_file(const std::string& path, std::string& out) {
    std::string content;
    if (!utils::read_file(path, content, 256 * 1024)) {
        term::print_error("Cannot read file: " + path);
        return false;
    }
    if (utils::looks_binary(content)) {
        term::print_error("File appears to be binary: " + path);
        return false;
    }
    out = "\n\nFile: " + path + "\n```\n" + content + "\n```";
    return true;
}

} // namespace

ReplSession::ReplSession(ConfigManager& config_mgr, IHttpClient& http_client,
                         RequestOptions options, std::string session_name, int timeout_sec)
    : config_mgr_(config_mgr), http_client_(http_client), options_(std::move(options)),
      session_name_(std::move(session_name)), timeout_sec_(timeout_sec) {
    if (!options_.system_prompt.empty()) session_.set_system_prompt(options_.system_prompt);
}

std::string ReplSession::session_path() const {
    return utils::get_session_path(session_name_.empty() ? "default" : session_name_);
}

bool ReplSession::save_session(const std::string& name) const {
    if (!utils::write_file(utils::get_session_path(name), session_.to_json(), true)) {
        term::print_error("Could not save session '" + name + "'.");
        return false;
    }
    return true;
}

bool ReplSession::load_session(const std::string& name) {
    std::string content;
    if (!utils::read_file(utils::get_session_path(name), content)) {
        term::print_error("No saved session named '" + name + "'.");
        return false;
    }
    std::string error;
    ChatSession loaded = ChatSession::from_json(content, error);
    if (!error.empty()) {
        term::print_error(error);
        return false;
    }
    session_ = std::move(loaded);
    options_.system_prompt = session_.get_system_prompt();
    session_total_usage_ = UsageInfo{};
    last_turn_usage_ = UsageInfo{};
    return true;
}

bool ReplSession::check_and_update_provider() {
    std::string prov = current_provider_name_.empty() ? config_mgr_.get_default_provider() : current_provider_name_;
    current_provider_name_ = ConfigManager::normalize_provider(prov);

    auto custom_endpoint = config_mgr_.get_custom_endpoint(current_provider_name_);
    auto provider = ProviderFactory::create(current_provider_name_, custom_endpoint);
    if (!provider) {
        term::print_error("Unsupported provider: " + current_provider_name_);
        return false;
    }
    provider_ = std::move(provider);
    if (options_.model.empty()) options_.model = config_mgr_.get_default_model(current_provider_name_);
    return true;
}

bool ReplSession::handle_command(const std::string& input) {
    std::string cmd = utils::trim(input);
    std::string token = command_token(cmd);
    std::string arg = command_arg(cmd);

    if (token == "quit" || token == "exit" || token == "/quit" || token == "/exit") return false;

    if (token == "/clear") {
        session_.clear();
        session_total_usage_ = UsageInfo{};
        last_turn_usage_ = UsageInfo{};
        term::print_success("Conversation history and usage counters cleared.");
    } else if (token == "/model") {
        if (!arg.empty()) {
            options_.model = arg;
            term::print_success("Switched model to: " + options_.model);
        } else {
            term::print_info("Current model: " + options_.model);
        }
    } else if (token == "/models") {
        if (!provider_) { term::print_error("No active provider."); return true; }
        std::string key = config_mgr_.get_api_key(current_provider_name_).value_or("");
        term::print_info("Fetching models for " + current_provider_name_ + "...");
        auto models = provider_->list_models(http_client_, key);
        if (models.empty()) term::print_error("No models returned from API.");
        for (const auto& m : models) {
            std::cout << "  " << (m == options_.model ? term::colorize("* " + m + " (active)", term::Color::Green) : "- " + m) << "\n";
        }
    } else if (token == "/provider") {
        if (!arg.empty()) {
            std::string old_provider = current_provider_name_;
            std::string old_model = options_.model;
            current_provider_name_ = ConfigManager::normalize_provider(arg);
            options_.model.clear();
            if (!check_and_update_provider()) {
                current_provider_name_ = old_provider;
                options_.model = old_model;
                check_and_update_provider();
                return true;
            }
            term::print_success("Switched provider to: " + current_provider_name_ + " (model: " + options_.model + ")");
        } else {
            term::print_info("Current provider: " + current_provider_name_);
        }
    } else if (token == "/system") {
        session_.set_system_prompt(arg);
        options_.system_prompt = arg;
        term::print_success(arg.empty() ? "System prompt cleared." : "Updated system prompt.");
    } else if (token == "/file") {
        std::string attachment;
        if (arg.empty()) {
            term::print_error("Usage: /file <path>");
        } else if (attach_file(arg, attachment)) {
            pending_file_ = attachment;
            term::print_success("File will be attached to your next message.");
        }
    } else if (token == "/usage") {
        std::string sub = utils::to_lower(arg);
        if (sub.empty()) {
            if (session_total_usage_.has_usage) {
                std::cout << term::colorize("Session Total Token Usage:", term::Color::Bold) << "\n";
                term::print_usage(session_total_usage_);
                if (last_turn_usage_.has_usage) {
                    std::cout << term::colorize("Last Turn Token Usage:", term::Color::Dim) << "\n";
                    term::print_usage(last_turn_usage_);
                }
            } else {
                term::print_info("No token usage recorded yet for this session.");
            }
        } else if (sub == "on" || sub == "true" || sub == "1") {
            options_.show_usage = true;
            term::print_success("Per-turn token usage display enabled.");
        } else if (sub == "off" || sub == "false" || sub == "0") {
            options_.show_usage = false;
            term::print_success("Per-turn token usage display disabled.");
        } else {
            term::print_error("Usage: /usage [on|off]");
        }
    } else if (token == "/quota" || token == "/balance") {
        if (!provider_) { term::print_error("No active provider."); return true; }
        std::string key = config_mgr_.get_api_key(current_provider_name_).value_or("");
        term::print_info("Checking quota / balance for " + current_provider_name_ + "...");
        term::print_quota(provider_->check_quota(http_client_, key));
    } else if (token == "/save") {
        std::string name = arg.empty() ? (session_name_.empty() ? "default" : session_name_) : arg;
        if (save_session(name)) term::print_success("Saved session '" + name + "'.");
    } else if (token == "/load") {
        std::string name = arg.empty() ? (session_name_.empty() ? "default" : session_name_) : arg;
        if (load_session(name)) term::print_success("Loaded session '" + name + "'.");
    } else if (token == "/history") {
        term::print_info("Total messages in history: " + std::to_string(session_.size()));
    } else if (token == "/help") {
        std::cout << "Commands: /help, /clear, /models, /model <name>, /provider <name>, /system <prompt>, "
                     "/file <path>, /usage [on|off], /quota, /save [name], /load [name], /history, quit\n";
    } else {
        term::print_error("Unknown command '" + token + "'. Type /help for available commands.");
    }
    return true;
}

void ReplSession::send_turn(const std::string& user_input) {
    auto api_key_opt = config_mgr_.get_api_key(current_provider_name_);
    std::string api_key = api_key_opt.value_or("");
    if (api_key.empty() && current_provider_name_ != "ollama") {
        term::print_error("No API key configured for provider '" + current_provider_name_ + "'. Set via: ai --set api <key> " + current_provider_name_);
        return;
    }
    if (!provider_) {
        term::print_error("No active provider.");
        return;
    }

    std::string message = user_input + pending_file_;
    pending_file_.clear();

    ChatSession working = session_;
    working.add_user_message(message);

    std::string url = provider_->get_endpoint(options_.model, api_key, options_.stream);
    auto headers = provider_->get_headers(api_key);
    std::string body = provider_->build_request_body(working, options_);

    std::string assistant_reply;
    std::string sse_buffer;
    UsageInfo turn_usage;

    if (options_.stream) {
        provider_->reset_stream_state();
        auto on_chunk = [&](const std::string& raw) {
            provider_->process_stream_chunk(raw, sse_buffer, [&](const std::string& token) {
                std::cout << token;
                std::cout.flush();
                assistant_reply += token;
            }, [&](const UsageInfo& u) {
                turn_usage = u;
            });
        };
        HttpResponse resp = timeout_sec_ > 0 ? http_client_.post_stream(url, headers, body, on_chunk, timeout_sec_)
                                             : http_client_.post_stream(url, headers, body, on_chunk);
        if (resp.success) on_chunk("\n");
        std::cout << "\n\n";
        if (!resp.success) {
            term::print_error("Request failed: " + (!resp.error.empty() ? resp.error : ("HTTP " + std::to_string(resp.status_code) + " - " + resp.body)));
            return;
        }
    } else {
        HttpResponse resp = timeout_sec_ > 0 ? http_client_.post(url, headers, body, timeout_sec_)
                                             : http_client_.post(url, headers, body);
        if (!resp.success) {
            term::print_error("Request failed: " + (!resp.error.empty() ? resp.error : ("HTTP " + std::to_string(resp.status_code) + " - " + resp.body)));
            return;
        }
        assistant_reply = provider_->extract_response_text(resp.body);
        std::cout << assistant_reply << "\n\n";
        turn_usage = provider_->extract_usage(resp.body);
    }

    session_ = std::move(working);
    if (!assistant_reply.empty()) session_.add_assistant_message(assistant_reply);

    if (turn_usage.has_usage) {
        last_turn_usage_ = turn_usage;
        session_total_usage_.prompt_tokens += turn_usage.prompt_tokens;
        session_total_usage_.completion_tokens += turn_usage.completion_tokens;
        session_total_usage_.total_tokens += turn_usage.total_tokens;
        session_total_usage_.cached_tokens += turn_usage.cached_tokens;
        session_total_usage_.has_usage = true;
        if (options_.show_usage) {
            term::print_usage(turn_usage);
            std::cout << "\n";
        }
    }
}

void ReplSession::run() {
    if (!check_and_update_provider()) return;
    if (!session_name_.empty()) {
        std::string existing;
        if (utils::read_file(session_path(), existing)) {
            std::string error;
            ChatSession loaded = ChatSession::from_json(existing, error);
            if (error.empty()) {
                session_ = std::move(loaded);
                options_.system_prompt = session_.get_system_prompt();
                term::print_success("Resumed session '" + session_name_ + "'.");
            }
        }
    }
    term::print_banner(current_provider_name_, options_.model);

    std::string input;
    std::string pending;
    while (true) {
        std::cout << term::colorize(pending.empty() ? "> " : "...> ", term::Color::Cyan);
        if (!std::getline(std::cin, input)) {
            if (!pending.empty()) break;
            break;
        }
        input = utils::trim(input);
        if (!input.empty() && input.back() == '\\') {
            pending += input.substr(0, input.size() - 1) + "\n";
            continue;
        }
        input = utils::trim(pending + input);
        pending.clear();
        if (input.empty()) continue;

        if (input[0] == '/' || input == "quit" || input == "exit") {
            if (!handle_command(input)) break;
            continue;
        }
        send_turn(input);
    }
    if (!session_name_.empty() && !session_.empty()) save_session(session_name_);
    std::cout << term::colorize("Goodbye!\n", term::Color::Dim);
}

} // namespace ai
