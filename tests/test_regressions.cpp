#include "test_runner.hpp"
#include "ai/crypto.hpp"
#include "ai/json.hpp"
#include "ai/cli.hpp"
#include "ai/config.hpp"
#include "ai/session.hpp"
#include "ai/provider.hpp"
#include "ai/query_runner.hpp"
#include "ai/terminal.hpp"
#include "ai/utils.hpp"
#include <fstream>
#include <cstdio>
#include <sstream>

using namespace ai;

namespace {

class RecordingHttpClient : public IHttpClient {
public:
    HttpResponse response;
    std::vector<std::string> urls;
    std::vector<std::vector<std::string>> headers;
    std::vector<std::string> bodies;

    HttpResponse get(const std::string& url, const std::vector<std::string>& h, int) override {
        urls.push_back(url); headers.push_back(h); return response;
    }
    HttpResponse post(const std::string& url, const std::vector<std::string>& h,
                      const std::string& body, int) override {
        urls.push_back(url); headers.push_back(h); bodies.push_back(body); return response;
    }
    HttpResponse post_stream(const std::string& url, const std::vector<std::string>& h,
                             const std::string& body, StreamChunkCallback, int) override {
        urls.push_back(url); headers.push_back(h); bodies.push_back(body); return response;
    }
    bool saw_header(const std::string& needle) const {
        for (const auto& hset : headers) {
            for (const auto& h : hset) if (h.find(needle) != std::string::npos) return true;
        }
        return false;
    }
};

class SseHttpClient : public IHttpClient {
public:
    HttpResponse response;
    std::string sse;
    HttpResponse get(const std::string&, const std::vector<std::string>&, int) override { return response; }
    HttpResponse post(const std::string&, const std::vector<std::string>&,
                      const std::string&, int) override { return response; }
    HttpResponse post_stream(const std::string&, const std::vector<std::string>&,
                             const std::string&, StreamChunkCallback cb, int) override {
        cb(sse);
        return response;
    }
};

std::string join_headers(const std::vector<std::string>& hs) {
    std::string out;
    for (const auto& h : hs) out += h + "\n";
    return out;
}

} // namespace

AI_TEST(CryptoHmacSha256KnownVector) {
    std::vector<uint8_t> key{'k', 'e', 'y'};
    std::string data = "The quick brown fox jumps over the lazy dog";
    auto mac = crypto::hmac_sha256(key, std::vector<uint8_t>(data.begin(), data.end()));
    std::string hex;
    for (auto b : mac) {
        char buf[3];
        std::snprintf(buf, sizeof(buf), "%02x", b);
        hex += buf;
    }
    ASSERT_STREQ(hex.c_str(), "f7bc83f430538424b13298e6aa6fb143ef4d59a14946175997479dbc2d1a3cd8");
}

AI_TEST(CryptoPbkdf2KnownVector) {
    auto out = crypto::pbkdf2_sha256(std::vector<uint8_t>{'p','a','s','s','w','o','r','d'},
                                     std::vector<uint8_t>{'s','a','l','t'}, 1, 32);
    std::string hex;
    for (auto b : out) {
        char buf[3];
        std::snprintf(buf, sizeof(buf), "%02x", b);
        hex += buf;
    }
    ASSERT_STREQ(hex.c_str(), "120fb6cffcf8b32c43e7225256c4f837a86548c92ccc35480805987cb70be17b");
}

AI_TEST(CryptoTamperDetection) {
    std::string key = "AIzaSyVerySecretKeyValue123456";
    std::string encrypted = crypto::encrypt_key(key);
    ASSERT_TRUE(utils::starts_with(encrypted, "enc:v3:"));
    auto raw = crypto::base64_decode(encrypted.substr(7));
    ASSERT_TRUE(raw.size() > 20);
    raw[raw.size() / 2] ^= 0x01;
    std::string tampered = "enc:v3:" + crypto::base64_encode(raw);
    ASSERT_STREQ(crypto::decrypt_key(tampered).c_str(), "");
}

AI_TEST(CryptoRandomSaltAndNonce) {
    std::string a = crypto::encrypt_key("same-plaintext");
    std::string b = crypto::encrypt_key("same-plaintext");
    ASSERT_TRUE(a != b);
    ASSERT_STREQ(crypto::decrypt_key(a).c_str(), "same-plaintext");
    ASSERT_STREQ(crypto::decrypt_key(b).c_str(), "same-plaintext");
}

AI_TEST(CryptoV1BackwardCompatibility) {
    std::string plaintext = "sk-legacy-1234567890";
    std::vector<uint8_t> nonce{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12};
    auto machine_key = crypto::get_machine_key();

    std::string seed(machine_key.begin(), machine_key.end());
    seed.append(reinterpret_cast<const char*>(nonce.data()), nonce.size());
    uint32_t counter = 0;
    seed.append(reinterpret_cast<const char*>(&counter), sizeof(counter));
    auto block = crypto::sha256_bytes(seed);

    std::vector<uint8_t> payload = nonce;
    for (size_t i = 0; i < plaintext.size(); ++i) {
        payload.push_back(static_cast<uint8_t>(plaintext[i] ^ block[i % block.size()]));
    }
    std::string legacy = "enc:v1:" + crypto::base64_encode(payload);
    ASSERT_STREQ(crypto::decrypt_key(legacy).c_str(), plaintext.c_str());
    std::string upgraded = crypto::upgrade_encryption(legacy);
    ASSERT_TRUE(utils::starts_with(upgraded, "enc:v3:"));
    ASSERT_STREQ(crypto::decrypt_key(upgraded).c_str(), plaintext.c_str());
}

