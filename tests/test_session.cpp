#include "test_runner.hpp"
#include "ai/session.hpp"

using namespace ai;

AI_TEST(SessionManagement) {
    ChatSession session("You are a helpful assistant.");
    ASSERT_STREQ(session.get_system_prompt().c_str(), "You are a helpful assistant.");
    ASSERT_TRUE(session.empty());

    session.add_user_message("What is the capital of France?");
    session.add_assistant_message("Paris is the capital of France.");
    ASSERT_EQ(session.size(), 2);

    const auto& msgs = session.get_messages();
    ASSERT_EQ(msgs[0].role, Role::User);
    ASSERT_STREQ(msgs[0].content.c_str(), "What is the capital of France?");
    ASSERT_EQ(msgs[1].role, Role::Assistant);
    ASSERT_STREQ(msgs[1].content.c_str(), "Paris is the capital of France.");

    session.clear();
    ASSERT_TRUE(session.empty());
    ASSERT_STREQ(session.get_system_prompt().c_str(), "You are a helpful assistant.");
}

AI_TEST(SessionTokenBudgetTrimsOldPairs) {
    ChatSession session;
    for (int i = 0; i < 10; ++i) {
        session.add_user_message("12345678");
        session.add_assistant_message("12345678");
    }
    ASSERT_TRUE(session.trim_to_token_budget(30));
    ASSERT_EQ(session.size(), 4);
    ASSERT_STREQ(session.get_messages()[2].content.c_str(), "12345678");

    ChatSession oversized;
    oversized.add_user_message(std::string(400, 'x'));
    ASSERT_FALSE(oversized.trim_to_token_budget(10));
    ASSERT_EQ(oversized.size(), 1);
}
