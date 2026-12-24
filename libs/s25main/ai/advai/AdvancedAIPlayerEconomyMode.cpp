// AdvancedAIPlayer – Angriffe im Wirtschaftsmodus, s. EconomyAttack.h.
// SPDX-License-Identifier: GPL-2.0-or-later

#include "AIParams.h"
#include "AdvancedAIPlayer.h"
#include "EconomyModeHandler.h"
#include "EventManager.h"
#include "FOWObjects.h"
#include "GlobalGameSettings.h"
#include "addons/const_addons.h"
#include "ai/AIInterface.h"
#include "buildings/noBaseBuilding.h"
#include "buildings/nobMilitary.h"
#include "buildings/nobUsual.h"
#include "figures/nofPassiveSoldier.h"
#include "helpers/EnumRange.h"
#include "helpers/containerUtils.h"
#include "world/GameWorldBase.h"
#include "gameTypes/Inventory.h"
#include "gameData/BuildingProperties.h"
#include "gameData/MilitaryConsts.h"
#include "gameData/ToolConsts.h"
#include <algorithm>
#include <climits>
#include <cstdlib>
#include <iostream>
#include <numeric>

namespace advai {

bool AdvancedAIPlayer::allowsAttackTactics() const
{
    const AIParams& P = AIParams::get();
    if(ggs.objective != GameObjective::EconomyMode || P.playerEconomyAttack[playerId] > 0)
        return true;
    if(P.playerEconomyAttack[playerId] < 0)
        return false;
    // Über jeden Angriff entscheidet attackForEconomy. Die Taktik richtet sich in langen Partien trotzdem nach
    // dem Gegner: Wer nur aufbaut, wird selbst zum Ziel
    const EconomyModeHandler* economyMode = gwb.getEconHandler();
    return !economyMode || economyMode->isInfinite()
           || economyMode->GetEndFrame() >= static_cast<unsigned>(std::max(0, P.economyTacticMinutes)) * 1200;
}

bool AdvancedAIPlayer::preparesAttacks() const
{
    constexpr unsigned kMinGF = 30 * 1200;
    const EconomyModeHandler* economyMode = gwb.getEconHandler();
    if(!economyMode || !profile_.attack)
        return profile_.attack;
    return economyMode->isInfinite() || currentGF_ + kMinGF < economyMode->GetEndFrame();
}

bool AdvancedAIPlayer::allowsSeaAttacks() const
{
    if(ggs.objective != GameObjective::EconomyMode || AIParams::get().playerEconomyAttack[playerId] > 0)
        return profile_.attack;
    return isSuperior();
}

void AdvancedAIPlayer::updateEconomyGoals()
{
    const AIParams& P = AIParams::get();
    const EconomyModeHandler* economyMode = gwb.getEconHandler();
    economyGoals_ = {};
    expandsForGoals_ = false;
    if(ggs.objective != GameObjective::EconomyMode || !economyMode || economyMode->isOver()
       || P.playerEconomyGoals[playerId] == 0)
        return;
    boost::optional<unsigned> minutesLeft;
    if(!economyMode->isInfinite())
        minutesLeft = (economyMode->GetEndFrame() - std::min(currentGF_, economyMode->GetEndFrame())) / 1200;
    economyGoals_ = planEconomyGoals(economyMode->GetGoodTypesToCollect(), minutesLeft,
                                     static_cast<unsigned>(std::max(0, P.economyGoalsStopMinutes)),
                                     static_cast<unsigned>(std::max(0, P.economyGoalsSoldierStopMinutes)));
    // Der Grundausbau geht vor, er trägt auch die gesuchten Waren
    const auto lastMinutes = static_cast<unsigned>(std::max(0, P.economyGoalsLastMinutes));
    const boost::optional<unsigned> strength = strengthPercent();
    expandsForGoals_ = openingPlaced_ && numEconomy() >= P.economyGoalsFrom
                       && (lastMinutes == 0 || !minutesLeft || *minutesLeft <= lastMinutes)
                       && (!strength || static_cast<int>(*strength) >= P.economyGoalsMinStrength);
    if(!expandsForGoals_)
        economyGoals_.extra = {};
}

void AdvancedAIPlayer::pauseForEconomyGoals()
{
    // Nach der Wertung darf weitergespielt werden, dann laufen die Betriebe wieder
    helpers::erase_if(pausedForGoals_, [&](const MapPoint pt) {
        const auto* building = gwb.GetSpecObj<nobUsual>(pt);
        if(!building || building->GetPlayer() != playerId)
            return true;
        if(economyGoals_.paused[building->GetBuildingType()])
            return false;
        if(building->IsProductionDisabled())
            aii.SetProductionEnabled(pt, true);
        return true;
    });
    for(const BuildingType type : helpers::enumRange<BuildingType>())
    {
        if(!economyGoals_.paused[type] || type == BuildingType::Armory || type == BuildingType::Metalworks
           || type == BuildingType::Shipyard)
            continue;
        for(const nobUsual* workplace : aii.GetBuildings(type))
        {
            if(!workplace->IsProductionDisabled())
                aii.SetProductionEnabled(workplace->GetPos(), false);
            if(!helpers::contains(pausedForGoals_, workplace->GetPos()))
                pausedForGoals_.push_back(workplace->GetPos());
        }
    }
}

bool AdvancedAIPlayer::collectsTools() const
{
    if(!expandsForGoals_)
        return false;
    for(const Tool tool : helpers::enumRange<Tool>())
        if(economyGoals_.collected[TOOL_TO_GOOD[tool]])
            return true;
    return false;
}

void AdvancedAIPlayer::addCollectedTools(helpers::EnumArray<int, Tool>& demand) const
{
    const int count = AIParams::get().economyGoalsTools;
    if(!expandsForGoals_ && !economyGoals_.onlyCollectedTools)
        return;
    for(const Tool tool : helpers::enumRange<Tool>())
    {
        if(economyGoals_.collected[TOOL_TO_GOOD[tool]])
            demand[tool] += count;
        else if(economyGoals_.onlyCollectedTools)
            demand[tool] = 0;
    }
}

bool AdvancedAIPlayer::attackForEconomy()
{
    const EconomyModeHandler* economyMode = gwb.getEconHandler();
    if(AIParams::get().playerEconomyAttack[playerId] < 0 || !economyMode || economyMode->isOver()
       || ggs.isEnabled(AddonId::PEACEFULMODE))
        return false;

    const GoodImportance importance = rateGoods(economyMode->GetGoodTypesToCollect());
    const nobBaseMilitary* best = nullptr;
    int bestValue = 0;
    unsigned bestAttackers = 0;
    const std::vector<const nobBaseMilitary*> targets = findLandTargets();
    numLandTargets_ = targets.size();
    for(const nobBaseMilitary* target : targets)
    {
        const EconomyAttack attack = assessEconomyAttack(*target, importance);
        const int value = rateEconomyAttack(attack);
        if(std::getenv("RTTR_AI_DEBUG"))
            std::cerr << "[ecoattack] p=" << static_cast<int>(playerId) << " min=" << currentGF_ / 1200
                      << " left=" << (attack.minutesLeft ? static_cast<int>(*attack.minutesLeft) : -1)
                      << " warehouses=" << attack.warehouses << " workplaces=" << attack.workplaces
                      << " resources=" << attack.resourceSpots << " n=" << attack.attackers << " vs "
                      << attack.defenders << " str=" << attack.attackStrength << "/" << attack.defenceStrength
                      << " counter=" << attack.counterStrength << " home=" << attack.homeStrength
                      << " pct=" << (attack.strengthPercent ? static_cast<int>(*attack.strengthPercent) : -1) << " -> "
                      << value << "\n";
        if(value > bestValue)
        {
            best = target;
            bestValue = value;
            bestAttackers = attack.attackers;
        }
    }
    if(!best || !aii.Attack(best->GetPos(), bestAttackers, true))
        return false;
    lastAttackGF_ = lastContactGF_ = currentGF_;
    return true;
}

EconomyAttack AdvancedAIPlayer::assessEconomyAttack(const nobBaseMilitary& target,
                                                    const GoodImportance& importance) const
{
    constexpr unsigned kGFPerMinute = 1200;
    constexpr unsigned kGFPerField = 20;
    constexpr unsigned kFightGF = 2 * kGFPerMinute;

    EconomyAttack attack;
    attack.strengthPercent = strengthPercent();
    const EconomyModeHandler& economyMode = *gwb.getEconHandler();
    const auto isCollected = [&](GoodType good) {
        return helpers::contains(economyMode.GetGoodTypesToCollect(), good) ? 1u : 0u;
    };
    attack.goodsPerSoldier = isCollected(GoodType::Beer) + isCollected(GoodType::Sword);

    // --- Kampf: nur so viele losschicken, wie sicher gewinnen und das Gebäude danach halten ---
    const std::vector<unsigned> strengths = attackerStrengths(target);
    if(strengths.empty())
        return attack;
    if(BuildingProperties::IsMilitary(target.GetBuildingType()))
    {
        for(const nofPassiveSoldier& soldier : static_cast<const nobMilitary&>(target).GetTroops())
        {
            ++attack.defenders;
            attack.defenceStrength += soldierStrength(soldier.GetRank());
        }
    } else if(target.DefendersAvailable())
    {
        // Besatzung nicht sichtbar: nur mit einer großen Gruppe versuchen
        constexpr unsigned kMinAttackers = 10;
        const unsigned total = std::accumulate(strengths.begin(), strengths.end(), 0u);
        attack.defenders = strengths.size() / 2;
        attack.defenceStrength = strengths.size() < kMinAttackers ? total : total / 2;
    }
    const unsigned wantedAttackers = attack.defenders + 2;
    while(attack.attackers < strengths.size()
          && (attack.attackers < wantedAttackers || attack.attackStrength < 2 * attack.defenceStrength))
        attack.attackStrength += strengths[attack.attackers++];

    // --- Gegenschlag: Wer könnte die Gebäude angreifen, aus denen die Soldaten kommen? ---
    unsigned distance = UINT_MAX;
    std::vector<const nobBaseMilitary*> threats;
    for(const nobBaseMilitary* own : gwb.LookForMilitaryBuildings(target.GetPos(), 2))
    {
        if(own->GetPlayer() != playerId || !BuildingProperties::IsMilitary(own->GetBuildingType()))
            continue;
        const auto& ownMilitary = static_cast<const nobMilitary&>(*own);
        distance = std::min(distance, gwb.CalcDistance(own->GetPos(), target.GetPos()));
        for(const nofPassiveSoldier& soldier : ownMilitary.GetTroops())
            attack.homeStrength += soldierStrength(soldier.GetRank());
        if(ownMilitary.GetNumSoldiersForAttack(target.GetPos()) == 0)
            continue;
        for(const nobBaseMilitary* enemy : gwb.LookForMilitaryBuildings(own->GetPos(), 2))
        {
            if(enemy != &target && enemy->GetPlayer() != playerId && aii.IsPlayerAttackable(enemy->GetPlayer())
               && BuildingProperties::IsMilitary(enemy->GetBuildingType()) && aii.IsVisible(enemy->GetPos())
               && gwb.CalcDistance(own->GetPos(), enemy->GetPos()) < BASE_ATTACKING_DISTANCE
               && !helpers::contains(threats, enemy))
                threats.push_back(enemy);
        }
    }
    attack.homeStrength -= std::min(attack.homeStrength, attack.attackStrength);
    for(const nobBaseMilitary* enemy : threats)
    {
        // Einer bleibt immer zurück
        unsigned strength = 0, weakest = UINT_MAX;
        for(const nofPassiveSoldier& soldier : static_cast<const nobMilitary*>(enemy)->GetTroops())
        {
            strength += soldierStrength(soldier.GetRank());
            weakest = std::min(weakest, soldierStrength(soldier.GetRank()));
        }
        attack.counterStrength += strength - std::min(strength, weakest);
    }

    // --- Restzeit nach dem Kampf ---
    if(!economyMode.isInfinite())
    {
        const unsigned capturedGF = currentGF_ + distance * kGFPerField + kFightGF;
        if(capturedGF >= economyMode.GetEndFrame())
        {
            attack.attackers = 0;
            return attack;
        }
        attack.minutesLeft = (economyMode.GetEndFrame() - capturedGF) / kGFPerMinute;
    }

    // --- Was der Gegner auf dem Land verliert, das nur dieses Gebäude hält ---
    const unsigned owner = target.GetPlayer();
    if(!BuildingProperties::IsMilitary(target.GetBuildingType()))
        ++attack.warehouses;
    const auto neighbours = gwb.LookForMilitaryBuildings(target.GetPos(), 3);
    for(const MapPoint pt : gwb.GetPointsInRadius(target.GetPos(), target.GetMilitaryRadius()))
    {
        // Im Nebel zählt, was dort zuletzt zu sehen war
        const MapNode& node = gwb.GetNode(pt);
        const bool isVisible = aii.IsVisible(pt);
        if((isVisible ? node.owner : node.fow[playerId].owner) != owner + 1)
            continue;
        const bool isHeldByOther = helpers::contains_if(neighbours, [&](const nobBaseMilitary* other) {
            return other != &target && other->GetPlayer() == owner && aii.IsVisible(other->GetPos())
                   && gwb.CalcDistance(other->GetPos(), pt) <= other->GetMilitaryRadius();
        });
        if(isHeldByOther)
            continue;
        boost::optional<BuildingType> building;
        if(isVisible)
        {
            const auto* object = gwb.GetSpecObj<noBaseBuilding>(pt);
            if(object && object->GetGOT() != GO_Type::Buildingsite)
                building = object->GetBuildingType();
        } else if(node.fow[playerId].object && node.fow[playerId].object->GetType() == FoW_Type::Building)
            building = static_cast<const fowBuilding&>(*node.fow[playerId].object).GetBuildingType();
        if(building && pt != target.GetPos())
        {
            if(BuildingProperties::IsWareHouse(*building))
                ++attack.warehouses;
            else
                attack.workplaces += rateWorkplace(*building, importance);
        }
        switch(aii.GetSubsurfaceResource(pt))
        {
            case AISubSurfaceResource::Coal: attack.resourceSpots += importance[GoodType::Coal]; break;
            case AISubSurfaceResource::Ironore: attack.resourceSpots += importance[GoodType::IronOre]; break;
            case AISubSurfaceResource::Gold: attack.resourceSpots += importance[GoodType::Gold]; break;
            case AISubSurfaceResource::Granite: attack.resourceSpots += importance[GoodType::Stones]; break;
            default: break;
        }
    }
    return attack;
}

} // namespace advai