AI_TEST(CryptoBase64RejectsGarbage) {
    ASSERT_TRUE(crypto::base64_decode("not!base64").empty());
    ASSERT_TRUE(crypto::base64_decode("abc").empty());
    ASSERT_TRUE(crypto::base64_decode("====").empty());
}

AI_TEST(JsonRejectsTrailingInput) {
    std::string err;
    Json::parse(R"({"a":1} trailing)", err);
    ASSERT_FALSE(err.empty());
    std::string err2;
    Json::parse("trueX", err2);
    ASSERT_FALSE(err2.empty());
}

AI_TEST(JsonSurrogatePairs) {
    std::string err;
    Json parsed = Json::parse(R"("\uD83D\uDE00")", err);
    ASSERT_TRUE(err.empty());
    ASSERT_EQ(parsed.as_string().size(), 4);
    ASSERT_EQ(static_cast<unsigned char>(parsed.as_string()[0]), 0xF0);
    std::string err2;
    Json reparsed = Json::parse(parsed.dump(), err2);
    ASSERT_TRUE(err2.empty());
    ASSERT_STREQ(reparsed.as_string().c_str(), parsed.as_string().c_str());

    std::string err3;
    Json::parse(R"("\uD83D")", err3);
    ASSERT_FALSE(err3.empty());
}

AI_TEST(JsonStrictNumbersAndEscapes) {
    for (const char* bad : {"+1", "01", "1.2.3", "1e++2", "nan", "[1,]", R"("\q")", R"("\u12ZZ")"}) {
        std::string err;
        Json::parse(bad, err);
        ASSERT_FALSE(err.empty());
    }
    std::string err;
    Json n = Json::parse("0.123456789012345", err);
    ASSERT_TRUE(err.empty());
    ASSERT_NEAR(n.as_number(), 0.123456789012345, 1e-15);
    ASSERT_STREQ(n.dump().c_str(), "0.123456789012345");
}

AI_TEST(JsonRejectsDuplicateKeysAndDeepNesting) {
    std::string err;
    Json::parse(R"({"a":1,"a":2})", err);
    ASSERT_FALSE(err.empty());
    std::string deep = std::string(300, '[') + "0" + std::string(300, ']');
    std::string err2;
    Json::parse(deep, err2);
    ASSERT_FALSE(err2.empty());
}

AI_TEST(CliRejectsUnknownOptionAndBadTemperature) {
    const char* argv_unknown[] = {"ai", "--typo", "hello"};
    CliArgs unknown = CliParser::parse(3, const_cast<char**>(argv_unknown));
    ASSERT_EQ(static_cast<int>(unknown.mode), static_cast<int>(CliMode::Error));
    ASSERT_FALSE(unknown.error_message.empty());

    const char* argv_bad[] = {"ai", "-t", "abc", "hi"};
    CliArgs bad = CliParser::parse(4, const_cast<char**>(argv_bad));
    ASSERT_EQ(static_cast<int>(bad.mode), static_cast<int>(CliMode::Error));

    const char* argv_neg[] = {"ai", "-t", "-1", "hi"};
    CliArgs neg = CliParser::parse(4, const_cast<char**>(argv_neg));
    ASSERT_EQ(static_cast<int>(neg.mode), static_cast<int>(CliMode::Error));
}

AI_TEST(CliEndOfOptionsAndExtraFlags) {
    const char* argv_dash[] = {"ai", "--", "-5", "degrees"};
    CliArgs dash = CliParser::parse(4, const_cast<char**>(argv_dash));
    ASSERT_EQ(static_cast<int>(dash.mode), static_cast<int>(CliMode::Query));
    ASSERT_STREQ(dash.query.c_str(), "-5 degrees");

    const char* argv_file[] = {"ai", "--file", "notes.txt", "--timeout", "45", "summarize"};
    CliArgs file = CliParser::parse(6, const_cast<char**>(argv_file));
    ASSERT_STREQ(file.file_path.c_str(), "notes.txt");
    ASSERT_EQ(file.timeout_sec, 45);
    ASSERT_STREQ(file.query.c_str(), "summarize");

    const char* argv_comp[] = {"ai", "--completion", "bash"};
    CliArgs comp = CliParser::parse(3, const_cast<char**>(argv_comp));
    ASSERT_EQ(static_cast<int>(comp.mode), static_cast<int>(CliMode::Completion));
}

AI_TEST(SessionJsonRoundtrip) {
    ChatSession session("Be terse.");
    session.add_user_message("hello");
    session.add_assistant_message("hi");
    std::string err;
    ChatSession restored = ChatSession::from_json(session.to_json(), err);
    ASSERT_TRUE(err.empty());
    ASSERT_STREQ(restored.get_system_prompt().c_str(), "Be terse.");
    ASSERT_EQ(restored.size(), 2);
    ASSERT_STREQ(restored.get_messages()[0].content.c_str(), "hello");
    ASSERT_STREQ(restored.get_messages()[1].content.c_str(), "hi");
}

