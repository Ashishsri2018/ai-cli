#include "test_runner.hpp"
#include "ai/config.hpp"
#include "ai/query_runner.hpp"
#include "ai/utils.hpp"
#include "ai/version.hpp"
#include <sstream>

using namespace ai;

namespace {

class NullHttpClient : public IHttpClient {
public:
    HttpResponse get(const std::string&, const std::vector<std::string>&, int) override {
        return {};
    }
    HttpResponse post(const std::string&, const std::vector<std::string>&, const std::string&, int) override {
        return {};
    }
    HttpResponse post_stream(const std::string&, const std::vector<std::string>&, const std::string&,
                             StreamChunkCallback, int) override {
        return {};
    }
};

} // namespace

AI_TEST(ConfigKeyManagement) {
    std::string temp_cfg = "/tmp/ai_test_config.json";
    std::remove(temp_cfg.c_str());
    ConfigManager cm(temp_cfg);

    cm.set_api_key("openai", "sk-test-key-12345");
    cm.set_api_key("google", "AIzaSyTestKey");
    cm.set_default_provider("openai");
    cm.set_default_model("openai", "gpt-4o");
    ASSERT_TRUE(cm.save());

    ConfigManager cm2(temp_cfg);
    ASSERT_STREQ(cm2.get_default_provider().c_str(), "openai");
    ASSERT_STREQ(cm2.get_default_model("openai").c_str(), "gpt-4o");

    auto key1 = cm2.get_api_key("openai");
    ASSERT_TRUE(key1.has_value());
    ASSERT_STREQ(key1->c_str(), "sk-test-key-12345");

    auto key2 = cm2.get_api_key("google");
    ASSERT_TRUE(key2.has_value());
    ASSERT_STREQ(key2->c_str(), "AIzaSyTestKey");

    ASSERT_TRUE(cm2.delete_api_key("openai"));
    ASSERT_TRUE(cm2.save());

    ConfigManager cm3(temp_cfg);
    // Since environment variable might not be set in test, verify config key deletion
    ASSERT_TRUE(cm3.get_config().api_keys.find("openai") == cm3.get_config().api_keys.end());
}

AI_TEST(ConfigSystemPromptAndTemperature) {
    std::string temp_cfg = "/tmp/ai_test_sys_temp.json";
    std::remove(temp_cfg.c_str());
    ConfigManager cm(temp_cfg);

    ASSERT_STREQ(cm.get_system_prompt().c_str(), "");
    ASSERT_NEAR(cm.get_temperature(), 0.7, 0.001);

    cm.set_system_prompt("Omit conversational filler.");
    cm.set_temperature(0.35);
    ASSERT_TRUE(cm.save());

    ConfigManager cm2(temp_cfg);
    ASSERT_STREQ(cm2.get_system_prompt().c_str(), "Omit conversational filler.");
    ASSERT_NEAR(cm2.get_temperature(), 0.35, 0.001);
}

AI_TEST(ConfigUserAgent) {
    std::string temp_cfg = "/tmp/ai_test_user_agent.json";
    std::remove(temp_cfg.c_str());
    ConfigManager cm(temp_cfg);

    ASSERT_TRUE(cm.get_config().user_agent.empty());
    ASSERT_STREQ(cm.get_user_agent().c_str(), default_user_agent().c_str());

    cm.set_user_agent("MyAgent/2.0");
    ASSERT_STREQ(cm.get_user_agent().c_str(), "MyAgent/2.0");
    ASSERT_TRUE(cm.save());

    ConfigManager cm2(temp_cfg);
    ASSERT_STREQ(cm2.get_config().user_agent.c_str(), "MyAgent/2.0");
    ASSERT_STREQ(cm2.get_user_agent().c_str(), "MyAgent/2.0");

    cm2.set_user_agent("");
    ASSERT_TRUE(cm2.save());
    ConfigManager cm3(temp_cfg);
    ASSERT_TRUE(cm3.get_config().user_agent.empty());
    ASSERT_STREQ(cm3.get_user_agent().c_str(), default_user_agent().c_str());
}

