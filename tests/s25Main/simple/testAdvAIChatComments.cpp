// Copyright (C) 2005 - 2026 Settlers Freaks (sf-team at siedler25.org)
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "ai/advai/ChatComments.h"
#include "helpers/EnumRange.h"
#include "helpers/containerUtils.h"
#include <boost/test/unit_test.hpp>
#include <set>

using namespace advai;

namespace {
constexpr unsigned minute = 1200;

/// All messages in [from, to)
std::vector<std::string> run(ChatComments& comments, unsigned from, unsigned to)
{
    std::vector<std::string> result;
    for(unsigned gf = from; gf < to; gf++)
    {
        if(const auto text = comments.poll(gf))
            result.push_back(*text);
    }
    return result;
}
} // namespace

BOOST_AUTO_TEST_SUITE(AdvancedAIChatComments)

BOOST_AUTO_TEST_CASE(EveryEventHasDistinctLines)
{
    for(const bool german : {false, true})
    {
        for(const auto event : helpers::enumRange<ChatEvent>())
        {
            BOOST_TEST_CONTEXT("German " << german << " event " << static_cast<int>(event))
            {
                const auto& lines = chatLines(event, german);
                BOOST_TEST(lines.size() >= 4u);
                BOOST_TEST(std::set<std::string>(lines.begin(), lines.end()).size() == lines.size());
            }
        }
    }
}

BOOST_AUTO_TEST_CASE(GreetingVaries)
{
    std::set<std::string> greetings;
    for(unsigned seed = 0; seed < 50; seed++)
    {
        ChatComments comments(seed, true);
        comments.add(ChatEvent::Greeting, 0);
        const auto messages = run(comments, 0, minute);
        BOOST_TEST_REQUIRE(messages.size() == 1u);
        BOOST_TEST(helpers::contains(chatLines(ChatEvent::Greeting, true), messages[0]));
        greetings.insert(messages[0]);
    }
    BOOST_TEST(greetings.size() > 5u);
}

BOOST_AUTO_TEST_CASE(OnlyAFewAIsGreetWithoutRepeating)
{
    std::vector<ChatComments> ais;
    for(unsigned seed = 0; seed < 7; seed++)
    {
        ais.emplace_back(seed, true);
        ais.back().add(ChatEvent::Greeting, 0);
    }
    std::vector<std::string> messages;
    for(unsigned gf = 0; gf < minute; gf++)
    {
        for(auto& ai : ais)
        {
            const auto text = ai.poll(gf);
            if(!text)
                continue;
            messages.push_back(*text);
            for(auto& other : ais)
            {
                if(&other != &ai)
                    other.onOtherAIMessage(*text);
            }
        }
    }
    BOOST_TEST(messages.size() == 3u);
    BOOST_TEST(std::set<std::string>(messages.begin(), messages.end()).size() == messages.size());
}

BOOST_AUTO_TEST_CASE(OnlyFirstConquestIsMentioned)
{
    ChatComments comments(1, false);
    comments.add(ChatEvent::FirstConquest, 0, "Bob");
    const auto messages = run(comments, 0, minute);
    BOOST_TEST_REQUIRE(messages.size() == 1u);
    BOOST_TEST(messages[0].find("Bob") != std::string::npos);
    BOOST_TEST(messages[0].find('{') == std::string::npos);
    comments.add(ChatEvent::FirstConquest, 30 * minute, "Bob");
    BOOST_TEST(run(comments, 30 * minute, 31 * minute).empty());
}

BOOST_AUTO_TEST_CASE(MinorEventsKeepDistance)
{
    ChatComments comments(1, false);
    comments.add(ChatEvent::FirstConquest, 0, "Bob");
    BOOST_TEST(run(comments, 0, minute).size() == 1u);
    comments.add(ChatEvent::FirstLoss, minute, "Bob");
    BOOST_TEST(run(comments, minute, 2 * minute).empty());
    // Important ones are always sent
    comments.add(ChatEvent::HeadquartersLost, 2 * minute);
    BOOST_TEST(run(comments, 2 * minute, 3 * minute).size() == 1u);
}

BOOST_AUTO_TEST_CASE(SharedEventsAreMentionedOnce)
{
    ChatComments comments(1, false);
    comments.add(ChatEvent::EnemyDefeated, 0, "Bob");
    comments.onOtherAIMessage("Bye, Bob!");
    BOOST_TEST(run(comments, 0, minute).empty());
}

BOOST_AUTO_TEST_CASE(ChangedBalanceOfPower)
{
    ChatComments comments(1, false);
    const auto update = [&](unsigned percent, unsigned minutes) {
        comments.updateStrength(percent, minutes * minute);
        return run(comments, minutes * minute, (minutes + 1) * minute);
    };
    const auto& ahead = chatLines(ChatEvent::TakesLead, false);
    const auto& behind = chatLines(ChatEvent::FallsBehind, false);
    BOOST_TEST(update(100, 0).empty());
    BOOST_TEST(update(300, 5).empty()); // too early
    auto messages = update(160, 20);
    BOOST_TEST_REQUIRE(messages.size() == 1u);
    BOOST_TEST(helpers::contains(ahead, messages[0]));
    BOOST_TEST(update(120, 40).empty());
    BOOST_TEST(update(170, 60).empty()); // was ahead before
    messages = update(50, 80);
    BOOST_TEST_REQUIRE(messages.size() == 1u);
    BOOST_TEST(helpers::contains(behind, messages[0]));
    BOOST_TEST(update(200, 85).empty()); // too soon
    messages = update(200, 95);
    BOOST_TEST_REQUIRE(messages.size() == 1u);
    BOOST_TEST(helpers::contains(ahead, messages[0]));

    // In a loaded game the AI may already be ahead
    ChatComments loaded(1, false);
    loaded.updateStrength(300u, 60 * minute);
    loaded.updateStrength(300u, 61 * minute);
    BOOST_TEST(run(loaded, 60 * minute, 62 * minute).empty());
}

BOOST_AUTO_TEST_CASE(DefeatIsSentAtOnce)
{
    ChatComments comments(1, true);
    comments.add(ChatEvent::HeadquartersLost, 100);
    comments.add(ChatEvent::Defeat, 100);
    const auto text = comments.poll(100);
    BOOST_TEST_REQUIRE(text.has_value());
    BOOST_TEST(helpers::contains(chatLines(ChatEvent::Defeat, true), *text));
    BOOST_TEST(run(comments, 100, minute).empty());
}

BOOST_AUTO_TEST_SUITE_END()