AI_TEST(GeminiKeyMovesToHeader) {
    auto p = ProviderFactory::create("google");
    std::string endpoint = p->get_endpoint("gemini-2.5-flash", "AIzaSySecret123", true);
    ASSERT_TRUE(endpoint.find("AIzaSySecret123") == std::string::npos);
    ASSERT_TRUE(endpoint.find("streamGenerateContent") != std::string::npos);
    std::string headers = join_headers(p->get_headers("AIzaSySecret123"));
    ASSERT_TRUE(headers.find("x-goog-api-key: AIzaSySecret123") != std::string::npos);

    RecordingHttpClient mock;
    mock.response.success = true;
    mock.response.status_code = 200;
    mock.response.body = R"({"models":[]})";
    p->list_models(mock, "AIzaSySecret123");
    ASSERT_EQ(mock.urls.size(), 1);
    ASSERT_TRUE(mock.urls[0].find("AIzaSySecret123") == std::string::npos);
    ASSERT_TRUE(mock.saw_header("x-goog-api-key: AIzaSySecret123"));
}

AI_TEST(GeminiConcatenatesTextParts) {
    auto p = ProviderFactory::create("google");
    std::string response = R"({"candidates":[{"content":{"parts":[
        {"text":"Hello "},{"thought":true,"text":"internal"},{"text":"world"}]}}]})";
    ASSERT_STREQ(p->extract_response_text(response).c_str(), "Hello world");
}

AI_TEST(AnthropicConcatenatesTextBlocks) {
    auto p = ProviderFactory::create("anthropic");
    std::string response = R"({"content":[{"type":"text","text":"One "},{"type":"text","text":"Two"}]})";
    ASSERT_STREQ(p->extract_response_text(response).c_str(), "One Two");
}

AI_TEST(AnthropicResetsUsageBetweenStreams) {
    auto p = ProviderFactory::create("anthropic");
    std::string sse1 = "data: {\"type\":\"message_start\",\"message\":{\"usage\":{\"input_tokens\":10}}}\n\n"
                       "data: {\"type\":\"message_delta\",\"usage\":{\"output_tokens\":5}}\n\n";
    std::string sse2 = "data: {\"type\":\"message_delta\",\"usage\":{\"output_tokens\":7}}\n\n";
    std::string buffer1, buffer2;
    UsageInfo first, second;
    p->process_stream_chunk(sse1, buffer1, nullptr, [&](const UsageInfo& u) { first = u; });
    p->reset_stream_state();
    p->process_stream_chunk(sse2, buffer2, nullptr, [&](const UsageInfo& u) { second = u; });
    ASSERT_EQ(first.prompt_tokens, 10);
    ASSERT_EQ(first.completion_tokens, 5);
    ASSERT_EQ(second.prompt_tokens, 0);
    ASSERT_EQ(second.completion_tokens, 7);
}

AI_TEST(OpenAIReasoningModelOmitsTemperature) {
    auto p = ProviderFactory::create("openai");
    ChatSession session;
    session.add_user_message("hi");
    RequestOptions opt;
    opt.model = "o3-mini";
    opt.stream = false;
    std::string err;
    Json body = Json::parse(p->build_request_body(session, opt), err);
    ASSERT_TRUE(err.empty());
    ASSERT_FALSE(body.has("temperature"));
    opt.model = "gpt-4o-mini";
    body = Json::parse(p->build_request_body(session, opt), err);
    ASSERT_TRUE(body.has("temperature"));
}

AI_TEST(QuotaAllUsesDecryptedKeys) {
    std::string path = "/tmp/ai_test_quota_all.json";
    std::remove(path.c_str());
    ConfigManager cm(path);
    cm.set_api_key("google", "AIzaSyQuotaAllTestKey");
    ASSERT_TRUE(cm.save());

    RecordingHttpClient mock;
    mock.response.success = true;
    mock.response.status_code = 200;
    mock.response.body = R"({"models":[{"name":"models/gemini-2.5-flash"}]})";
    QueryRunner::check_provider_quota(cm, mock, "all");

    std::string all_headers = join_headers(mock.headers.size() ? mock.headers[0] : std::vector<std::string>{});
    ASSERT_TRUE(all_headers.find("enc:v") == std::string::npos);
    ASSERT_TRUE(mock.saw_header("x-goog-api-key: AIzaSyQuotaAllTestKey"));
}

