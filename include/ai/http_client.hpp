#pragma once

#include <string>
#include <vector>
#include <functional>
#include "ai/types.hpp"
#include "ai/version.hpp"

namespace ai {

void request_stream_cancel();
void clear_stream_cancel();
bool stream_cancel_requested();

using StreamChunkCallback = std::function<void(const std::string& raw_chunk)>;

class IHttpClient {
public:
    virtual ~IHttpClient() = default;
    virtual HttpResponse get(const std::string& url,
                             const std::vector<std::string>& headers,
                             int timeout_sec = 30) = 0;

    virtual HttpResponse post(const std::string& url,
                              const std::vector<std::string>& headers,
                              const std::string& body,
                              int timeout_sec = 60) = 0;

    virtual HttpResponse post_stream(const std::string& url,
                                     const std::vector<std::string>& headers,
                                     const std::string& body,
                                     StreamChunkCallback on_chunk,
                                     int timeout_sec = 0) = 0;
};

class CurlHttpClient : public IHttpClient {
public:
    explicit CurlHttpClient(std::string user_agent = default_user_agent());
    ~CurlHttpClient() override;
    CurlHttpClient(const CurlHttpClient&) = delete;
    CurlHttpClient& operator=(const CurlHttpClient&) = delete;

    HttpResponse get(const std::string& url,
                     const std::vector<std::string>& headers,
                     int timeout_sec = 30) override;

    HttpResponse post(const std::string& url,
                      const std::vector<std::string>& headers,
                      const std::string& body,
                      int timeout_sec = 60) override;

    HttpResponse post_stream(const std::string& url,
                             const std::vector<std::string>& headers,
                             const std::string& body,
                             StreamChunkCallback on_chunk,
                             int timeout_sec = 0) override;

private:
    void* handle_{nullptr};
    std::string user_agent_;
};

} // namespace ai
