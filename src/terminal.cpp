#include "ai/terminal.hpp"
#include "ai/utils.hpp"
#include "ai/version.hpp"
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

bool read_escape_sequence(std::string& sequence) {
    char next = 0;
    if (!read_byte(next, 250)) return false;
    sequence.assign(1, next);

    if (next == 'O') {
        char final = 0;
        if (read_byte(final, 250)) sequence += final;
        return true;
    }
    if (next != '[') return true;

    char final = 0;
    while (sequence.size() < 32 && read_byte(final, 250)) {
        sequence += final;
        if (final >= 0x40 && final <= 0x7E) break;
    }
    return true;
}

bool read_bracketed_paste(std::string& pasted) {
    static const std::string end_marker = "\033[201~";
    pasted.clear();
    char next = 0;
    while (read_byte(next, 2000)) {
        pasted += next;
        if (pasted.size() >= end_marker.size() &&
            pasted.compare(pasted.size() - end_marker.size(), end_marker.size(), end_marker) == 0) {
            pasted.resize(pasted.size() - end_marker.size());
            return true;
        }
    }
    return false;
}

void move_word_left_text(const std::string& text, size_t& cursor) {
    while (cursor > 0 &&
           std::isspace(static_cast<unsigned char>(text[prev_boundary(text, cursor)]))) {
        cursor = prev_boundary(text, cursor);
    }
    while (cursor > 0 &&
           !std::isspace(static_cast<unsigned char>(text[prev_boundary(text, cursor)]))) {
        cursor = prev_boundary(text, cursor);
    }
}

void move_word_right_text(const std::string& text, size_t& cursor) {
    while (cursor < text.size() &&
           std::isspace(static_cast<unsigned char>(text[cursor]))) {
        cursor = next_boundary(text, cursor);
    }
    while (cursor < text.size() &&
           !std::isspace(static_cast<unsigned char>(text[cursor]))) {
        cursor = next_boundary(text, cursor);
    }
}

bool word_move_modifier(const std::string& params) {
    size_t semicolon = params.rfind(';');
    if (semicolon == std::string::npos) return false;
    int modifier = std::atoi(params.c_str() + semicolon + 1);
    return modifier == 3 || modifier == 5 || modifier == 7 || modifier == 9;
}

struct termios g_raw_saved_termios{};
bool g_raw_termios_active = false;

void raw_terminal_signal_handler(int signo) {
    if (g_raw_termios_active) {
        static const char disable_bracketed_paste[] = "\033[?2004l";
        (void)!::write(STDOUT_FILENO, disable_bracketed_paste, sizeof(disable_bracketed_paste) - 1);
        tcsetattr(STDIN_FILENO, TCSANOW, &g_raw_saved_termios);
        g_raw_termios_active = false;
    }
    _exit(128 + signo);
}

class RawTerminal {
public:
    RawTerminal() {
        if (tcgetattr(STDIN_FILENO, &saved_) != 0) return;
        struct termios raw = saved_;
        cfmakeraw(&raw);
        raw.c_oflag = saved_.c_oflag;
        raw.c_cc[VMIN] = 1;
        raw.c_cc[VTIME] = 0;
        active_ = tcsetattr(STDIN_FILENO, TCSANOW, &raw) == 0;
        if (active_) {
            g_raw_saved_termios = saved_;
            g_raw_termios_active = true;
            std::signal(SIGTERM, raw_terminal_signal_handler);
            std::signal(SIGHUP, raw_terminal_signal_handler);
            std::signal(SIGQUIT, raw_terminal_signal_handler);
            std::cout << "\033[?2004h" << std::flush;
        }
    }
    ~RawTerminal() { restore(); }
    void restore() {
        if (!active_) return;
        std::cout << "\033[?2004l" << std::flush;
        tcsetattr(STDIN_FILENO, TCSANOW, &saved_);
        g_raw_termios_active = false;
        active_ = false;
    }
    bool active() const { return active_; }

private:
    struct termios saved_{};
    bool active_{false};
};

class LineEditor {
public:
    explicit LineEditor(std::string prompt) : prompt_(std::move(prompt)) {}

    void set_block_open(bool* block_open) { block_open_ = block_open; }