AI_TEST(ConfigCustomProviders) {
    std::string temp_cfg = "/tmp/ai_test_custom_provider_config.json";
    std::remove(temp_cfg.c_str());
    const std::string content = R"({
        "provider": {
            "koda": {
                "npm": "@ai-sdk/openai-compatible",
                "options": {
                    "baseURL": "https://api.kado.so/v1",
                    "apiKey": "{env:AI_TEST_KODA_KEY}"
                },
                "models": {
                    "koda_deepseek": {
                        "limit": {
                            "context": 131072,
                            "input": 64000,
                            "output": 32768
                        },
                        "options": {
                            "safety_identifier": "59182edd2d722579c7ba21f0b3ae22ca0d47128e722b3b1a28ff7e180581dbb9"
                        }
                    }
                }
            }
        }
    })";
    ASSERT_TRUE(utils::write_file(temp_cfg, content));

    ConfigManager cm(temp_cfg);
    ASSERT_TRUE(cm.load_ok());
    ASSERT_TRUE(cm.is_custom_provider("koda"));
    ASSERT_TRUE(cm.is_custom_provider("KODA"));
    ASSERT_FALSE(cm.is_custom_provider("missing"));

    auto base_url = cm.get_custom_provider_base_url("koda");
    ASSERT_TRUE(base_url.has_value());
    ASSERT_STREQ(base_url->c_str(), "https://api.kado.so/v1");
    ASSERT_STREQ(cm.get_custom_provider_default_model("koda").c_str(), "koda_deepseek");
    ASSERT_STREQ(cm.get_default_model("koda").c_str(), "koda_deepseek");

    auto options = cm.get_custom_provider_model_options("koda");
    ASSERT_EQ(options.size(), 1);
    ASSERT_STREQ(options["koda_deepseek"].get("safety_identifier").as_string().c_str(),
                 "59182edd2d722579c7ba21f0b3ae22ca0d47128e722b3b1a28ff7e180581dbb9");

    ModelLimits limits = cm.get_custom_provider_model_limits("koda", "koda_deepseek");
    ASSERT_EQ(limits.context, 131072);
    ASSERT_EQ(limits.input, 64000);
    ASSERT_EQ(limits.output, 32768);
    auto all_limits = cm.get_custom_provider_model_limits("koda");
    ASSERT_EQ(all_limits.size(), 1);
    ASSERT_EQ(all_limits["koda_deepseek"].output, 32768);

    ASSERT_TRUE(cm.save());
    ConfigManager cm2(temp_cfg);
    ASSERT_TRUE(cm2.is_custom_provider("koda"));
    ASSERT_TRUE(cm2.get_config().custom_providers.has("koda"));
}

AI_TEST(ConfigSetAndDeleteCustomProvider) {
    std::string temp_cfg = "/tmp/ai_test_custom_provider_set.json";
    std::remove(temp_cfg.c_str());
    ConfigManager cm(temp_cfg);

    ModelLimits limits;
    limits.context = 128000;
    limits.output = 8192;
    cm.set_custom_provider("My-Endpoint", "https://api.example.com/v1", "model-1", limits);
    cm.set_api_key("my-endpoint", "sk-test-custom");
    ASSERT_TRUE(cm.save());

    ConfigManager loaded(temp_cfg);
    ASSERT_TRUE(loaded.is_custom_provider("my-endpoint"));
    auto base_url = loaded.get_custom_provider_base_url("my-endpoint");
    ASSERT_TRUE(base_url.has_value());
    ASSERT_STREQ(base_url->c_str(), "https://api.example.com/v1");
    ASSERT_STREQ(loaded.get_custom_provider_default_model("my-endpoint").c_str(), "model-1");
    ModelLimits loaded_limits = loaded.get_custom_provider_model_limits("my-endpoint", "model-1");
    ASSERT_EQ(loaded_limits.context, 128000);
    ASSERT_EQ(loaded_limits.output, 8192);
    auto key = loaded.get_api_key("my-endpoint");
    ASSERT_TRUE(key.has_value());
    ASSERT_STREQ(key->c_str(), "sk-test-custom");

    ASSERT_TRUE(loaded.delete_custom_provider("MY-ENDPOINT"));
    ASSERT_FALSE(loaded.is_custom_provider("my-endpoint"));
    ASSERT_TRUE(loaded.get_config().api_keys.find("my-endpoint") == loaded.get_config().api_keys.end());
    ASSERT_TRUE(loaded.save());
    ConfigManager reloaded(temp_cfg);
    ASSERT_FALSE(reloaded.is_custom_provider("my-endpoint"));
    ASSERT_TRUE(reloaded.get_config().api_keys.find("my-endpoint") == reloaded.get_config().api_keys.end());
}

