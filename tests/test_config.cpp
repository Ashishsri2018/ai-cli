#include "test_runner.hpp"
#include "ai/config.hpp"
#include "ai/utils.hpp"
#include "ai/version.hpp"

using namespace ai;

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