AI_TEST(RedactionAndSseLineSplitting) {
    std::string redacted = utils::redact_secrets("https://x/y?key=SUPERSECRET&model=a");
    ASSERT_TRUE(redacted.find("SUPERSECRET") == std::string::npos);
    ASSERT_TRUE(redacted.find("key=***") != std::string::npos);
    std::string header = utils::redact_secrets("x-goog-api-key: AIzaSyShouldNotAppear");
    ASSERT_TRUE(header.find("AIzaSyShouldNotAppear") == std::string::npos);
    ASSERT_TRUE(header.find("x-goog-api-key: ***") != std::string::npos);

    std::string json = R"({"apiKey":"sk-proj-SHOULD_NOT_LEAK","model":"gpt-4o"})";
    std::string json_redacted = utils::redact_secrets(json);
    ASSERT_TRUE(json_redacted.find("sk-proj-SHOULD_NOT_LEAK") == std::string::npos);
    ASSERT_TRUE(json_redacted.find("\"apiKey\":\"***\"") != std::string::npos);
    ASSERT_TRUE(json_redacted.find("\"model\":\"gpt-4o\"") != std::string::npos);

    std::string token_json = R"({"access_token": "tok-12345", "ok": true})";
    std::string token_redacted = utils::redact_secrets(token_json);
    ASSERT_TRUE(token_redacted.find("tok-12345") == std::string::npos);
    ASSERT_TRUE(token_redacted.find("\"access_token\": \"***\"") != std::string::npos);
    ASSERT_TRUE(token_redacted.find("\"ok\": true") != std::string::npos);

    std::string buffer = "data: first\r\ndata: second\r\n";
    std::vector<std::string> lines;
    utils::consume_sse_lines(buffer, [&](const std::string& line) { lines.push_back(line); });
    ASSERT_EQ(lines.size(), 2);
    ASSERT_STREQ(lines[0].c_str(), "data: first");
    ASSERT_STREQ(lines[1].c_str(), "data: second");
    ASSERT_TRUE(buffer.empty());
}

AI_TEST(CliNewFeatureFlags) {
    const char* argv[] = {"ai", "--json", "--dry-run", "--out", "reply.txt",
                          "--image", "a.png", "--image", "b.jpg", "--max-tokens", "800",
                          "--doctor", "ignored"};
    CliArgs args = CliParser::parse(13, const_cast<char**>(argv));
    ASSERT_EQ(static_cast<int>(args.mode), static_cast<int>(CliMode::Doctor));
    ASSERT_TRUE(args.json_output);
    ASSERT_TRUE(args.dry_run);
    ASSERT_STREQ(args.output_path.c_str(), "reply.txt");
    ASSERT_EQ(args.image_paths.size(), 2);
    ASSERT_STREQ(args.image_paths[1].c_str(), "b.jpg");
    ASSERT_EQ(args.max_tokens, 800);

    const char* bad[] = {"ai", "--max-tokens", "0", "hi"};
    CliArgs invalid = CliParser::parse(4, const_cast<char**>(bad));
    ASSERT_EQ(static_cast<int>(invalid.mode), static_cast<int>(CliMode::Error));
}

AI_TEST(KeyCacheReturnsConsistentValues) {
    std::string path = "/tmp/ai_test_key_cache.json";
    std::remove(path.c_str());
    ConfigManager cm(path);
    cm.set_api_key("openai", "sk-cached-key-123");
    ASSERT_TRUE(cm.save());
    auto first = cm.get_api_key("openai");
    auto second = cm.get_api_key("openai");
    ASSERT_TRUE(first.has_value());
    ASSERT_TRUE(second.has_value());
    ASSERT_STREQ(first->c_str(), second->c_str());
    cm.set_api_key("openai", "sk-replaced-key-456");
    ASSERT_STREQ(cm.get_api_key("openai")->c_str(), "sk-replaced-key-456");
}

AI_TEST(ConfigLimitsRoundtrip) {
    std::string path = "/tmp/ai_test_limits.json";
    std::remove(path.c_str());
    ConfigManager cm(path);
    cm.set_max_tokens(1234);
    cm.set_max_history(17);
    ASSERT_TRUE(cm.save());
    ConfigManager cm2(path);
    ASSERT_EQ(cm2.get_max_tokens(), 1234);
    ASSERT_EQ(cm2.get_max_history(), 17);
    cm2.set_max_history(-5);
    ASSERT_EQ(cm2.get_max_history(), 50);
}

AI_TEST(SessionTrimKeepsUserPairs) {
    ChatSession session;
    for (int i = 0; i < 10; ++i) {
        session.add_user_message("u" + std::to_string(i));
        session.add_assistant_message("a" + std::to_string(i));
    }
    session.trim(4);
    ASSERT_EQ(session.size(), 4);
    ASSERT_STREQ(session.get_messages()[0].content.c_str(), "u8");
    ASSERT_STREQ(session.get_messages()[1].content.c_str(), "a8");
}

AI_TEST(ImageAttachmentLoading) {
    std::string path = "/tmp/ai_test_image.png";
    std::ofstream file(path, std::ios::binary);
    file << "\x89PNG\r\n\x1a\n" << "fake-image-bytes";
    file.close();
    Attachment image;
    std::string error;
    ASSERT_TRUE(utils::load_image_attachment(path, image, error));
    ASSERT_STREQ(image.mime_type.c_str(), "image/png");
    ASSERT_FALSE(image.base64_data.empty());
    Attachment bad;
    ASSERT_FALSE(utils::load_image_attachment("/tmp/ai_test_image.txt", bad, error));
    std::remove(path.c_str());
}

