#include "ai/repl.hpp"
#include "ai/query_runner.hpp"
#include "ai/terminal.hpp"
#include "ai/utils.hpp"
#include "ai/markdown.hpp"
#include <algorithm>
#include <iostream>
#include <csignal>
#include <filesystem>
#include <cstdlib>
#include <cerrno>

namespace ai {

namespace {

volatile std::sig_atomic_t g_interrupted = 0;
void on_sigint(int) {
    g_interrupted = 1;
    request_stream_cancel();
}

bool parse_limit(const std::string& text, int& out) {
    if (text.empty()) return false;
    char* end = nullptr;
    errno = 0;
    long value = std::strtol(text.c_str(), &end, 10);
    if (end != text.c_str() + text.size() || errno == ERANGE || value < 1 || value > 10000) return false;
    out = static_cast<int>(value);
    return true;
}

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
    bool truncated = false;
    if (!utils::read_file(path, content, 256 * 1024, &truncated)) {
        term::print_error("Cannot read file: " + path);
        return false;
    }
    if (truncated) {
        std::cerr << "Warning: attached first 256 KiB of " << path << "\n";
    }
    if (utils::looks_binary(content)) {
        term::print_error("File appears to be binary: " + path);
        return false;
    }
    out = "\n\nFile: " + path + "\n```\n" + content + "\n```";
    return true;
}

std::string preview_line(const std::string& text, size_t max_width = 96) {
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t end = text.find('\n', pos);
        if (end == std::string::npos) end = text.size();
        std::string line = utils::trim(text.substr(pos, end - pos));
        if (!line.empty()) {
            if (line.size() > max_width) line = line.substr(0, max_width - 3) + "...";
            return line;
        }
        if (end == text.size()) break;
        pos = end + 1;
    }
    return "";
}

} // namespace

ReplSession::ReplSession(ConfigManager& config_mgr, IHttpClient& http_client,
                         RequestOptions options, std::string session_name, int timeout_sec)
    : config_mgr_(config_mgr), http_client_(http_client), options_(std::move(options)),
      session_name_(std::move(session_name)), timeout_sec_(timeout_sec) {
    if (!options_.system_prompt.empty()) session_.set_system_prompt(options_.system_prompt);
    if (options_.max_tokens <= 0) options_.max_tokens = config_mgr_.get_max_tokens();
    base_max_tokens_ = options_.max_tokens;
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
    bool truncated = false;
    if (!utils::read_file(utils::get_session_path(name), content, kMaxSessionFileBytes, &truncated)) {
        term::print_error("No saved session named '" + name + "'.");
        return false;
    }
    if (truncated) {
        term::print_error("Session '" + name + "' is too large to load (limit 64 MiB).");
        return false;
    }
    std::string error;
    ChatSession loaded = ChatSession::from_json(content, error);
    if (!error.empty()) {
        term::print_error(error);
        return false;
    }
    session_ = std::move(loaded);
    session_name_ = name;
    options_.system_prompt = session_.get_system_prompt();
    session_total_usage_ = UsageInfo{};
    last_turn_usage_ = UsageInfo{};
    pending_file_.clear();
    pending_images_.clear();
    return true;
}

void ReplSession::print_session_preview(const std::string& name) const {
    const auto& messages = session_.get_messages();
    if (messages.empty()) {
        term::print_info("Session '" + name + "' has no messages yet.");
        return;
    }
    const ChatMessage* first_user = nullptr;
    const ChatMessage* latest = nullptr;
    for (const auto& message : messages) {
        if (message.content.empty()) continue;
        if (!first_user && message.role == Role::User) first_user = &message;
        latest = &message;
    }
    std::cout << term::colorize("  " + std::to_string(messages.size()) + " messages", term::Color::Dim) << "\n";
    if (first_user) {
        std::cout << term::colorize("  First:  ", term::Color::Dim)
                  << preview_line(first_user->content) << "\n";
    }
    if (latest && latest != first_user) {
        std::cout << term::colorize("  Latest: ", term::Color::Dim)
                  << preview_line(latest->content) << "\n";
    }
}

