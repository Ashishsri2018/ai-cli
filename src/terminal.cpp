#include "ai/terminal.hpp"
#include "ai/utils.hpp"
#include <unistd.h>
#include <sys/ioctl.h>

namespace ai::term {

namespace {
bool g_color_enabled = true;
}

void set_color_enabled(bool enabled) {
    g_color_enabled = enabled;
}

bool is_color_enabled() {
    return g_color_enabled && is_stdout_tty();
}

bool is_stdout_tty() {
    return isatty(fileno(stdout));
}

bool is_stdin_tty() {
    return isatty(fileno(stdin));
}

int terminal_width() {
    struct winsize size {};
    if (ioctl(STDOUT_FILENO, TIOCGWINSZ, &size) == 0 && size.ws_col > 0) {
        return static_cast<int>(size.ws_col);
    }
    return 80;
}

std::string colorize(const std::string& text, Color color) {
    if (!is_color_enabled()) return text;
    std::string code;
    switch (color) {
        case Color::Bold:    code = "\033[1m"; break;
        case Color::Dim:     code = "\033[2m"; break;
        case Color::Red:     code = "\033[31m"; break;
        case Color::Green:   code = "\033[32m"; break;
        case Color::Yellow:  code = "\033[33m"; break;
        case Color::Blue:    code = "\033[34m"; break;
        case Color::Magenta: code = "\033[35m"; break;
        case Color::Cyan:    code = "\033[36m"; break;
        case Color::White:   code = "\033[37m"; break;
        default:             return text;
    }
    return code + text + "\033[0m";
}

void print_banner(const std::string& provider, const std::string& model) {
    std::cout << colorize("🤖 AI Terminal Assistant", Color::Cyan)
              << " (" << colorize("Provider: " + provider, Color::Dim)
              << " | " << colorize("Model: " + model, Color::Dim) << ")\n"
              << colorize("Commands: /help, /clear, /models, /model <name>, /provider <name>, /system <prompt>, /file, /image, /json, /usage, /quota, /save, /load, /sessions, quit.", Color::Dim)
              << "\n\n";
}

void print_error(const std::string& msg) {
    std::cerr << colorize("Error: ", Color::Red) << utils::redact_secrets(msg) << "\n";
}

void print_success(const std::string& msg) {
    std::cout << colorize("✓ ", Color::Green) << msg << "\n";
}

void print_info(const std::string& msg) {
    std::cout << colorize("ℹ ", Color::Cyan) << msg << "\n";
}

void print_usage(const UsageInfo& usage) {
    if (!usage.has_usage) return;
    std::cout << colorize("[Usage] ", Color::Dim)
              << "Prompt: " << colorize(std::to_string(usage.prompt_tokens), Color::Cyan);
    if (usage.cached_tokens > 0) {
        std::cout << " (" << colorize("cached: " + std::to_string(usage.cached_tokens), Color::Dim) << ")";
    }
    std::cout << " tokens | Completion: " << colorize(std::to_string(usage.completion_tokens), Color::Cyan)
              << " tokens | Total: " << colorize(std::to_string(usage.total_tokens), Color::Green) << " tokens\n";
}

void print_quota(const QuotaInfo& q) {
    std::cout << colorize("=== Quota & Balance: " + q.provider + " ===", Color::Bold) << "\n";
    if (!q.status.empty()) {
        std::cout << "Status        : " << (q.success ? colorize(q.status, Color::Green) : colorize(q.status, Color::Red)) << "\n";
    }
    if (!q.total_balance.empty()) {
        std::string curr = q.currency.empty() ? "" : (" " + q.currency);
        std::cout << "Total Balance : " << colorize(q.total_balance + curr, Color::Bold) << "\n";
    }
    if (!q.granted_balance.empty()) {
        std::cout << "Granted Credit: " << colorize(q.granted_balance, Color::Cyan) << "\n";
    }
    if (!q.topped_up_balance.empty()) {
        std::cout << "Top-up Balance: " << colorize(q.topped_up_balance, Color::Cyan) << "\n";
    }
    if (!q.total_usage.empty()) {
        std::cout << "Total Usage   : " << colorize(q.total_usage, Color::Yellow) << "\n";
    }
    if (!q.limit.empty()) {
        std::cout << "Usage Limit   : " << colorize(q.limit, Color::Yellow) << "\n";
    }
    if (!q.info_message.empty()) {
        std::cout << "Information   : " << colorize(q.info_message, Color::Dim) << "\n";
    }
    if (!q.error_message.empty()) {
        std::cout << "Error Details : " << colorize(utils::redact_secrets(q.error_message), Color::Red) << "\n";
    }
    if (!q.console_url.empty()) {
        std::cout << "Console URL   : " << colorize(q.console_url, Color::Cyan) << "\n";
    }
    std::cout << "\n";
}

void print_help() {
    std::cout << colorize("ai - dependency-free C++17 cloud LLM terminal client", Color::Bold) << "\n\n"
              << colorize("USAGE:", Color::Yellow) << "\n"
              << "  ai [FLAGS] [QUERY]        Ask a single question (or pipe stdin)\n"
              << "  ai                        Start interactive multi-turn chat\n"
              << "  cat file | ai \"review\"   Pipe file contents into a prompt\n"
              << "  ai --file a.cpp \"review\" Attach a file to a prompt\n"
              << "  ai --session work         Resume a named chat session\n\n"
              << colorize("MODEL & PROMPT:", Color::Yellow) << "\n"
              << "  -p, --provider [name]    Select provider; omit name to list providers\n"
              << "  -m, --model [name]       Select model; omit name to list remote models\n"
              << "  -s, --system [prompt]    Show/set the default system prompt\n"
              << "  -t, --temperature [val]  Show/set temperature (0..2; default 0.7)\n"
              << "  -u, --usage              Show token usage for this query\n"
              << "  --no-stream              Disable token streaming\n"
              << "  --timeout <sec>          Override request timeout\n"
              << "  --file <path>            Attach a text file to the prompt\n"
              << "  --image <path>           Attach an image (png/jpg/gif/webp, repeatable)\n"
              << "  --max-tokens <n>         Override max output tokens\n"
              << "  --concise                One-off concise mode (low temperature, short answer)\n"
              << "  --json                   Emit raw/full JSON output\n"
              << "  --dry-run                Print the request without sending it\n"
              << "  --out <file>             Write the response to a file\n"
              << "  --doctor                 Run local configuration health checks\n"
              << "  --session <name>         Save/load an interactive session by name\n\n"
              << colorize("ACCOUNT:", Color::Yellow) << "\n"
              << "  -q, --quota [provider]   Check quota/balance ('all' checks every provider)\n"
              << "  -l, --list               Show configuration (keys are never printed)\n"
              << "  --set <field> ...        Set api/model/provider/system/temp/endpoint\n"
              << "  --del <field> ...        Delete api/system/endpoint setting\n\n"
              << colorize("OTHER:", Color::Yellow) << "\n"
              << "  -c, --chat               Force interactive chat\n"
              << "  --raw                    Plain output (no Markdown, no ANSI colors)\n"
              << "  --no-color               Keep Markdown layout without ANSI colors\n"
              << "  --completion <shell>     Print shell completion script (bash|zsh|fish)\n"
              << "  -h, --help               Show this help\n"
              << "  -v, --version            Show version\n"
              << "  --                       Treat all following arguments as the query\n\n"
              << colorize("ENVIRONMENT:", Color::Yellow) << "\n"
              << "  GEMINI_API_KEY / GOOGLE_API_KEY, OPENAI_API_KEY, ANTHROPIC_API_KEY,\n"
              << "  GROQ_API_KEY, DEEPSEEK_API_KEY are used when no stored key exists.\n";
}

void print_version() {
    std::cout << "ai version 1.3.0 (C++17, zero runtime dependencies beyond libcurl)\n";
}

void print_completion(const std::string& shell) {
    const std::string flags = "-p --provider -m --model -s --system -t --temperature -u --usage "
                              "-q --quota --balance -c --chat --no-stream --raw --no-color "
                              "--file --image --out --session --timeout --max-tokens --json --dry-run --doctor --concise "
                              "--completion --set --del --list --help --version";
    if (shell == "bash") {
        std::cout << "_ai_completion() {\n"
                  << "  local cur=\"${COMP_WORDS[COMP_CWORD]}\"\n"
                  << "  COMPREPLY=( $(compgen -W \"" << flags << "\" -- \"$cur\") )\n"
                  << "}\ncomplete -F _ai_completion ai\n";
    } else if (shell == "zsh") {
        std::cout << "#compdef ai\n_arguments '*: :->args' \\\n"
                  << "  '-p[provider]' '-m[model]' '-s[system prompt]' '-t[temperature]' \\\n"
                  << "  '-u[show usage]' '-q[quota]' '-c[chat]' \\\n"
                  << "  '--provider=' '--model=' '--system=' '--temperature=' \\\n"
                  << "  '--file=' '--session=' '--timeout=' '--completion=' \\\n"
                  << "  '--no-stream' '--raw' '--list' '--set' '--del' '--help' '--version'\n";
    } else if (shell == "fish") {
        std::cout << "# fish completion for ai\n";
        for (const auto& flag : utils::split(flags, ' ')) {
            if (utils::starts_with(flag, "--")) {
                std::cout << "complete -c ai -l " << flag.substr(2) << "\n";
            }
        }
        std::cout << "complete -c ai -s p -d 'Provider'\ncomplete -c ai -s m -d 'Model'\n"
                  << "complete -c ai -s s -d 'System prompt'\ncomplete -c ai -s t -d 'Temperature'\n"
                  << "complete -c ai -s q -d 'Quota'\ncomplete -c ai -s u -d 'Usage'\n"
                  << "complete -c ai -s c -d 'Chat'\n";
    }
}

} // namespace ai::term
