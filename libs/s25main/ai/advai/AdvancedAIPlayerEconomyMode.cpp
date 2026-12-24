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
           || economyMode->getEndFrame() >= static_cast<unsigned>(std::max(0, P.economyTacticMinutes)) * 1200;
}

bool AdvancedAIPlayer::preparesAttacks() const
{
    constexpr unsigned kMinGF = 30 * 1200;
    const EconomyModeHandler* economyMode = gwb.getEconHandler();
    if(!economyMode || !profile_.attack)
        return profile_.attack;
    return economyMode->isInfinite() || currentGF_ + kMinGF < economyMode->getEndFrame();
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
    std::optional<unsigned> minutesLeft;
    if(!economyMode->isInfinite())
        minutesLeft = (economyMode->getEndFrame() - std::min(currentGF_, economyMode->getEndFrame())) / 1200;
    economyGoals_ = planEconomyGoals(economyMode->getGoodTypesToCollect(), minutesLeft,
                                     static_cast<unsigned>(std::max(0, P.economyGoalsStopMinutes)),
                                     static_cast<unsigned>(std::max(0, P.economyGoalsSoldierStopMinutes)));
    // Der Grundausbau geht vor, er trägt auch die gesuchten Waren
    const auto lastMinutes = static_cast<unsigned>(std::max(0, P.economyGoalsLastMinutes));
    const std::optional<unsigned> strength = strengthPercent();
    expandsForGoals_ = openingPlaced_ && numEconomy() >= P.economyGoalsFrom
                       && (lastMinutes == 0 || !minutesLeft || *minutesLeft <= lastMinutes)
                       && (!strength || static_cast<int>(*strength) >= P.economyGoalsMinStrength);
    if(!expandsForGoals_)
        economyGoals_.extra = {};
}

