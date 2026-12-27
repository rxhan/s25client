// Copyright (C) 2005 - 2026 Settlers Freaks (sf-team at siedler25.org)
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "ai/advai/OpeningPlan.h"
#include "helpers/EnumRange.h"
#include "gameTypes/GameTypesOutput.h"
#include "gameTypes/Inventory.h"
#include "gameData/BuildingConsts.h"
#include <boost/test/unit_test.hpp>
#include <initializer_list>
#include <utility>

using namespace advai;

namespace {
Inventory makeInventory(std::initializer_list<std::pair<GoodType, unsigned>> goods,
                        std::initializer_list<std::pair<Job, unsigned>> people)
{
    Inventory inventory;
    inventory.clear();
    for(const auto& good : goods)
        inventory.add(good.first, good.second);
    for(const auto& job : people)
        inventory.add(job.first, job.second);
    return inventory;
}

// Relevant part of the start wares, see nobHQ::addStartWares
Inventory veryLowWares()
{
    return makeInventory({{GoodType::Boards, 11},
                          {GoodType::Stones, 17},
                          {GoodType::Wood, 6},
                          {GoodType::Axe, 1},
                          {GoodType::Shovel, 1},
                          {GoodType::Hammer, 4},
                          {GoodType::Tongs, 1},
                          {GoodType::Crucible, 1},
                          {GoodType::IronOre, 4},
                          {GoodType::Coal, 4}},
                         {{Job::Helper, 13},
                          {Job::Woodcutter, 2},
                          {Job::Carpenter, 1},
                          {Job::Forester, 1},
                          {Job::Stonemason, 1},
                          {Job::Private, 13}});
}
Inventory lowWares()
{
    return makeInventory({{GoodType::Boards, 22},
                          {GoodType::Stones, 34},
                          {GoodType::Wood, 12},
                          {GoodType::Axe, 3},
                          {GoodType::Saw, 1},
                          {GoodType::Shovel, 2},
                          {GoodType::Hammer, 8},
                          {GoodType::Crucible, 2},
                          {GoodType::IronOre, 8},
                          {GoodType::Coal, 8}},
                         {{Job::Helper, 26},
                          {Job::Woodcutter, 4},
                          {Job::Carpenter, 2},
                          {Job::Forester, 2},
                          {Job::Stonemason, 2},
                          {Job::Metalworker, 1},
                          {Job::Private, 26}});
}
Inventory normalWares()
{
    return makeInventory({{GoodType::Boards, 44},
                          {GoodType::Stones, 68},
                          {GoodType::Wood, 24},
                          {GoodType::Axe, 6},
                          {GoodType::Saw, 2},
                          {GoodType::Shovel, 4},
                          {GoodType::Hammer, 16},
                          {GoodType::Crucible, 4},
                          {GoodType::IronOre, 16},
                          {GoodType::Coal, 16}},
                         {{Job::Helper, 52},
                          {Job::Woodcutter, 8},
                          {Job::Carpenter, 4},
                          {Job::Forester, 4},
                          {Job::Stonemason, 4},
                          {Job::Metalworker, 2},
                          {Job::Private, 46}});
}
} // namespace

BOOST_AUTO_TEST_SUITE(AdvancedAIOpeningPlan)

BOOST_AUTO_TEST_CASE(MaxWorkersCountsToolsAndHelpers)
{
    const Inventory inventory =
      makeInventory({{GoodType::Axe, 3}, {GoodType::Saw, 5}}, {{Job::Helper, 4}, {Job::Woodcutter, 2}});
    BOOST_TEST(maxWorkers(inventory, Job::Woodcutter) == 5); // Limited by axes
    BOOST_TEST(maxWorkers(inventory, Job::Carpenter) == 4);  // Limited by helpers
    BOOST_TEST(maxWorkers(inventory, Job::Fisher) == 0);     // No tool
    BOOST_TEST(maxWorkers(inventory, Job::Miller) == 4);     // Doesn't need a tool
    BOOST_TEST(maxWorkers(inventory, Job::Helper) == 4);
    BOOST_TEST(maxWorkers(inventory, Job::Private) == 0); // Can't be trained from tools
}

BOOST_AUTO_TEST_CASE(WoodChainScalesWithStartWares)
{
    const OpeningPlan veryLow = computeOpeningPlan(veryLowWares(), {});
    BOOST_TEST(veryLow.target[BuildingType::Sawmill] == 1);
    BOOST_TEST(veryLow.target[BuildingType::Woodcutter] == 2);

    // Same as the best human openings with low wares
    const OpeningPlan low = computeOpeningPlan(lowWares(), {});
    BOOST_TEST(low.target[BuildingType::Sawmill] == 3);
    BOOST_TEST(low.target[BuildingType::Woodcutter] == 6);

    const OpeningPlan normal = computeOpeningPlan(normalWares(), {});
    BOOST_TEST(normal.target[BuildingType::Sawmill] == 3);
    BOOST_TEST(normal.target[BuildingType::Woodcutter] == 6);
}

BOOST_AUTO_TEST_CASE(MakesToolsAndStonesOnlyIfShort)
{
    for(const Inventory& inventory : {veryLowWares(), lowWares()})
    {
        const OpeningPlan plan = computeOpeningPlan(inventory, {});
        BOOST_TEST(plan.target[BuildingType::Ironsmelter] == 1);
        BOOST_TEST(plan.target[BuildingType::Metalworks] == 1);
        BOOST_TEST(plan.target[BuildingType::Quarry] == 1);
    }
    const OpeningPlan normal = computeOpeningPlan(normalWares(), {});
    BOOST_TEST(normal.target[BuildingType::Ironsmelter] == 0);
    BOOST_TEST(normal.target[BuildingType::Metalworks] == 0);
    BOOST_TEST(normal.target[BuildingType::Quarry] == 0);

    // Without ore the metalworks would be useless
    Inventory noOre = lowWares();
    noOre.remove(GoodType::IronOre, noOre[GoodType::IronOre]);
    BOOST_TEST(computeOpeningPlan(noOre, {}).target[BuildingType::Metalworks] == 0);
}

