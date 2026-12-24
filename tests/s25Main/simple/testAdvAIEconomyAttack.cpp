// Copyright (C) 2005 - 2026 Settlers Freaks (sf-team at siedler25.org)
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "ai/advai/EconomyAttack.h"
#include <boost/test/unit_test.hpp>

using namespace advai;

BOOST_AUTO_TEST_SUITE(AdvAIEconomyAttackSuite)

namespace {
/// Twice as strong as the defenders, no other enemy around
EconomyAttack easyAttack()
{
    EconomyAttack attack;
    attack.minutesLeft = 60;
    attack.attackers = 4;
    attack.defenders = 2;
    attack.attackStrength = 40;
    attack.defenceStrength = 20;
    attack.homeStrength = 40;
    attack.strengthPercent = 110;
    return attack;
}
} // namespace

BOOST_AUTO_TEST_CASE(RatesGoodsByDistanceToTheCollectedOnes)
{
    const GoodImportance importance = rateGoods({GoodType::Iron, GoodType::Saw});
    BOOST_TEST(importance[GoodType::Iron] == 6u);
    BOOST_TEST(importance[GoodType::Saw] == 6u);
    BOOST_TEST(importance[GoodType::IronOre] == 3u);
    BOOST_TEST(importance[GoodType::Coal] == 3u);
    BOOST_TEST(importance[GoodType::Boards] == 3u); // For the saw
    BOOST_TEST(importance[GoodType::Wood] == 1u);
    BOOST_TEST(importance[GoodType::Coins] == 0u);

    BOOST_TEST(rateWorkplace(BuildingType::Ironsmelter, importance) == 6u);
    BOOST_TEST(rateWorkplace(BuildingType::Metalworks, importance) == 6u);
    BOOST_TEST(rateWorkplace(BuildingType::IronMine, importance) == 3u);
    BOOST_TEST(rateWorkplace(BuildingType::Mint, importance) == 0u);
    BOOST_TEST(rateWorkplace(BuildingType::Storehouse, importance) == 0u);
    BOOST_TEST(rateWorkplace(BuildingType::Metalworks, rateGoods({GoodType::Iron})) == 0u);
}

BOOST_AUTO_TEST_CASE(AttacksOnlyForUsefulTargets)
{
    EconomyAttack attack = easyAttack();
    BOOST_TEST(rateEconomyAttack(attack) <= 0); // Just a bit of land
    attack.workplaces = 12;
    const int valueWorkplace = rateEconomyAttack(attack);
    BOOST_TEST(valueWorkplace > 0);
    attack.workplaces = 0;
    attack.resourceSpots = 400;
    BOOST_TEST(rateEconomyAttack(attack) > 0);
    attack.resourceSpots = 0;
    attack.warehouses = 1;
    BOOST_TEST(rateEconomyAttack(attack) > valueWorkplace);
}

BOOST_AUTO_TEST_CASE(WeakensTheEnemyOnlyWhenSuperiorAndInTime)
{
    EconomyAttack attack = easyAttack();
    BOOST_TEST(rateEconomyAttack(attack) <= 0);
    attack.strengthPercent = 200;
    BOOST_TEST(rateEconomyAttack(attack) > 0);
    attack.minutesLeft = 15;
    BOOST_TEST(rateEconomyAttack(attack) <= 0);
    attack.minutesLeft = std::nullopt; // Unlimited
    BOOST_TEST(rateEconomyAttack(attack) > 0);
}

BOOST_AUTO_TEST_CASE(ConsidersTimeLimit)
{
    EconomyAttack attack = easyAttack();
    attack.workplaces = 12;
    attack.resourceSpots = 300;
    BOOST_TEST(rateEconomyAttack(attack) > 0);
    // Production does not matter anymore, but lost stock does
    attack.minutesLeft = 5;
    BOOST_TEST(rateEconomyAttack(attack) <= 0);
    attack.warehouses = 1;
    BOOST_TEST(rateEconomyAttack(attack) > 0);
}

BOOST_AUTO_TEST_CASE(AvoidsBecomingATarget)
{
    EconomyAttack attack = easyAttack();
    attack.warehouses = 1;
    const int safeValue = rateEconomyAttack(attack);
    BOOST_TEST_REQUIRE(safeValue > 0);

    attack.counterStrength = 50;
    BOOST_TEST(rateEconomyAttack(attack) < safeValue);
    attack.counterStrength = 100;
    BOOST_TEST(rateEconomyAttack(attack) < 0);
    // Too late to strike back
    attack.minutesLeft = 3;
    BOOST_TEST(rateEconomyAttack(attack) > 0);

    attack = easyAttack();
    attack.warehouses = 1;
    attack.strengthPercent = 80;
    BOOST_TEST(rateEconomyAttack(attack) < 0);
    attack.strengthPercent = std::nullopt; // Unknown is not better than slightly superior
    BOOST_TEST(rateEconomyAttack(attack) > 0);
    BOOST_TEST(rateEconomyAttack(attack) <= safeValue);
}

BOOST_AUTO_TEST_CASE(NeedsClearlyMoreStrengthThanTheDefenders)
{
    EconomyAttack attack = easyAttack();
    attack.warehouses = 1;
    attack.attackStrength = 25;
    BOOST_TEST(rateEconomyAttack(attack) < 0);
    attack.attackStrength = 30;
    const int value = rateEconomyAttack(attack);
    BOOST_TEST(value > 0);
    // Lost soldiers are lost goods
    attack.attackers = 9;
    attack.goodsPerSoldier = 2;
    BOOST_TEST(rateEconomyAttack(attack) < value);
    attack.attackers = 0;
    BOOST_TEST(rateEconomyAttack(attack) < 0);
}

BOOST_AUTO_TEST_SUITE_END()