    bool read(std::string& out) {
        while (true) {
            char ch = 0;
            ssize_t count = ::read(STDIN_FILENO, &ch, 1);
            if (count < 0) {
                if (errno != EINTR) {
                    std::cout << "\n";
                    return false;
                }
                std::cout << "\n";
                out = text_;
                return true;
            }
            if (count == 0) {
                std::cout << "\n";
                return false;
            }

            unsigned char byte = static_cast<unsigned char>(ch);
            if (ch == '\r' || ch == '\n') {
                std::cout << "\n";
                out = text_;
                return true;
            }
            if (ch == 0x03) {
                std::cout << "\n";
                out.clear();
                std::raise(SIGINT);
                return true;
            }
            if (ch == 0x7F || ch == 0x08) { erase_before(); continue; }
            if (ch == 0x04) {
                if (text_.empty()) {
                    std::cout << "\n";
                    return false;
                }
                erase_at();
                continue;
            }
            if (ch == 0x01) { move_home(); continue; }
            if (ch == 0x05) { move_end(); continue; }
            if (ch == 0x02) { move_left(); continue; }
            if (ch == 0x06) { move_right(); continue; }
            if (ch == 0x0B) {
                if (cursor_ < text_.size()) { text_.erase(cursor_); redraw(); }
                continue;
            }
            if (ch == 0x15) {
                if (cursor_ > 0) { text_.erase(0, cursor_); cursor_ = 0; redraw(); }
                continue;
            }
            if (ch == 0x17) { erase_word_before(); continue; }
            if (ch == 0x1B) { handle_escape(); continue; }
            if (byte < 0x20) continue;
            insert_utf8(byte);
        }
    }

private:
    void redraw() const {
        Rendered line = render_text(text_);
        Rendered tail = render_text(text_.substr(cursor_));
        std::cout << "\r\033[K" << prompt_ << colorize(line.text, Color::Green);
        if (tail.width > 0) std::cout << "\033[" << tail.width << "D";
        std::cout << std::flush;
    }

    void insert_text(const std::string& text) {
        if (block_open_ && !*block_open_ && is_stdout_tty()) {
            std::cout << "\r\033[K";
            print_horizontal_border();
            *block_open_ = true;
        }
        text_.insert(cursor_, text);
        cursor_ += text.size();
        redraw();
    }

    void erase_before() {
        if (cursor_ == 0) return;
        size_t start = prev_boundary(text_, cursor_);
        text_.erase(start, cursor_ - start);
        cursor_ = start;
        redraw();
    }

    void erase_at() {
        if (cursor_ >= text_.size()) return;
        size_t end = next_boundary(text_, cursor_);
        text_.erase(cursor_, end - cursor_);
        redraw();
    }

    void move_left() {
        if (cursor_ == 0) return;
        cursor_ = prev_boundary(text_, cursor_);
        redraw();
    }

    void move_right() {
        if (cursor_ >= text_.size()) return;
        cursor_ = next_boundary(text_, cursor_);
        redraw();
    }

    void move_home() { cursor_ = 0; redraw(); }
    void move_end() { cursor_ = text_.size(); redraw(); }

    void move_word_left() {
        move_word_left_text(text_, cursor_);
        redraw();
    }

    void move_word_right() {
        move_word_right_text(text_, cursor_);
        redraw();
    }

    void erase_word_before() {
        size_t end = cursor_;
        move_word_left_text(text_, cursor_);
        if (cursor_ != end) {
            text_.erase(cursor_, end - cursor_);
            redraw();
        }
    }

    void erase_word_after() {
        size_t start = cursor_;
        move_word_right_text(text_, cursor_);
        if (cursor_ != start) {
            text_.erase(start, cursor_ - start);
            cursor_ = start;
            redraw();
        }
    }

    void handle_escape() {
        std::string sequence;
        if (!read_escape_sequence(sequence)) {
            redraw();
            return;
        }
        if (sequence.size() >= 2 && sequence[0] == 'O') {
            char final = sequence.back();
            if (final == 'D') move_left();
            else if (final == 'C') move_right();
            else if (final == 'H') move_home();
            else if (final == 'F') move_end();
            return;
        }
        if (sequence.size() < 2 || sequence[0] != '[') {
            char key = sequence.empty() ? 0 : sequence[0];
            if (key == 'b' || key == 'B') move_word_left();
            else if (key == 'f' || key == 'F') move_word_right();
            else if (key == 0x7F || key == 0x08) erase_word_before();
            else redraw();
            return;
        }

        char final = sequence.back();
        std::string params = sequence.substr(1, sequence.size() - 2);
        std::string first = params.substr(0, params.find(';'));
        bool modified = word_move_modifier(params);

        if (final == 'D') { if (modified) move_word_left(); else move_left(); }
        else if (final == 'C') { if (modified) move_word_right(); else move_right(); }
        else if (final == 'H') move_home();
        else if (final == 'F') move_end();
        else if (final == '~') {
            if (params == "200") {
                std::string pasted;
                read_bracketed_paste(pasted);
                if (!pasted.empty()) {
                    pasted = utils::replace_all(pasted, "\r\n", "\n");
                    pasted = utils::replace_all(pasted, "\r", "\n");
                    insert_text(pasted);
                } else {
                    redraw();
                }
            } else if (first == "3") {
                if (modified) erase_word_after(); else erase_at();
            } else if (first == "1" || first == "7") {
                move_home();
            } else if (first == "4" || first == "8") {
                move_end();
            }
        }
    }

