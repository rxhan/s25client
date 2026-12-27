// Eröffnungsplan der AdvancedAI – siehe OpeningPlan.h.
// SPDX-License-Identifier: GPL-2.0-or-later

#include "OpeningPlan.h"
#include "gameTypes/Inventory.h"
#include "gameData/BuildingConsts.h"
#include "gameData/JobConsts.h"
#include <algorithm>

namespace advai {

namespace {
    /// So viele Holz-Einheiten (1 Sägewerk + 2 Holzfäller) soll die Wirtschaft in
    /// der Eröffnung höchstens bekommen, auch wenn der Bestand mehr hergäbe.
    constexpr int kMaxWoodUnits = 3;
    /// Auf so viele Einheiten soll das Werkzeug für den weiteren Ausbau reichen.
    constexpr int kWoodUnitsForGrowth = 4;
    /// Bäume je Holz-Einheit, damit die Holzfäller nicht sofort leerlaufen.
    constexpr int kTreesPerWoodUnit = 10;
    /// Unterhalb dieses Steinvorrats gehört ein Steinbruch zur Eröffnung.
    constexpr int kLowStones = 40;
    /// Mit weniger Nahrung stehen die ersten Bergwerke bald still.
    constexpr unsigned kLowFood = 10;

    int boardsOf(BuildingType bt) { return BUILDING_COSTS[bt].boards; }
} // namespace

int maxWorkers(const Inventory& inventory, Job job)
{
    const int helpers = static_cast<int>(inventory[Job::Helper]);
    if(job == Job::Helper)
        return helpers;
    const int workers = static_cast<int>(inventory[job]);
    const auto& tool = JOB_CONSTS[job].tool;
    if(!tool)
        return workers;
    if(*tool == GoodType::Nothing)
        return workers + helpers;
    return workers + std::min(helpers, static_cast<int>(inventory[*tool]));
}

OpeningPlan computeOpeningPlan(const Inventory& inventory, const OpeningSurroundings& surroundings)
{
    const int saws = maxWorkers(inventory, Job::Carpenter);
    const int cutters = maxWorkers(inventory, Job::Woodcutter);
    const int foresters = maxWorkers(inventory, Job::Forester);

    // Stämme werden im ersten Sägewerk zu Brettern -> zählen als künftige Bretter.
    const int boardBudget = static_cast<int>(inventory[GoodType::Boards] + inventory[GoodType::Wood]);
    const int boardsPerUnit =
      boardsOf(BuildingType::Sawmill) + 2 * boardsOf(BuildingType::Woodcutter) + boardsOf(BuildingType::Forester);

    const int unitCap = surroundings.smallMap ? 1 : kMaxWoodUnits;
    const int possibleUnits = std::min({unitCap, saws, (cutters + 1) / 2, boardBudget / boardsPerUnit});
    const int woodUnits =
      std::max(1, std::min(possibleUnits, static_cast<int>(surroundings.trees) / kTreesPerWoodUnit));
    const int extraSawmills = std::min(possibleUnits, surroundings.minSawmills) - woodUnits;

    OpeningPlan plan;
    const auto add = [&plan](BuildingType bt, bool possible = true) {
        if(!possible)
            return;
        plan.order.push_back(bt);
        ++plan.target[bt];
    };

    // Holzkette zuerst: ohne Bretter steht alles andere still. Das Sägewerk vor
    // den Holzfällern: es verarbeitet gleich die mitgebrachten Stämme und braucht
    // einen der knappen größeren Bauplätze.
    for(int unit = 0; unit < woodUnits; ++unit)
    {
        add(BuildingType::Sawmill, plan.target[BuildingType::Sawmill] < saws);
        for(int i = 0; unit == 0 && i < extraSawmills; ++i)
            add(BuildingType::Sawmill);
        add(BuildingType::Woodcutter, plan.target[BuildingType::Woodcutter] < cutters);
        add(BuildingType::Woodcutter, plan.target[BuildingType::Woodcutter] < cutters);
        add(BuildingType::Forester,
            plan.target[BuildingType::Forester] < std::min(foresters, surroundings.earlyForesters));
        // Zwischendurch Land nehmen, sonst fehlt bald der Platz zum Bauen.
        add(BuildingType::Barracks, inventory[Job::Private] > 0);
    }

    const unsigned food = inventory[GoodType::Fish] + inventory[GoodType::Meat] + inventory[GoodType::Bread];
    add(BuildingType::Hunter, surroundings.earlyHunter && food < kLowFood && maxWorkers(inventory, Job::Hunter) > 0);

    if(inventory[GoodType::Stones] < static_cast<unsigned>(kLowStones))
        add(BuildingType::Quarry, maxWorkers(inventory, Job::Stonemason) > 0);
    add(BuildingType::Forester, foresters > plan.target[BuildingType::Forester] && surroundings.earlyForesters == 0);

    // Fehlt Werkzeug für den weiteren Ausbau der Holzkette? Dann das mitgebrachte
    // Erz und die Kohle zu Werkzeug machen, statt auf den Bergbau zu warten.
    const int growthUnits = surroundings.smallMap ? 1 : kWoodUnitsForGrowth;
    const int missingTools = std::max(0, growthUnits - saws) + std::max(0, 2 * growthUnits - cutters);
    const int meltableIron =
      std::min(static_cast<int>(inventory[GoodType::IronOre]), static_cast<int>(inventory[GoodType::Coal]));
    const bool canSmelt = meltableIron > 0 && maxWorkers(inventory, Job::IronFounder) > 0;
    const bool hasIron = inventory[GoodType::Iron] > 0;
    if(missingTools > 0 && (canSmelt || hasIron) && maxWorkers(inventory, Job::Metalworker) > 0)
    {
        add(BuildingType::Ironsmelter, canSmelt);
        add(BuildingType::Metalworks);
    }

    return plan;
}

} // namespace advai
