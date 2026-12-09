#include "test_runner.hpp"
#include "ai/cli.hpp"

using namespace ai;

AI_TEST(CliParserQuery) {
    const char* argv[] = {"ai", "-p", "openai", "-m", "gpt-4o", "capital", "of", "france"};
    int argc = sizeof(argv) / sizeof(argv[0]);

    CliArgs args = CliParser::parse(argc, const_cast<char**>(argv));
    ASSERT_EQ(static_cast<int>(args.mode), static_cast<int>(CliMode::Query));
    ASSERT_STREQ(args.provider.c_str(), "openai");
    ASSERT_STREQ(args.model.c_str(), "gpt-4o");
    ASSERT_STREQ(args.query.c_str(), "capital of france");
}

AI_TEST(CliParserSetConfig) {
    const char* argv[] = {"ai", "--set", "api", "sk-test-key", "openai"};
    int argc = sizeof(argv) / sizeof(argv[0]);

    CliArgs args = CliParser::parse(argc, const_cast<char**>(argv));
    ASSERT_EQ(static_cast<int>(args.mode), static_cast<int>(CliMode::SetConfig));
    ASSERT_STREQ(args.config_subcommand.c_str(), "api");
    ASSERT_EQ(args.config_args.size(), 2);
    ASSERT_STREQ(args.config_args[0].c_str(), "sk-test-key");
    ASSERT_STREQ(args.config_args[1].c_str(), "openai");
}

AI_TEST(CliParserDelConfig) {
    const char* argv[] = {"ai", "--del", "api", "openai"};
    int argc = sizeof(argv) / sizeof(argv[0]);

    CliArgs args = CliParser::parse(argc, const_cast<char**>(argv));
    ASSERT_EQ(static_cast<int>(args.mode), static_cast<int>(CliMode::DelConfig));
    ASSERT_STREQ(args.config_subcommand.c_str(), "api");
    ASSERT_EQ(args.config_args.size(), 1);
    ASSERT_STREQ(args.config_args[0].c_str(), "openai");
}

AI_TEST(CliParserListConfig) {
    const char* argv[] = {"ai", "--list"};
    int argc = sizeof(argv) / sizeof(argv[0]);

    CliArgs args = CliParser::parse(argc, const_cast<char**>(argv));
    ASSERT_EQ(static_cast<int>(args.mode), static_cast<int>(CliMode::ListConfig));
}

AI_TEST(CliParserListModels) {
    const char* argv[] = {"ai", "--models", "google"};
    int argc = sizeof(argv) / sizeof(argv[0]);

    CliArgs args = CliParser::parse(argc, const_cast<char**>(argv));
    ASSERT_EQ(static_cast<int>(args.mode), static_cast<int>(CliMode::ListModels));
    ASSERT_STREQ(args.provider.c_str(), "google");
}

AI_TEST(CliParserBareFlags) {
    const char* argv_p[] = {"ai", "-p"};
    CliArgs args_p = CliParser::parse(2, const_cast<char**>(argv_p));
    ASSERT_EQ(static_cast<int>(args_p.mode), static_cast<int>(CliMode::ListProviders));

    const char* argv_m[] = {"ai", "-m"};
    CliArgs args_m = CliParser::parse(2, const_cast<char**>(argv_m));
    ASSERT_EQ(static_cast<int>(args_m.mode), static_cast<int>(CliMode::ListModels));

    const char* argv_pm[] = {"ai", "-p", "google", "-m"};
    CliArgs args_pm = CliParser::parse(4, const_cast<char**>(argv_pm));
    ASSERT_EQ(static_cast<int>(args_pm.mode), static_cast<int>(CliMode::ListModels));
    ASSERT_STREQ(args_pm.provider.c_str(), "google");

    const char* argv_s[] = {"ai", "-s"};
    CliArgs args_s = CliParser::parse(2, const_cast<char**>(argv_s));
    ASSERT_EQ(static_cast<int>(args_s.mode), static_cast<int>(CliMode::ShowSystemPrompt));

    const char* argv_t[] = {"ai", "-t"};
    CliArgs args_t = CliParser::parse(2, const_cast<char**>(argv_t));
    ASSERT_EQ(static_cast<int>(args_t.mode), static_cast<int>(CliMode::ShowTemperature));

    const char* argv_set_s[] = {"ai", "-s", "Omit conversational filler."};
    CliArgs args_set_s = CliParser::parse(3, const_cast<char**>(argv_set_s));
    ASSERT_EQ(static_cast<int>(args_set_s.mode), static_cast<int>(CliMode::SetSystemPrompt));
    ASSERT_STREQ(args_set_s.system_prompt.c_str(), "Omit conversational filler.");

    const char* argv_set_t[] = {"ai", "-t", "0.3"};
    CliArgs args_set_t = CliParser::parse(3, const_cast<char**>(argv_set_t));
    ASSERT_EQ(static_cast<int>(args_set_t.mode), static_cast<int>(CliMode::SetTemperature));
    ASSERT_NEAR(args_set_t.temperature, 0.3, 0.001);

    const char* argv_query_s[] = {"ai", "-s", "Be brief", "capital", "of", "france"};
    CliArgs args_query_s = CliParser::parse(6, const_cast<char**>(argv_query_s));
    ASSERT_EQ(static_cast<int>(args_query_s.mode), static_cast<int>(CliMode::Query));
    ASSERT_TRUE(args_query_s.has_system_prompt);
    ASSERT_STREQ(args_query_s.system_prompt.c_str(), "Be brief");
    ASSERT_STREQ(args_query_s.query.c_str(), "capital of france");
}