    void insert_utf8(unsigned char lead) {
        size_t length = 1;
        if ((lead & 0xE0) == 0xC0) length = 2;
        else if ((lead & 0xF0) == 0xE0) length = 3;
        else if ((lead & 0xF8) == 0xF0) length = 4;

        std::string sequence(1, static_cast<char>(lead));
        for (size_t i = 1; i < length; ++i) {
            char continuation = 0;
            if (!read_byte(continuation, 250) ||
                (static_cast<unsigned char>(continuation) & 0xC0) != 0x80) {
                redraw();
                return;
            }
            sequence += continuation;
        }
        insert_text(sequence);
    }

    std::string prompt_;
    std::string text_;
    size_t cursor_{0};
    bool* block_open_{nullptr};
};

} // namespace

bool read_line(const std::string& prompt, std::string& out, bool* block_open) {
    out.clear();
    if (!is_stdin_tty()) return static_cast<bool>(std::getline(std::cin, out));

    RawTerminal raw;
    if (!raw.active()) {
        std::cout << prompt << std::flush;
        return static_cast<bool>(std::getline(std::cin, out));
    }

    std::cout << prompt << std::flush;
    LineEditor editor(prompt);
    if (block_open) editor.set_block_open(block_open);
    return editor.read(out);
}

bool read_secret_line(const std::string& prompt, std::string& out) {
    out.clear();
    if (!is_stdin_tty()) return static_cast<bool>(std::getline(std::cin, out));

    struct termios saved{};
    bool masked = false;
    if (tcgetattr(STDIN_FILENO, &saved) == 0) {
        struct termios quiet = saved;
        quiet.c_lflag &= static_cast<tcflag_t>(~ECHO);
        masked = tcsetattr(STDIN_FILENO, TCSANOW, &quiet) == 0;
    }
    std::cout << prompt << std::flush;
    bool ok = static_cast<bool>(std::getline(std::cin, out));
    if (masked) tcsetattr(STDIN_FILENO, TCSANOW, &saved);
    std::cout << "\n" << std::flush;
    return ok;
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

void print_horizontal_border() {
    if (!is_stdout_tty()) return;
    int width = terminal_width() - 1;
    if (width < 20) width = 20;
    std::string rule;
    rule.reserve(static_cast<size_t>(width) * 3);
    for (int i = 0; i < width; ++i) rule += "─";
    std::cout << colorize(rule, Color::Green) << "\n";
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
              << colorize("Commands: /help, /new [name], /clear, /models, /model <name>, /provider <name>, /system [prompt], /file, /image, /json, /usage, /quota, /save, /load, /sessions, quit. Prefix // to send slash text.", Color::Dim)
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
              << "  --ua [string]            Show/set HTTP User-Agent (default " << default_user_agent() << ")\n"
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
              << "  --add-provider           Add an OpenAI-compatible provider interactively\n"
              << "  --set <field> ...        Set api/model/provider/system/temp/endpoint\n"
              << "  --del <field> ...        Delete api/system/endpoint/provider setting\n\n"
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
    std::cout << "ai version " << kVersion << " (C++17, zero runtime dependencies beyond libcurl)\n";
}

void print_completion(const std::string& shell) {
    const std::string flags = "-p --provider -m --model -s --system -t --temperature --ua --user-agent -u --usage "
                              "-q --quota --balance -c --chat --no-stream --raw --no-color "
                              "--file --image --out --session --timeout --max-tokens --json --dry-run --doctor --concise "
                              "--completion --set --del --add-provider --list --help --version";
    if (shell == "bash") {
        std::cout << "_ai_completion() {\n"
                  << "  local cur=\"${COMP_WORDS[COMP_CWORD]}\"\n"
                  << "  COMPREPLY=( $(compgen -W \"" << flags << "\" -- \"$cur\") )\n"
                  << "}\ncomplete -F _ai_completion ai\n";
    } else if (shell == "zsh") {
        std::cout << "#compdef ai\n_arguments '*: :->args'";
        for (const auto& flag : utils::split(flags, ' ')) {
            if (flag == "--") continue;
            std::cout << " \\\n  '" << flag << "'";
        }
        std::cout << "\n";
    } else if (shell == "fish") {
        std::cout << "# fish completion for ai\n";
        for (const auto& flag : utils::split(flags, ' ')) {
            if (utils::starts_with(flag, "--")) {
                std::cout << "complete -c ai -l " << flag.substr(2) << "\n";
            }
        }
        std::cout << "complete -c ai -s p -d 'Provider'\ncomplete -c ai -s m -d 'Model'\n"
                  << "complete -c ai -s s -d 'System prompt'\ncomplete -c ai -s t -d 'Temperature'\n"
                  << "complete -c ai -l ua -d 'User-Agent'\n"
                  << "complete -c ai -s q -d 'Quota'\ncomplete -c ai -s u -d 'Usage'\n"
                  << "complete -c ai -s c -d 'Chat'\n";
    }
}

} // namespace ai::term
