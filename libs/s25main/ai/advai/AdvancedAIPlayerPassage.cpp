// AdvancedAIPlayer – versperrte Durchgänge zum Gegner. Siehe AdvancedAIPlayer.h.
//
// Soldaten laufen zwischen Bäumen hindurch, aber nicht durch Gebäude. Steht eines im einzigen Durchgang, kommt von der
// anderen Seite niemand mehr zum Gegner, auch wenn das Gebäude den eigenen Soldaten gehört. Durch schmale Streifen
// seichten Wassers kommen sie nur auf einer Straße. Erobert man das Gebäude davor, verschwindet die des Gegners.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "AIParams.h"
#include "AdvancedAIPlayer.h"

#include "GlobalGameSettings.h"
#include "RttrForeachPt.h"
#include "addons/const_addons.h"
#include "ai/AIInterface.h"
#include "buildings/noBaseBuilding.h"
#include "buildings/nobMilitary.h"
#include "helpers/EnumRange.h"
#include "helpers/containerUtils.h"
#include "pathfinding/PathConditionHuman.h"
#include "pathfinding/PathConditionRoad.h"
#include "world/GameWorldBase.h"
#include "nodeObjs/noExtension.h"
#include "nodeObjs/noFlag.h"
#include "gameTypes/BuildingQuality.h"
#include "gameTypes/Direction.h"
#include "gameData/BuildingProperties.h"
#include "gameData/MilitaryConsts.h"

#include <algorithm>
#include <climits>
#include <cstddef>

