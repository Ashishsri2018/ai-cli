#pragma once

#include <string>
#include <vector>
#include <optional>
#include <cstddef>
#include <functional>
#include "ai/types.hpp"

namespace ai::utils {

std::string trim(const std::string& str);
std::string to_lower(const std::string& str);
bool starts_with(const std::string& str, const std::string& prefix);
bool ends_with(const std::string& str, const std::string& suffix);
std::vector<std::string> split(const std::string& str, char delimiter);
std::string replace_all(std::string str, const std::string& from, const std::string& to);

std::string redact_secrets(const std::string& text);
bool next_sse_line(std::string& buffer, std::string& line);
void consume_sse_lines(std::string& buffer, const std::function<void(const std::string&)>& on_line);
bool looks_binary(const std::string& data);
bool load_image_attachment(const std::string& path, Attachment& out, std::string& error);
std::string http_error_hint(long status_code);

std::string get_home_dir();
std::string get_config_dir();
std::string get_config_file_path();
std::string get_sessions_dir();
std::string get_session_path(const std::string& name);

bool read_file(const std::string& path, std::string& out_content,
               size_t max_bytes = 8 * 1024 * 1024);
bool write_file(const std::string& path, const std::string& content, bool secure = false);
bool create_directories(const std::string& path);
std::optional<std::string> get_env(const std::string& var_name);

} // namespace ai::utils