void ReplSession::start_new_chat(const std::string& name) {
    std::string target = utils::trim(name);
    if (!target.empty() && target != session_name_) {
        std::error_code ec;
        if (std::filesystem::exists(utils::get_session_path(target), ec) && !ec) {
            term::print_error("Session '" + target + "' already exists. Use /load or choose another name.");
            return;
        }
    }

    if (!session_name_.empty() && !session_.empty()) save_session(session_name_);

    if (!target.empty()) session_name_ = target;
    else session_name_.clear();
    session_.clear();
    session_total_usage_ = UsageInfo{};
    last_turn_usage_ = UsageInfo{};
    pending_file_.clear();
    pending_images_.clear();
    if (session_name_.empty()) {
        term::print_success("Started a new chat. Use /save <name> to save it.");
    } else {
        term::print_success("Started new chat '" + session_name_ + "'.");
    }
}

bool ReplSession::check_and_update_provider() {
    std::string prov = current_provider_name_.empty() ? config_mgr_.get_default_provider() : current_provider_name_;
    current_provider_name_ = ConfigManager::normalize_provider(prov);

    auto provider = ProviderFactory::create(config_mgr_, current_provider_name_);
    if (!provider) {
        term::print_error("Unsupported provider: " + current_provider_name_);
        return false;
    }
    provider_ = std::move(provider);
    if (options_.model.empty()) {
        std::string configured = config_mgr_.get_default_model(current_provider_name_);
        if (configured != "default") options_.model = configured;
    }
    apply_model_limits();
    return true;
}

void ReplSession::apply_model_limits() {
    ModelLimits limits = config_mgr_.get_custom_provider_model_limits(current_provider_name_, options_.model);
    options_.max_tokens = resolve_output_tokens(base_max_tokens_, options_.max_tokens_explicit, limits);
}

