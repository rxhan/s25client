// Wirtschaft im Wirtschaftsmodus – siehe EconomyGoals.h.
// SPDX-License-Identifier: GPL-2.0-or-later

#include "EconomyGoals.h"
#include "ProductionData.h"
#include "helpers/EnumRange.h"
#include "gameData/ToolConsts.h"
#include <algorithm>

namespace advai {

namespace {
    /// Neue Betriebe müssen erst gebaut, besetzt und beliefert werden
    constexpr unsigned kMinutesToPayOff = 15;
    /// So lange braucht eine Ware bis zum nächsten Betrieb und durch ihn hindurch
    constexpr unsigned kMinutesPerStep = 3;
    /// Neue Baustellen werden in dieser Zeit nicht mehr fertig
    constexpr unsigned kMinutesToBuild = 8;

    struct ExtraWorkplace
    {
        GoodType good;
        BuildingType building;
        int count;
    };
    // Vorstufen stehen mit dabei, damit sie den übrigen Ketten nichts wegnehmen
    constexpr ExtraWorkplace extraWorkplaces[] = {
      {GoodType::Water, BuildingType::Well, 2},
      {GoodType::Boat, BuildingType::Shipyard, 1},
      {GoodType::Wood, BuildingType::Woodcutter, 3},
      {GoodType::Wood, BuildingType::Forester, 1},
      {GoodType::Stones, BuildingType::Quarry, 1},
      {GoodType::Fish, BuildingType::Fishery, 2},
      {GoodType::Meat, BuildingType::Hunter, 1},
      {GoodType::Meat, BuildingType::PigFarm, 1},
      {GoodType::Meat, BuildingType::Slaughterhouse, 1},
      {GoodType::Meat, BuildingType::Farm, 1},
      {GoodType::Meat, BuildingType::Well, 1},
      {GoodType::Ham, BuildingType::PigFarm, 1},
      {GoodType::Ham, BuildingType::Farm, 1},
      {GoodType::Ham, BuildingType::Well, 1},
      {GoodType::Grain, BuildingType::Farm, 1},
      {GoodType::Flour, BuildingType::Farm, 1},
      {GoodType::Flour, BuildingType::Mill, 1},
      {GoodType::Bread, BuildingType::Farm, 1},
      {GoodType::Bread, BuildingType::Mill, 1},
      {GoodType::Bread, BuildingType::Bakery, 1},
      {GoodType::Bread, BuildingType::Well, 1},
      {GoodType::Beer, BuildingType::Farm, 1},
      {GoodType::Beer, BuildingType::Brewery, 1},
      {GoodType::Beer, BuildingType::Well, 1},
      {GoodType::Coal, BuildingType::CoalMine, 1},
      {GoodType::IronOre, BuildingType::IronMine, 1},
      {GoodType::Iron, BuildingType::CoalMine, 1},
      {GoodType::Iron, BuildingType::IronMine, 1},
      {GoodType::Iron, BuildingType::Ironsmelter, 1},
      {GoodType::Gold, BuildingType::GoldMine, 1},
      {GoodType::Coins, BuildingType::GoldMine, 1},
      // Leder- und Weinwirtschaft (Addons)
      {GoodType::Skins, BuildingType::Farm, 1},
      {GoodType::Skins, BuildingType::Well, 1},
      {GoodType::Skins, BuildingType::PigFarm, 1},
      {GoodType::Skins, BuildingType::Skinner, 1},
      {GoodType::Leather, BuildingType::Farm, 1},
      {GoodType::Leather, BuildingType::Well, 1},
      {GoodType::Leather, BuildingType::PigFarm, 1},
      {GoodType::Leather, BuildingType::Skinner, 1},
      {GoodType::Leather, BuildingType::Tannery, 1},
      {GoodType::Armor, BuildingType::Farm, 1},
      {GoodType::Armor, BuildingType::Well, 1},
      {GoodType::Armor, BuildingType::PigFarm, 1},
      {GoodType::Armor, BuildingType::Skinner, 1},
      {GoodType::Armor, BuildingType::Tannery, 1},
      {GoodType::Armor, BuildingType::LeatherWorks, 1},
      {GoodType::Grapes, BuildingType::Well, 1},
      {GoodType::Grapes, BuildingType::Vineyard, 2},
      {GoodType::Wine, BuildingType::Well, 1},
      {GoodType::Wine, BuildingType::Vineyard, 2},
      {GoodType::Wine, BuildingType::Winery, 1},
    };