AI_TEST(CliParserUsageFlags) {
    const char* argv_u[] = {"ai", "-u", "what", "is", "ai"};
    CliArgs args_u = CliParser::parse(5, const_cast<char**>(argv_u));
    ASSERT_EQ(static_cast<int>(args_u.mode), static_cast<int>(CliMode::Query));
    ASSERT_TRUE(args_u.show_usage);
    ASSERT_STREQ(args_u.query.c_str(), "what is ai");

    const char* argv_usage[] = {"ai", "--usage", "-p", "google", "hello"};
    CliArgs args_usage = CliParser::parse(5, const_cast<char**>(argv_usage));
    ASSERT_EQ(static_cast<int>(args_usage.mode), static_cast<int>(CliMode::Query));
    ASSERT_TRUE(args_usage.show_usage);
    ASSERT_STREQ(args_usage.provider.c_str(), "google");
    ASSERT_STREQ(args_usage.query.c_str(), "hello");
}

AI_TEST(CliParserQuotaFlags) {
    const char* argv_q[] = {"ai", "-q"};
    CliArgs args_q = CliParser::parse(2, const_cast<char**>(argv_q));
    ASSERT_EQ(static_cast<int>(args_q.mode), static_cast<int>(CliMode::CheckQuota));
    ASSERT_TRUE(args_q.provider.empty());

    const char* argv_quota_prov[] = {"ai", "--quota", "deepseek"};
    CliArgs args_quota_prov = CliParser::parse(3, const_cast<char**>(argv_quota_prov));
    ASSERT_EQ(static_cast<int>(args_quota_prov.mode), static_cast<int>(CliMode::CheckQuota));
    ASSERT_STREQ(args_quota_prov.provider.c_str(), "deepseek");

    const char* argv_balance_all[] = {"ai", "--balance", "all"};
    CliArgs args_balance_all = CliParser::parse(3, const_cast<char**>(argv_balance_all));
    ASSERT_EQ(static_cast<int>(args_balance_all.mode), static_cast<int>(CliMode::CheckQuota));
    ASSERT_STREQ(args_balance_all.provider.c_str(), "all");
}


AI_TEST(CliParserUserAgentFlag) {
    const char* argv_show[] = {"ai", "--ua"};
    CliArgs args_show = CliParser::parse(2, const_cast<char**>(argv_show));
    ASSERT_EQ(static_cast<int>(args_show.mode), static_cast<int>(CliMode::ShowUserAgent));

    const char* argv_set[] = {"ai", "--ua", "MyAgent/2.0"};
    CliArgs args_set = CliParser::parse(3, const_cast<char**>(argv_set));
    ASSERT_EQ(static_cast<int>(args_set.mode), static_cast<int>(CliMode::SetUserAgent));
    ASSERT_TRUE(args_set.has_user_agent);
    ASSERT_STREQ(args_set.user_agent.c_str(), "MyAgent/2.0");

    const char* argv_alias[] = {"ai", "--user-agent", "Alias/1.0"};
    CliArgs args_alias = CliParser::parse(3, const_cast<char**>(argv_alias));
    ASSERT_EQ(static_cast<int>(args_alias.mode), static_cast<int>(CliMode::SetUserAgent));
    ASSERT_STREQ(args_alias.user_agent.c_str(), "Alias/1.0");

    const char* argv_query[] = {"ai", "--ua", "MyAgent/2.0", "hello"};
    CliArgs args_query = CliParser::parse(4, const_cast<char**>(argv_query));
    ASSERT_EQ(static_cast<int>(args_query.mode), static_cast<int>(CliMode::Query));
    ASSERT_TRUE(args_query.has_user_agent);
    ASSERT_STREQ(args_query.user_agent.c_str(), "MyAgent/2.0");
    ASSERT_STREQ(args_query.query.c_str(), "hello");
}

AI_TEST(CliMarkdownAndColorFlags) {
    const char* argv_raw[] = {"ai", "--raw", "hi"};
    CliArgs raw = CliParser::parse(3, const_cast<char**>(argv_raw));
    ASSERT_FALSE(raw.markdown);
    ASSERT_FALSE(raw.color);

    const char* argv_plain[] = {"ai", "--no-color", "hi"};
    CliArgs plain = CliParser::parse(3, const_cast<char**>(argv_plain));
    ASSERT_TRUE(plain.markdown);
    ASSERT_FALSE(plain.color);

    const char* argv_default[] = {"ai", "hi"};
    CliArgs defaults = CliParser::parse(2, const_cast<char**>(argv_default));
    ASSERT_TRUE(defaults.markdown);
    ASSERT_TRUE(defaults.color);
}

AI_TEST(CliParserAddProvider) {
    const char* argv[] = {"ai", "--add-provider"};
    int argc = sizeof(argv) / sizeof(argv[0]);

    CliArgs args = CliParser::parse(argc, const_cast<char**>(argv));
    ASSERT_EQ(static_cast<int>(args.mode), static_cast<int>(CliMode::AddProvider));
}