AI_TEST(AttachmentsAppearInProviderPayloads) {
    ChatSession session;
    session.add_user_message("What is in this image?", {{"image/png", "QUJD"}});
    RequestOptions opt;
    opt.model = "gemini-flash-lite-latest";

    auto gemini = ProviderFactory::create("google");
    std::string err;
    Json g = Json::parse(gemini->build_request_body(session, opt), err);
    ASSERT_TRUE(err.empty());
    const auto& parts = g.get("contents")[0].get("parts");
    ASSERT_EQ(parts.size(), 2);
    ASSERT_STREQ(parts[1].get("inline_data").get("mime_type").as_string("").c_str(), "image/png");

    auto openai = ProviderFactory::create("openai");
    Json o = Json::parse(openai->build_request_body(session, opt), err);
    ASSERT_TRUE(err.empty());
    const auto& content = o.get("messages")[0].get("content");
    ASSERT_EQ(content.size(), 2);
    ASSERT_TRUE(content[1].get("image_url").get("url").as_string("").find("data:image/png;base64,") == 0);

    auto anthropic = ProviderFactory::create("anthropic");
    Json a = Json::parse(anthropic->build_request_body(session, opt), err);
    ASSERT_TRUE(err.empty());
    const auto& blocks = a.get("messages")[0].get("content");
    ASSERT_EQ(blocks.size(), 2);
    ASSERT_STREQ(blocks[1].get("source").get("media_type").as_string("").c_str(), "image/png");
}

AI_TEST(HttpErrorHints) {
    ASSERT_TRUE(utils::http_error_hint(401).find("API key") != std::string::npos);
    ASSERT_TRUE(utils::http_error_hint(429).find("Rate limit") != std::string::npos);
    ASSERT_TRUE(utils::http_error_hint(404).find("Model") != std::string::npos);
    ASSERT_TRUE(utils::http_error_hint(200).empty());
}

AI_TEST(StreamingOutputAppearsOnce) {
    std::string path = "/tmp/ai_test_stream_once.json";
    std::remove(path.c_str());
    ConfigManager cm(path);
    cm.set_api_key("google", "AIzaSyStreamOnceKey");
    ASSERT_TRUE(cm.save());

    SseHttpClient mock;
    mock.response.success = true;
    mock.response.status_code = 200;
    mock.sse = "data: {\"candidates\":[{\"content\":{\"parts\":[{\"text\":\"UNIQUE_TOKEN_X\"}]}}]}\n\n";

    CliArgs args;
    args.provider = "google";
    args.query = "hi";

    std::ostringstream captured;
    std::streambuf* old = std::cout.rdbuf(captured.rdbuf());
    bool ok = QueryRunner::run_single_query(cm, mock, args);
    std::cout.rdbuf(old);

    ASSERT_TRUE(ok);
    std::string out = captured.str();
    size_t first = out.find("UNIQUE_TOKEN_X");
    ASSERT_TRUE(first != std::string::npos);
    ASSERT_TRUE(out.find("UNIQUE_TOKEN_X", first + 1) == std::string::npos);
}

AI_TEST(ConciseFlagParsing) {
    const char* argv[] = {"ai", "--concise", "explain gravity"};
    CliArgs args = CliParser::parse(3, const_cast<char**>(argv));
    ASSERT_TRUE(args.concise);
    ASSERT_EQ(static_cast<int>(args.mode), static_cast<int>(CliMode::Query));
    ASSERT_FALSE(CliParser::concise_system_prompt().empty());
}

AI_TEST(DoctorChecksLocalConfig) {
    std::string path = "/tmp/ai_test_doctor.json";
    std::remove(path.c_str());
    ConfigManager cm(path);
    cm.set_api_key("google", "AIzaSyDoctorKey");
    ASSERT_TRUE(cm.save());
    ASSERT_TRUE(QueryRunner::doctor(cm));
    std::remove(path.c_str());
}

AI_TEST(ProviderListMarksProvidersWithKeys) {
    term::set_color_enabled(false);
    std::string path = "/tmp/ai_test_provider_list.json";
    std::remove(path.c_str());
    ConfigManager cm(path);
    cm.set_api_key("google", "AIzaSyListMarkerKey");
    ASSERT_TRUE(cm.save());

    std::ostringstream captured;
    std::streambuf* old = std::cout.rdbuf(captured.rdbuf());
    QueryRunner::list_supported_providers(cm);
    std::cout.rdbuf(old);

    std::string out = captured.str();
    size_t google = out.find("google");
    ASSERT_TRUE(google != std::string::npos);
    ASSERT_TRUE(out.find("✓", google) < out.find("\n", google));
    size_t openrouter = out.find("- openrouter");
    ASSERT_TRUE(openrouter != std::string::npos);
    ASSERT_TRUE(out.find("✓", openrouter) > out.find("\n", openrouter));
    std::remove(path.c_str());
}

