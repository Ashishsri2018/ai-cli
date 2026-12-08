#include "ai/utils.hpp"
#include "ai/crypto.hpp"
#include <fstream>
#include <sstream>
#include <cstdlib>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <filesystem>
#include <algorithm>
#include <fcntl.h>
#include <cerrno>
#include <cstring>
#include <cctype>
#include <cmath>

namespace fs = std::filesystem;

namespace ai::utils {

std::string trim(const std::string& str) {
    size_t first = str.find_first_not_of(" \t\n\r");
    if (first == std::string::npos) return "";
    size_t last = str.find_last_not_of(" \t\n\r");
    return str.substr(first, (last - first + 1));
}

std::string to_lower(const std::string& str) {
    std::string result = str;
    std::transform(result.begin(), result.end(), result.begin(),
                   [](unsigned char c) { return std::tolower(c); });
    return result;
}

bool starts_with(const std::string& str, const std::string& prefix) {
    return str.rfind(prefix, 0) == 0;
}

bool ends_with(const std::string& str, const std::string& suffix) {
    if (suffix.size() > str.size()) return false;
    return std::equal(suffix.rbegin(), suffix.rend(), str.rbegin());
}

std::vector<std::string> split(const std::string& str, char delimiter) {
    std::vector<std::string> tokens;
    std::string token;
    std::istringstream token_stream(str);
    while (std::getline(token_stream, token, delimiter)) {
        tokens.push_back(token);
    }
    return tokens;
}

std::string replace_all(std::string str, const std::string& from, const std::string& to) {
    if (from.empty()) return str;
    size_t start_pos = 0;
    while ((start_pos = str.find(from, start_pos)) != std::string::npos) {
        str.replace(start_pos, from.length(), to);
        start_pos += to.length();
    }
    return str;
}

std::string get_home_dir() {
    const char* home = std::getenv("HOME");
    if (home) return std::string(home);
    const char* userprofile = std::getenv("USERPROFILE");
    if (userprofile) return std::string(userprofile);
    return ".";
}

std::string get_config_dir() {
    return get_home_dir() + "/.config/ai";
}

std::string get_config_file_path() {
    return get_config_dir() + "/config.json";
}

std::string get_sessions_dir() {
    return get_config_dir() + "/sessions";
}

std::string get_session_path(const std::string& name) {
    std::string safe;
    for (char c : name) {
        if (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_') safe += c;
        else safe += '_';
    }
    if (safe.empty()) safe = "default";
    return get_sessions_dir() + "/" + safe + ".json";
}

namespace {

bool is_sensitive_json_key(const std::string& key) {
    std::string lower;
    lower.reserve(key.size());
    for (char c : key) lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    static const char* keys[] = {"key", "api_key", "apikey", "api-key", "x-api-key",
                                 "x-goog-api-key", "token", "access_token", "accesstoken",
                                 "authorization", "secret", "client_secret", "password"};
    for (const char* candidate : keys) {
        if (lower == candidate) return true;
    }
    return false;
}

void redact_json_pairs(std::string& text) {
    size_t pos = 0;
    while ((pos = text.find_first_of("\"'", pos)) != std::string::npos) {
        char quote = text[pos];
        size_t name_end = text.find(quote, pos + 1);
        if (name_end == std::string::npos) break;
        std::string name = text.substr(pos + 1, name_end - pos - 1);
        size_t cursor = name_end + 1;
        while (cursor < text.size() && std::isspace(static_cast<unsigned char>(text[cursor]))) ++cursor;
        if (cursor >= text.size() || text[cursor] != ':' || !is_sensitive_json_key(name)) {
            pos = name_end + 1;
            continue;
        }
        ++cursor;
        while (cursor < text.size() && std::isspace(static_cast<unsigned char>(text[cursor]))) ++cursor;
        if (cursor >= text.size()) break;
        if (text[cursor] == '"' || text[cursor] == '\'') {
            char value_quote = text[cursor];
            size_t value_start = cursor + 1;
            size_t i = value_start;
            bool closed = false;
            while (i < text.size()) {
                if (text[i] == '\\') { i += 2; continue; }
                if (text[i] == value_quote) { closed = true; break; }
                ++i;
            }
            if (!closed) {
                pos = name_end + 1;
                continue;
            }
            text.replace(value_start, i - value_start, "***");
            pos = value_start + 3;
        } else {
            size_t value_start = cursor;
            size_t i = cursor;
            while (i < text.size() && text[i] != ',' && text[i] != '}' && text[i] != ']' &&
                   text[i] != '\r' && text[i] != '\n') ++i;
            size_t value_end = i;
            while (value_end > value_start && std::isspace(static_cast<unsigned char>(text[value_end - 1]))) --value_end;
            if (value_end > value_start) text.replace(value_start, value_end - value_start, "***");
            pos = value_start + 3;
        }
    }
}

} // namespace

namespace {

bool at_parameter_boundary(const std::string& text, size_t pos) {
    if (pos == 0) return true;
    switch (text[pos - 1]) {
        case '&': case '?': case ';': case '/': case ' ': case '\t':
        case '\r': case '\n': case ',': case '{': case '"': case '\'':
            return true;
        default:
            return false;
    }
}

} // namespace

std::string redact_secrets(const std::string& text) {
    static const char* markers[] = {"api_key=", "apikey=", "access_token=", "token=", "key="};
    std::string result = text;
    redact_json_pairs(result);
    for (const char* marker : markers) {
        size_t pos = 0;
        while ((pos = result.find(marker, pos)) != std::string::npos) {
            if (!at_parameter_boundary(result, pos)) {
                pos += std::strlen(marker);
                continue;
            }
            size_t start = pos + std::strlen(marker);
            size_t end = result.find_first_of("&\"' \t\r\n", start);
            if (end == std::string::npos) end = result.size();
            if (end > start) result.replace(start, end - start, "***");
            pos = start + 3;
        }
    }
    std::string lower = to_lower(result);
    for (const char* prefix : {"bearer ", "x-api-key: ", "x-goog-api-key: ", "api-key: ", "authorization: "}) {
        size_t pos = 0;
        while ((pos = lower.find(prefix, pos)) != std::string::npos) {
            size_t start = pos + std::strlen(prefix);
            size_t end = result.find_first_of("\r\n", start);
            if (end == std::string::npos) end = result.size();
            if (end > start) {
                result.replace(start, end - start, "***");
                lower.replace(start, end - start, "***");
            }
            pos = start + 3;
        }
    }
    return result;
}

void consume_sse_lines(std::string& buffer, const std::function<void(const std::string&)>& on_line) {
    size_t cursor = 0;
    while (cursor < buffer.size()) {
        size_t end = cursor;
        while (end < buffer.size() && buffer[end] != '\n' && buffer[end] != '\r') ++end;
        if (end == buffer.size()) break;
        on_line(std::string(buffer.data() + cursor, end - cursor));
        cursor = end + 1;
        if (buffer[end] == '\r' && cursor < buffer.size() && buffer[cursor] == '\n') ++cursor;
    }
    if (cursor > 0) buffer.erase(0, cursor);
}

bool looks_binary(const std::string& data) {
    return data.find('\0') != std::string::npos;
}

std::string http_error_hint(long status_code) {
    switch (status_code) {
        case 400: return " The request was rejected; check model name and parameters.";
        case 401: return " Invalid API key; verify with: ai --set api <key> <provider>";
        case 403: return " Access denied for this key or model.";
        case 404: return " Model or endpoint not found; try: ai -m <provider>";
        case 429: return " Rate limit reached; retry later or use a different model.";
        case 500: return " Provider server error; retry shortly.";
        case 503: return " Provider is overloaded; retry shortly or try another model.";
        default: return "";
    }
}

std::string http_failure_message(const HttpResponse& response) {
    std::string reason = !response.error.empty()
                             ? response.error
                             : ("HTTP " + std::to_string(response.status_code) + " - " + response.body);
    return redact_secrets(reason) + http_error_hint(response.status_code);
}

std::string join_url(const std::string& base, const std::string& path) {
    return (ends_with(base, "/") ? base.substr(0, base.size() - 1) : base) + path;
}

bool parse_double(const std::string& text, double& out, double min_value, double max_value) {
    if (text.empty()) return false;
    char* end = nullptr;
    errno = 0;
    double value = std::strtod(text.c_str(), &end);
    if (end != text.c_str() + text.size() || errno == ERANGE ||
        !std::isfinite(value) || value < min_value || value > max_value) {
        return false;
    }
    out = value;
    return true;
}

bool parse_int(const std::string& text, int& out, int min_value, int max_value) {
    if (text.empty()) return false;
    char* end = nullptr;
    errno = 0;
    long value = std::strtol(text.c_str(), &end, 10);
    if (end != text.c_str() + text.size() || errno == ERANGE ||
        value < min_value || value > max_value) {
        return false;
    }
    out = static_cast<int>(value);
    return true;
}

bool load_image_attachment(const std::string& path, Attachment& out, std::string& error) {
    std::string lower = to_lower(path);
    std::string mime;
    if (ends_with(lower, ".png")) mime = "image/png";
    else if (ends_with(lower, ".jpg") || ends_with(lower, ".jpeg")) mime = "image/jpeg";
    else if (ends_with(lower, ".gif")) mime = "image/gif";
    else if (ends_with(lower, ".webp")) mime = "image/webp";
    else {
        error = "Unsupported image type (use png, jpg, gif or webp): " + path;
        return false;
    }

    std::string raw;
    bool truncated = false;
    if (!read_file(path, raw, 8 * 1024 * 1024, &truncated)) {
        error = "Cannot read image: " + path;
        return false;
    }
    if (truncated) {
        error = "Image too large (limit 8 MiB): " + path;
        return false;
    }
    if (raw.empty()) {
        error = "Cannot read image: " + path;
        return false;
    }
    out.mime_type = mime;
    out.base64_data = crypto::base64_encode(std::vector<uint8_t>(raw.begin(), raw.end()));
    return true;
}

bool read_file(const std::string& path, std::string& out_content, size_t max_bytes, bool* truncated) {
    if (truncated) *truncated = false;
    std::ifstream file(path, std::ios::in | std::ios::binary);
    if (!file.is_open()) return false;
    out_content.clear();
    char buffer[8192];
    while (out_content.size() < max_bytes) {
        size_t want = std::min(sizeof(buffer), max_bytes - out_content.size());
        file.read(buffer, static_cast<std::streamsize>(want));
        std::streamsize got = file.gcount();
        if (got > 0) out_content.append(buffer, static_cast<size_t>(got));
        if (static_cast<size_t>(got) < want) break;
    }
    if (out_content.size() >= max_bytes && file.peek() != std::char_traits<char>::eof()) {
        if (truncated) *truncated = true;
    }
    return !file.bad();
}

bool write_file(const std::string& path, const std::string& content, bool secure) {
    std::error_code ec;
    fs::path p(path);
    if (p.has_parent_path()) {
        fs::create_directories(p.parent_path(), ec);
        if (secure) fs::permissions(p.parent_path(), fs::perms::owner_all, fs::perm_options::replace, ec);
    }

    int flags = O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC;
    if (secure) flags |= O_NOFOLLOW;
    mode_t mode = secure ? 0600 : 0666;
    int fd = ::open(path.c_str(), flags, mode);
    if (fd < 0) return false;

    size_t offset = 0;
    while (offset < content.size()) {
        ssize_t written = ::write(fd, content.data() + offset, content.size() - offset);
        if (written < 0) {
            if (errno == EINTR) continue;
            ::close(fd);
            return false;
        }
        offset += static_cast<size_t>(written);
    }
    int sync_result = ::fsync(fd);
    int close_result = ::close(fd);
    return sync_result == 0 && close_result == 0;
}

std::optional<std::string> get_env(const std::string& var_name) {
    const char* val = std::getenv(var_name.c_str());
    if (val && *val) return std::string(val);
    return std::nullopt;
}

} // namespace ai::utils
