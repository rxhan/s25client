// AdvancedAIPlayer – Katapulte bei Steinüberfluss. Siehe AdvancedAIPlayer.h.
//
// Ein Katapult schießt von allein auf besetzte feindliche Militärgebäude in Reichweite und verbraucht je Schuss einen
// Stein. Jeder Treffer kostet den Gegner einen Soldaten, der letzte das Gebäude. Das lohnt sich nur mit Steinen, die
// sonst niemand braucht, und nur dort, wo es etwas zu treffen gibt.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "AIParams.h"
#include "AdvancedAIPlayer.h"

#include "PointOutput.h"
#include "ai/AIInterface.h"
#include "buildings/noBuildingSite.h"
#include "buildings/nobMilitary.h"
#include "buildings/nobUsual.h"
#include "helpers/containerUtils.h"
#include "world/GameWorldBase.h"
#include "gameTypes/BuildingQuality.h"
#include "gameData/BuildingConsts.h"
#include "gameData/JobConsts.h"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <set>

namespace advai {

bool AdvancedAIPlayer::isCatapultTarget(const nobBaseMilitary& building) const
{
    // Dieselben Bedingungen wie in nofCatapultMan
    return building.getGOT() == GO_Type::NobMilitary && aii.isPlayerAttackable(building.getPlayer())
           && !static_cast<const nobMilitary&>(building).isNewBuilt() && aii.isVisible(building.getPos());
}

bool AdvancedAIPlayer::hasCatapultTarget(const MapPoint catapult) const
{
    return helpers::containsIf(gwb.lookForMilitaryBuildings(catapult, 3), [&](const nobBaseMilitary* building) {
        return isCatapultTarget(*building)
               && gwb.calcDistance(catapult, building->getPos()) <= CATAPULT_MAX_TARGET_RANGE;
    });
}

void AdvancedAIPlayer::manageCatapults()
{
    if(AIParams::get().playerCatapults[playerId] == 0)
        return;
    giveUpNeedlessCatapults();
    rationCatapultStones();
    buildCatapult();
}

void AdvancedAIPlayer::giveUpNeedlessCatapults()
{
    // So lange kann es dauern, bis der Gegner ein zerstörtes Gebäude ersetzt oder wieder zu sehen ist
    constexpr unsigned kMaxIdleGF = 12000;
    std::map<unsigned, unsigned> idleSince;
    for(const MapPoint pos : positionsOf(BuildingType::Catapult))
    {
        if(hasCatapultTarget(pos))
            continue;
        const unsigned idx = gwb.getIdx(pos);
        const auto it = catapultIdleSince_.find(idx);
        const unsigned since = it == catapultIdleSince_.end() ? currentGF_ : it->second;
        idleSince[idx] = since;
        if(currentGF_ - since < kMaxIdleGF)
            continue;
        if(std::getenv("RTTR_AI_DEBUG"))
            std::cerr << "[catapult] p=" << static_cast<int>(playerId) << " gf=" << currentGF_ << " gives up " << pos
                      << "\n";
        aii.DestroyBuilding(pos);
    }
    catapultIdleSince_ = std::move(idleSince);
}

void AdvancedAIPlayer::rationCatapultStones()
{
    constexpr int kPauseBelow = 10;
    constexpr int kContinueFrom = 30;
    const auto& catapults = aii.getBuildings(BuildingType::Catapult);
    if(catapults.empty())
        return;
    const int stones = uncommittedMaterial().stones;
    for(const nobUsual* catapult : catapults)
    {
        const bool isPaused = catapult->isProductionDisabled();
        if(isPaused ? stones >= kContinueFrom : stones < kPauseBelow)
            aii.SetProductionEnabled(catapult->getPos(), isPaused);
    }
}

void AdvancedAIPlayer::buildCatapult()
{
    const AIParams& P = AIParams::get();
    constexpr BuildingType bt = BuildingType::Catapult;
    // Die Obergrenze zählt beauftragte Bauten noch nicht mit
    if(!openingPlaced_ || !preparesAttacks() || economyGoals_.collected[GoodType::Stones]
       || !aii.canBuildBuildingtype(bt) || !aii.canBuildCatapult() || countSites(bt) > 0 || countPendingSites(bt) > 0
       || !canAfford(bt))
        return;
    const std::vector<MapPoint> catapults = positionsOf(bt);
    const auto numCatapults = static_cast<int>(catapults.size());
    if(uncommittedMaterial().stones < P.catapultMinStones + numCatapults * P.catapultStonesEach)
        return;

    // So viele eigene Katapulte schießen schon auf dieses Ziel
    const auto numAimingAt = [&](const MapPoint target) {
        return static_cast<int>(std::count_if(catapults.begin(), catapults.end(), [&](const MapPoint catapult) {
            return gwb.calcDistance(catapult, target) <= CATAPULT_MAX_TARGET_RANGE;
        }));
    };
    std::vector<MapPoint> targets;
    for(const nobMilitary* mb : aii.getMilitaryBuildings())
    {
        if(mb->getFrontierDistance() == FrontierDistance::Far)
            continue;
        for(const nobBaseMilitary* building : gwb.lookForMilitaryBuildings(mb->getPos(), 3))
        {
            const MapPoint pos = building->getPos();
            if(isCatapultTarget(*building) && !helpers::contains(targets, pos)
               && numAimingAt(pos) < P.catapultsPerTarget)
                targets.push_back(pos);
        }
    }
    if(targets.empty())
        return;

    reserveMilitarySpots();
    const bool canSupplyOverseas = !hasEnoughSitesOverseas();
    std::set<unsigned> checked;
    std::vector<std::pair<unsigned, MapPoint>> spots;
    for(const MapPoint target : targets)
    {
        for(const MapPoint pt : collectPoints(target, CATAPULT_MAX_TARGET_RANGE))
        {
            if(!aii.isOwnTerritory(pt) || !canUseBq(aii.getBuildingQuality(pt), BUILDING_SIZE[bt])
               || !checked.insert(gwb.getIdx(pt)).second)
                continue;
            if(isKnownUnreachable(pt) || isNearPendingSite(pt) || isCutOff(gwb.getNeighbour(pt, Direction::SouthEast))
               || (!canSupplyOverseas && !onSameLand(pt, startPositions_[playerId])) || isReservedForHarbor(bt, pt)
               || isVacatedForMilitary(pt) || isReservedForMilitary(pt) || !placementAllowed(bt, pt))
                continue;
            // Mehrere Ziele beschäftigen das Katapult länger. Bei gleich vielen ist es weiter hinten sicherer
            unsigned numTargets = 0;
            unsigned closest = CATAPULT_MAX_TARGET_RANGE;
            for(const MapPoint other : targets)
            {
                const unsigned distance = gwb.calcDistance(pt, other);
                if(distance <= CATAPULT_MAX_TARGET_RANGE)
                {
                    ++numTargets;
                    closest = std::min(closest, distance);
                }
            }
            spots.emplace_back(numTargets * (CATAPULT_MAX_TARGET_RANGE + 1) + closest, pt);
        }
    }
    std::stable_sort(spots.begin(), spots.end(),
                     [](const auto& lhs, const auto& rhs) { return lhs.first > rhs.first; });
    constexpr std::size_t kMaxTries = 15;
    for(std::size_t i = 0; i < std::min(spots.size(), kMaxTries); ++i)
    {
        const MapPoint pt = spots[i].second;
        if(placeAt(bt, pt))
        {
            if(std::getenv("RTTR_AI_DEBUG"))
                std::cerr << "[catapult] p=" << static_cast<int>(playerId) << " gf=" << currentGF_ << " builds at "
                          << pt << ", " << spots[i].first / (CATAPULT_MAX_TARGET_RANGE + 1) << " targets\n";
            return;
        }
        unreachableSites_[gwb.getIdx(pt)] = currentGF_;
    }
}

} // namespace advai