AI_TEST(EnsureWorkingKeyAcceptsVerifiedStoredKey) {
    std::string path = "/tmp/ai_test_working_stored.json";
    std::remove(path.c_str());
    ConfigManager cm(path);
    cm.set_api_key("google", "AIzaSyStoredWorkingKey");
    ASSERT_TRUE(cm.save());

    RecordingHttpClient mock;
    mock.response.success = true;
    mock.response.status_code = 200;
    std::istringstream input("SHOULD_NOT_BE_READ\n");
    ASSERT_TRUE(QueryRunner::ensure_working_key(cm, mock, "gemini", input));
    ASSERT_STREQ(cm.get_api_key("google")->c_str(), "AIzaSyStoredWorkingKey");
    std::remove(path.c_str());
}

AI_TEST(EnsureWorkingKeyPromptsAndSavesVerifiedKey) {
    std::string path = "/tmp/ai_test_working_prompt.json";
    std::remove(path.c_str());
    ConfigManager cm(path);

    RecordingHttpClient mock;
    mock.response.success = true;
    mock.response.status_code = 200;
    std::istringstream input("AIzaSyPromptedWorkingKey\n");
    ASSERT_TRUE(QueryRunner::ensure_working_key(cm, mock, "google", input));
    ASSERT_STREQ(cm.get_api_key("google")->c_str(), "AIzaSyPromptedWorkingKey");

    ConfigManager reloaded(path);
    ASSERT_TRUE(reloaded.get_api_key("google"));
    ASSERT_STREQ(reloaded.get_api_key("google")->c_str(), "AIzaSyPromptedWorkingKey");
    std::remove(path.c_str());
}

AI_TEST(EnsureWorkingKeyKeepsProviderWhenNoKeyGiven) {
    std::string path = "/tmp/ai_test_working_blank.json";
    std::remove(path.c_str());
    ConfigManager cm(path);
    cm.set_default_provider("google");
    ASSERT_TRUE(cm.save());

    RecordingHttpClient mock;
    mock.response.success = true;
    mock.response.status_code = 200;
    std::istringstream input("\n");
    std::ostringstream captured;
    std::streambuf* old = std::cout.rdbuf(captured.rdbuf());
    bool ok = QueryRunner::ensure_working_key(cm, mock, "openai", input);
    std::cout.rdbuf(old);

    ASSERT_FALSE(ok);
    ASSERT_FALSE(cm.get_api_key("openai"));
    ASSERT_STREQ(cm.get_default_provider().c_str(), "google");
    std::remove(path.c_str());
}

AI_TEST(EnsureWorkingKeyRejectsUnverifiableKey) {
    std::string path = "/tmp/ai_test_working_bad.json";
    std::remove(path.c_str());
    ConfigManager cm(path);

    RecordingHttpClient mock;
    mock.response.success = false;
    mock.response.status_code = 401;
    std::istringstream input("bad-key\n");
    std::ostringstream captured;
    std::streambuf* old = std::cout.rdbuf(captured.rdbuf());
    bool ok = QueryRunner::ensure_working_key(cm, mock, "google", input);
    std::cout.rdbuf(old);

    ASSERT_FALSE(ok);
    ASSERT_FALSE(cm.get_api_key("google"));
    std::remove(path.c_str());
}

AI_TEST(EnsureWorkingKeyAllowsOllamaWithoutKey) {
    std::string path = "/tmp/ai_test_working_ollama.json";
    std::remove(path.c_str());
    ConfigManager cm(path);

    RecordingHttpClient mock;
    mock.response.success = false;
    mock.response.status_code = 401;
    std::istringstream input("SHOULD_NOT_BE_READ\n");
    ASSERT_TRUE(QueryRunner::ensure_working_key(cm, mock, "ollama", input));
    ASSERT_FALSE(cm.get_api_key("ollama"));
    std::remove(path.c_str());
}

AI_TEST(SetProviderKeepsDefaultWhenKeyNotProvided) {
    term::set_color_enabled(false);
    std::string path = "/tmp/ai_test_set_provider.json";
    std::remove(path.c_str());
    ConfigManager cm(path);
    cm.set_default_provider("google");
    ASSERT_TRUE(cm.save());

    RecordingHttpClient mock;
    mock.response.success = false;
    mock.response.status_code = 401;
    CliArgs args;
    args.mode = CliMode::SetConfig;
    args.config_subcommand = "provider";
    args.config_args = {"openai"};

    std::istringstream input("\n");
    std::streambuf* old_in = std::cin.rdbuf(input.rdbuf());
    std::ostringstream captured;
    std::streambuf* old_out = std::cout.rdbuf(captured.rdbuf());
    QueryRunner::handle_config_command(cm, args, mock);
    std::cout.rdbuf(old_out);
    std::cin.rdbuf(old_in);

    ASSERT_STREQ(cm.get_default_provider().c_str(), "google");
    ConfigManager reloaded(path);
    ASSERT_STREQ(reloaded.get_default_provider().c_str(), "google");
    std::remove(path.c_str());
}

AI_TEST(QueryWithoutModelFailsClearly) {
    std::string path = "/tmp/ai_test_no_model_query.json";
    std::remove(path.c_str());
    ConfigManager cm(path);
    cm.set_custom_provider("nomodel", "https://api.nomodel.test/v1", "");
    ASSERT_TRUE(cm.save());

    RecordingHttpClient mock;
    mock.response.success = true;
    mock.response.status_code = 200;
    mock.response.body = R"({"choices":[{"message":{"content":"ok"}}]})";

    CliArgs args;
    args.provider = "nomodel";
    args.query = "hi";
    args.stream = false;
    bool ok = QueryRunner::run_single_query(cm, mock, args);
    ASSERT_FALSE(ok);
    ASSERT_TRUE(mock.bodies.empty());
}