namespace advai {

const noBaseBuilding* AdvancedAIPlayer::buildingAt(MapPoint pt) const
{
    // Große Gebäude belegen auch Nachbarfelder
    const auto* extension = gwb.getSpecObj<noExtension>(pt);
    return extension ? dynamic_cast<const noBaseBuilding*>(extension->getBaseObject()) :
                       gwb.getSpecObj<noBaseBuilding>(pt);
}

std::vector<unsigned> AdvancedAIPlayer::attackDistances(std::vector<MapPoint> queue, const bool throughFords,
                                                        const noBaseBuilding* ignored) const
{
    std::vector<unsigned> distances(static_cast<std::size_t>(gwb.getWidth()) * gwb.getHeight(), UINT_MAX);
    for(const MapPoint pt : queue)
        distances[gwb.getIdx(pt)] = 0;
    const PathConditionHuman condition(gwb);
    for(std::size_t i = 0; i < queue.size(); ++i)
    {
        const MapPoint pt = queue[i];
        const unsigned distance = distances[gwb.getIdx(pt)] + 1;
        // Das Spiel lässt Soldaten nicht weiter laufen
        if(distance > MAX_ATTACKING_RUN_DISTANCE)
            break;
        for(const Direction dir : helpers::enumRange<Direction>())
        {
            const MapPoint next = gwb.getNeighbour(pt, dir);
            unsigned& nextDistance = distances[gwb.getIdx(next)];
            const bool isEdgeOk =
              throughFords ? condition.PathConditionReachable::isEdgeOk(pt, dir) : condition.isEdgeOk(pt, dir);
            if(nextDistance != UINT_MAX || !isEdgeOk)
                continue;
            const bool isPassable =
              condition.isNodeOk(next)
              || (ignored && buildingAt(next) == ignored && condition.PathConditionReachable::isNodeOk(next));
            // Aus dem eigenen Gebäude heraus geht es immer, nur nicht hindurch
            if(isPassable || buildingAt(next))
                nextDistance = distance;
            if(isPassable)
                queue.push_back(next);
        }
    }
    return distances;
}

std::vector<const nobMilitary*> AdvancedAIPlayer::findFalseFronts() const
{
    if(AIParams::get().thinFalseFronts == 0)
        return {};
    std::vector<MapPoint> enemies;
    for(const nobMilitary* mb : aii.getMilitaryBuildings())
    {
        if(mb->getFrontierDistance() == FrontierDistance::Far)
            continue;
        for(const nobBaseMilitary* enemy : gwb.lookForMilitaryBuildings(mb->getPos(), 3))
        {
            if(enemy->getPlayer() != playerId && aii.isPlayerAttackable(enemy->getPlayer())
               && !helpers::contains(enemies, enemy->getFlagPos()))
                enemies.push_back(enemy->getFlagPos());
        }
    }
    const std::vector<unsigned> distances = attackDistances(std::move(enemies));
    std::vector<const nobMilitary*> result;
    // Von dort aus fahren sie zum Gegner, das ist dann auch eine Front
    const bool usesHarbors = allowsSeaAttacks() && ggs.isEnabled(AddonId::SEA_ATTACK) && fightsFromHarbors();
    bool isFrontWeak = false;
    for(const nobMilitary* mb : aii.getMilitaryBuildings())
    {
        const FrontierDistance frontier = mb->getFrontierDistance();
        if(distances[gwb.getIdx(mb->getPos())] != UINT_MAX)
            // Wohin keine Straße führt, kommt auch keine Verstärkung
            isFrontWeak |= frontier == FrontierDistance::Near && mb->getNumTroops() < mb->getMaxTroopsCt()
                           && isFlagConnected(mb->getFlagPos());
        else if((frontier == FrontierDistance::Near || frontier == FrontierDistance::Mid
                 || (frontier == FrontierDistance::Harbor && AIParams::get().thinFalseFronts > 1))
                && !mb->isNewBuilt() && !mb->isUnderAttack() && !mb->isBeingCaptured()
                && !(usesHarbors ? isGarrisonAtHarbor(mb->getPos()) : isNeededAtHarbor(*mb)))
            result.push_back(mb);
    }
    return isFrontWeak ? result : std::vector<const nobMilitary*>{};
}

void AdvancedAIPlayer::updateFrontAccess()
{
    constexpr unsigned kIntervalGF = 600;
    const auto noContact = static_cast<unsigned>(std::max(0, AIParams::get().targetAccessGF));
    if(currentGF_ < nextFrontCheckGF_)
        return;
    nextFrontCheckGF_ = currentGF_ + kIntervalGF;
    // Diese Plätze bleiben aufgegeben, auch wenn der Weg wieder frei ist
    for(const HarborId harborId : usefulHarbors_)
    {
        if(isGivenUpForAdvance(harborId) && !helpers::contains(givenUpHarbors_, harborId))
            givenUpHarbors_.push_back(harborId);
    }
    isFrontBlocked_ = false;
    if(noContact == 0 || currentGF_ < lastLandContactGF_ + noContact)
        return;
    std::vector<MapPoint> targets;
    for(const nobBaseMilitary* target : findLandTargets())
        targets.push_back(target->getFlagPos());
    // Fehlt es nur an Soldaten, liegen die Gebäude schon richtig
    const std::vector<unsigned> distances = attackDistances(std::move(targets));
    isFrontBlocked_ = !helpers::containsIf(aii.getMilitaryBuildings(), [&](const nobMilitary* mb) {
        return distances[gwb.getIdx(mb->getPos())] != UINT_MAX;
    });
}

void AdvancedAIPlayer::openBlockedPassage()
{
    constexpr unsigned kIntervalGF = 1200;
    constexpr unsigned kNoContactGF = 2400;
    if(AIParams::get().openPassages == 0 || currentGF_ < nextPassageCheckGF_)
        return;
    nextPassageCheckGF_ = currentGF_ + kIntervalGF;
    blockedPassage_ = MapPoint::invalid();
    if(currentGF_ < lastLandContactGF_ + kNoContactGF || !isSuperior())
        return;
    std::vector<MapPoint> targets;
    for(const nobBaseMilitary* target : findLandTargets())
        targets.push_back(target->getPos());
    std::vector<MapPoint> garrisons;
    for(const nobMilitary* mb : aii.getMilitaryBuildings())
    {
        if(mb->getNumTroops() > 1 && helpers::containsIf(targets, [&](const MapPoint target) {
               return gwb.calcDistance(mb->getPos(), target) < BASE_ATTACKING_DISTANCE;
           }))
            garrisons.push_back(mb->getPos());
    }
    if(garrisons.empty())
        return;
    const auto canAttack = [&](const std::vector<unsigned>& distances) {
        return helpers::containsIf(garrisons,
                                   [&](const MapPoint pos) { return distances[gwb.getIdx(pos)] != UINT_MAX; });
    };
    const std::vector<unsigned> distances = attackDistances(targets);
    if(canAttack(distances))
        return;
    if(buildFordRoad(attackDistances(garrisons), distances))
        return;
    if(canAttack(attackDistances(targets, true)))
    {
        // Der Weg führt durch seichtes Wasser, aber das Land dort gehört noch zum Gebäude des Gegners davor
        const std::vector<unsigned> fordDistances = attackDistances(garrisons, true);
        unsigned closest = UINT_MAX;
        for(const nobBaseMilitary* target : findLandTargets())
        {
            const unsigned distance = fordDistances[gwb.getIdx(target->getPos())];
            if(BuildingProperties::isMilitary(target->getBuildingType()) && distance < closest)
            {
                closest = distance;
                blockedPassage_ = target->getPos();
            }
        }
        return;
    }
    std::vector<const noBaseBuilding*> checked;
    RTTR_FOREACH_PT(MapPoint, gwb.getSize())
    {
        if(distances[gwb.getIdx(pt)] == UINT_MAX)
            continue;
        const noBaseBuilding* building = buildingAt(pt);
        // Lager und Hauptquartier sind mehr wert als der Weg
        if(!building || building->getPlayer() != playerId || helpers::contains(checked, building)
           || BuildingProperties::isWareHouse(building->getBuildingType()))
            continue;
        checked.push_back(building);
        if(canAttack(attackDistances(targets, true, building)))
        {
            aii.DestroyBuilding(building->getPos());
            return;
        }
    }
}

std::vector<char> AdvancedAIPlayer::landFrom(std::vector<MapPoint> queue, const noBaseBuilding* ignored) const
{
    std::vector<char> isReached(static_cast<std::size_t>(gwb.getWidth()) * gwb.getHeight(), 0);
    for(const MapPoint pt : queue)
        isReached[gwb.getIdx(pt)] = 1;
    const PathConditionReachable condition(gwb);
    for(std::size_t i = 0; i < queue.size(); ++i)
    {
        const MapPoint pt = queue[i];
        for(const Direction dir : helpers::enumRange<Direction>())
        {
            const MapPoint next = gwb.getNeighbour(pt, dir);
            if(isReached[gwb.getIdx(next)] || !aii.isOwnTerritory(next)
               || gwb.getNode(next).boundary_stones[BorderStonePos::OnPoint] || !condition.isNodeOk(next)
               || !condition.isEdgeOk(pt, dir))
                continue;
            const noBaseBuilding* building = buildingAt(next);
            if(building && building != ignored)
                continue;
            isReached[gwb.getIdx(next)] = 1;
            queue.push_back(next);
        }
    }
    return isReached;
}

void AdvancedAIPlayer::openWayToOwnLand()
{
    constexpr unsigned kIntervalGF = 2400;
    const int minLand = AIParams::get().ownPassageLand;
    if(minLand <= 0 || !openingPlaced_ || currentGF_ < nextOwnPassageCheckGF_)
        return;
    nextOwnPassageCheckGF_ = currentGF_ + kIntervalGF;
    std::vector<MapPoint> network;
    for(const noRoadNode* node : connectedNodes({}))
        network.push_back(node->getPos());
    const std::vector<char> connected = landFrom(network);
    const PathConditionReachable condition(gwb);
    std::vector<const noBaseBuilding*> checked;
    const noBaseBuilding* worst = nullptr;
    int mostLand = minLand - 1;
    RTTR_FOREACH_PT(MapPoint, gwb.getSize())
    {
        // Lager sind mehr wert als der Weg, und ohne Militärgebäude ginge das Land dahinter verloren
        const noBaseBuilding* building = aii.isOwnTerritory(pt) ? buildingAt(pt) : nullptr;
        if(!building || helpers::contains(checked, building)
           || BuildingProperties::isWareHouse(building->getBuildingType())
           || BuildingProperties::isMilitary(building->getBuildingType()))
            continue;
        // Nur neben abgeschnittenem Land kann es im Weg stehen
        if(!helpers::containsIf(gwb.getNeighbours(pt), [&](const MapPoint n) {
               return !connected[gwb.getIdx(n)] && !buildingAt(n) && aii.isOwnTerritory(n) && condition.isNodeOk(n);
           }))
            continue;
        checked.push_back(building);
        const std::vector<char> reached = landFrom(network, building);
        int land = 0;
        RTTR_FOREACH_PT(MapPoint, gwb.getSize())
        {
            if(reached[gwb.getIdx(pt)] && !connected[gwb.getIdx(pt)] && isBuildableWithoutObstacles(pt))
                ++land;
        }
        if(land > mostLand)
        {
            mostLand = land;
            worst = building;
        }
    }
    if(!worst)
        return;
    ownPassages_.push_back(worst->getPos());
    aii.DestroyBuilding(worst->getPos());
}

bool AdvancedAIPlayer::buildFordRoad(const std::vector<unsigned>& ownSide, const std::vector<unsigned>& enemySide)
{
    constexpr std::size_t kMaxLength = 8;
    const PathConditionRoad<GameWorldBase> condition(gwb, false);
    const auto canHaveFlag = [&](const MapPoint pt) {
        const auto* flag = gwb.getSpecObj<noFlag>(pt);
        return flag ? flag->getPlayer() == playerId :
                      aii.isOwnTerritory(pt) && aii.getBuildingQuality(pt) != BuildingQuality::Nothing;
    };
    struct Step
    {
        MapPoint pt;
        std::size_t previous;
        Direction dir;
        std::size_t length;
    };
    std::vector<Step> steps;
    std::vector<bool> visited(ownSide.size(), false);
    RTTR_FOREACH_PT(MapPoint, gwb.getSize())
    {
        if(ownSide[gwb.getIdx(pt)] == UINT_MAX || !canHaveFlag(pt))
            continue;
        visited[gwb.getIdx(pt)] = true;
        steps.push_back({pt, 0, Direction::West, 0});
    }
    for(std::size_t i = 0; i < steps.size(); ++i)
    {
        const Step step = steps[i];
        if(step.length == kMaxLength)
            break;
        for(const Direction dir : helpers::enumRange<Direction>())
        {
            const MapPoint next = gwb.getNeighbour(step.pt, dir);
            if(visited[gwb.getIdx(next)] || !aii.isOwnTerritory(next))
                continue;
            if(step.length > 0 && enemySide[gwb.getIdx(next)] != UINT_MAX && canHaveFlag(next))
            {
                std::vector<Direction> route(1, dir);
                std::size_t start = i;
                for(; steps[start].length > 0; start = steps[start].previous)
                    route.insert(route.begin(), steps[start].dir);
                const MapPoint startFlag = steps[start].pt;
                fordFlags_ = {startFlag, next};
                if(gwb.getSpecObj<noFlag>(startFlag))
                    buildRoad(startFlag, route);
                else
                {
                    aii.SetFlag(startFlag);
                    nextPassageCheckGF_ = currentGF_;
                }
                return true;
            }
            if(!condition.isNodeOk(next))
                continue;
            visited[gwb.getIdx(next)] = true;
            steps.push_back({next, i, dir, step.length + 1});
        }
    }
    return false;
}

} // namespace advai