void AdvancedAIPlayer::pauseForEconomyGoals()
{
    // Nach der Wertung darf weitergespielt werden, dann laufen die Betriebe wieder
    helpers::eraseIf(pausedForGoals_, [&](const MapPoint pt) {
        const auto* building = gwb.getSpecObj<nobUsual>(pt);
        if(!building || building->getPlayer() != playerId)
            return true;
        if(economyGoals_.paused[building->getBuildingType()])
            return false;
        if(building->isProductionDisabled())
            aii.SetProductionEnabled(pt, true);
        return true;
    });
    for(const BuildingType type : helpers::enumRange<BuildingType>())
    {
        if(!economyGoals_.paused[type] || type == BuildingType::Armory || type == BuildingType::Metalworks
           || type == BuildingType::Shipyard)
            continue;
        for(const nobUsual* workplace : aii.getBuildings(type))
        {
            if(!workplace->isProductionDisabled())
                aii.SetProductionEnabled(workplace->getPos(), false);
            if(!helpers::contains(pausedForGoals_, workplace->getPos()))
                pausedForGoals_.push_back(workplace->getPos());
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

    const GoodImportance importance = rateGoods(economyMode->getGoodTypesToCollect());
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
    if(!best || !aii.Attack(best->getPos(), bestAttackers, true))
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
        return helpers::contains(economyMode.getGoodTypesToCollect(), good) ? 1u : 0u;
    };
    attack.goodsPerSoldier = isCollected(GoodType::Beer) + isCollected(GoodType::Sword);

    // --- Kampf: nur so viele losschicken, wie sicher gewinnen und das Gebäude danach halten ---
    const std::vector<unsigned> strengths = attackerStrengths(target);
    if(strengths.empty())
        return attack;
    if(BuildingProperties::isMilitary(target.getBuildingType()))
    {
        for(const nofPassiveSoldier& soldier : static_cast<const nobMilitary&>(target).getTroops())
        {
            ++attack.defenders;
            attack.defenceStrength += soldierStrength(soldier.getRank());
        }
    } else if(target.defendersAvailable())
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
    for(const nobBaseMilitary* own : gwb.lookForMilitaryBuildings(target.getPos(), 2))
    {
        if(own->getPlayer() != playerId || !BuildingProperties::isMilitary(own->getBuildingType()))
            continue;
        const auto& ownMilitary = static_cast<const nobMilitary&>(*own);
        distance = std::min(distance, gwb.calcDistance(own->getPos(), target.getPos()));
        for(const nofPassiveSoldier& soldier : ownMilitary.getTroops())
            attack.homeStrength += soldierStrength(soldier.getRank());
        if(ownMilitary.getNumSoldiersForAttack(target.getPos()) == 0)
            continue;
        for(const nobBaseMilitary* enemy : gwb.lookForMilitaryBuildings(own->getPos(), 2))
        {
            if(enemy != &target && enemy->getPlayer() != playerId && aii.isPlayerAttackable(enemy->getPlayer())
               && BuildingProperties::isMilitary(enemy->getBuildingType()) && aii.isVisible(enemy->getPos())
               && gwb.calcDistance(own->getPos(), enemy->getPos()) < BASE_ATTACKING_DISTANCE
               && !helpers::contains(threats, enemy))
                threats.push_back(enemy);
        }
    }
    attack.homeStrength -= std::min(attack.homeStrength, attack.attackStrength);
    for(const nobBaseMilitary* enemy : threats)
    {
        // Einer bleibt immer zurück
        unsigned strength = 0, weakest = UINT_MAX;
        for(const nofPassiveSoldier& soldier : static_cast<const nobMilitary*>(enemy)->getTroops())
        {
            strength += soldierStrength(soldier.getRank());
            weakest = std::min(weakest, soldierStrength(soldier.getRank()));
        }
        attack.counterStrength += strength - std::min(strength, weakest);
    }

    // --- Restzeit nach dem Kampf ---
    if(!economyMode.isInfinite())
    {
        const unsigned capturedGF = currentGF_ + distance * kGFPerField + kFightGF;
        if(capturedGF >= economyMode.getEndFrame())
        {
            attack.attackers = 0;
            return attack;
        }
        attack.minutesLeft = (economyMode.getEndFrame() - capturedGF) / kGFPerMinute;
    }

    // --- Was der Gegner auf dem Land verliert, das nur dieses Gebäude hält ---
    const unsigned owner = target.getPlayer();
    if(!BuildingProperties::isMilitary(target.getBuildingType()))
        ++attack.warehouses;
    const auto neighbours = gwb.lookForMilitaryBuildings(target.getPos(), 3);
    for(const MapPoint pt : gwb.getPointsInRadius(target.getPos(), target.getMilitaryRadius()))
    {
        // Im Nebel zählt, was dort zuletzt zu sehen war
        const MapNode& node = gwb.getNode(pt);
        const bool isVisible = aii.isVisible(pt);
        if((isVisible ? node.owner : node.fow[playerId].owner) != owner + 1)
            continue;
        const bool isHeldByOther = helpers::containsIf(neighbours, [&](const nobBaseMilitary* other) {
            return other != &target && other->getPlayer() == owner && aii.isVisible(other->getPos())
                   && gwb.calcDistance(other->getPos(), pt) <= other->getMilitaryRadius();
        });
        if(isHeldByOther)
            continue;
        std::optional<BuildingType> building;
        if(isVisible)
        {
            const auto* object = gwb.getSpecObj<noBaseBuilding>(pt);
            if(object && object->getGOT() != GO_Type::Buildingsite)
                building = object->getBuildingType();
        } else if(node.fow[playerId].object && node.fow[playerId].object->getType() == FoW_Type::Building)
            building = static_cast<const fowBuilding&>(*node.fow[playerId].object).getBuildingType();
        if(building && pt != target.getPos())
        {
            if(BuildingProperties::isWareHouse(*building))
                ++attack.warehouses;
            else
                attack.workplaces += rateWorkplace(*building, importance);
        }
        switch(aii.getSubsurfaceResource(pt))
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
