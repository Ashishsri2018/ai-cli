#include "ai/markdown.hpp"

#include <cctype>
#include <sstream>

namespace ai::md {

namespace {

bool is_word_char(char c) {
    unsigned char u = static_cast<unsigned char>(c);
    return std::isalnum(u) != 0 || c == '_';
}

std::string sanitize(const std::string& input) {
    std::string out;
    out.reserve(input.size());
    for (std::size_t i = 0; i < input.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(input[i]);
        if (c == 0x1b) {
            if (i + 1 < input.size() && input[i + 1] == '[') {
                i += 2;
                while (i < input.size()) {
                    unsigned char value = static_cast<unsigned char>(input[i]);
                    if (value >= 0x40 && value <= 0x7e) break;
                    ++i;
                }
            } else if (i + 1 < input.size() && input[i + 1] == ']') {
                i += 2;
                while (i < input.size()) {
                    if (input[i] == '\a') break;
                    if (input[i] == 0x1b && i + 1 < input.size() && input[i + 1] == '\\') {
                        ++i;
                        break;
                    }
                    ++i;
                }
            } else {
                ++i;
            }
            continue;
        }
        if (c == '\t') {
            out += "    ";
            continue;
        }
        if (c == '\r') continue;
        if (c < 0x20 || c == 0x7f) continue;
        out += static_cast<char>(c);
    }
    return out;
}

std::string trim_left(const std::string& text) {
    std::size_t pos = 0;
    while (pos < text.size() && text[pos] == ' ') ++pos;
    return text.substr(pos);
}

std::string trim_right(const std::string& text) {
    std::size_t end = text.size();
    while (end > 0 && text[end - 1] == ' ') --end;
    return text.substr(0, end);
}

std::string trim(const std::string& text) {
    return trim_right(trim_left(text));
}

bool is_hr(const std::string& text) {
    char marker = 0;
    int count = 0;
    for (char c : text) {
        if (c == ' ') continue;
        if (c != '-' && c != '*' && c != '_') return false;
        if (marker == 0) marker = c;
        else if (c != marker) return false;
        ++count;
    }
    return count >= 3;
}

bool fence_open(const std::string& text, char& marker, std::size_t& length) {
    if (text.empty()) return false;
    char c = text[0];
    if (c != '`' && c != '~') return false;
    std::size_t run = 0;
    while (run < text.size() && text[run] == c) ++run;
    if (run < 3) return false;
    if (c == '`' && text.find('`', run) != std::string::npos) return false;
    marker = c;
    length = run;
    return true;
}

bool fence_close(const std::string& text, char marker, std::size_t length) {
    std::size_t run = 0;
    while (run < text.size() && text[run] == marker) ++run;
    if (run < length) return false;
    return trim(text.substr(run)).empty();
}

int heading_level(const std::string& text, std::string& content) {
    std::size_t level = 0;
    while (level < text.size() && level < 6 && text[level] == '#') ++level;
    if (level == 0 || level >= text.size() || text[level] != ' ') return 0;
    std::string heading = trim_right(text.substr(level + 1));
    std::size_t end = heading.size();
    while (end > 0 && heading[end - 1] == '#') --end;
    if (end < heading.size() && (end == 0 || heading[end - 1] == ' ')) {
        heading = trim_right(heading.substr(0, end));
    }
    content = heading;
    return static_cast<int>(level);
}

int quote_depth(const std::string& text, std::string& content) {
    std::size_t pos = 0;
    int depth = 0;
    while (pos < text.size() && text[pos] == '>') {
        ++depth;
        ++pos;
        if (pos < text.size() && text[pos] == ' ') ++pos;
    }
    content = text.substr(pos);
    return depth;
}

struct ListMarker {
    bool valid{false};
    std::string prefix;
    std::string rest;
};

ListMarker parse_list(const std::string& text) {
    ListMarker marker;
    if (text.size() >= 2 && (text[0] == '-' || text[0] == '+' || text[0] == '*') &&
        text[1] == ' ') {
        std::size_t pos = 1;
        while (pos < text.size() && text[pos] == ' ') ++pos;
        marker.valid = true;
        marker.prefix = "\u2022 ";
        marker.rest = text.substr(pos);
        return marker;
    }
    std::size_t digits = 0;
    while (digits < text.size() &&
           std::isdigit(static_cast<unsigned char>(text[digits])) != 0) {
        ++digits;
    }
    if (digits == 0 || digits + 1 >= text.size()) return marker;
    if ((text[digits] != '.' && text[digits] != ')') || text[digits + 1] != ' ') return marker;
    std::size_t pos = digits + 1;
    while (pos < text.size() && text[pos] == ' ') ++pos;
    marker.valid = true;
    marker.prefix = text.substr(0, digits + 1) + " ";
    marker.rest = text.substr(pos);
    return marker;
}

} // namespace

Renderer::Renderer(std::ostream& out, Options options)
    : out_(out), options_(options) {
    if (options_.width <= 0) options_.width = 80;
}

std::string Renderer::ansi_codes(const Style& style) const {
    std::string codes;
    auto add = [&](const std::string& code) {
        if (!codes.empty()) codes += ';';
        codes += code;
    };
    if (style.bold) add("1");
    if (style.dim) add("2");
    if (style.italic) add("3");
    if (style.underline) add("4");
    if (style.strike) add("9");
    if (style.fg >= 0) add(std::to_string(style.fg));
    if (codes.empty()) return "";
    return "\033[" + codes + "m";
}

void Renderer::emit(const std::string& text, const Style& style) {
    if (text.empty()) return;
    if (!options_.color) {
        out_ << text;
        return;
    }
    std::string codes = ansi_codes(style);
    if (codes.empty()) {
        out_ << text;
        return;
    }
    out_ << codes << text << "\033[0m";
}

void Renderer::write_line(const std::string& text, const Style& style) {
    emit(text, style);
    out_ << '\n';
}

void Renderer::render_inline(const std::string& text, const Style& style, bool allow_links,
                             int depth) {
    if (text.empty()) return;
    if (depth > 6) {
        emit(text, style);
        return;
    }

    std::string plain;
    auto flush_plain = [&]() {
        if (!plain.empty()) {
            emit(plain, style);
            plain.clear();
        }
    };

    std::size_t i = 0;
    while (i < text.size()) {
        char c = text[i];

        if (c == '\\' && i + 1 < text.size()) {
            char next = text[i + 1];
            if (next == '\\' || next == '`' || next == '*' || next == '_' || next == '{' ||
                next == '}' || next == '[' || next == ']' || next == '(' || next == ')' ||
                next == '#' || next == '+' || next == '-' || next == '.' || next == '!' ||
                next == '~' || next == '>' || next == '|') {
                plain += next;
                i += 2;
                continue;
            }
        }

        if (c == '`') {
            std::size_t run = 1;
            while (i + run < text.size() && text[i + run] == '`') ++run;
            std::string fence(run, '`');
            std::size_t close = text.find(fence, i + run);
            if (close != std::string::npos) {
                flush_plain();
                std::string code = text.substr(i + run, close - (i + run));
                if (code.size() >= 2 && code.front() == ' ' && code.back() == ' ' &&
                    code.find_first_not_of(' ') != std::string::npos) {
                    code = code.substr(1, code.size() - 2);
                }
                Style code_style = style;
                code_style.fg = 36;
                code_style.bold = true;
                emit(code, code_style);
                i = close + run;
                continue;
            }
            plain += fence;
            i += run;
            continue;
        }

        if (c == '~' && i + 1 < text.size() && text[i + 1] == '~') {
            std::size_t close = text.find("~~", i + 2);
            if (close != std::string::npos && close > i + 2) {
                flush_plain();
                Style strike_style = style;
                strike_style.strike = true;
                render_inline(text.substr(i + 2, close - (i + 2)), strike_style, false, depth + 1);
                i = close + 2;
                continue;
            }
            plain += "~~";
            i += 2;
            continue;
        }

        if (c == '*' || c == '_') {
            if (c == '_' && i > 0 && is_word_char(text[i - 1])) {
                plain += c;
                ++i;
                continue;
            }
            std::size_t run = 1;
            while (i + run < text.size() && text[i + run] == c) ++run;
            std::string fence(run, c);
            std::size_t close = text.find(fence, i + run);
            if (close != std::string::npos && close > i + run) {
                flush_plain();
                Style emphasis = style;
                if (run >= 3) {
                    emphasis.bold = true;
                    emphasis.italic = true;
                } else if (run == 2) {
                    emphasis.bold = true;
                } else {
                    emphasis.italic = true;
                }
                render_inline(text.substr(i + run, close - (i + run)), emphasis, false, depth + 1);
                i = close + run;
                continue;
            }
            plain.append(run, c);
            i += run;
            continue;
        }

        if (allow_links && c == '[') {
            std::size_t bracket = text.find("](", i + 1);
            if (bracket != std::string::npos) {
                std::size_t end = text.find(')', bracket + 2);
                if (end != std::string::npos) {
                    std::string label = text.substr(i + 1, bracket - (i + 1));
                    std::string url = text.substr(bracket + 2, end - (bracket + 2));
                    if (!url.empty() && url.find_first_of(" \t") == std::string::npos) {
                        flush_plain();
                        std::string shown = label.empty() ? url : label;
                        if (options_.color) {
                            Style link_style = style;
                            link_style.underline = true;
                            link_style.fg = 34;
                            out_ << "\033]8;;" << url << "\033\\";
                            render_inline(shown, link_style, false, depth + 1);
                            out_ << "\033]8;;\033\\";
                        } else {
                            render_inline(shown, style, false, depth + 1);
                            if (!label.empty()) emit(" (" + url + ")", style);
                        }
                        i = end + 1;
                        continue;
                    }
                }
            }
        }

        plain += c;
        ++i;
    }
    flush_plain();
}

void Renderer::process_line(const std::string& raw) {
    std::string line = raw;
    if (!line.empty() && line.back() == '\r') line.pop_back();
    line = sanitize(line);

    if (in_code_) {
        std::string left = trim_left(line);
        std::size_t indent = line.size() - left.size();
        if (indent <= 3 && fence_close(left, fence_char_, fence_len_)) {
            in_code_ = false;
            return;
        }
        Style code_style;
        code_style.dim = true;
        if (line.empty()) {
            out_ << '\n';
        } else {
            write_line("  " + line, code_style);
        }
        return;
    }

    std::size_t indent = 0;
    while (indent < line.size() && line[indent] == ' ') ++indent;
    std::string trimmed = line.substr(indent);

    if (indent <= 3) {
        char marker = 0;
        std::size_t length = 0;
        if (fence_open(trimmed, marker, length)) {
            in_code_ = true;
            fence_char_ = marker;
            fence_len_ = length;
            return;
        }
    }

    if (trimmed.empty()) {
        out_ << '\n';
        return;
    }

    std::string heading;
    int level = heading_level(trimmed, heading);
    if (level > 0) {
        Style heading_style;
        heading_style.bold = true;
        heading_style.fg = level <= 2 ? 36 : 35;
        render_inline(heading, heading_style, true, 0);
        out_ << '\n';
        return;
    }

    if (is_hr(trimmed)) {
        int width = options_.width;
        if (width < 10) width = 10;
        if (width > 120) width = 120;
        std::string rule;
        for (int i = 0; i < width; ++i) rule += "\u2500";
        Style rule_style;
        rule_style.dim = true;
        write_line(rule, rule_style);
        return;
    }

    std::string quoted;
    int depth = quote_depth(trimmed, quoted);
    if (depth > 0) {
        std::string prefix(static_cast<std::size_t>(depth) * 2, ' ');
        for (int i = 0; i < depth; ++i) {
            prefix[i * 2] = '|';
            prefix[i * 2 + 1] = ' ';
        }
        Style quote_style;
        quote_style.dim = true;
        emit(std::string(indent, ' ') + prefix, quote_style);
        render_inline(quoted, quote_style, true, 0);
        out_ << '\n';
        return;
    }

    ListMarker item = parse_list(trimmed);
    if (item.valid && !item.rest.empty()) {
        std::string rest = item.rest;
        std::string prefix = item.prefix;
        if (rest.size() >= 3 && rest[0] == '[' && rest[2] == ']' &&
            (rest[1] == ' ' || rest[1] == 'x' || rest[1] == 'X') && rest.size() >= 4 &&
            rest[3] == ' ') {
            prefix = rest[1] == ' ' ? "\u2610 " : "\u2611 ";
            rest = rest.substr(4);
        }
        out_ << std::string(indent, ' ');
        Style marker_style;
        marker_style.fg = 36;
        marker_style.bold = true;
        emit(prefix, marker_style);
        render_inline(rest, Style{}, true, 0);
        out_ << '\n';
        return;
    }

    render_inline(line, Style{}, true, 0);
    out_ << '\n';
}

void Renderer::feed(const std::string& chunk) {
    pending_ += chunk;
    std::size_t start = 0;
    std::size_t pos = 0;
    while ((pos = pending_.find('\n', start)) != std::string::npos) {
        process_line(pending_.substr(start, pos - start));
        start = pos + 1;
    }
    if (start > 0) pending_.erase(0, start);
}

void Renderer::finish() {
    if (!pending_.empty()) {
        process_line(pending_);
        pending_.clear();
    }
    in_code_ = false;
}

void Renderer::render(const std::string& text) {
    feed(text);
    finish();
}

std::string render(const std::string& text, Options options) {
    std::ostringstream out;
    Renderer renderer(out, options);
    renderer.render(text);
    return out.str();
}

} // namespace ai::md