    bool makesSoldiersStronger(BuildingType type)
    {
        return type == BuildingType::Armory || type == BuildingType::Brewery || type == BuildingType::Mint
               || type == BuildingType::Ironsmelter;
    }

    bool isFood(GoodType good) { return good == GoodType::Fish || good == GoodType::Meat || good == GoodType::Bread; }

    bool usesGood(BuildingType type, GoodType good)
    {
        const ChainInfo& chain = chainOf(type);
        // Davon braucht jeder Betrieb nur wenig, der Vorrat reicht dafür
        if(good == GoodType::Boards)
            return type == BuildingType::Shipyard;
        return (chain.isMine && isFood(good))
               || std::find(chain.inputs.begin(), chain.inputs.end(), good) != chain.inputs.end();
    }

    using GoodSet = helpers::EnumArray<bool, GoodType>;

    bool producesAnyOf(BuildingType type, const GoodSet& goods)
    {
        if(type == BuildingType::Metalworks)
        {
            for(const Tool tool : helpers::enumRange<Tool>())
                if(goods[TOOL_TO_GOOD[tool]])
                    return true;
            return false;
        }
        const ChainInfo& chain = chainOf(type);
        return chain.producesGood && goods[chain.output];
    }

    /// Alle Waren, aus denen in der Restzeit noch eine gesuchte Ware wird, einschließlich dieser selbst
    GoodSet findUsefulGoods(const GoodSet& collected, unsigned minutesLeft)
    {
        GoodSet useful = collected;
        for(unsigned steps = minutesLeft / kMinutesPerStep; steps > 0; --steps)
        {
            const GoodSet previous = useful;
            for(const BuildingType type : helpers::enumRange<BuildingType>())
            {
                if(!producesAnyOf(type, previous))
                    continue;
                for(const GoodType good : helpers::enumRange<GoodType>())
                    useful[good] = useful[good] || usesGood(type, good);
            }
            if(useful == previous)
                break;
        }
        return useful;
    }
} // namespace

EconomyGoals planEconomyGoals(const std::vector<GoodType>& goodsToCollect, std::optional<unsigned> minutesLeft,
                              unsigned stopMinutes, unsigned soldierStopMinutes)
{
    EconomyGoals goals;
    for(const GoodType good : goodsToCollect)
        goals.collected[good] = true;

    if(!minutesLeft || *minutesLeft >= kMinutesToPayOff)
    {
        for(const ExtraWorkplace& extra : extraWorkplaces)
            if(goals.collected[extra.good])
                goals.extra[extra.building] += extra.count;
    }
    if(!minutesLeft || *minutesLeft > stopMinutes)
        return goals;

    const GoodSet useful = findUsefulGoods(goals.collected, *minutesLeft);
    for(const BuildingType type : helpers::enumRange<BuildingType>())
    {
        if(producesAnyOf(type, useful))
            continue;
        // Ohne neue Soldaten und Beförderungen wird man leicht zum Ziel: nur für gesuchte Waren selbst und nur kurz
        const bool isForSoldiers = makesSoldiersStronger(type);
        if(isForSoldiers && *minutesLeft > soldierStopMinutes)
            continue;
        const GoodSet& needed = isForSoldiers ? goals.collected : useful;
        for(const GoodType good : helpers::enumRange<GoodType>())
        {
            if(needed[good] && usesGood(type, good))
                goals.paused[type] = true;
        }
    }
    goals.keepCoins = *minutesLeft <= soldierStopMinutes && goals.collected[GoodType::Coins];
    goals.keepArmor = *minutesLeft <= soldierStopMinutes && goals.collected[GoodType::Armor];
    goals.stopBuilding =
      *minutesLeft <= kMinutesToBuild && (goals.collected[GoodType::Boards] || goals.collected[GoodType::Stones]);
    goals.onlyCollectedTools = producesAnyOf(BuildingType::Metalworks, goals.collected);
    return goals;
}

} // namespace advai
