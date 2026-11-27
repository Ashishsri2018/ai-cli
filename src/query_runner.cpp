#include "ai/query_runner.hpp"
#include "ai/session.hpp"
#include "ai/provider.hpp"
#include "ai/terminal.hpp"
#include "ai/utils.hpp"
#include <iostream>

namespace ai {

bool QueryRunner::run_single_query(ConfigManager& cm, IHttpClient& http_client, const CliArgs& args) {
    std::string prov_name = args.provider.empty() ? cm.get_default_provider() : args.provider;
    prov_name = ConfigManager::normalize_provider(prov_name);

    auto api_key_opt = cm.get_api_key(prov_name);
    std::string api_key = api_key_opt.value_or("");
    if (api_key.empty() && prov_name != "ollama") {
        term::print_error("No API key for provider '" + prov_name + "'. Set via: ai --set api <key> " + prov_name);
        return false;
    }

    auto custom_endpoint = cm.get_custom_endpoint(prov_name);
    auto provider = ProviderFactory::create(prov_name, custom_endpoint);
    if (!provider) {
        term::print_error("Unknown provider '" + prov_name + "'. See: ai -p");
        return false;
    }

    std::string model = args.model.empty() ? cm.get_default_model(prov_name) : args.model;
    std::string sys_prompt = args.has_system_prompt ? args.system_prompt : cm.get_system_prompt();
    double temp = args.has_temperature ? args.temperature : cm.get_temperature();
    ChatSession session(sys_prompt);

    std::string full_query = args.query;
    if (!args.stdin_content.empty()) {
        full_query = full_query.empty() ? args.stdin_content : args.stdin_content + "\n\n" + full_query;
    }
    if (!args.file_path.empty()) {
        std::string file_content;
        if (!utils::read_file(args.file_path, file_content, 256 * 1024)) {
            term::print_error("Cannot read file: " + args.file_path);
            return false;
        }
        if (utils::looks_binary(file_content)) {
            term::print_error("File appears to be binary: " + args.file_path);
            return false;
        }
        std::string attachment = "File: " + args.file_path + "\n```\n" + file_content + "\n```";
        full_query = full_query.empty() ? attachment : full_query + "\n\n" + attachment;
    }
    if (full_query.empty()) {
        term::print_error("Empty prompt.");
        return false;
    }
    session.add_user_message(full_query);

    RequestOptions opt;
    opt.model = model;
    opt.system_prompt = sys_prompt;
    opt.temperature = temp;
    opt.stream = args.stream;
    opt.show_usage = args.show_usage;

    int timeout = args.timeout_sec > 0 ? args.timeout_sec : 0;
    std::string url = provider->get_endpoint(model, api_key, opt.stream);
    auto headers = provider->get_headers(api_key);
    std::string body = provider->build_request_body(session, opt);

    UsageInfo usage;
    if (opt.stream) {
        provider->reset_stream_state();
        std::string buffer;
        auto on_chunk = [&](const std::string& raw) {
            provider->process_stream_chunk(raw, buffer, [&](const std::string& token) {
                std::cout << token;
                std::cout.flush();
            }, [&](const UsageInfo& u) {
                usage = u;
            });
        };
        HttpResponse resp = timeout > 0 ? http_client.post_stream(url, headers, body, on_chunk, timeout)
                                        : http_client.post_stream(url, headers, body, on_chunk);
        if (resp.success) on_chunk("\n");
        std::cout << "\n";
        if (!resp.success) {
            term::print_error("Request failed: " + (!resp.error.empty() ? resp.error : ("HTTP " + std::to_string(resp.status_code) + " - " + resp.body)));
            return false;
        }
        if (args.show_usage) term::print_usage(usage);
        return true;
    }

    HttpResponse resp = timeout > 0 ? http_client.post(url, headers, body, timeout)
                                    : http_client.post(url, headers, body);
    if (!resp.success) {
        term::print_error("Request failed: " + (!resp.error.empty() ? resp.error : ("HTTP " + std::to_string(resp.status_code) + " - " + resp.body)));
        return false;
    }
    std::cout << provider->extract_response_text(resp.body) << "\n";
    if (args.show_usage) term::print_usage(provider->extract_usage(resp.body));
    return true;
}

} // namespace ai
