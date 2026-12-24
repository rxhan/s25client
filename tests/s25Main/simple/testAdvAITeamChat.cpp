// Copyright (C) 2005 - 2026 Settlers Freaks (sf-team at siedler25.org)
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "ai/advai/TeamChat.h"
#include <boost/test/unit_test.hpp>

using namespace advai;

BOOST_AUTO_TEST_SUITE(AdvancedAITeamChat)

BOOST_AUTO_TEST_CASE(FormattedMessagesAreUnderstood)
{
    // Names must not be confused with wares, numbers or positions
    for(const std::string player : {"Computer 1", "Jo", "Gold: 7", "Eisen 12"})
    {
        for(const bool german : {true, false})
        {
            for(const TeamMessageType type :
                {TeamMessageType::NeedGood, TeamMessageType::SendGood, TeamMessageType::SendSoldiers,
                 TeamMessageType::ProposeAttack, TeamMessageType::JoinAttack, TeamMessageType::Attack,
                 TeamMessageType::Help})
            {
                TeamMessage msg{type};
                msg.good = GoodType::IronOre;
                msg.count = 8;
                msg.pos = MapPoint(45, 167);
                msg.percent = 80;
                msg.player = player;
                const std::string text = formatTeamMessage(msg, german);
                BOOST_TEST_INFO(text);
                const auto parsed = parseTeamMessage(text);
                BOOST_TEST_REQUIRE(!!parsed);
                BOOST_TEST_INFO(text);
                BOOST_TEST((parsed->type == type));
                const bool isGood = type == TeamMessageType::NeedGood || type == TeamMessageType::SendGood;
                if(isGood)
                    BOOST_TEST((parsed->good == GoodType::IronOre));
                if(isGood || type == TeamMessageType::SendSoldiers)
                    BOOST_TEST(parsed->count == 8u);
                else
                    BOOST_TEST((parsed->pos == MapPoint(45, 167)));
                if(type == TeamMessageType::ProposeAttack)
                    BOOST_TEST(parsed->percent == 80u);
            }
        }
    }
}

BOOST_AUTO_TEST_CASE(SeveralGoodsInOneRequest)
{
    TeamMessage msg{TeamMessageType::NeedGood};
    msg.good = GoodType::Bread;
    msg.count = 20;
    msg.moreGoods = {{GoodType::IronOre, 12}, {GoodType::Axe, 1}};
    for(const std::string& text :
        {formatTeamMessage(msg, true), formatTeamMessage(msg, false), std::string("Brauche 20 Brot, 12 Erz und 1 Axt"),
         std::string("need 20 food; 12 iron ore and 1 axe")})
    {
        BOOST_TEST_CONTEXT(text)
        {
            const auto parsed = parseTeamMessage(text);
            BOOST_TEST_REQUIRE(!!parsed);
            BOOST_TEST((parsed->good == GoodType::Bread));
            BOOST_TEST(parsed->count == 20u);
            BOOST_TEST_REQUIRE(parsed->moreGoods.size() == 2u);
            BOOST_TEST((parsed->moreGoods[0].good == GoodType::IronOre));
            BOOST_TEST(parsed->moreGoods[0].count == 12u);
            BOOST_TEST((parsed->moreGoods[1].good == GoodType::Axe));
            BOOST_TEST(parsed->moreGoods[1].count == 1u);
        }
    }
}

BOOST_AUTO_TEST_CASE(AllGoodNamesAreUnderstood)
{
    for(const GoodType good :
        {GoodType::Bread,  GoodType::Fish,    GoodType::Meat,       GoodType::Boards,   GoodType::Stones,
         GoodType::Wood,   GoodType::Coal,    GoodType::IronOre,    GoodType::Iron,     GoodType::Gold,
         GoodType::Coins,  GoodType::Beer,    GoodType::Water,      GoodType::Grain,    GoodType::Flour,
         GoodType::Ham,    GoodType::Sword,   GoodType::Tongs,      GoodType::Hammer,   GoodType::Axe,
         GoodType::Saw,    GoodType::PickAxe, GoodType::Shovel,     GoodType::Crucible, GoodType::RodAndLine,
         GoodType::Scythe, GoodType::Cleaver, GoodType::Rollingpin, GoodType::Bow})
    {
        for(const bool german : {true, false})
        {
            TeamMessage msg{TeamMessageType::NeedGood};
            msg.good = good;
            msg.count = 1;
            const std::string text = formatTeamMessage(msg, german);
            const auto parsed = parseTeamMessage(text);
            BOOST_TEST_INFO(text);
            BOOST_TEST_REQUIRE(!!parsed);
            BOOST_TEST_INFO(text);
            BOOST_TEST((parsed->good == good));
        }
    }
}

BOOST_AUTO_TEST_CASE(HumanMessagesAreUnderstood)
{
    auto msg = parseTeamMessage("Mir fehlt KOHLE!!");
    BOOST_TEST_REQUIRE(!!msg);
    BOOST_TEST((msg->type == TeamMessageType::NeedGood && msg->good == GoodType::Coal && msg->count == 0));
    msg = parseTeamMessage("hilfe, brauche 5 Äxte");
    BOOST_TEST_REQUIRE(!!msg);
    BOOST_TEST((msg->type == TeamMessageType::NeedGood && msg->good == GoodType::Axe && msg->count == 5));
    msg = parseTeamMessage("i need iron ore pls");
    BOOST_TEST_REQUIRE(!!msg);
    BOOST_TEST((msg->type == TeamMessageType::NeedGood && msg->good == GoodType::IronOre));
    msg = parseTeamMessage("Angriff auf Rot");
    BOOST_TEST_REQUIRE(!!msg);
    BOOST_TEST((msg->type == TeamMessageType::Attack && !msg->pos.isValid()));
    msg = parseTeamMessage("greift 45,67 an");
    BOOST_TEST_REQUIRE(!!msg);
    BOOST_TEST((msg->type == TeamMessageType::Attack && msg->pos == MapPoint(45, 67)));
    msg = parseTeamMessage("Hilfe!");
    BOOST_TEST_REQUIRE(!!msg);
    BOOST_TEST((msg->type == TeamMessageType::Help));
}

BOOST_AUTO_TEST_CASE(OtherTextIsIgnored)
{
    for(const char* text : {"", " ", "Hallo zusammen", "gg", "Ich brauche eine Pause", "99999999999999999999, 1",
                            "Kohle ist toll", "\xC3", "\xC3\xBC\xFF%"})
    {
        BOOST_TEST_INFO(text);
        BOOST_TEST(!parseTeamMessage(text));
    }
}

BOOST_AUTO_TEST_SUITE_END()
