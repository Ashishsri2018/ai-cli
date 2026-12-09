#include "ai/cli.hpp"
#include "ai/config.hpp"
#include "ai/http_client.hpp"
#include "ai/terminal.hpp"
#include "ai/repl.hpp"
#include "ai/query_runner.hpp"
#include "ai/utils.hpp"
#include <iostream>

int main(int argc, char* argv[]) {
    try {
        using namespace ai;
        CliArgs args = CliParser::parse(argc, argv);
        term::set_color_enabled(args.color);

        if (args.mode == CliMode::Error) {
            term::print_error(args.error_message);
            return 2;
        }
        if (args.mode == CliMode::Help) { term::print_help(); return 0; }
        if (args.mode == CliMode::Version) { term::print_version(); return 0; }
        if (args.mode == CliMode::Completion) { term::print_completion(args.completion_shell); return 0; }

        if (args.mode == CliMode::Doctor) {
            ConfigManager check_cm;
            return QueryRunner::doctor(check_cm) ? 0 : 1;
        }

        if (args.concise) {
            if (!args.has_system_prompt) {
                args.system_prompt = CliParser::concise_system_prompt();
                args.has_system_prompt = true;
            }
            if (!args.has_temperature) {
                args.temperature = 0.2;
                args.has_temperature = true;
            }
            if (args.max_tokens == 0) args.max_tokens = 512;
        }

        ConfigManager cm;
        if (!cm.load_ok()) {
            term::print_error("Configuration is invalid (" + cm.load_error() + "). Fix or remove " +
                              utils::get_config_file_path() + "; changes will not be saved until then.");
        }
        if (args.has_user_agent) {
            if (args.user_agent.find_first_of("\r\n") != std::string::npos) {
                term::print_error("Invalid User-Agent: newline characters are not allowed.");
                return 2;
            }
            cm.set_user_agent(args.user_agent);
            if (!cm.save()) {
                term::print_error("Could not write configuration ('" + utils::get_config_file_path() + "'). Changes were not saved.");
                return 1;
            }
            if (args.mode == CliMode::SetUserAgent) {
                term::print_success("Saved User-Agent: " + cm.get_user_agent());
                return 0;
            }
        }
        CurlHttpClient http_client(cm.get_user_agent());

        if (args.mode == CliMode::AddProvider) {
            return QueryRunner::add_custom_provider_interactive(cm, http_client).has_value() ? 0 : 1;
        }

        if (args.mode == CliMode::ListConfig || args.mode == CliMode::SetConfig ||
            args.mode == CliMode::DelConfig || args.mode == CliMode::ShowSystemPrompt ||
            args.mode == CliMode::SetSystemPrompt || args.mode == CliMode::ShowTemperature ||
            args.mode == CliMode::SetTemperature || args.mode == CliMode::ShowUserAgent) {
            return QueryRunner::handle_config_command(cm, args, http_client) ? 0 : 1;
        }

        if (args.mode == CliMode::ListProviders) {
            QueryRunner::list_supported_providers(cm);
            return 0;
        }

        if (args.mode == CliMode::ListModels) {
            QueryRunner::list_provider_models(cm, http_client, args.provider);
            return 0;
        }

        if (args.mode == CliMode::CheckQuota) {
            QueryRunner::check_provider_quota(cm, http_client, args.provider);
            return 0;
        }

        if (args.mode == CliMode::Chat) {
            RequestOptions opt;
            opt.model = args.model;
            opt.system_prompt = args.has_system_prompt ? args.system_prompt : cm.get_system_prompt();
            opt.temperature = args.has_temperature ? args.temperature : cm.get_temperature();
            opt.max_tokens_explicit = args.max_tokens > 0;
            opt.max_tokens = args.max_tokens > 0 ? args.max_tokens : cm.get_max_tokens();
            opt.stream = args.stream;
            opt.show_usage = args.show_usage;
            opt.json_output = args.json_output;
            opt.markdown = args.markdown;
            ReplSession repl(cm, http_client, opt, args.session_name, args.timeout_sec);
            repl.run();
            return 0;
        }

        return QueryRunner::run_single_query(cm, http_client, args) ? 0 : 1;
    } catch (const std::exception& e) {
        std::cerr << "Fatal error: " << e.what() << "\n";
        return 1;
    } catch (...) {
        std::cerr << "Fatal error: unknown exception\n";
        return 1;
    }
}
