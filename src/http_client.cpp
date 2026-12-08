#include "ai/http_client.hpp"
#include "ai/utils.hpp"
#include <curl/curl.h>
#include <algorithm>
#include <csignal>
#include <mutex>
#include <exception>
#include <utility>

namespace ai {

namespace {
std::once_flag curl_init_flag_;
void curl_global_cleanup_handler() { curl_global_cleanup(); }
volatile std::sig_atomic_t g_stream_cancelled = 0;
} // namespace

void request_stream_cancel() { g_stream_cancelled = 1; }
void clear_stream_cancel() { g_stream_cancelled = 0; }
bool stream_cancel_requested() { return g_stream_cancelled != 0; }

CurlHttpClient::CurlHttpClient(std::string user_agent) : user_agent_(std::move(user_agent)) {
    if (user_agent_.empty()) user_agent_ = default_user_agent();
    std::call_once(curl_init_flag_, []() {
        curl_global_init(CURL_GLOBAL_DEFAULT);
        std::atexit(curl_global_cleanup_handler);
    });
    handle_ = curl_easy_init();
}

CurlHttpClient::~CurlHttpClient() {
    if (handle_) curl_easy_cleanup(static_cast<CURL*>(handle_));
}

namespace {

size_t write_string_cb(void* contents, size_t size, size_t nmemb, void* userp) {
    size_t total_size = size * nmemb;
    static_cast<std::string*>(userp)->append(static_cast<char*>(contents), total_size);
    return total_size;
}

constexpr size_t kMaxBufferedStreamBody = 64 * 1024;

struct StreamContext {
    StreamChunkCallback callback;
    std::string full_response;
    std::exception_ptr error;
};

int stream_progress_cb(void*, curl_off_t, curl_off_t, curl_off_t, curl_off_t) {
    return g_stream_cancelled ? 1 : 0;
}

size_t write_stream_cb(void* contents, size_t size, size_t nmemb, void* userp) {
    size_t total_size = size * nmemb;
    auto* ctx = static_cast<StreamContext*>(userp);
    if (ctx->full_response.size() < kMaxBufferedStreamBody) {
        size_t room = kMaxBufferedStreamBody - ctx->full_response.size();
        ctx->full_response.append(static_cast<char*>(contents), std::min(total_size, room));
    }
    if (ctx->callback) {
        try {
            std::string chunk(static_cast<char*>(contents), total_size);
            ctx->callback(chunk);
        } catch (...) {
            ctx->error = std::current_exception();
            return 0;
        }
    }
    return total_size;
}

struct CurlSlistGuard {
    curl_slist* list{nullptr};
    ~CurlSlistGuard() { if (list) curl_slist_free_all(list); }
};

void init_curl_common(CURL* curl, const std::string& url, curl_slist* slist,
                      int timeout_sec, char* error_buffer, const std::string& user_agent) {
    curl_easy_reset(curl);
    curl_easy_setopt(curl, CURLOPT_URL, url.c_str());
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, slist);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT, static_cast<long>(timeout_sec));
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 15L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_LIMIT, 1L);
    curl_easy_setopt(curl, CURLOPT_LOW_SPEED_TIME, 30L);
    curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 0L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYPEER, 1L);
    curl_easy_setopt(curl, CURLOPT_SSL_VERIFYHOST, 2L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    curl_easy_setopt(curl, CURLOPT_TCP_KEEPALIVE, 1L);
    curl_easy_setopt(curl, CURLOPT_ACCEPT_ENCODING, "");
    curl_easy_setopt(curl, CURLOPT_USERAGENT, user_agent.c_str());
    curl_easy_setopt(curl, CURLOPT_ERRORBUFFER, error_buffer);
}

std::string request_error(CURLcode res, const HttpResponse& resp, const char* error_buffer) {
    if (*error_buffer) return utils::redact_secrets(error_buffer);
    if (!resp.body.empty() && resp.status_code >= 400) {
        return utils::redact_secrets("HTTP " + std::to_string(resp.status_code) + " - " + resp.body);
    }
    if (res != CURLE_OK) return utils::redact_secrets(curl_easy_strerror(res));
    return "HTTP " + std::to_string(resp.status_code);
}

} // namespace

