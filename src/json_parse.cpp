#include "ai/json.hpp"
#include <cerrno>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace ai {

namespace {

struct JsonParser {
    const std::string& src;
    size_t pos{0};
    std::string err;
    int depth{0};

    static constexpr int kMaxDepth = 128;

    void fail(const std::string& message) {
        if (err.empty()) err = message + " at offset " + std::to_string(pos);
    }

    void skip_ws() {
        while (pos < src.size() && (src[pos] == ' ' || src[pos] == '\t' || src[pos] == '\n' || src[pos] == '\r')) ++pos;
    }

    char peek() { skip_ws(); return pos < src.size() ? src[pos] : '\0'; }
    char get() { skip_ws(); return pos < src.size() ? src[pos++] : '\0'; }

    static int hex_value(char c) {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return c - 'a' + 10;
        if (c >= 'A' && c <= 'F') return c - 'A' + 10;
        return -1;
    }

    bool read_hex4(uint32_t& out) {
        if (pos + 4 > src.size()) { fail("Truncated unicode escape"); return false; }
        out = 0;
        for (int i = 0; i < 4; ++i) {
            int digit = hex_value(src[pos + i]);
            if (digit < 0) { fail("Invalid unicode escape"); return false; }
            out = (out << 4) | static_cast<uint32_t>(digit);
        }
        pos += 4;
        return true;
    }

    static void append_utf8(std::string& out, uint32_t cp) {
        if (cp < 0x80) {
            out += static_cast<char>(cp);
        } else if (cp < 0x800) {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else if (cp < 0x10000) {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xF0 | (cp >> 18));
            out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }

    bool parse_unicode(std::string& s) {
        uint32_t cp = 0;
        if (!read_hex4(cp)) return false;
        if (cp >= 0xD800 && cp <= 0xDBFF) {
            if (pos + 2 > src.size() || src[pos] != '\\' || src[pos + 1] != 'u') {
                fail("Unpaired high surrogate");
                return false;
            }
            pos += 2;
            uint32_t low = 0;
            if (!read_hex4(low) || low < 0xDC00 || low > 0xDFFF) {
                fail("Invalid low surrogate");
                return false;
            }
            cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
        } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
            fail("Unpaired low surrogate");
            return false;
        }
        append_utf8(s, cp);
        return true;
    }

    Json parse_str() {
        if (get() != '"') { fail("Expected string"); return {}; }
        std::string s;
        while (pos < src.size()) {
            unsigned char c = static_cast<unsigned char>(src[pos++]);
            if (c == '"') return Json(std::move(s));
            if (c < 0x20) { fail("Unescaped control character in string"); return {}; }
            if (c != '\\') { s += static_cast<char>(c); continue; }
            if (pos >= src.size()) { fail("Truncated escape sequence"); return {}; }
            char esc = src[pos++];
            switch (esc) {
                case '"': s += '"'; break;
                case '\\': s += '\\'; break;
                case '/': s += '/'; break;
                case 'b': s += '\b'; break;
                case 'f': s += '\f'; break;
                case 'n': s += '\n'; break;
                case 'r': s += '\r'; break;
                case 't': s += '\t'; break;
                case 'u': if (!parse_unicode(s)) return {}; break;
                default: fail("Invalid escape sequence"); return {};
            }
        }
        fail("Unterminated string");
        return {};
    }

    Json parse_num() {
        skip_ws();
        size_t start = pos;
        if (pos < src.size() && src[pos] == '-') ++pos;
        if (pos >= src.size()) { fail("Invalid number"); return {}; }
        if (src[pos] == '0') {
            ++pos;
        } else if (src[pos] >= '1' && src[pos] <= '9') {
            while (pos < src.size() && src[pos] >= '0' && src[pos] <= '9') ++pos;
        } else {
            fail("Invalid number");
            return {};
        }
        if (pos < src.size() && src[pos] == '.') {
            ++pos;
            if (pos >= src.size() || src[pos] < '0' || src[pos] > '9') { fail("Invalid number fraction"); return {}; }
            while (pos < src.size() && src[pos] >= '0' && src[pos] <= '9') ++pos;
        }
        if (pos < src.size() && (src[pos] == 'e' || src[pos] == 'E')) {
            ++pos;
            if (pos < src.size() && (src[pos] == '+' || src[pos] == '-')) ++pos;
            if (pos >= src.size() || src[pos] < '0' || src[pos] > '9') { fail("Invalid number exponent"); return {}; }
            while (pos < src.size() && src[pos] >= '0' && src[pos] <= '9') ++pos;
        }
        std::string token(src.data() + start, pos - start);
        errno = 0;
        char* end = nullptr;
        double value = std::strtod(token.c_str(), &end);
        if (end != token.c_str() + token.size() || errno == ERANGE || !std::isfinite(value)) {
            fail("Invalid number");
            return {};
        }
        return Json(value);
    }

    bool enter() {
        if (++depth > kMaxDepth) { fail("Maximum nesting depth exceeded"); --depth; return false; }
        return true;
    }
    void leave() { --depth; }

    Json parse_arr() {
        if (!enter()) return {};
        get(); // '['
        Json arr = Json::array();
        if (peek() == ']') { get(); leave(); return arr; }
        while (pos < src.size()) {
            arr.push_back(parse_val());
            if (!err.empty()) { leave(); return {}; }
            if (peek() == ']') { get(); leave(); return arr; }
            if (peek() == ',') { get(); continue; }
            fail("Expected ',' or ']'");
            leave();
            return {};
        }
        fail("Unterminated array");
        leave();
        return {};
    }

    Json parse_obj() {
        if (!enter()) return {};
        get(); // '{'
        Json obj = Json::object();
        if (peek() == '}') { get(); leave(); return obj; }
        while (pos < src.size()) {
            if (peek() != '"') { fail("Expected object key"); leave(); return {}; }
            std::string key = parse_str().as_string();
            if (!err.empty()) { leave(); return {}; }
            if (obj.has(key)) { fail("Duplicate object key"); leave(); return {}; }
            if (peek() != ':') { fail("Expected ':'"); leave(); return {}; }
            get();
            obj[key] = parse_val();
            if (!err.empty()) { leave(); return {}; }
            if (peek() == '}') { get(); leave(); return obj; }
            if (peek() == ',') { get(); continue; }
            fail("Expected ',' or '}'");
            leave();
            return {};
        }
        fail("Unterminated object");
        leave();
        return {};
    }

    bool literal(const char* text) {
        size_t len = std::strlen(text);
        if (src.compare(pos, len, text) != 0) { fail("Invalid literal"); return false; }
        pos += len;
        return true;
    }

    Json parse_val() {
        skip_ws();
        char c = peek();
        if (c == '{') return parse_obj();
        if (c == '[') return parse_arr();
        if (c == '"') return parse_str();
        if (c == 't') { skip_ws(); return literal("true") ? Json(true) : Json{}; }
        if (c == 'f') { skip_ws(); return literal("false") ? Json(false) : Json{}; }
        if (c == 'n') { skip_ws(); return literal("null") ? Json(nullptr) : Json{}; }
        if (c == '-' || (c >= '0' && c <= '9')) return parse_num();
        fail("Unexpected token");
        return {};
    }
};

} // namespace

Json Json::parse(const std::string& src, std::string& err) {
    JsonParser parser{src, 0, "", 0};
    Json result = parser.parse_val();
    if (parser.err.empty()) {
        parser.skip_ws();
        if (parser.pos != src.size()) parser.fail("Unexpected trailing input");
    }
    err = parser.err;
    return result;
}

} // namespace ai
