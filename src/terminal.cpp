#include "ai/terminal.hpp"
#include "ai/utils.hpp"
#include <unistd.h>
#include <sys/ioctl.h>
#include <termios.h>
#include <poll.h>
#include <cerrno>
#include <cctype>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>

namespace ai::term {

namespace {
bool g_color_enabled = true;

size_t utf8_length(const std::string& text, size_t pos) {
    unsigned char lead = static_cast<unsigned char>(text[pos]);
    size_t length = 1;
    if ((lead & 0xE0) == 0xC0) length = 2;
    else if ((lead & 0xF0) == 0xE0) length = 3;
    else if ((lead & 0xF8) == 0xF0) length = 4;
    if (pos + length > text.size()) return 1;
    for (size_t i = 1; i < length; ++i) {
        if ((static_cast<unsigned char>(text[pos + i]) & 0xC0) != 0x80) return 1;
    }
    return length;
}

uint32_t decode_utf8(const std::string& text, size_t pos, size_t length) {
    unsigned char lead = static_cast<unsigned char>(text[pos]);
    if (length == 1) return lead;
    uint32_t value = lead & (0xFFu >> (length + 1));
    for (size_t i = 1; i < length; ++i) {
        value = (value << 6) | (static_cast<unsigned char>(text[pos + i]) & 0x3F);
    }
    return value;
}

bool is_wide(uint32_t cp) {
    return (cp >= 0x1100 && cp <= 0x115F) ||
           (cp >= 0x2E80 && cp <= 0xA4CF) ||
           (cp >= 0xAC00 && cp <= 0xD7A3) ||
           (cp >= 0xF900 && cp <= 0xFAFF) ||
           (cp >= 0xFE30 && cp <= 0xFE4F) ||
           (cp >= 0xFF00 && cp <= 0xFF60) ||
           (cp >= 0xFFE0 && cp <= 0xFFE6) ||
           (cp >= 0x1F300 && cp <= 0x1FAFF) ||
           (cp >= 0x20000 && cp <= 0x3FFFD);
}

struct Rendered {
    std::string text;
    int width{0};
};

Rendered render_text(const std::string& text) {
    Rendered out;
    char buffer[16];
    size_t pos = 0;
    while (pos < text.size()) {
        unsigned char byte = static_cast<unsigned char>(text[pos]);
        size_t length = utf8_length(text, pos);
        uint32_t cp = decode_utf8(text, pos, length);

        if (length == 1 && byte < 0x20) {
            std::snprintf(buffer, sizeof(buffer), "\\x%02x", byte);
            out.text += buffer;
            out.width += 4;
            ++pos;
        } else if (length == 1 && byte == 0x7F) {
            out.text += "\\x7f";
            out.width += 4;
            ++pos;
        } else if (length > 1 && (cp < 0xA0 || cp > 0x10FFFF ||
                                  (cp >= 0xD800 && cp <= 0xDFFF))) {
            std::snprintf(buffer, sizeof(buffer), "\\u%04x", static_cast<unsigned>(cp));
            out.text += buffer;
            out.width += 6;
            pos += length;
        } else if (length > 1) {
            out.text.append(text, pos, length);
            out.width += is_wide(cp) ? 2 : 1;
            pos += length;
        } else if (byte >= 0x80) {
            std::snprintf(buffer, sizeof(buffer), "\\x%02x", byte);
            out.text += buffer;
            out.width += 4;
            ++pos;
        } else {
            out.text += static_cast<char>(byte);
            out.width += 1;
            ++pos;
        }
    }
    return out;
}

size_t prev_boundary(const std::string& text, size_t pos) {
    if (pos == 0) return 0;
    size_t index = pos - 1;
    while (index > 0 && (static_cast<unsigned char>(text[index]) & 0xC0) == 0x80) --index;
    return index;
}

size_t next_boundary(const std::string& text, size_t pos) {
    if (pos >= text.size()) return text.size();
    return pos + utf8_length(text, pos);
}

bool read_byte(char& out, int timeout_ms) {
    pollfd pfd{STDIN_FILENO, POLLIN, 0};
    int ready = 0;
    do {
        ready = ::poll(&pfd, 1, timeout_ms);
    } while (ready < 0 && errno == EINTR);
    if (ready <= 0) return false;
    ssize_t count = 0;
    do {
        count = ::read(STDIN_FILENO, &out, 1);
    } while (count < 0 && errno == EINTR);
    return count == 1;
}

class RawTerminal {
public:
    RawTerminal() {
        if (tcgetattr(STDIN_FILENO, &saved_) != 0) return;
        struct termios raw = saved_;
        raw.c_lflag &= static_cast<tcflag_t>(~(ICANON | ECHO | ISIG));
        raw.c_iflag &= static_cast<tcflag_t>(~(IXON | ICRNL));
        raw.c_cc[VMIN] = 1;
        raw.c_cc[VTIME] = 0;
        active_ = tcsetattr(STDIN_FILENO, TCSANOW, &raw) == 0;
    }
    ~RawTerminal() {
        if (active_) tcsetattr(STDIN_FILENO, TCSANOW, &saved_);
    }
    bool active() const { return active_; }

private:
    struct termios saved_{};
    bool active_{false};
};

} // namespace

bool read_line(const std::string& prompt, std::string& out) {
    out.clear();
    if (!is_stdin_tty()) return static_cast<bool>(std::getline(std::cin, out));

    RawTerminal raw;
    if (!raw.active()) {
        std::cout << prompt << std::flush;
        return static_cast<bool>(std::getline(std::cin, out));
    }

    std::cout << prompt << std::flush;
    size_t cursor = 0;

    auto redraw = [&]() {
        Rendered line = render_text(out);
        Rendered tail = render_text(out.substr(cursor));
        std::cout << "\r\033[K" << prompt << line.text;
        if (tail.width > 0) std::cout << "\033[" << tail.width << "D";
        std::cout << std::flush;
    };

    auto insert_text = [&](const std::string& text) {
        out.insert(cursor, text);
        cursor += text.size();
        redraw();
    };

    auto erase_before = [&]() {
        if (cursor == 0) return;
        size_t start = prev_boundary(out, cursor);
        out.erase(start, cursor - start);
        cursor = start;
        redraw();
    };

    auto erase_at = [&]() {
        if (cursor >= out.size()) return;
        size_t end = next_boundary(out, cursor);
        out.erase(cursor, end - cursor);
        redraw();
    };

    auto move_left = [&]() {
        if (cursor == 0) return;
        cursor = prev_boundary(out, cursor);
        redraw();
    };

    auto move_right = [&]() {
        if (cursor >= out.size()) return;
        cursor = next_boundary(out, cursor);
        redraw();
    };

    auto handle_escape = [&]() {
        char next = 0;
        if (!read_byte(next, 30)) {
            redraw();
            return;
        }
        if (next == 'O') {
            char final = 0;
            if (!read_byte(final, 30)) { redraw(); return; }
            if (final == 'D') move_left();
            else if (final == 'C') move_right();
            else if (final == 'H') { cursor = 0; redraw(); }
            else if (final == 'F') { cursor = out.size(); redraw(); }
            return;
        }
        if (next != '[') { redraw(); return; }

        std::string params;
        char final = 0;
        bool complete = false;
        while (read_byte(final, 30)) {
            if (final >= 0x40 && final <= 0x7E) { complete = true; break; }
            if (params.size() < 16) params += final;
        }
        if (!complete) return;

        if (final == 'D') move_left();
        else if (final == 'C') move_right();
        else if (final == 'H') { cursor = 0; redraw(); }
        else if (final == 'F') { cursor = out.size(); redraw(); }
        else if (final == '~') {
            if (params == "3") erase_at();
            else if (params == "1" || params == "7") { cursor = 0; redraw(); }
            else if (params == "4" || params == "8") { cursor = out.size(); redraw(); }
        }
    };

    while (true) {
        char ch = 0;
        ssize_t count = ::read(STDIN_FILENO, &ch, 1);
        if (count < 0) {
            if (errno == EINTR) { std::cout << "\n"; return true; }
            std::cout << "\n";
            return false;
        }
        if (count == 0) { std::cout << "\n"; return false; }

        unsigned char byte = static_cast<unsigned char>(ch);
        if (ch == '\r' || ch == '\n') { std::cout << "\n"; return true; }
        if (ch == 0x03) {
            std::cout << "\n";
            std::raise(SIGINT);
            return true;
        }
        if (ch == 0x7F || ch == 0x08) { erase_before(); continue; }
        if (ch == 0x04) {
            if (out.empty()) { std::cout << "\n"; return false; }
            erase_at();
            continue;
        }
        if (ch == 0x01) { cursor = 0; redraw(); continue; }
        if (ch == 0x05) { cursor = out.size(); redraw(); continue; }
        if (ch == 0x02) { move_left(); continue; }
        if (ch == 0x06) { move_right(); continue; }
        if (ch == 0x0B) {
            if (cursor < out.size()) { out.erase(cursor); redraw(); }
            continue;
        }
        if (ch == 0x15) {
            if (cursor > 0) { out.erase(0, cursor); cursor = 0; redraw(); }
            continue;
        }
        if (ch == 0x17) {
            size_t end = cursor;
            while (cursor > 0 &&
                   std::isspace(static_cast<unsigned char>(out[prev_boundary(out, cursor)]))) {
                cursor = prev_boundary(out, cursor);
            }
            while (cursor > 0 &&
                   !std::isspace(static_cast<unsigned char>(out[prev_boundary(out, cursor)]))) {
                cursor = prev_boundary(out, cursor);
            }
            if (cursor != end) { out.erase(cursor, end - cursor); redraw(); }
            continue;
        }
        if (ch == 0x1B) { handle_escape(); continue; }
        if (byte < 0x20) continue;

        size_t length = 1;
        if ((byte & 0xE0) == 0xC0) length = 2;
        else if ((byte & 0xF0) == 0xE0) length = 3;
        else if ((byte & 0xF8) == 0xF0) length = 4;

        std::string sequence(1, ch);
        bool complete = true;
        for (size_t i = 1; i < length; ++i) {
            char continuation = 0;
            if (!read_byte(continuation, 30) ||
                (static_cast<unsigned char>(continuation) & 0xC0) != 0x80) {
                complete = false;
                break;
            }
            sequence += continuation;
        }
        if (complete) insert_text(sequence);
        else redraw();
    }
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
              << colorize("Commands: /help, /clear, /models, /model <name>, /provider <name>, /system [prompt], /file, /image, /json, /usage, /quota, /save, /load, /sessions, quit. Prefix // to send slash text.", Color::Dim)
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