AI_TEST(CustomProviderWizard) {
    std::string temp_cfg = "/tmp/ai_test_custom_provider_wizard.json";
    std::remove(temp_cfg.c_str());
    ConfigManager cm(temp_cfg);
    NullHttpClient http;

    std::istringstream input(
        "acme\n"
        "https://api.acme.test/v1\n"
        "sk-acme-secret\n"
        "acme-chat\n"
        "131072\n"
        "32768\n"
        "y\n");
    auto added = QueryRunner::add_custom_provider_interactive(cm, http, input);
    ASSERT_TRUE(added.has_value());
    ASSERT_STREQ(added->c_str(), "acme");
    ASSERT_STREQ(cm.get_default_provider().c_str(), "acme");
    auto key = cm.get_api_key("acme");
    ASSERT_TRUE(key.has_value());
    ASSERT_STREQ(key->c_str(), "sk-acme-secret");

    ConfigManager loaded(temp_cfg);
    ASSERT_TRUE(loaded.is_custom_provider("acme"));
    auto base_url = loaded.get_custom_provider_base_url("acme");
    ASSERT_TRUE(base_url.has_value());
    ASSERT_STREQ(base_url->c_str(), "https://api.acme.test/v1");
    ASSERT_STREQ(loaded.get_custom_provider_default_model("acme").c_str(), "acme-chat");
    ModelLimits limits = loaded.get_custom_provider_model_limits("acme", "acme-chat");
    ASSERT_EQ(limits.context, 131072);
    ASSERT_EQ(limits.output, 32768);
    ASSERT_STREQ(loaded.get_default_provider().c_str(), "acme");
}

AI_TEST(CustomProviderWizardValidationAndKeyless) {
    std::string temp_cfg = "/tmp/ai_test_custom_provider_wizard_validation.json";
    std::remove(temp_cfg.c_str());
    ConfigManager cm(temp_cfg);
    NullHttpClient http;

    std::istringstream input(
        "openai\n"
        "acme2\n"
        "ftp://bad.example.com\n"
        "https://api.acme2.test/v1\n"
        "\n"
        "acme2-model\n"
        "\n"
        "\n"
        "n\n");
    auto added = QueryRunner::add_custom_provider_interactive(cm, http, input);
    ASSERT_TRUE(added.has_value());
    ASSERT_STREQ(added->c_str(), "acme2");
    ASSERT_STREQ(cm.get_default_provider().c_str(), "google");
    ASSERT_TRUE(cm.get_config().api_keys.find("acme2") == cm.get_config().api_keys.end());

    ConfigManager loaded(temp_cfg);
    ASSERT_TRUE(loaded.is_custom_provider("acme2"));
    ModelLimits limits = loaded.get_custom_provider_model_limits("acme2", "acme2-model");
    ASSERT_EQ(limits.context, 0);
    ASSERT_EQ(limits.output, 0);
}

AI_TEST(CustomProviderWizardOptionalModel) {
    std::string temp_cfg = "/tmp/ai_test_custom_provider_wizard_optional_model.json";
    std::remove(temp_cfg.c_str());
    ConfigManager cm(temp_cfg);
    NullHttpClient http;

    std::istringstream input(
        "acme3\n"
        "https://api.acme3.test/v1\n"
        "\n"
        "\n"
        "n\n");
    auto added = QueryRunner::add_custom_provider_interactive(cm, http, input);
    ASSERT_TRUE(added.has_value());
    ASSERT_STREQ(added->c_str(), "acme3");

    ConfigManager loaded(temp_cfg);
    ASSERT_TRUE(loaded.is_custom_provider("acme3"));
    ASSERT_STREQ(loaded.get_custom_provider_default_model("acme3").c_str(), "default");
    ASSERT_STREQ(loaded.get_default_model("acme3").c_str(), "default");

    std::string saved;
    ASSERT_TRUE(utils::read_file(temp_cfg, saved));
    std::string err;
    Json root = Json::parse(saved, err);
    ASSERT_TRUE(err.empty());
    const Json& entry = root.get("providers").get("acme3");
    ASSERT_STREQ(entry.get("base_url").as_string().c_str(), "https://api.acme3.test/v1");
    ASSERT_FALSE(entry.has("model"));
    ASSERT_FALSE(entry.has("models"));
}