HttpResponse CurlHttpClient::get(const std::string& url, const std::vector<std::string>& headers, int timeout_sec) {
    HttpResponse resp;
    CURL* curl = static_cast<CURL*>(handle_);
    if (!curl) { resp.error = "Failed to initialize CURL"; return resp; }

    char error_buffer[CURL_ERROR_SIZE] = {0};
    CurlSlistGuard slist_guard;
    for (const auto& h : headers) slist_guard.list = curl_slist_append(slist_guard.list, h.c_str());

    init_curl_common(curl, url, slist_guard.list, timeout_sec, error_buffer, user_agent_);
    curl_easy_setopt(curl, CURLOPT_HTTPGET, 1L);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_string_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &resp.body);

    CURLcode res = curl_easy_perform(curl);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &resp.status_code);
    resp.success = (res == CURLE_OK && resp.status_code >= 200 && resp.status_code < 300);
    if (!resp.success) resp.error = request_error(res, resp, error_buffer);
    return resp;
}

HttpResponse CurlHttpClient::post(const std::string& url, const std::vector<std::string>& headers,
                                  const std::string& body, int timeout_sec) {
    HttpResponse resp;
    CURL* curl = static_cast<CURL*>(handle_);
    if (!curl) { resp.error = "Failed to initialize CURL"; return resp; }

    char error_buffer[CURL_ERROR_SIZE] = {0};
    CurlSlistGuard slist_guard;
    for (const auto& h : headers) slist_guard.list = curl_slist_append(slist_guard.list, h.c_str());

    init_curl_common(curl, url, slist_guard.list, timeout_sec, error_buffer, user_agent_);
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(body.size()));
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_string_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &resp.body);

    CURLcode res = curl_easy_perform(curl);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &resp.status_code);
    resp.success = (res == CURLE_OK && resp.status_code >= 200 && resp.status_code < 300);
    if (!resp.success) resp.error = request_error(res, resp, error_buffer);
    return resp;
}

HttpResponse CurlHttpClient::post_stream(const std::string& url, const std::vector<std::string>& headers,
                                         const std::string& body, StreamChunkCallback on_chunk, int timeout_sec) {
    HttpResponse resp;
    CURL* curl = static_cast<CURL*>(handle_);
    if (!curl) { resp.error = "Failed to initialize CURL"; return resp; }

    char error_buffer[CURL_ERROR_SIZE] = {0};
    CurlSlistGuard slist_guard;
    for (const auto& h : headers) slist_guard.list = curl_slist_append(slist_guard.list, h.c_str());

    init_curl_common(curl, url, slist_guard.list, timeout_sec, error_buffer, user_agent_);
    curl_easy_setopt(curl, CURLOPT_POST, 1L);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, body.c_str());
    curl_easy_setopt(curl, CURLOPT_POSTFIELDSIZE_LARGE, static_cast<curl_off_t>(body.size()));

    StreamContext ctx{std::move(on_chunk), "", nullptr};
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, write_stream_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, &ctx);
    curl_easy_setopt(curl, CURLOPT_NOPROGRESS, 0L);
    curl_easy_setopt(curl, CURLOPT_XFERINFOFUNCTION, stream_progress_cb);
    curl_easy_setopt(curl, CURLOPT_XFERINFODATA, nullptr);

    CURLcode res = curl_easy_perform(curl);
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &resp.status_code);
    resp.body = std::move(ctx.full_response);
    resp.success = (res == CURLE_OK && ctx.error == nullptr && resp.status_code >= 200 && resp.status_code < 300);
    if (!resp.success && res == CURLE_ABORTED_BY_CALLBACK && stream_cancel_requested()) {
        resp.error = "Request cancelled.";
    } else if (!resp.success) {
        resp.error = request_error(res, resp, error_buffer);
    }
    if (ctx.error) std::rethrow_exception(ctx.error);
    return resp;
}

} // namespace ai