AI_TEST(CustomModelLimitsAppliedToQuery) {
    std::string path = "/tmp/ai_test_model_limits_runtime.json";
    std::remove(path.c_str());
    const std::string content = R"({
        "provider": {
            "koda": {
                "options": { "baseURL": "https://api.kado.so/v1" },
                "models": {
                    "koda_deepseek": {
                        "limit": { "context": 131072, "input": 64000, "output": 2048 },
                        "options": { "safety_identifier": "abc123" }
                    }
                }
            }
        }
    })";
    ASSERT_TRUE(utils::write_file(path, content));
    ConfigManager cm(path);

    RecordingHttpClient mock;
    mock.response.success = true;
    mock.response.status_code = 200;
    mock.response.body = R"({"choices":[{"message":{"content":"ok"}}]})";

    CliArgs args;
    args.provider = "koda";
    args.model = "koda_deepseek";
    args.query = "hi";
    args.stream = false;
    std::ostringstream captured;
    std::streambuf* old = std::cout.rdbuf(captured.rdbuf());
    bool ok = QueryRunner::run_single_query(cm, mock, args);
    args.query = std::string(300000, 'x');
    bool oversized = QueryRunner::run_single_query(cm, mock, args);
    std::cout.rdbuf(old);

    ASSERT_TRUE(ok);
    ASSERT_FALSE(oversized);
    ASSERT_EQ(mock.bodies.size(), 1);
    std::string error;
    Json body = Json::parse(mock.bodies[0], error);
    ASSERT_TRUE(error.empty());
    ASSERT_EQ(body.get("max_tokens").as_int(), 2048);
}

AI_TEST(ReadFileReportsTruncation) {
    std::string path = "/tmp/ai_test_truncation.txt";
    ASSERT_TRUE(utils::write_file(path, std::string(100, 'x')));

    std::string content;
    bool truncated = false;
    ASSERT_TRUE(utils::read_file(path, content, 10, &truncated));
    ASSERT_TRUE(truncated);
    ASSERT_EQ(content.size(), 10);

    ASSERT_TRUE(utils::read_file(path, content, 100, &truncated));
    ASSERT_FALSE(truncated);
    ASSERT_EQ(content.size(), 100);
    std::remove(path.c_str());
}

AI_TEST(OversizedImageIsRejected) {
    std::string path = "/tmp/ai_test_oversized.png";
    std::string oversized(8 * 1024 * 1024 + 1, 'x');
    ASSERT_TRUE(utils::write_file(path, oversized));

    Attachment image;
    std::string error;
    ASSERT_FALSE(utils::load_image_attachment(path, image, error));
    ASSERT_TRUE(error.find("too large") != std::string::npos);
    std::remove(path.c_str());
}

AI_TEST(RedactionIsCaseInsensitiveAndKeyBoundaryAware) {
    std::string headers = utils::redact_secrets(
        "X-Api-Key: SECRET_ONE\nAuthorization: Bearer SECRET_TWO\nx-goog-api-key: SECRET_THREE");
    ASSERT_TRUE(headers.find("SECRET_ONE") == std::string::npos);
    ASSERT_TRUE(headers.find("SECRET_TWO") == std::string::npos);
    ASSERT_TRUE(headers.find("SECRET_THREE") == std::string::npos);
    ASSERT_TRUE(headers.find("X-Api-Key: ***") != std::string::npos);
    ASSERT_TRUE(headers.find("Authorization: ***") != std::string::npos);

    std::string sort_key = utils::redact_secrets("https://example.com/?sortkey=visible");
    ASSERT_TRUE(sort_key.find("sortkey=visible") != std::string::npos);
    std::string monkey = utils::redact_secrets("https://example.com/?monkey=visible");
    ASSERT_TRUE(monkey.find("monkey=visible") != std::string::npos);
    std::string real_key = utils::redact_secrets("https://example.com/?key=hidden");
    ASSERT_TRUE(real_key.find("key=***") != std::string::npos);
    ASSERT_TRUE(real_key.find("hidden") == std::string::npos);
}

AI_TEST(GeminiSendsMaxOutputTokens) {
    auto p = ProviderFactory::create("google");
    ChatSession session;
    session.add_user_message("hi");
    RequestOptions opt;
    opt.max_tokens = 1234;
    opt.max_tokens_explicit = true;

    std::string err;
    Json body = Json::parse(p->build_request_body(session, opt), err);
    ASSERT_TRUE(err.empty());
    ASSERT_EQ(body.get("generationConfig").get("maxOutputTokens").as_int(), 1234);
}

AI_TEST(AnthropicClampsTemperature) {
    auto p = ProviderFactory::create("anthropic");
    ChatSession session;
    session.add_user_message("hi");
    RequestOptions opt;
    opt.temperature = 1.8;

    std::string err;
    Json body = Json::parse(p->build_request_body(session, opt), err);
    ASSERT_TRUE(err.empty());
    ASSERT_NEAR(body.get("temperature").as_number(), 1.0, 1e-9);
}

