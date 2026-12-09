#include "ai/query_runner.hpp"
#include "ai/session.hpp"
#include "ai/provider.hpp"
#include "ai/terminal.hpp"
#include "ai/utils.hpp"
#include "ai/crypto.hpp"
#include "ai/markdown.hpp"
#include <algorithm>
#include <iostream>

namespace ai {

namespace {

Json usage_to_json(const UsageInfo& u) {
    Json out = Json::object();
    out["prompt_tokens"] = u.prompt_tokens;
    out["completion_tokens"] = u.completion_tokens;
    out["total_tokens"] = u.total_tokens;
    out["cached_tokens"] = u.cached_tokens;
    return out;
}

std::string pretty_or_raw(const std::string& text) {
    std::string err;
    Json parsed = Json::parse(text, err);
    return err.empty() ? parsed.dump(2) : text;
}

std::string format_headers(const std::vector<std::string>& headers) {
    std::string out;
    for (const auto& h : headers) {
        size_t colon = h.find(':');
        std::string name = colon == std::string::npos ? "" : utils::to_lower(h.substr(0, colon));
        bool sensitive = name.find("key") != std::string::npos ||
                         name.find("token") != std::string::npos ||
                         name.find("secret") != std::string::npos ||
                         name.find("auth") != std::string::npos ||
                         name.find("cookie") != std::string::npos;
        out += "  " + (sensitive && colon != std::string::npos ? h.substr(0, colon + 1) + " ***" : h) + "\n";
    }
    return utils::redact_secrets(out);
}

bool emit_output(const std::string& text, const std::string& output_path) {
    if (output_path.empty()) {
        std::cout << text << "\n";
        return true;
    }
    if (!utils::write_file(output_path, text + "\n")) {
        term::print_error("Could not write output file: " + output_path);
        return false;
    }
    return true;
}

bool persist_session(const ChatSession& session, const std::string& name) {
    if (name.empty()) return true;
    if (!utils::write_file(utils::get_session_path(name), session.to_json(), true)) {
        term::print_error("Could not save session '" + name + "'.");
        return false;
    }
    return true;
}

bool check_prompt_budget(const ChatSession& session, const ModelLimits& limits,
                         int output_tokens, std::string& error) {
    size_t budget = resolve_prompt_budget(limits, output_tokens);
    if (budget == 0 || session.estimated_tokens() <= budget) return true;
    error = "Prompt is approximately " + std::to_string(session.estimated_tokens()) +
            " tokens, exceeding the model input limit of " + std::to_string(budget) + " tokens.";
    return false;
}

bool build_query_input(const CliArgs& args, std::string& full_query, std::vector<Attachment>& images) {
    full_query = args.query;
    if (!args.stdin_content.empty()) {
        full_query = full_query.empty() ? args.stdin_content : args.stdin_content + "\n\n" + full_query;
    }
    if (!args.file_path.empty()) {
        std::string file_content;
        bool truncated = false;
        if (!utils::read_file(args.file_path, file_content, 256 * 1024, &truncated)) {
            term::print_error("Cannot read file: " + args.file_path);
            return false;
        }
        if (truncated) {
            std::cerr << "Warning: attached first 256 KiB of " << args.file_path << "\n";
        }
        if (utils::looks_binary(file_content)) {
            term::print_error("File appears to be binary: " + args.file_path);
            return false;
        }
        std::string attachment = "File: " + args.file_path + "\n```\n" + file_content + "\n```";
        full_query = full_query.empty() ? attachment : full_query + "\n\n" + attachment;
    }
    for (const auto& path : args.image_paths) {
        Attachment image;
        std::string error;
        if (!utils::load_image_attachment(path, image, error)) {
            term::print_error(error);
            return false;
        }
        images.push_back(std::move(image));
    }
    return true;
}

} // namespace

bool QueryRunner::run_single_query(ConfigManager& cm, IHttpClient& http_client, const CliArgs& args) {
    std::string prov_name = args.provider.empty() ? cm.get_default_provider() : args.provider;
    prov_name = ConfigManager::normalize_provider(prov_name);

    auto api_key_opt = cm.get_api_key(prov_name);
    std::string api_key = api_key_opt.value_or("");
    if (api_key.empty() && prov_name != "ollama" && !cm.is_custom_provider(prov_name)) {
        if (cm.had_decrypt_failure(prov_name)) {
            term::print_error("Stored API key for provider '" + prov_name +
                              "' could not be decrypted (machine identity changed?). Set it again via: ai --set api <key> " +
                              prov_name);
        } else {
            term::print_error("No API key for provider '" + prov_name + "'. Set via: ai --set api <key> " + prov_name);
        }
        return false;
    }

    auto provider = ProviderFactory::create(cm, prov_name);
    if (!provider) {
        term::print_error("Unknown provider '" + prov_name + "'. See: ai -p");
        return false;
    }

    std::string model = args.model.empty() ? cm.get_default_model(prov_name) : args.model;
    if (model.empty() || (args.model.empty() && model == "default")) {
        term::print_error("No model configured for provider '" + prov_name + "'. List models with: ai -m " +
                          prov_name + ", then set one with: ai --set model <model> " + prov_name);
        return false;
    }
    ModelLimits limits = provider->get_model_limits(model);
    std::string sys_prompt = args.has_system_prompt ? args.system_prompt : cm.get_system_prompt();
    double temp = args.has_temperature ? args.temperature : cm.get_temperature();
    ChatSession session;

    if (!args.session_name.empty()) {
        std::string content;
        bool truncated = false;
        if (utils::read_file(utils::get_session_path(args.session_name), content,
                             kMaxSessionFileBytes, &truncated)) {
            if (truncated) {
                term::print_error("Session '" + args.session_name +
                                  "' is too large to load (limit 64 MiB).");
                return false;
            }
            std::string error;
            ChatSession loaded = ChatSession::from_json(content, error);
            if (!error.empty()) {
                term::print_error(error);
                return false;
            }
            session = std::move(loaded);
            if (!args.has_system_prompt) sys_prompt = session.get_system_prompt();
        }
    }
    session.set_system_prompt(sys_prompt);

    std::string full_query;
    std::vector<Attachment> images;
    if (!build_query_input(args, full_query, images)) return false;

    if (full_query.empty() && images.empty()) {
        term::print_error("Empty prompt.");
        return false;
    }
    session.add_user_message(full_query, images);

    RequestOptions opt;
    opt.model = model;
    opt.system_prompt = sys_prompt;
    opt.temperature = temp;
    opt.max_tokens_explicit = args.max_tokens > 0;
    int requested_tokens = opt.max_tokens_explicit ? args.max_tokens : cm.get_max_tokens();
    opt.max_tokens = resolve_output_tokens(requested_tokens, opt.max_tokens_explicit, limits);
    opt.stream = args.stream;
    opt.show_usage = args.show_usage;
    opt.json_output = args.json_output;
    opt.markdown = args.markdown;

    std::string context_error;
    if (!check_prompt_budget(session, limits, opt.max_tokens, context_error)) {
        term::print_error(context_error);
        return false;
    }

    int timeout = args.timeout_sec > 0 ? args.timeout_sec : 0;
    std::string url = provider->get_endpoint(model, api_key, opt.stream);
    auto headers = provider->get_headers(api_key);
    std::string body = provider->build_request_body(session, opt);

    if (args.dry_run) {
        std::cout << "=== Dry run (no request sent) ===\n"
                  << "Provider : " << prov_name << "\n"
                  << "Model    : " << model << "\n"
                  << "Endpoint : " << utils::redact_secrets(url) << "\n"
                  << "Headers  :\n" << format_headers(headers)
                  << "Body     :\n" << pretty_or_raw(body) << "\n";
        return true;
    }

    UsageInfo usage;
    if (opt.stream) {
        bool writing_to_file = !args.output_path.empty();
        bool render_markdown = opt.markdown && !opt.json_output && !writing_to_file &&
                               term::is_stdout_tty();
        bool show_border = term::is_color_enabled() && !opt.json_output && !writing_to_file;
        bool border_open = false;
        auto open_border = [&]() {
            if (!show_border || border_open) return;
            term::print_horizontal_border();
            border_open = true;
        };
        md::Options md_options;
        md_options.color = term::is_color_enabled();
        md_options.width = term::terminal_width();
        md::Renderer display(std::cout, md_options);
        provider->reset_stream_state();
        std::string buffer;
        std::string collected;
        auto on_chunk = [&](const std::string& raw) {
            provider->process_stream_chunk(raw, buffer, [&](const std::string& token) {
                collected += token;
                open_border();
                if (render_markdown) {
                    display.feed(token);
                } else if (!opt.json_output && !writing_to_file) {
                    std::cout << token;
                    std::cout.flush();
                }
            }, [&](const UsageInfo& u) { usage = u; });
        };
        HttpResponse resp = timeout > 0 ? http_client.post_stream(url, headers, body, on_chunk, timeout)
                                        : http_client.post_stream(url, headers, body, on_chunk);
        if (resp.success) on_chunk("\n");
        if (!resp.success) {
            if (render_markdown) display.finish();
            if (border_open) term::print_horizontal_border();
            term::print_error("Request failed: " + utils::http_failure_message(resp));
            return false;
        }
        bool output_ok = true;
        if (opt.json_output) {
            Json result = Json::object();
            result["text"] = collected;
            if (usage.has_usage) result["usage"] = usage_to_json(usage);
            output_ok = emit_output(result.dump(), args.output_path);
        } else {
            if (writing_to_file) {
                output_ok = emit_output(collected, args.output_path);
            } else if (render_markdown) {
                display.finish();
            }
            if (output_ok) {
                if (border_open) {
                    term::print_horizontal_border();
                } else if (!writing_to_file) {
                    std::cout << "\n";
                }
                if (args.show_usage) term::print_usage(usage);
            }
        }
        if (!output_ok) return false;
        if (!collected.empty()) session.add_assistant_message(collected);
        return persist_session(session, args.session_name);
    }

    HttpResponse resp = timeout > 0 ? http_client.post(url, headers, body, timeout)
                                    : http_client.post(url, headers, body);
    if (!resp.success) {
        term::print_error("Request failed: " + utils::http_failure_message(resp));
        return false;
    }
    ParsedResponse parsed;
    if (!opt.json_output || !args.session_name.empty()) {
        parsed = provider->parse_response(resp.body);
    }
    if (opt.json_output) {
        if (!emit_output(resp.body, args.output_path)) return false;
    } else if (opt.markdown && args.output_path.empty() && term::is_stdout_tty()) {
        bool show_border = term::is_color_enabled();
        if (show_border) term::print_horizontal_border();
        md::Options md_options;
        md_options.color = term::is_color_enabled();
        md_options.width = term::terminal_width();
        md::Renderer display(std::cout, md_options);
        display.render(parsed.text);
        if (show_border) term::print_horizontal_border();
    } else if (!emit_output(parsed.text, args.output_path)) {
        return false;
    }
    if (args.show_usage && !opt.json_output) term::print_usage(parsed.usage);
    if (!parsed.text.empty()) session.add_assistant_message(parsed.text);
    return persist_session(session, args.session_name);
}

} // namespace ai
