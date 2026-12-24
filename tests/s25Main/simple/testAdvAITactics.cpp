// Copyright (C) 2005 - 2026 Settlers Freaks (sf-team at siedler25.org)
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "ai/advai/Tactics.h"
#include <boost/test/unit_test.hpp>

using namespace advai;

namespace {
Situation defaultSituation()
{
    Situation s;
    s.enemyDistance = 68;
    s.openLand = 4000;
    s.coalAndIron = 500;
    s.gold = 50;
    return s;
}
Tactic choose(const Situation& s)
{
    TacticSelector selector;
    BOOST_TEST_REQUIRE(selector.update(s));
    return *selector.current();
}
} // namespace

BOOST_AUTO_TEST_SUITE(AdvancedAITactics)

BOOST_AUTO_TEST_CASE(StartWaresChangeTactic)
{
    Situation s = defaultSituation();
    s.startWares = StartWares::ALot;
    BOOST_TEST((choose(s) == Tactic::Pressure));
    s.startWares = StartWares::Low;
    BOOST_TEST((choose(s) == Tactic::LandElite));
    s.startWares = StartWares::VLow;
    BOOST_TEST((choose(s) == Tactic::LandElite));
    // Later the economy matters, not the start wares
    s.minutes = 200;
    BOOST_TEST(rateTactics(s)[Tactic::Pressure] == rateTactics(s)[Tactic::LandElite]);
}

BOOST_AUTO_TEST_CASE(MapChangesTactic)
{
    Situation nearEnemy = defaultSituation();
    nearEnemy.startWares = StartWares::Low;
    nearEnemy.enemyDistance = 44;
    BOOST_TEST((choose(nearEnemy) == Tactic::Pressure));

    Situation largeMap = defaultSituation();
    largeMap.enemyDistance = 112;
    largeMap.openLand = 10000;
    BOOST_TEST((choose(largeMap) == Tactic::LandElite));

    // Elite soldiers need gold and ranks
    Situation noGold = defaultSituation();
    noGold.startWares = StartWares::Low;
    noGold.gold = 0;
    BOOST_TEST((choose(noGold) == Tactic::Pressure));
    Situation noRanks = defaultSituation();
    noRanks.startWares = StartWares::Low;
    noRanks.maxRank = 0;
    BOOST_TEST((choose(noRanks) == Tactic::Pressure));
}

BOOST_AUTO_TEST_CASE(SafeBuildupOnlyWithoutPossibleAttacks)
{
    Situation island = defaultSituation();
    island.enemyDistance = std::nullopt;
    BOOST_TEST((choose(island) == Tactic::SafeBuildup));
    // Ships can carry the soldiers to the enemy
    island.enemyBySea = true;
    BOOST_TEST((choose(island) != Tactic::SafeBuildup));

    Situation peaceful = defaultSituation();
    peaceful.attacksUseful = false;
    BOOST_TEST((choose(peaceful) == Tactic::SafeBuildup));

    // Not even in the worst situation with a reachable enemy
    Situation worst = defaultSituation();
    worst.startWares = StartWares::VLow;
    worst.enemyDistance = 200;
    worst.openLand = worst.coalAndIron = worst.gold = 0;
    worst.strengthPercent = 0;
    BOOST_TEST((choose(worst) != Tactic::SafeBuildup));
}

BOOST_AUTO_TEST_CASE(SwitchesOnlyIfClearlyBetterAndNotTooOften)
{
    Situation s = defaultSituation();
    s.startWares = StartWares::Low;
    TacticSelector selector;
    BOOST_TEST(selector.update(s));
    BOOST_TEST_REQUIRE((*selector.current() == Tactic::LandElite));
    BOOST_TEST(!selector.update(s));

    // All land is taken: Attack, but only after some time
    s.openLand = 0;
    s.minutes = 5;
    BOOST_TEST(!selector.update(s));
    s.minutes = 60;
    BOOST_TEST(selector.update(s));
    BOOST_TEST((*selector.current() == Tactic::Pressure));

    // Slightly worse is not enough to switch back
    s.minutes = 200;
    s.openLand = 4500;
    s.gold = 50;
    BOOST_TEST_REQUIRE((rateTactics(s)[Tactic::LandElite] >= rateTactics(s)[Tactic::Pressure]));
    s.openLand = 4000;
    s.coalAndIron = 500;
    BOOST_TEST(!selector.update(s));
    BOOST_TEST((*selector.current() == Tactic::Pressure));
}

BOOST_AUTO_TEST_CASE(ReactsAtOnceIfEnemyBecomesReachableOrUnreachable)
{
    Situation s = defaultSituation();
    TacticSelector selector;
    selector.update(s);
    s.minutes = 1;
    s.enemyDistance = std::nullopt; // E.g. non-aggression pact
    BOOST_TEST(selector.update(s));
    BOOST_TEST((*selector.current() == Tactic::SafeBuildup));
    s.minutes = 2;
    s.enemyDistance = 68;
    BOOST_TEST(selector.update(s));
    BOOST_TEST((*selector.current() != Tactic::SafeBuildup));
}

BOOST_AUTO_TEST_CASE(ProfilesDiffer)
{
    BOOST_TEST(!getProfile(Tactic::SafeBuildup).attack);
    const TacticProfile pressure = getProfile(Tactic::Pressure);
    const TacticProfile elite = getProfile(Tactic::LandElite);
    BOOST_TEST(pressure.attack);
    BOOST_TEST(elite.attack);
    BOOST_TEST(pressure.attackIntervalPct < elite.attackIntervalPct);
    BOOST_TEST(pressure.extraOreMines > elite.extraOreMines);
    BOOST_TEST(elite.bigMilitaryEarlier > pressure.bigMilitaryEarlier);
    // Early fights need early weapons
    BOOST_TEST(!pressure.economyFirst);
    BOOST_TEST(elite.economyFirst);
}

BOOST_AUTO_TEST_CASE(ProfileOverridesReplaceOnlyNamedValues)
{
    TacticProfile profile = getProfile(Tactic::Pressure);
    const TacticProfile original = profile;
    applyProfileOverrides(profile, {});
    BOOST_TEST(profile.attackIntervalPct == original.attackIntervalPct);
    BOOST_TEST(profile.milSettingsBonus == original.milSettingsBonus, boost::test_tools::per_element());

    applyProfileOverrides(profile, {{"extraOreMines", 7}, {"attack", 0}, {"mil3", -2}, {"unknown", 5}});
    BOOST_TEST(profile.extraOreMines == 7);
    BOOST_TEST(!profile.attack);
    BOOST_TEST(profile.milSettingsBonus[3] == -2);
    BOOST_TEST(profile.milSettingsBonus[0] == original.milSettingsBonus[0]);
    BOOST_TEST(profile.extraFarms == original.extraFarms);
}

BOOST_AUTO_TEST_SUITE_END()
