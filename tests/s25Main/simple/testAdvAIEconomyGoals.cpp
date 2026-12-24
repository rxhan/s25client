// Copyright (C) 2005 - 2026 Settlers Freaks (sf-team at siedler25.org)
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "ai/advai/EconomyGoals.h"
#include "helpers/EnumRange.h"
#include <boost/test/unit_test.hpp>

using namespace advai;

BOOST_AUTO_TEST_SUITE(AdvAIEconomyGoalsSuite)

namespace {
constexpr unsigned stopMinutes = 7;
constexpr unsigned soldierStopMinutes = 3;

unsigned countPaused(const EconomyGoals& goals)
{
    unsigned result = 0;
    for(const BuildingType type : helpers::enumRange<BuildingType>())
        result += goals.paused[type];
    return result;
}
} // namespace

BOOST_AUTO_TEST_CASE(PlansWorkplacesForCollectedGoods)
{
    for(const std::optional<unsigned> minutesLeft : {std::optional<unsigned>(), std::optional<unsigned>(60)})
    {
        const EconomyGoals goals =
          planEconomyGoals({GoodType::Water, GoodType::Boat}, minutesLeft, stopMinutes, soldierStopMinutes);
        BOOST_TEST(goals.collected[GoodType::Water]);
        BOOST_TEST(!goals.collected[GoodType::Wood]);
        BOOST_TEST(goals.extra[BuildingType::Well] > 0);
        BOOST_TEST(goals.extra[BuildingType::Shipyard] == 1);
        BOOST_TEST(goals.extra[BuildingType::Woodcutter] == 0);
        BOOST_TEST(countPaused(goals) == 0u);
        BOOST_TEST(!goals.stopBuilding);
    }
    // Too late to pay off
    const EconomyGoals goals =
      planEconomyGoals({GoodType::Water, GoodType::Boat}, 10u, stopMinutes, soldierStopMinutes);
    BOOST_TEST(goals.extra[BuildingType::Well] == 0);
    BOOST_TEST(goals.extra[BuildingType::Shipyard] == 0);
}

BOOST_AUTO_TEST_CASE(PausesConsumersShortlyBeforeTheEnd)
{
    EconomyGoals goals =
      planEconomyGoals({GoodType::Wood, GoodType::Grain}, stopMinutes + 1, stopMinutes, soldierStopMinutes);
    BOOST_TEST(countPaused(goals) == 0u);

    goals = planEconomyGoals({GoodType::Wood, GoodType::Grain}, stopMinutes, stopMinutes, soldierStopMinutes);
    BOOST_TEST(goals.paused[BuildingType::Sawmill]);
    BOOST_TEST(goals.paused[BuildingType::Mill]);
    BOOST_TEST(!goals.paused[BuildingType::Brewery]);
    BOOST_TEST(goals.paused[BuildingType::DonkeyBreeder]);
    BOOST_TEST(!goals.paused[BuildingType::Woodcutter]);
    BOOST_TEST(!goals.paused[BuildingType::Farm]);
    BOOST_TEST(!goals.paused[BuildingType::CoalMine]);

    // The boards and the flour are collected too
    const std::vector<GoodType> collected = {GoodType::Wood, GoodType::Boards, GoodType::Grain, GoodType::Flour};
    goals = planEconomyGoals(collected, 3u, stopMinutes, soldierStopMinutes);
    BOOST_TEST(!goals.paused[BuildingType::Sawmill]);
    BOOST_TEST(!goals.paused[BuildingType::Mill]);
    BOOST_TEST(goals.paused[BuildingType::Brewery]);
    BOOST_TEST(goals.stopBuilding);
}

BOOST_AUTO_TEST_CASE(KeepsSuppliersWhileTheirGoodsStillArrive)
{
    // Grain can become bread within 6 minutes but not within 2
    EconomyGoals goals = planEconomyGoals({GoodType::Grain, GoodType::Bread}, 6u, stopMinutes, soldierStopMinutes);
    BOOST_TEST(!goals.paused[BuildingType::Mill]);
    goals = planEconomyGoals({GoodType::Grain, GoodType::Bread}, 2u, stopMinutes, soldierStopMinutes);
    BOOST_TEST(goals.paused[BuildingType::Mill]);

    // Food is only worth it for ore that counts
    goals = planEconomyGoals({GoodType::Fish, GoodType::Coal}, 2u, stopMinutes, soldierStopMinutes);
    BOOST_TEST(!goals.paused[BuildingType::CoalMine]);
    BOOST_TEST(goals.paused[BuildingType::GoldMine]);
}

BOOST_AUTO_TEST_CASE(StopsWeaponsAndPromotionsOnlyAtTheVeryEnd)
{
    EconomyGoals goals =
      planEconomyGoals({GoodType::Coal, GoodType::Coins}, stopMinutes, stopMinutes, soldierStopMinutes);
    BOOST_TEST(!goals.paused[BuildingType::Armory]);
    BOOST_TEST(!goals.paused[BuildingType::Ironsmelter]);
    BOOST_TEST(!goals.keepCoins);
    goals = planEconomyGoals({GoodType::Coal, GoodType::Coins}, 2u, stopMinutes, soldierStopMinutes);
    BOOST_TEST(goals.paused[BuildingType::Armory]);
    BOOST_TEST(goals.keepCoins);
    BOOST_TEST(!goals.paused[BuildingType::Mint]);
    // Swords count themselves
    goals = planEconomyGoals({GoodType::Coal, GoodType::Sword}, 2u, stopMinutes, soldierStopMinutes);
    BOOST_TEST(!goals.paused[BuildingType::Armory]);
}

BOOST_AUTO_TEST_CASE(CollectsArmorAndWine)
{
    EconomyGoals goals = planEconomyGoals({GoodType::Armor, GoodType::Wine}, 60u, stopMinutes, soldierStopMinutes);
    for(const BuildingType type : {BuildingType::PigFarm, BuildingType::Skinner, BuildingType::Tannery,
                                   BuildingType::LeatherWorks, BuildingType::Vineyard, BuildingType::Winery})
        BOOST_TEST(goals.extra[type] > 0);
    BOOST_TEST(goals.extra[BuildingType::Temple] == 0);
    BOOST_TEST(!goals.keepArmor);

    // The temple would only use up the wine. Armor given to soldiers doesn't count
    goals = planEconomyGoals({GoodType::Armor, GoodType::Wine}, 3u, stopMinutes, soldierStopMinutes);
    BOOST_TEST(goals.paused[BuildingType::Temple]);
    BOOST_TEST(!goals.paused[BuildingType::LeatherWorks]);
    BOOST_TEST(goals.keepArmor);
}

BOOST_AUTO_TEST_CASE(MakesOnlyCollectedToolsAtTheEnd)
{
    BOOST_TEST(!planEconomyGoals({GoodType::Saw}, 30u, stopMinutes, soldierStopMinutes).onlyCollectedTools);
    const EconomyGoals goals = planEconomyGoals({GoodType::Saw, GoodType::Iron}, 5u, stopMinutes, soldierStopMinutes);
    BOOST_TEST(goals.onlyCollectedTools);
    BOOST_TEST(!goals.paused[BuildingType::Metalworks]);
    BOOST_TEST(!planEconomyGoals({GoodType::Iron}, 5u, stopMinutes, soldierStopMinutes).onlyCollectedTools);
    BOOST_TEST(
      planEconomyGoals({GoodType::Iron}, 5u, stopMinutes, soldierStopMinutes).paused[BuildingType::Metalworks]);
}

BOOST_AUTO_TEST_SUITE_END()