BOOST_AUTO_TEST_CASE(PlanIsConsistentAndStartsWithAffordableSawmill)
{
    for(const Inventory& inventory : {veryLowWares(), lowWares(), normalWares()})
    {
        const OpeningPlan plan = computeOpeningPlan(inventory, {});
        BOOST_TEST_REQUIRE(plan.order.size() >= 3u);
        BOOST_TEST(plan.order[0] == BuildingType::Sawmill);
        unsigned boards = 0;
        for(unsigned i = 0; i < 3; i++)
            boards += BUILDING_COSTS[plan.order[i]].boards;
        BOOST_TEST(boards <= inventory[GoodType::Boards]);

        helpers::EnumArray<int, BuildingType> counts{};
        for(const BuildingType bld : plan.order)
            ++counts[bld];
        for(const auto bld : helpers::enumRange<BuildingType>())
            BOOST_TEST(counts[bld] == plan.target[bld]);
    }
}

BOOST_AUTO_TEST_CASE(RespectsSurroundings)
{
    OpeningSurroundings smallMap;
    smallMap.smallMap = true;
    BOOST_TEST(computeOpeningPlan(normalWares(), smallMap).target[BuildingType::Sawmill] == 1);

    OpeningSurroundings fewTrees;
    fewTrees.trees = 20;
    BOOST_TEST(computeOpeningPlan(normalWares(), fewTrees).target[BuildingType::Sawmill] == 2);
    fewTrees.trees = 0;
    fewTrees.minSawmills = 1;
    BOOST_TEST(computeOpeningPlan(normalWares(), fewTrees).target[BuildingType::Sawmill] == 1);
}

// With a lot of time until the first attack, wood is worth more than anything else
BOOST_AUTO_TEST_CASE(PlansOneForesterPerWoodUnitIfEnemyIsFar)
{
    OpeningSurroundings farEnemy;
    farEnemy.earlyForesters = 3;
    for(const Inventory& inventory : {lowWares(), normalWares()})
    {
        const OpeningPlan plan = computeOpeningPlan(inventory, farEnemy);
        BOOST_TEST(plan.target[BuildingType::Forester] > 1);
        BOOST_TEST(plan.target[BuildingType::Forester] <= 3);
        BOOST_TEST(plan.target[BuildingType::Forester] <= maxWorkers(inventory, Job::Forester));
        BOOST_TEST(plan.target[BuildingType::Forester] <= plan.target[BuildingType::Woodcutter]);
    }
}

// Without food the first mines stop after a few minutes
BOOST_AUTO_TEST_CASE(PlansHunterIfFoodIsShort)
{
    Inventory inventory = veryLowWares();
    inventory.add(GoodType::Bread, 2);
    BOOST_TEST(computeOpeningPlan(inventory, {}).target[BuildingType::Hunter] == 0);

    inventory.add(Job::Hunter, 1);
    const OpeningPlan plan = computeOpeningPlan(inventory, {});
    BOOST_TEST(plan.target[BuildingType::Hunter] == 1);
    // Boards are still more important
    BOOST_TEST_REQUIRE(!plan.order.empty());
    BOOST_TEST(plan.order.front() == BuildingType::Sawmill);

    OpeningSurroundings noEarlyHunter;
    noEarlyHunter.earlyHunter = false;
    BOOST_TEST(computeOpeningPlan(inventory, noEarlyHunter).target[BuildingType::Hunter] == 0);

    inventory.add(GoodType::Fish, 20);
    BOOST_TEST(computeOpeningPlan(inventory, {}).target[BuildingType::Hunter] == 0);
}

BOOST_AUTO_TEST_CASE(StartsWithTwoSawmillsEvenWithFewTrees)
{
    OpeningSurroundings fewTrees;
    fewTrees.trees = 0;
    for(const Inventory& inventory : {lowWares(), normalWares()})
    {
        const OpeningPlan plan = computeOpeningPlan(inventory, fewTrees);
        BOOST_TEST(plan.target[BuildingType::Sawmill] == 2);
        BOOST_TEST_REQUIRE(plan.order.size() >= 2u);
        BOOST_TEST(plan.order[0] == BuildingType::Sawmill);
        BOOST_TEST(plan.order[1] == BuildingType::Sawmill);
        // Without trees there is no need for more woodcutters
        BOOST_TEST(plan.target[BuildingType::Woodcutter] == 2);
    }
    // Only as many as can be staffed
    BOOST_TEST(computeOpeningPlan(veryLowWares(), fewTrees).target[BuildingType::Sawmill]
               <= maxWorkers(veryLowWares(), Job::Carpenter));

    fewTrees.smallMap = true;
    BOOST_TEST(computeOpeningPlan(normalWares(), fewTrees).target[BuildingType::Sawmill] == 1);
}

BOOST_AUTO_TEST_CASE(EmptyInventoryGivesEmptyPlan)
{
    BOOST_TEST(computeOpeningPlan(makeInventory({}, {}), {}).order.empty());
}

BOOST_AUTO_TEST_SUITE_END()