AI_TEST(SessionAllowsAttachmentOnlyMessages) {
    std::string json = R"({"version":1,"system_prompt":"","messages":[
        {"role":"user","content":"","attachments":[{"mime_type":"image/png","base64_data":"QUJD"}]}
    ]})";
    std::string error;
    ChatSession restored = ChatSession::from_json(json, error);
    ASSERT_TRUE(error.empty());
    ASSERT_EQ(restored.size(), 1);
    ASSERT_EQ(restored.get_messages()[0].attachments.size(), 1);

    std::string empty_error;
    ChatSession empty = ChatSession::from_json(
        R"({"messages":[{"role":"user","content":""}]})", empty_error);
    ASSERT_FALSE(empty_error.empty());
    ASSERT_TRUE(empty.empty());
}

AI_TEST(ConfigReportsUndecryptableStoredKey) {
    std::string path = "/tmp/ai_test_bad_ciphertext.json";
    std::remove(path.c_str());
    ASSERT_TRUE(utils::write_file(path, R"({"api_keys":{"openrouter":"enc:v3:AAAA"}})"));

    ConfigManager cm(path);
    ASSERT_FALSE(cm.get_api_key("openrouter").has_value());
    ASSERT_TRUE(cm.had_decrypt_failure("openrouter"));

    ASSERT_TRUE(cm.save());
    std::string saved;
    ASSERT_TRUE(utils::read_file(path, saved));
    ASSERT_TRUE(saved.find("enc:v3:AAAA") != std::string::npos);

    ConfigManager reloaded(path);
    ASSERT_FALSE(reloaded.get_api_key("openrouter").has_value());
    ASSERT_TRUE(reloaded.had_decrypt_failure("openrouter"));
    std::remove(path.c_str());
}

AI_TEST(ConfigCommandFailureReturnsFalse) {
    std::string path = "/tmp/ai_test_config_cmd_exit.json";
    std::remove(path.c_str());
    ConfigManager cm(path);
    RecordingHttpClient mock;

    CliArgs bad;
    bad.mode = CliMode::SetConfig;
    bad.config_subcommand = "not-a-real-field";
    std::ostringstream captured;
    std::streambuf* old = std::cout.rdbuf(captured.rdbuf());
    bool ok = QueryRunner::handle_config_command(cm, bad, mock);
    std::cout.rdbuf(old);
    ASSERT_FALSE(ok);

    CliArgs list;
    list.mode = CliMode::ListConfig;
    old = std::cout.rdbuf(captured.rdbuf());
    ok = QueryRunner::handle_config_command(cm, list, mock);
    std::cout.rdbuf(old);
    ASSERT_TRUE(ok);
    std::remove(path.c_str());
}

AI_TEST(SessionNameAppendsInOneShotMode) {
    term::set_color_enabled(false);
    std::string path = "/tmp/ai_test_oneshot_session_cfg.json";
    std::string session_name = "ai_test_oneshot_session";
    std::remove(path.c_str());
    std::remove(utils::get_session_path(session_name).c_str());

    ConfigManager cm(path);
    cm.set_api_key("openai", "sk-one-shot-session-key");
    ASSERT_TRUE(cm.save());

    RecordingHttpClient mock;
    mock.response.success = true;
    mock.response.status_code = 200;
    mock.response.body = R"({"choices":[{"message":{"content":"answer"}}]})";

    CliArgs args;
    args.provider = "openai";
    args.query = "first";
    args.stream = false;
    args.session_name = session_name;

    std::ostringstream captured;
    std::streambuf* old = std::cout.rdbuf(captured.rdbuf());
    bool ok = QueryRunner::run_single_query(cm, mock, args);
    args.query = "second";
    bool second_ok = QueryRunner::run_single_query(cm, mock, args);
    std::cout.rdbuf(old);
    ASSERT_TRUE(ok);
    ASSERT_TRUE(second_ok);

    std::string saved;
    bool truncated = false;
    ASSERT_TRUE(utils::read_file(utils::get_session_path(session_name), saved,
                                 kMaxSessionFileBytes, &truncated));
    ASSERT_FALSE(truncated);
    std::string error;
    ChatSession restored = ChatSession::from_json(saved, error);
    ASSERT_TRUE(error.empty());
    ASSERT_EQ(restored.size(), 4);
    ASSERT_STREQ(restored.get_messages()[0].content.c_str(), "first");
    ASSERT_STREQ(restored.get_messages()[1].content.c_str(), "answer");
    ASSERT_STREQ(restored.get_messages()[2].content.c_str(), "second");
    ASSERT_STREQ(restored.get_messages()[3].content.c_str(), "answer");

    std::remove(utils::get_session_path(session_name).c_str());
    std::remove(path.c_str());
}

AI_TEST(StreamCancelFlagRoundtrip) {
    clear_stream_cancel();
    ASSERT_FALSE(stream_cancel_requested());
    request_stream_cancel();
    ASSERT_TRUE(stream_cancel_requested());
    clear_stream_cancel();
    ASSERT_FALSE(stream_cancel_requested());
}