AI_TEST(CustomProviderWizardOverwriteKeepsKey) {
    std::string temp_cfg = "/tmp/ai_test_custom_provider_wizard_overwrite.json";
    std::remove(temp_cfg.c_str());
    ConfigManager cm(temp_cfg);
    NullHttpClient http;

    cm.set_custom_provider("acme", "https://old.example.com/v1", "old-model");
    cm.set_api_key("acme", "sk-existing");
    ASSERT_TRUE(cm.save());

    std::istringstream input(
        "acme\n"
        "y\n"
        "https://new.example.com/v1\n"
        "\n"
        "new-model\n"
        "\n"
        "\n"
        "n\n");
    auto added = QueryRunner::add_custom_provider_interactive(cm, http, input);
    ASSERT_TRUE(added.has_value());
    ASSERT_STREQ(added->c_str(), "acme");

    ConfigManager loaded(temp_cfg);
    auto base_url = loaded.get_custom_provider_base_url("acme");
    ASSERT_TRUE(base_url.has_value());
    ASSERT_STREQ(base_url->c_str(), "https://new.example.com/v1");
    ASSERT_STREQ(loaded.get_custom_provider_default_model("acme").c_str(), "new-model");
    auto key = loaded.get_api_key("acme");
    ASSERT_TRUE(key.has_value());
    ASSERT_STREQ(key->c_str(), "sk-existing");
}

AI_TEST(CustomProviderWizardCancel) {
    std::string temp_cfg = "/tmp/ai_test_custom_provider_wizard_cancel.json";
    std::remove(temp_cfg.c_str());
    ConfigManager cm(temp_cfg);
    NullHttpClient http;

    std::istringstream input("");
    auto added = QueryRunner::add_custom_provider_interactive(cm, http, input);
    ASSERT_FALSE(added.has_value());
    ASSERT_TRUE(cm.get_custom_provider_names().empty());
}

AI_TEST(ConfigNewFormatRoundtrip) {
    std::string temp_cfg = "/tmp/ai_test_config_v2.json";
    std::remove(temp_cfg.c_str());
    const std::string content = R"({
        "config_version": 2,
        "default_provider": "koda",
        "providers": {
            "google": {
                "model": "gemini-flash-lite-latest",
                "api_key": "AIzaNewFormatKey"
            },
            "koda": {
                "base_url": "https://api.kado.so/v1",
                "model": "koda_deepseek",
                "context_window": 131072,
                "max_output_tokens": 32768,
                "headers": { "X-Custom": "yes" }
            },
            "envpp": {
                "base_url": "https://envpp.example.com/v1",
                "model": "env-model",
                "api_key": "{env:AI_TEST_ENVPP_KEY}"
            }
        }
    })";
    ASSERT_TRUE(utils::write_file(temp_cfg, content));

    ConfigManager cm(temp_cfg);
    ASSERT_TRUE(cm.load_ok());
    ASSERT_STREQ(cm.get_default_provider().c_str(), "koda");
    ASSERT_STREQ(cm.get_default_model("google").c_str(), "gemini-flash-lite-latest");
    auto key = cm.get_api_key("google");
    ASSERT_TRUE(key.has_value());
    ASSERT_STREQ(key->c_str(), "AIzaNewFormatKey");
    ASSERT_TRUE(cm.is_custom_provider("koda"));
    auto base_url = cm.get_custom_provider_base_url("koda");
    ASSERT_TRUE(base_url.has_value());
    ASSERT_STREQ(base_url->c_str(), "https://api.kado.so/v1");
    ModelLimits limits = cm.get_custom_provider_model_limits("koda", "koda_deepseek");
    ASSERT_EQ(limits.context, 131072);
    ASSERT_EQ(limits.output, 32768);
    auto headers = cm.get_custom_provider_headers("koda");
    ASSERT_STREQ(headers["X-Custom"].c_str(), "yes");
    ASSERT_TRUE(cm.is_custom_provider("envpp"));

    ASSERT_TRUE(cm.save());
    std::string saved;
    ASSERT_TRUE(utils::read_file(temp_cfg, saved));
    std::string err;
    Json root = Json::parse(saved, err);
    ASSERT_TRUE(err.empty());
    ASSERT_EQ(root.get("config_version").as_int(), 2);
    ASSERT_FALSE(root.has("default_models"));
    ASSERT_FALSE(root.has("api_keys"));
    ASSERT_FALSE(root.has("custom_endpoints"));
    ASSERT_FALSE(root.has("provider"));
    const Json& providers = root.get("providers");
    ASSERT_TRUE(providers.has("google"));
    ASSERT_TRUE(providers.has("koda"));
    ASSERT_TRUE(providers.has("envpp"));
    ASSERT_TRUE(utils::starts_with(providers.get("google").get("api_key").as_string(), "enc:"));
    const Json& koda = providers.get("koda");
    ASSERT_FALSE(koda.has("npm"));
    ASSERT_FALSE(koda.get("options").is_object());
    ASSERT_STREQ(koda.get("base_url").as_string().c_str(), "https://api.kado.so/v1");
    ASSERT_STREQ(koda.get("model").as_string().c_str(), "koda_deepseek");
    ASSERT_EQ(koda.get("context_window").as_int(), 131072);
    ASSERT_EQ(koda.get("max_output_tokens").as_int(), 32768);
    ASSERT_STREQ(koda.get("headers").get("X-Custom").as_string().c_str(), "yes");
    ASSERT_STREQ(providers.get("envpp").get("api_key").as_string().c_str(), "{env:AI_TEST_ENVPP_KEY}");

    ConfigManager cm2(temp_cfg);
    ASSERT_TRUE(cm2.load_ok());
    ASSERT_TRUE(cm2.is_custom_provider("koda"));
    ASSERT_STREQ(cm2.get_default_provider().c_str(), "koda");
    limits = cm2.get_custom_provider_model_limits("koda", "koda_deepseek");
    ASSERT_EQ(limits.context, 131072);
}