bool ReplSession::handle_command(const std::string& input) {
    std::string cmd = utils::trim(input);
    std::string token = command_token(cmd);
    std::string arg = command_arg(cmd);

    if (token == "quit" || token == "exit" || token == "/quit" || token == "/exit") return false;

    if (token == "/new") {
        start_new_chat(arg);
    } else if (token == "/clear") {
        session_.clear();
        session_total_usage_ = UsageInfo{};
        last_turn_usage_ = UsageInfo{};
        term::print_success("Conversation history and usage counters cleared.");
    } else if (token == "/model") {
        if (!arg.empty()) {
            options_.model = arg;
            apply_model_limits();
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
        if (arg == "add") {
            auto added = QueryRunner::add_custom_provider_interactive(config_mgr_, http_client_);
            if (added && ConfigManager::normalize_provider(config_mgr_.get_default_provider()) == *added) {
                current_provider_name_ = *added;
                options_.model.clear();
                if (check_and_update_provider()) {
                    if (options_.model.empty()) {
                        term::print_info("Switched provider to: " + current_provider_name_ +
                                         ". No model set; use /models then /model <name>.");
                    } else {
                        term::print_success("Switched provider to: " + current_provider_name_ +
                                            " (model: " + options_.model + ")");
                    }
                }
            }
        } else if (!arg.empty()) {
            std::string target = ConfigManager::normalize_provider(arg);
            if (!QueryRunner::ensure_working_key(config_mgr_, http_client_, target)) return true;
            std::string old_provider = current_provider_name_;
            std::string old_model = options_.model;
            current_provider_name_ = target;
            options_.model.clear();
            if (!check_and_update_provider()) {
                current_provider_name_ = old_provider;
                options_.model = old_model;
                check_and_update_provider();
                return true;
            }
            if (options_.model.empty()) {
                term::print_info("Switched provider to: " + current_provider_name_ +
                                 ". No model set; use /models then /model <name>.");
            } else {
                term::print_success("Switched provider to: " + current_provider_name_ + " (model: " + options_.model + ")");
            }
        } else {
            term::print_info("Current provider: " + current_provider_name_);
        }
    } else if (token == "/system") {
        if (arg.empty()) {
            const std::string& current = session_.get_system_prompt();
            if (current.empty()) term::print_info("System prompt is not set.");
            else term::print_info("Current system prompt: " + current);
        } else if (arg == "\"\"" || arg == "''") {
            session_.set_system_prompt("");
            options_.system_prompt.clear();
            term::print_success("System prompt cleared.");
        } else {
            session_.set_system_prompt(arg);
            options_.system_prompt = arg;
            term::print_success("Updated system prompt.");
        }
    } else if (token == "/file") {
        std::string attachment;
        if (arg.empty()) {
            term::print_error("Usage: /file <path>");
        } else if (attach_file(arg, attachment)) {
            pending_file_ = attachment;
            term::print_success("File will be attached to your next message.");
        }
    } else if (token == "/image") {
        Attachment image;
        std::string error;
        if (arg.empty()) {
            term::print_error("Usage: /image <path.png|jpg|gif|webp>");
        } else if (utils::load_image_attachment(arg, image, error)) {
            pending_images_.push_back(std::move(image));
            term::print_success("Image will be attached to your next message.");
        } else {
            term::print_error(error);
        }
    } else if (token == "/json") {
        std::string sub = utils::to_lower(arg);
        if (sub == "on" || sub == "true" || sub == "1") {
            options_.json_output = true;
            term::print_success("JSON output enabled.");
        } else if (sub == "off" || sub == "false" || sub == "0") {
            options_.json_output = false;
            term::print_success("JSON output disabled.");
        } else {
            options_.json_output = true;
            term::print_success("JSON output enabled.");
        }
    } else if (token == "/max-history") {
        int limit = 0;
        if (arg.empty() || !parse_limit(arg, limit)) {
            term::print_error("Usage: /max-history <messages>");
        } else {
            config_mgr_.set_max_history(limit);
            session_.trim(static_cast<size_t>(limit));
            term::print_success("History limit set to " + std::to_string(limit) + " messages.");
        }
    } else if (token == "/sessions") {
        std::error_code ec;
        std::vector<std::string> names;
        for (const auto& entry : std::filesystem::directory_iterator(utils::get_sessions_dir(), ec)) {
            if (entry.is_regular_file(ec) && entry.path().extension() == ".json") {
                names.push_back(entry.path().stem().string());
            }
        }
        std::sort(names.begin(), names.end());
        if (names.empty()) term::print_info("No saved sessions yet.");
        for (const auto& name : names) {
            std::cout << "  " << (name == session_name_ ? "* " : "- ") << name << "\n";
        }
    } else if (token == "/rename") {
        if (arg.empty()) {
            term::print_error("Usage: /rename <name>");
        } else if (save_session(arg)) {
            term::print_success("Session saved as '" + arg + "'.");
        }
    } else if (token == "/delete") {
        if (arg.empty()) {
            term::print_error("Usage: /delete <name>");
        } else {
            std::error_code ec;
            std::string path = utils::get_session_path(arg);
            if (std::filesystem::remove(path, ec) && !ec) {
                term::print_success("Deleted session '" + arg + "'.");
            } else {
                term::print_error("No saved session named '" + arg + "'.");
            }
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
        if (load_session(name)) {
            term::print_success("Loaded session '" + name + "'.");
            print_session_preview(name);
        }
    } else if (token == "/history") {
        term::print_info("Total messages in history: " + std::to_string(session_.size()));
    } else if (token == "/help") {
        std::cout << "Commands: /help, /new [name], /clear, /models, /model <name>, /provider <name>, /provider add, /system [prompt], "
                     "/file <path>, /image <path>, /json [on|off], /usage [on|off], /quota, "
                     "/save [name], /load [name], /sessions, /rename <name>, /delete <name>, "
                     "/max-history <n>, /history, quit\n"
                     "/provider add runs an interactive wizard for an OpenAI-compatible provider.\n"
                     "/new starts a fresh chat (and saves the current named session first).\n"
                     "/system with no prompt shows it; /system \"\" clears it.\n"
                     "Prefix a message with // to send text starting with / (//command sends /command).\n";
    } else {
        term::print_error("Unknown command '" + token + "'. Type /help for available commands.");
    }
    return true;
}

void ReplSession::send_turn(const std::string& user_input) {
    clear_stream_cancel();
    if (options_.model.empty()) {
        term::print_error("No model selected. List models with /models, then choose one with /model <name>.");
        return;
    }
    auto api_key_opt = config_mgr_.get_api_key(current_provider_name_);
    std::string api_key = api_key_opt.value_or("");
    if (api_key.empty() && current_provider_name_ != "ollama" && !config_mgr_.is_custom_provider(current_provider_name_)) {
        if (config_mgr_.had_decrypt_failure(current_provider_name_)) {
            term::print_error("Stored API key for provider '" + current_provider_name_ +
                              "' could not be decrypted (machine identity changed?). Set it again via: ai --set api <key> " +
                              current_provider_name_);
        } else {
            term::print_error("No API key configured for provider '" + current_provider_name_ + "'. Set via: ai --set api <key> " + current_provider_name_);
        }
        return;
    }
    if (!provider_) {
        term::print_error("No active provider.");
        return;
    }

    std::string message = user_input + pending_file_;
    pending_file_.clear();
    std::vector<Attachment> images = std::move(pending_images_);
    pending_images_.clear();

    session_.add_user_message(message, images);

    ChatSession trimmed;
    const ChatSession* request_session = &session_;
    bool using_trimmed = false;
    ModelLimits limits = config_mgr_.get_custom_provider_model_limits(current_provider_name_, options_.model);
    size_t budget = resolve_prompt_budget(limits, options_.max_tokens);
    if (budget > 0) {
        if (session_.estimated_tokens() > budget) {
            trimmed = session_;
            if (!trimmed.trim_to_token_budget(budget)) {
                term::print_error("Message is approximately " + std::to_string(trimmed.estimated_tokens()) +
                                  " tokens, exceeding the model input limit of " + std::to_string(budget) + " tokens.");
                session_.pop_back();
                return;
            }
            request_session = &trimmed;
            using_trimmed = true;
        }
    }

    std::string url = provider_->get_endpoint(options_.model, api_key, options_.stream);
    auto headers = provider_->get_headers(api_key);
    std::string body = provider_->build_request_body(*request_session, options_);

    std::string assistant_reply;
    std::string sse_buffer;
    UsageInfo turn_usage;

    if (options_.stream) {
        bool render_markdown = options_.markdown && !options_.json_output && term::is_stdout_tty();
        md::Options md_options;
        md_options.color = term::is_color_enabled();
        md_options.width = term::terminal_width();
        md::Renderer display(std::cout, md_options);
        provider_->reset_stream_state();
        auto on_chunk = [&](const std::string& raw) {
            provider_->process_stream_chunk(raw, sse_buffer, [&](const std::string& token) {
                assistant_reply += token;
                if (render_markdown) {
                    display.feed(token);
                } else if (!options_.json_output) {
                    std::cout << token;
                    std::cout.flush();
                }
            }, [&](const UsageInfo& u) {
                turn_usage = u;
            });
        };
        HttpResponse resp = timeout_sec_ > 0 ? http_client_.post_stream(url, headers, body, on_chunk, timeout_sec_)
                                             : http_client_.post_stream(url, headers, body, on_chunk);
        if (resp.success) on_chunk("\n");
        if (!resp.success) {
            if (g_interrupted) {
                g_interrupted = 0;
                clear_stream_cancel();
                std::cout << "\n";
            } else {
                if (render_markdown) display.finish();
                session_.pop_back();
                term::print_error("Request failed: " + utils::http_failure_message(resp));
                return;
            }
        }
        if (options_.json_output) {
            Json result = Json::object();
            result["text"] = assistant_reply;
            if (turn_usage.has_usage) {
                Json usage = Json::object();
                usage["prompt_tokens"] = turn_usage.prompt_tokens;
                usage["completion_tokens"] = turn_usage.completion_tokens;
                usage["total_tokens"] = turn_usage.total_tokens;
                usage["cached_tokens"] = turn_usage.cached_tokens;
                result["usage"] = usage;
            }
            std::cout << result.dump() << "\n\n";
        } else if (render_markdown) {
            display.finish();
            std::cout << "\n";
        } else {
            std::cout << "\n\n";
        }
    } else {
        HttpResponse resp = timeout_sec_ > 0 ? http_client_.post(url, headers, body, timeout_sec_)
                                             : http_client_.post(url, headers, body);
        if (!resp.success) {
            session_.pop_back();
            if (g_interrupted) {
                g_interrupted = 0;
                clear_stream_cancel();
                term::print_info("Request cancelled.");
            } else {
                term::print_error("Request failed: " + utils::http_failure_message(resp));
            }
            return;
        }
        ParsedResponse parsed = provider_->parse_response(resp.body);
        assistant_reply = parsed.text;
        turn_usage = parsed.usage;
        if (options_.json_output) {
            std::cout << resp.body << "\n\n";
        } else if (options_.markdown && term::is_stdout_tty()) {
            md::Options md_options;
            md_options.color = term::is_color_enabled();
            md_options.width = term::terminal_width();
            md::Renderer display(std::cout, md_options);
            display.render(assistant_reply);
            std::cout << "\n";
        } else {
            std::cout << assistant_reply << "\n\n";
        }
    }

    if (using_trimmed) session_ = std::move(trimmed);
    if (!assistant_reply.empty()) session_.add_assistant_message(assistant_reply);
    session_.trim(static_cast<size_t>(config_mgr_.get_max_history()));

    if (turn_usage.has_usage) {
        last_turn_usage_ = turn_usage;
        session_total_usage_.prompt_tokens += turn_usage.prompt_tokens;
        session_total_usage_.completion_tokens += turn_usage.completion_tokens;
        session_total_usage_.total_tokens += turn_usage.total_tokens;
        session_total_usage_.cached_tokens += turn_usage.cached_tokens;
        session_total_usage_.has_usage = true;
        if (options_.show_usage && !options_.json_output) {
            term::print_usage(turn_usage);
            std::cout << "\n";
        }
    }
}

void ReplSession::run() {
    g_interrupted = 0;
    std::signal(SIGINT, on_sigint);
    if (!check_and_update_provider()) return;
    term::print_banner(current_provider_name_, options_.model);
    if (!session_name_.empty()) {
        std::string existing;
        bool truncated = false;
        if (utils::read_file(session_path(), existing, kMaxSessionFileBytes, &truncated)) {
            if (truncated) {
                term::print_error("Session '" + session_name_ + "' is too large to load (limit 64 MiB).");
            } else {
                std::string error;
                ChatSession loaded = ChatSession::from_json(existing, error);
                if (error.empty()) {
                    session_ = std::move(loaded);
                    options_.system_prompt = session_.get_system_prompt();
                    term::print_success("Resumed session '" + session_name_ + "'.");
                    print_session_preview(session_name_);
                }
            }
        }
    }

    std::string input;
    std::string pending;
    bool input_block_open = false;
    while (true) {
        if (g_interrupted) { std::cout << "\n"; break; }
        std::string line;
        if (!term::read_line(term::colorize(pending.empty() ? "> " : "...> ", term::Color::Cyan),
                             line, &input_block_open)) {
            if (input_block_open) term::print_horizontal_border();
            break;
        }
        if (g_interrupted) {
            if (input_block_open) term::print_horizontal_border();
            break;
        }
        input = utils::trim(line);
        if (!input.empty() && input.back() == '\\') {
            pending += input.substr(0, input.size() - 1) + "\n";
            continue;
        }
        input = utils::trim(pending + input);
        pending.clear();
        if (input_block_open) {
            term::print_horizontal_border();
            input_block_open = false;
        }
        if (input.empty()) continue;

        if (utils::starts_with(input, "//")) {
            send_turn(input.substr(1));
            continue;
        }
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