AI_TEST(ConfigLegacyMigration) {
    std::string temp_cfg = "/tmp/ai_test_config_legacy_migration.json";
    std::string seed_cfg = "/tmp/ai_test_config_legacy_seed.json";
    std::remove(temp_cfg.c_str());
    std::remove(seed_cfg.c_str());
    std::string encrypted;
    {
        ConfigManager seed(seed_cfg);
        seed.set_api_key("google", "legacy-key");
        encrypted = seed.get_config().api_keys.at("google");
    }

    Json legacy = Json::object();
    legacy["default_provider"] = "google";
    legacy["api_keys"] = Json::object();
    legacy["api_keys"]["google"] = encrypted;
    Json endpoints = Json::object();
    endpoints["ollama"] = "http://127.0.0.1:1234/v1";
    endpoints["koda"] = "https://api.kado.so/v1";
    legacy["custom_endpoints"] = endpoints;
    Json models = Json::object();
    models["openai"] = "gpt-4o-mini";
    models["anthropic"] = "custom-claude";
    legacy["default_models"] = models;
    Json koda = Json::object();
    koda["npm"] = "@ai-sdk/openai-compatible";
    koda["options"] = Json::object();
    koda["options"]["baseURL"] = "https://api.kado.so/v1";
    Json koda_models = Json::object();
    koda_models["koda_deepseek"] = Json::object();
    koda_models["koda_deepseek"]["limit"] = Json::object();
    koda_models["koda_deepseek"]["limit"]["context"] = 131072;
    koda_models["koda_deepseek"]["limit"]["output"] = 32768;
    koda["models"] = koda_models;
    legacy["provider"] = Json::object();
    legacy["provider"]["koda"] = koda;
    ASSERT_TRUE(utils::write_file(temp_cfg, legacy.dump(2)));

    ConfigManager cm(temp_cfg);
    ASSERT_TRUE(cm.load_ok());
    ASSERT_STREQ(cm.get_default_model("anthropic").c_str(), "custom-claude");
    auto key = cm.get_api_key("google");
    ASSERT_TRUE(key.has_value());
    ASSERT_STREQ(key->c_str(), "legacy-key");
    ASSERT_TRUE(cm.is_custom_provider("koda"));

    ASSERT_TRUE(cm.save());
    std::string saved;
    ASSERT_TRUE(utils::read_file(temp_cfg, saved));
    std::string err;
    Json root = Json::parse(saved, err);
    ASSERT_TRUE(err.empty());
    ASSERT_EQ(root.get("config_version").as_int(), 2);
    ASSERT_FALSE(root.has("default_models"));
    ASSERT_FALSE(root.has("api_keys"));
    ASSERT_FALSE(root.has("custom_endpoints"));
    ASSERT_FALSE(root.has("provider"));
    const Json& providers = root.get("providers");
    ASSERT_FALSE(providers.has("openai"));
    ASSERT_TRUE(providers.has("google"));
    ASSERT_TRUE(providers.has("anthropic"));
    ASSERT_TRUE(providers.has("ollama"));
    ASSERT_TRUE(providers.has("koda"));
    ASSERT_STREQ(providers.get("anthropic").get("model").as_string().c_str(), "custom-claude");
    ASSERT_STREQ(providers.get("ollama").get("base_url").as_string().c_str(), "http://127.0.0.1:1234/v1");
    ASSERT_EQ(providers.get("koda").get("context_window").as_int(), 131072);
    ASSERT_EQ(providers.get("koda").get("max_output_tokens").as_int(), 32768);
}

AI_TEST(ConfigMultipleModelRoundtrip) {
    std::string temp_cfg = "/tmp/ai_test_config_multi_model.json";
    std::remove(temp_cfg.c_str());
    const std::string content = R"({
        "config_version": 2,
        "default_provider": "koda",
        "providers": {
            "koda": {
                "base_url": "https://api.kado.so/v1",
                "model": "model-two",
                "options": { "common": "shared" },
                "models": {
                    "model-one": { "context_window": 64000 },
                    "model-two": {
                        "max_output_tokens": 4096,
                        "options": { "safety_identifier": "abc" }
                    }
                }
            }
        }
    })";
    ASSERT_TRUE(utils::write_file(temp_cfg, content));

    ConfigManager cm(temp_cfg);
    ASSERT_TRUE(cm.load_ok());
    ASSERT_STREQ(cm.get_default_model("koda").c_str(), "model-two");
    ModelLimits one = cm.get_custom_provider_model_limits("koda", "model-one");
    ASSERT_EQ(one.context, 64000);
    ModelLimits two = cm.get_custom_provider_model_limits("koda", "model-two");
    ASSERT_EQ(two.output, 4096);
    ASSERT_TRUE(cm.save());

    std::string saved;
    ASSERT_TRUE(utils::read_file(temp_cfg, saved));
    std::string err;
    Json root = Json::parse(saved, err);
    ASSERT_TRUE(err.empty());
    const Json& models = root.get("providers").get("koda").get("models");
    ASSERT_TRUE(models.has("model-one"));
    ASSERT_TRUE(models.has("model-two"));
    ASSERT_EQ(models.get("model-one").get("context_window").as_int(), 64000);
    ASSERT_STREQ(models.get("model-one").get("options").get("common").as_string().c_str(), "shared");
    ASSERT_EQ(models.get("model-two").get("max_output_tokens").as_int(), 4096);
    ASSERT_STREQ(models.get("model-two").get("options").get("common").as_string().c_str(), "shared");
    ASSERT_STREQ(models.get("model-two").get("options").get("safety_identifier").as_string().c_str(), "abc");
    ASSERT_FALSE(root.get("providers").get("koda").has("context_window"));

    ConfigManager cm2(temp_cfg);
    ASSERT_TRUE(cm2.load_ok());
    ASSERT_STREQ(cm2.get_default_model("koda").c_str(), "model-two");
    ASSERT_EQ(cm2.get_custom_provider_model_limits("koda", "model-one").context, 64000);
}

AI_TEST(ConfigBuiltinModelFallbacks) {
    std::string temp_cfg = "/tmp/ai_test_config_builtin_fallbacks.json";
    std::remove(temp_cfg.c_str());
    ConfigManager cm(temp_cfg);
    ASSERT_STREQ(cm.get_default_model("openai").c_str(), "gpt-4o-mini");
    ASSERT_STREQ(cm.get_default_model("openrouter").c_str(), "openai/gpt-4o-mini");
    ASSERT_STREQ(cm.get_default_model("custom").c_str(), "gpt-4o-mini");
    ASSERT_FALSE(cm.get_custom_endpoint("ollama").has_value());
}
