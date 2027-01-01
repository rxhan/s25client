// AdvancedAIPlayer – Seefahrt und Seeangriffe. Siehe AdvancedAIPlayer.h.
//
// Ablauf: Hafenplatz einnehmen und freihalten -> Hafen -> Werft -> Schiffe. Danach laufen
// nebeneinander: große Militärgebäude am Hafen (nur von dort fahren Soldaten mit), Kolonien auf
// freien Hafenplätzen und Spähschiffe, damit an der fremden Küste etwas angreifbar wird.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "AIParams.h"
#include "AdvancedAIPlayer.h"

#include "GamePlayer.h"
#include "GlobalGameSettings.h"
#include "HarborGround.h"
#include "RttrForeachPt.h"
#include "addons/const_addons.h"
#include "ai/AIInterface.h"
#include "buildings/noBuildingSite.h"
#include "buildings/nobHQ.h"
#include "buildings/nobHarborBuilding.h"
#include "buildings/nobMilitary.h"
#include "buildings/nobShipYard.h"
#include "figures/nofFarmhand.h"
#include "figures/nofPassiveSoldier.h"
#include "helpers/EnumRange.h"
#include "helpers/IdRange.h"
#include "helpers/containerUtils.h"
#include "pathfinding/FreePathFinder.h"
#include "pathfinding/FreePathFinderImpl.h"
#include "pathfinding/PathConditionReachable.h"
#include "pathfinding/PathConditionRoad.h"
#include "world/GameWorldBase.h"
#include "nodeObjs/noFlag.h"
#include "nodeObjs/noShip.h"
#include "gameTypes/ShipDirection.h"
#include "gameData/BuildingConsts.h"
#include "gameData/BuildingProperties.h"
#include "gameData/MilitaryConsts.h"

#include <algorithm>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <map>
#include <numeric>

namespace advai {

namespace {
    /// So lange dauert es etwa, bis die Soldaten übergesetzt haben
    constexpr unsigned kSeaAttackWaitGF = 1500;
} // namespace

void AdvancedAIPlayer::calcLandRegions()
{
    landRegions_.assign(static_cast<std::size_t>(gwb.getWidth()) * gwb.getHeight(), 0);
    // Granit, Bäume und Gebäude können weichen, die festen Gegenstände der Karte (Ruinen, Stalagmiten) nie. Wo niemand
    // querfeldein geht, kann trotzdem eine Straße verlaufen, deshalb zählt das als verbunden.
    const PathConditionReachable condition(gwb);
    const auto canStandAt = [&](const MapPoint pt) {
        return condition.isNodeOk(pt) && gwb.getNO(pt)->getType() != NodalObjectType::Object;
    };
    unsigned numRegions = 0;
    std::vector<MapPoint> queue;
    RTTR_FOREACH_PT(MapPoint, gwb.getSize())
    {
        if(landRegions_[gwb.getIdx(pt)] != 0 || !canStandAt(pt))
            continue;
        landRegions_[gwb.getIdx(pt)] = ++numRegions;
        queue.assign(1, pt);
        while(!queue.empty())
        {
            const MapPoint cur = queue.back();
            queue.pop_back();
            for(const Direction dir : helpers::enumRange<Direction>())
            {
                const MapPoint next = gwb.getNeighbour(cur, dir);
                unsigned& region = landRegions_[gwb.getIdx(next)];
                if(region != 0 || !canStandAt(next) || !condition.isEdgeOk(cur, dir))
                    continue;
                region = numRegions;
                queue.push_back(next);
            }
        }
    }

    usefulHarbors_.clear();
    for(const auto harborId : helpers::idRange<HarborId>(gwb.getNumHarborPoints()))
    {
        if(!harborsAcrossSea(harborId).empty())
            usefulHarbors_.push_back(harborId);
    }
}

bool AdvancedAIPlayer::onSameLand(MapPoint a, MapPoint b) const
{
    const unsigned region = landRegions_[gwb.getIdx(a)];
    return region != 0 && region == landRegions_[gwb.getIdx(b)];
}

std::vector<HarborId> AdvancedAIPlayer::harborsAtSea(SeaId seaId) const
{
    std::vector<HarborId> result;
    for(const auto harborId : helpers::idRange<HarborId>(gwb.getNumHarborPoints()))
    {
        if(gwb.isHarborAtSea(harborId, seaId))
            result.push_back(harborId);
    }
    return result;
}

std::vector<HarborId> AdvancedAIPlayer::harborsAcrossSea(HarborId harborId) const
{
    std::vector<HarborId> result;
    for(const Direction dir : helpers::enumRange<Direction>())
    {
        const SeaId seaId = gwb.getSeaId(harborId, dir);
        if(!seaId)
            continue;
        for(const HarborId other : harborsAtSea(seaId))
        {
            if(other != harborId && !helpers::contains(result, other))
                result.push_back(other);
        }
    }
    return result;
}

bool AdvancedAIPlayer::isReachableBySea(MapPoint target) const
{
    if(!ggs.isEnabled(AddonId::SEA_ATTACK) || AIParams::get().seaAttack == 0)
        return false;
    for(const HarborId own : usefulHarbors_)
    {
        if(!onSameLand(gwb.getHarborPoint(own), startPositions_[playerId]))
            continue;
        const std::vector<HarborId> landings = harborsAcrossSea(own);
        if(std::any_of(landings.begin(), landings.end(),
                       [&](const HarborId landing) { return onSameLand(gwb.getHarborPoint(landing), target); }))
            return true;
    }
    return false;
}

bool AdvancedAIPlayer::leadsToEnemy(HarborId harborId) const
{
    const std::vector<HarborId> landings = harborsAcrossSea(harborId);
    return std::any_of(landings.begin(), landings.end(), [&](const HarborId landing) {
        if(helpers::contains(landingsWithoutShip_, landing))
            return true;
        for(unsigned i = 0; i < gwb.getNumPlayers(); ++i)
        {
            const GamePlayer& other = gwb.getPlayer(i);
            if(i != playerId && other.isUsed() && !other.isDefeated() && enemyPositions_[i].isValid()
               && aii.isPlayerAttackable(i) && onSameLand(gwb.getHarborPoint(landing), enemyPositions_[i]))
                return true;
        }
        return false;
    });
}

bool AdvancedAIPlayer::hasHarborToEnemy() const
{
    if(!hasEnemyOnlyBySea())
        return true;
    return helpers::containsIf(aii.getHarbors(),
                               [&](const nobHarborBuilding* harbor) { return leadsToEnemy(harbor->getHarborPosID()); });
}

void AdvancedAIPlayer::updateEnemyPositions()
{
    const auto isOwnedBy = [&](MapPoint pt, unsigned player) { return gwb.getNode(pt).owner == player + 1; };
    constexpr unsigned kIntervalGF = 1000;
    if(currentGF_ < nextEnemyPositionsGF_)
        return;
    nextEnemyPositionsGF_ = currentGF_ + kIntervalGF;
    for(unsigned i = 0; i < gwb.getNumPlayers(); ++i)
    {
        MapPoint& position = enemyPositions_[i];
        if(i == playerId || !position.isValid() || gwb.getPlayer(i).isDefeated() || isOwnedBy(position, i))
            continue;
        MapPoint remaining = MapPoint::invalid();
        RTTR_FOREACH_PT(MapPoint, gwb.getSize())
        {
            if(!isOwnedBy(pt, i) || landRegions_[gwb.getIdx(pt)] == 0)
                continue;
            remaining = pt;
            // Ein Gegner auf dem eigenen Land geht vor
            if(onSameLand(pt, startPositions_[playerId]))
                break;
        }
        if(remaining.isValid())
            position = remaining;
    }
}

void AdvancedAIPlayer::updateCutOffGarrisons()
{
    cutOffGarrisons_.clear();
    std::vector<MapPoint> connected;
    for(const nobMilitary* building : aii.getMilitaryBuildings())
        (isFlagConnected(building->getFlagPos()) ? connected : cutOffGarrisons_).push_back(building->getPos());
    // In der Nähe des eigenen Wegenetzes reicht eine Straße
    helpers::eraseIf(cutOffGarrisons_, [&](const MapPoint pos) {
        return helpers::containsIf(
          connected, [&](const MapPoint other) { return gwb.calcDistance(pos, other) < BASE_ATTACKING_DISTANCE; });
    });
}

bool AdvancedAIPlayer::hasEnemyOnlyBySea() const
{
    bool bySea = false;
    for(unsigned i = 0; i < gwb.getNumPlayers(); ++i)
    {
        const GamePlayer& other = gwb.getPlayer(i);
        if(i == playerId || !other.isUsed() || other.isDefeated() || !enemyPositions_[i].isValid()
           || !aii.isPlayerAttackable(i))
            continue;
        if(onSameLand(startPositions_[playerId], enemyPositions_[i]))
            return false;
        bySea |= isReachableBySea(enemyPositions_[i]);
    }
    return bySea;
}

bool AdvancedAIPlayer::fightsFromHarbors() const
{
    if(hasEnemyOnlyBySea())
        return true;
    // Ist der Landweg weit, wartet die Armee sonst stundenlang im Lager auf die erste Front
    const AIParams& P = AIParams::get();
    if(P.harborArmy <= 0 || !allowsSeaAttacks() || !ggs.isEnabled(AddonId::SEA_ATTACK) || aii.getHarbors().empty())
        return false;
    // Findet eine große Armee an der Front keinen Platz, ist diese zu schmal
    const int numIdle = idleSoldiers();
    if(P.harborArmyBesidesFront > 0 && numIdle >= P.harborArmyBesidesFront)
        return true;
    if(!hasNearFront())
        return numIdle >= P.harborArmy;
    // Steht der Gegner nur jenseits einer Meerenge nahe, ist an dieser Front nie jemand anzugreifen
    return P.quietFrontGF > 0 && currentGF_ >= lastLandContactGF_ + static_cast<unsigned>(P.quietFrontGF)
           && isSuperior();
}

bool AdvancedAIPlayer::hasNearFront() const
{
    return helpers::containsIf(aii.getMilitaryBuildings(), [](const nobMilitary* building) {
        return building->getFrontierDistance() == FrontierDistance::Near;
    });
}

bool AdvancedAIPlayer::enemyCanLand() const
{
    if(!ggs.isEnabled(AddonId::SEA_ATTACK))
        return false;
    // Wer kaum noch Soldaten hat, landet damit nicht mehr. Dafür fehlen sie sonst beim letzten Angriff
    const int harmlessPct = AIParams::get().harmlessStrengthPct;
    const std::optional<unsigned> strength = strengthPercent();
    if(harmlessPct > 0 && strength && *strength >= static_cast<unsigned>(harmlessPct))
        return false;
    return helpers::containsIf(helpers::idRange<HarborId>(gwb.getNumHarborPoints()), [&](const HarborId harborId) {
        const MapPoint pt = gwb.getHarborPoint(harborId);
        const unsigned owner = gwb.getNode(pt).owner;
        return owner != 0 && aii.isPlayerAttackable(owner - 1)
               && aii.isBuildingOnNode(pt, BuildingType::HarborBuilding);
    });
}

bool AdvancedAIPlayer::isFrontOverseas() const
{
    return AIParams::get().concentrateOverseas != 0 && numLandTargets_ > 0 && hasEnemyOnlyBySea() && isSuperior()
           && hasBridgeheadHarbor() && !enemyCanLand();
}

bool AdvancedAIPlayer::isFreeHarborSpot(HarborId harborId) const
{
    return !aii.isBuildingOnNode(gwb.getHarborPoint(harborId), BuildingType::HarborBuilding);
}

bool AdvancedAIPlayer::isSparedForHarbor(HarborId harborId) const
{
    if(!isFreeHarborSpot(harborId) || isGivenUpForAdvance(harborId))
        return false;
    const int minDistance = AIParams::get().spareHarborSpots;
    if(minDistance <= 0)
        return true;
    // Neben einem anderen Hafen am selben Ufer bringt ein zweiter nichts. Dort gehört das Land den Straßen und
    // Gebäuden, sonst bekommt der erste womöglich nie einen Anschluss
    const MapPoint spot = gwb.getHarborPoint(harborId);
    return !helpers::containsIf(positionsOf(BuildingType::HarborBuilding), [&](const MapPoint harborPos) {
        return gwb.calcDistance(harborPos, spot) <= static_cast<unsigned>(minDistance)
               && helpers::contains(harborsAcrossSea(gwb.getHarborPointID(harborPos)), harborId);
    });
}

std::vector<MapPoint> AdvancedAIPlayer::harborSpotsToClaim() const
{
    std::vector<MapPoint> spots;
    const bool missesHarborToEnemy = !hasHarborToEnemy();
    const bool onlyForLand = hasHarborOrSite() && !missesHarborToEnemy;
    const bool claimsGold = AIParams::get().goldSeaHarbor >= 2;
    const bool claimsNewLand = AIParams::get().landSeaHarbor >= 2 && !hasHarborToNewLand();
    if(usefulHarbors_.empty() || (onlyForLand && !claimsGold && !claimsNewLand)
       || (!hasEnemyOnlyBySea() && static_cast<int>(numMilitary()) < AIParams::get().seaMinMilitaryLand))
        return spots;
    for(const HarborId harborId : usefulHarbors_)
    {
        const MapPoint pt = gwb.getHarborPoint(harborId);
        if(!onSameLand(pt, startPositions_[playerId]) || (missesHarborToEnemy && !leadsToEnemy(harborId))
           || (onlyForLand
               && (!isFreeHarborSpot(harborId)
                   || !((claimsGold && leadsToNeededGold(harborId)) || (claimsNewLand && leadsToNewLand(harborId))))))
            continue;
        if(aii.isOwnTerritory(pt))
        {
            if(aii.getBuildingQuality(pt) == BuildingQuality::Harbor)
                return {}; // einer reicht für den Anfang
            // Direkt an der Grenze lässt sich nichts bauen: Das eigene Land muss noch darüber hinaus
            if(aii.getBuildingQualityAnyOwner(pt) == BuildingQuality::Harbor)
                spots.push_back(pt);
        } else if(gwb.getNode(pt).owner == 0)
            spots.push_back(pt);
    }
    return spots;
}

bool AdvancedAIPlayer::isReservedForHarbor(BuildingType bt, MapPoint pt) const
{
    if(bt == BuildingType::HarborBuilding || pt == harborHutSpot_)
        return false;
    // Förster und Höfe stellen auch ihre Umgebung mit Bäumen und Feldern zu
    const unsigned radius = bt == BuildingType::Forester ? 8 : bt == BuildingType::Farm ? 5 : 2;
    if(bt != BuildingType::Shipyard && shipyardSpot_.isValid() && gwb.calcDistance(pt, shipyardSpot_) <= radius)
        return true;
    // Führt nur ein Platz zum Gegner, gehört das Land bis dorthin Militärgebäuden und Holzfällern
    constexpr unsigned kHarborAccessRadius = 7;
    if(AIParams::get().clearHarborRoad != 0 && !BuildingProperties::isMilitary(bt) && bt != BuildingType::Woodcutter
       && !hasHarborOrSite())
    {
        const std::vector<MapPoint> spots = harborSpotsToClaim();
        if(spots.size() == 1 && gwb.calcDistance(pt, spots.front()) <= kHarborAccessRadius)
            return true;
    }
    return std::any_of(usefulHarbors_.begin(), usefulHarbors_.end(), [&](const HarborId harborId) {
        const MapPoint spot = gwb.getHarborPoint(harborId);
        return (gwb.calcDistance(pt, spot) <= radius || ruinsHarborGround(gwb, bt, pt, spot))
               && isSparedForHarbor(harborId) && !(BuildingProperties::isMilitary(bt) && yieldsToAdvance(harborId));
    });
}

bool AdvancedAIPlayer::yieldsToAdvance(HarborId harborId) const
{
    // Liegt der Platz im einzigen Durchgang zum Gegner, kommt die wartende Armee sonst nie an ihm vorbei
    return AIParams::get().advanceOverHarborSpots != 0 && isFrontBlocked_ && !aii.getHarbors().empty() && hasIdleArmy()
           && onSameLand(gwb.getHarborPoint(harborId), startPositions_[playerId]) && bridgeheadBuildings(harborId) == 0;
}

bool AdvancedAIPlayer::isGivenUpForAdvance(HarborId harborId) const
{
    if(helpers::contains(givenUpHarbors_, harborId))
        return true;
    const MapPoint spot = gwb.getHarborPoint(harborId);
    if(AIParams::get().advanceOverHarborSpots == 0 || !isFrontBlocked_ || aii.getHarbors().empty()
       || !onSameLand(spot, startPositions_[playerId]))
        return false;
    const bool hasMilitary = helpers::containsIf(collectPoints(spot, 2), [&](const MapPoint pt) {
        const auto* building = gwb.getSpecObj<noBaseBuilding>(pt);
        return building && building->getPlayer() == playerId
               && BuildingProperties::isMilitary(building->getBuildingType());
    });
    return hasMilitary && bridgeheadBuildings(harborId) == 0;
}

bool AdvancedAIPlayer::hasEnoughSitesOverseas() const
{
    const int limit = AIParams::get().maxSitesOverseas;
    if(limit <= 0)
        return false;
    const auto isOverseas = [&](MapPoint pt, BuildingType bt) {
        return !BuildingProperties::isMilitary(bt) && !onSameLand(pt, startPositions_[playerId]);
    };
    const auto numSites =
      std::count_if(aii.getBuildingSites().begin(), aii.getBuildingSites().end(),
                    [&](const noBuildingSite* site) { return isOverseas(site->getPos(), site->getBuildingType()); });
    const auto numPending = std::count_if(pendingSites_.begin(), pendingSites_.end(),
                                          [&](const PendingSite& site) { return isOverseas(site.pos, site.type); });
    return numSites + numPending >= limit;
}

bool AdvancedAIPlayer::isNeededForHarbor(MapPoint pt) const
{
    if(shipyardSpot_.isValid() && gwb.calcDistance(pt, shipyardSpot_) <= 1
       && pt != gwb.getNeighbour(shipyardSpot_, Direction::SouthEast))
        return true;
    return std::any_of(usefulHarbors_.begin(), usefulHarbors_.end(), [&](const HarborId harborId) {
        const MapPoint spot = gwb.getHarborPoint(harborId);
        if(gwb.calcDistance(pt, spot) > 1 || !isSparedForHarbor(harborId))
            return false;
        // Große Gebäude belegen auch die drei Punkte links und oben. Rechts und links unten verhindern
        // Flaggen jedes Gebäude, dort darf deshalb kein Weg entlang. Frei bleibt nur die Hafenflagge
        return pt != gwb.getNeighbour(spot, Direction::SouthEast);
    });
}

bool AdvancedAIPlayer::isNextToHarborFlag(MapPoint pt) const
{
    if(shipyardSpot_.isValid() && gwb.calcDistance(pt, gwb.getNeighbour(shipyardSpot_, Direction::SouthEast)) == 1)
        return true;
    return std::any_of(usefulHarbors_.begin(), usefulHarbors_.end(), [&](const HarborId harborId) {
        const MapPoint flagPos = gwb.getNeighbour(gwb.getHarborPoint(harborId), Direction::SouthEast);
        return gwb.calcDistance(pt, flagPos) == 1 && isSparedForHarbor(harborId);
    });
}

bool AdvancedAIPlayer::blocksHarborSpot(MapPoint start, const std::vector<Direction>& route) const
{
    // Der Weg von der Hafenflagge selbst darf neben dem Hafenplatz entlang, an der Küste geht es oft nicht anders
    if(usefulHarbors_.empty()
       || (shipyardSpot_.isValid() && start == gwb.getNeighbour(shipyardSpot_, Direction::SouthEast))
       || std::any_of(usefulHarbors_.begin(), usefulHarbors_.end(), [&](const HarborId harborId) {
              return start == gwb.getNeighbour(gwb.getHarborPoint(harborId), Direction::SouthEast);
          }))
        return false;
    MapPoint pt = start;
    for(const Direction dir : route)
    {
        pt = gwb.getNeighbour(pt, dir);
        if(isNeededForHarbor(pt))
            return true;
    }
    return false;
}

bool AdvancedAIPlayer::findRoadAroundHarborSpots(MapPoint start, MapPoint target, std::vector<Direction>& route,
                                                 unsigned& length) const
{
    struct Condition : PathConditionRoad<GameWorldBase>
    {
        const AdvancedAIPlayer& ai;
        explicit Condition(const AdvancedAIPlayer& ai) : PathConditionRoad<GameWorldBase>(ai.gwb, false), ai(ai) {}
        bool isNodeOk(const MapPoint& pt) const
        {
            return PathConditionRoad<GameWorldBase>::isNodeOk(pt) && !ai.isNeededForHarbor(pt);
        }
    };
    route.clear();
    return !isNeededForHarbor(target)
           && gwb.getFreePathFinder().findPath(start, target, false, 100, &route, &length, nullptr, Condition(*this));
}

bool AdvancedAIPlayer::findRoadAround(MapPoint start, MapPoint target, const std::vector<MapPoint>& blocked,
                                      std::vector<Direction>& route, unsigned& length) const
{
    struct Condition : PathConditionRoad<GameWorldBase>
    {
        const std::vector<MapPoint>& blocked;
        Condition(const GameWorldBase& gwb, const std::vector<MapPoint>& blocked)
            : PathConditionRoad<GameWorldBase>(gwb, false), blocked(blocked)
        {}
        bool isNodeOk(const MapPoint& pt) const
        {
            return PathConditionRoad<GameWorldBase>::isNodeOk(pt) && !helpers::contains(blocked, pt);
        }
    };
    route.clear();
    return !helpers::contains(blocked, target)
           && gwb.getFreePathFinder().findPath(start, target, false, 100, &route, &length, nullptr,
                                               Condition(gwb, blocked));
}

void AdvancedAIPlayer::runSea()
{
    if(usefulHarbors_.empty())
        return;

    const AIParams& P = AIParams::get();
    updateEnemyPositions();
    updateCutOffGarrisons();
    updateHarborsToNewLand();
    clearHarborSpots();
    removeHutsOnHarborSpots();
    clearObstaclesAtHarborSpot();
    clearWayToHarborSpot();
    separateHomeIfTrapped();
    prioritizeFirstShip();
    // Auf kleinen Inseln geht es ohne Hafen nicht weiter, in engen Tälern manchmal auch nicht
    const bool isIslandFull =
      !hasRoomForMilitary_
      && (needsShipsToExpand()
          || (P.fullLandGF > 0 && currentGF_ > lastMilitarySiteGF_ + static_cast<unsigned>(P.fullLandGF)));
    if(isIslandFull || isHomeWithoutHarbor()
       || numMilitary() >= (hasEnemyOnlyBySea() ? P.seaMinMilitary : P.seaMinMilitaryLand))
        buildOnHarborSpot();
    // Auf kleinen Inseln nicht auf den fertigen Hafen warten, sonst ist der letzte Platz für die Werft weg
    if(shipyardSpot_.isValid() && canUseBq(aii.getBuildingQuality(shipyardSpot_), BuildingQuality::House)
       && hasHarborForShipyardSpot() && placeAt(BuildingType::Shipyard, shipyardSpot_))
    {
        shipyardSpot_ = MapPoint::invalid();
        clearedShipyardSpotUntil_ = 0;
    }
    if(aii.getHarbors().empty())
        return;
    buildShipyardNearHarbor();
    manageShipyards();
    directWaitingShips();
    manageExpeditions();
    connectHarborGarrisons();
    guardColonies();
    gatherSoldiersForLanding();
    if(P.seaAttack != 0 && ggs.isEnabled(AddonId::SEA_ATTACK) && profile_.attack)
    {
        buildHarborGarrison();
        scoutEnemyCoast();
    }
    if(std::getenv("RTTR_AI_DEBUG"))
    {
        unsigned waiting = 0, expedition = 0, exploring = 0, attacking = 0;
        for(const noShip* ship : aii.getShips())
        {
            waiting += ship->isWaitingForExpeditionInstructions();
            expedition += ship->isOnExpedition();
            exploring += ship->isOnExplorationExpedition();
            attacking += ship->isOnAttackMission();
        }
        std::cerr << "[sea] p=" << static_cast<int>(playerId) << " min=" << currentGF_ / 1200
                  << " harbors=" << aii.getHarbors().size() << " ships=" << aii.getNumShips() << " waiting=" << waiting
                  << " expedition=" << expedition << " exploring=" << exploring << " attacking=" << attacking << "\n";
    }
}

void AdvancedAIPlayer::prioritizeFirstShip()
{
    const bool isNeeded = AIParams::get().firstHarborFirst > 1 && aii.getNumShips() == 0
                          && (countSites(BuildingType::HarborBuilding) > 0 || countSites(BuildingType::Shipyard) > 0);
    if(isNeeded == prioritizesFirstShip_)
        return;
    BuildOrders order = GamePlayer::getStandardBuildOrder();
    std::stable_partition(order.begin(), order.end(), [](const BuildingType bt) {
        return bt == BuildingType::HarborBuilding || bt == BuildingType::Shipyard;
    });
    if(aii.ChangeBuildOrder(isNeeded, order))
        prioritizesFirstShip_ = isNeeded;
}

void AdvancedAIPlayer::clearHarborSpots()
{
    for(const HarborId harborId : usefulHarbors_)
    {
        const MapPoint spot = gwb.getHarborPoint(harborId);
        if(!aii.isOwnTerritory(spot) || !isSparedForHarbor(harborId)
           || aii.getBuildingQuality(spot) == BuildingQuality::Harbor
           || aii.isBuildingOnNode(spot, BuildingType::Woodcutter))
            continue;
        // Bis dorthin reicht auch die Umgebung der Hafenflagge
        for(const MapPoint pt : collectPoints(spot, 2))
        {
            const auto* flag = gwb.getSpecObj<noFlag>(pt);
            const MapPoint buildingPt = gwb.getNeighbour(pt, Direction::NorthWest);
            if(flag && flag->getPlayer() == playerId && (isNeededForHarbor(pt) || isNextToHarborFlag(pt))
               && !gwb.getSpecObj<noBuilding>(buildingPt) && !gwb.getSpecObj<noBuildingSite>(buildingPt))
                aii.DestroyFlag(flag);
        }
        clearBridgeheadSpot(harborId);
    }
}

void AdvancedAIPlayer::removeHutsOnHarborSpots()
{
    const BuildingType harbor = BuildingType::HarborBuilding;
    for(const HarborId harborId : usefulHarbors_)
    {
        const MapPoint spot = gwb.getHarborPoint(harborId);
        const auto* hut = gwb.getSpecObj<nobUsual>(spot);
        std::vector<Direction> route;
        if(hut && hut->getPlayer() == playerId && hut->getBuildingType() == BuildingType::Woodcutter
           && planConnection(hut->getFlagPos(), route, nullptr, nullptr, kLongConnectRadius, &harbor))
            aii.DestroyBuilding(spot);
    }
}

std::vector<MapPoint> AdvancedAIPlayer::treesAroundHarborFlag(MapPoint spot) const
{
    const MapPoint flagPos = gwb.getNeighbour(spot, Direction::SouthEast);
    const BuildingType harbor = BuildingType::HarborBuilding;
    std::vector<Direction> route;
    if(AIParams::get().clearHarborRoad == 0
       || planConnection(flagPos, route, nullptr, nullptr, kLongConnectRadius, &harbor))
        return {};
    // Der Wald steht oft so dicht um den Platz, dass nur ein Weg quer durch das Gebäude selbst frei bliebe
    std::vector<MapPoint> trees;
    constexpr unsigned kAccessRadius = 5;
    for(const MapPoint pt : collectPoints(flagPos, kAccessRadius))
        if(isWoodTree(pt))
            trees.push_back(pt);
    return trees;
}

void AdvancedAIPlayer::clearObstaclesAtHarborSpot()
{
    const int minMilitary = AIParams::get().harborSpotClearing;
    if(minMilitary <= 0 || !openingPlaced_ || static_cast<int>(numMilitary()) < minMilitary || hasHarborOrSite())
        return;
    const std::size_t numNodes = static_cast<std::size_t>(gwb.getWidth()) * gwb.getHeight();
    std::vector<int> blockedByTree(numNodes, 0), blockedByGranite(numNodes, 0);
    std::vector<MapPoint> trees, granite;
    std::optional<MapPoint> lockedSpot;
    for(const HarborId harborId : usefulHarbors_)
    {
        const MapPoint spot = gwb.getHarborPoint(harborId);
        if(!aii.isOwnTerritory(spot) || !onSameLand(spot, startPositions_[playerId]))
            continue;
        std::vector<MapPoint> obstacles;
        if(aii.getBuildingQuality(spot) == BuildingQuality::Harbor)
        {
            obstacles = treesAroundHarborFlag(spot);
            if(obstacles.empty())
                return; // einer reicht für den Anfang
            lockedSpot = spot;
        } else if(const auto houseObstacles = obstaclesToHouse(spot))
            obstacles = *houseObstacles;
        for(const MapPoint pt : obstacles)
        {
            const bool isGranite = gwb.getNO(pt)->getType() == NodalObjectType::Granite;
            int& value = (isGranite ? blockedByGranite : blockedByTree)[gwb.getIdx(pt)];
            if(value == 0)
                (isGranite ? granite : trees).push_back(pt);
            constexpr int kValue = 36; // Für eine Hütte genügt schon ein Hindernis
            value += kValue;
        }
    }
    clearObstacles(BuildingType::Woodcutter, trees, blockedByTree, 1);
    if(lockedSpot)
    {
        // Daneben ist oft kein Platz. Auf dem Hafenplatz selbst fällt der Holzfäller zuerst, was den Weg versperrt
        if(total(BuildingType::Woodcutter) >= staffableCount(BuildingType::Woodcutter))
        {
            if(currentGF_ >= nextGiveUpGF_)
                giveUpHutExcept(BuildingType::Woodcutter, {});
            return;
        }
        harborHutSpot_ = *lockedSpot;
        placeAt(BuildingType::Woodcutter, *lockedSpot, false, kLongConnectRadius);
        harborHutSpot_ = MapPoint::invalid();
    }
    if(hasSparePickaxe())
        clearObstacles(BuildingType::Quarry, granite, blockedByGranite, 1);
}

void AdvancedAIPlayer::clearWayToHarborSpot()
{
    constexpr unsigned kInterval = 500;
    if(AIParams::get().clearWayToHarbor == 0 || !openingPlaced_ || currentGF_ < nextHarborWayGF_ || hasHarborOrSite()
       || !needsShipsToExpand())
        return;
    nextHarborWayGF_ = currentGF_ + kInterval;
    watchHarborApproach();
    std::vector<MapPoint> spots;
    for(const HarborId harborId : usefulHarbors_)
    {
        const MapPoint spot = gwb.getHarborPoint(harborId);
        if(!onSameLand(spot, startPositions_[playerId]))
            continue;
        if(aii.isOwnTerritory(spot))
            return;
        spots.push_back(spot);
    }
    const bool isBeingClaimed =
      helpers::containsIf(
        aii.getBuildingSites(),
        [&](const noBuildingSite* site) { return claimsHarborSpot(site->getBuildingType(), site->getPos()); })
      || helpers::containsIf(pendingSites_,
                             [&](const PendingSite& site) { return claimsHarborSpot(site.type, site.pos); });
    if(isBeingClaimed)
        return;
    // Von diesen Plätzen aus gehört der Hafenplatz auch einem kleinen Militärgebäude
    std::vector<MapPoint> sites;
    constexpr unsigned kMaxDistance = 7;
    for(const MapPoint spot : spots)
    {
        for(const MapPoint pt : collectPoints(spot, kMaxDistance))
        {
            if(isMilitarySiteWithoutTrees(pt))
                sites.push_back(pt);
        }
    }
    if(sites.empty())
    {
        if(AIParams::get().fellForApproach != 0)
            sites = sitesTowardsHarborSpots();
        if(!sites.empty())
            clearWayToOneOf(sites);
        return;
    }
    // Sobald dort etwas passt, geht das jedem anderen Militärgebäude vor
    constexpr int kMaxTries = 8;
    int tries = 0;
    for(const MapPoint site : sites)
    {
        if(!canUseBq(aii.getBuildingQuality(site), BuildingQuality::Hut)
           || isCutOff(gwb.getNeighbour(site, Direction::SouthEast)))
            continue;
        for(const BuildingType bt : {BuildingType::Barracks, BuildingType::Guardhouse})
        {
            if(!aii.canBuildBuildingtype(bt) || !claimsHarborSpot(bt, site))
                continue;
            if(!canAfford(bt))
                return;
            if(placeAt(bt, site, false, kLongConnectRadius))
            {
                lastMilitarySiteGF_ = currentGF_;
                return;
            }
            if(++tries >= kMaxTries)
                break;
        }
        if(tries >= kMaxTries)
            break;
    }
    clearWayToOneOf(sites);
}

bool AdvancedAIPlayer::isMilitarySiteWithoutTrees(const MapPoint pt) const
{
    const NodalObjectType type = gwb.getNO(pt)->getType();
    return aii.isOwnTerritory(pt) && !gwb.getNode(pt).boundary_stones[BorderStonePos::OnPoint]
           && (type == NodalObjectType::Nothing || type == NodalObjectType::Environment || isWoodTree(pt))
           && isBuildableWithoutObstacles(pt) && isMilitaryAllowedAt(pt);
}

std::vector<unsigned> AdvancedAIPlayer::landsWithoutNeedForGarrisons() const
{
    const int maxGarrisons = AIParams::get().maxIdleColony;
    if(maxGarrisons <= 0 || !hasEnemyOnlyBySea())
        return {};
    std::map<unsigned, int> numGarrisons;
    for(const nobMilitary* building : aii.getMilitaryBuildings())
        ++numGarrisons[landRegions_[gwb.getIdx(building->getPos())]];
    for(const noBuildingSite* site : aii.getBuildingSites())
    {
        if(BuildingProperties::isMilitary(site->getBuildingType()))
            ++numGarrisons[landRegions_[gwb.getIdx(site->getPos())]];
    }
    for(unsigned player = 0; player < gwb.getNumPlayers(); ++player)
    {
        if(!aii.isPlayerAttackable(player))
            continue;
        for(const nobMilitary* building : gwb.getPlayer(player).getBuildingRegister().getMilitaryBuildings())
            numGarrisons.erase(landRegions_[gwb.getIdx(building->getPos())]);
    }
    std::vector<unsigned> result;
    for(const auto& land : numGarrisons)
    {
        if(land.second >= maxGarrisons && land.first != landRegions_[gwb.getIdx(startPositions_[playerId])])
            result.push_back(land.first);
    }
    return result;
}

unsigned AdvancedAIPlayer::closestMilitaryTo(const std::vector<unsigned>& distances) const
{
    unsigned closest = UINT_MAX;
    if(const nobHQ* hq = aii.getHeadquarter())
        closest = distances[gwb.getIdx(hq->getPos())];
    for(const nobMilitary* building : aii.getMilitaryBuildings())
        closest = std::min(closest, distances[gwb.getIdx(building->getPos())]);
    for(const noBuildingSite* site : aii.getBuildingSites())
    {
        if(BuildingProperties::isMilitary(site->getBuildingType()))
            closest = std::min(closest, distances[gwb.getIdx(site->getPos())]);
    }
    return closest;
}

void AdvancedAIPlayer::watchHarborApproach()
{
    const std::vector<MapPoint> spots = harborSpotsToClaim();
    if(spots.empty() || !hasEnemyOnlyBySea())
        return;
    const unsigned closest = closestMilitaryTo(walkDistancesFrom(spots));
    if(closest < closestHarborApproach_)
    {
        closestHarborApproach_ = closest;
        harborApproachGF_ = currentGF_;
    }
}

unsigned AdvancedAIPlayer::minHarborApproach() const
{
    const AIParams& params = AIParams::get();
    const bool isStuck = params.stuckApproach > 0 && closestHarborApproach_ != UINT_MAX && !hasHarborOrSite()
                         && currentGF_ >= harborApproachGF_ + static_cast<unsigned>(params.stuckApproachGF);
    return isStuck ? static_cast<unsigned>(params.stuckApproach) : kMinHarborApproach;
}

std::vector<MapPoint> AdvancedAIPlayer::sitesTowardsHarborSpots() const
{
    const std::vector<MapPoint> spots = harborSpotsToClaim();
    if(spots.empty() || !hasEnemyOnlyBySea())
        return {};
    const std::vector<unsigned> distances = walkDistancesFrom(spots);
    const unsigned closest = closestMilitaryTo(distances);
    if(closest == UINT_MAX)
        return {};
    std::vector<MapPoint> sites;
    RTTR_FOREACH_PT(MapPoint, gwb.getSize())
    {
        const unsigned distance = distances[gwb.getIdx(pt)];
        if(distance >= closest || closest - distance < minHarborApproach() || !isMilitarySiteWithoutTrees(pt))
            continue;
        // Dort lässt sich schon bauen
        if(!isKnownUnreachable(pt) && canUseBq(aii.getBuildingQuality(pt), BuildingQuality::Hut)
           && !isCutOff(gwb.getNeighbour(pt, Direction::SouthEast)))
            return {};
        sites.push_back(pt);
    }
    return sites;
}

bool AdvancedAIPlayer::clearWayToOneOf(const std::vector<MapPoint>& sites, std::vector<MapPoint>* treesOnWay)
{
    const std::vector<char> inReach = treesInReach();
    const std::vector<MapPoint> previousOnWay = shortestWaysWithFelling(inReach);
    std::vector<MapPoint> fewestTrees;
    for(const MapPoint site : sites)
    {
        const MapPoint flag = gwb.getNeighbour(site, Direction::SouthEast);
        if(!previousOnWay[gwb.getIdx(flag)].isValid())
            continue;
        std::vector<MapPoint> trees;
        for(MapPoint pt = flag; pt.isValid(); pt = previousOnWay[gwb.getIdx(pt)])
            if(isWoodTree(pt))
                trees.push_back(pt);
        if(isWoodTree(site))
        {
            if(trees.empty() && !inReach[gwb.getIdx(site)])
                continue;
            trees.push_back(site);
        }
        if(!trees.empty() && (fewestTrees.empty() || trees.size() < fewestTrees.size()))
            fewestTrees = trees;
    }
    if(treesOnWay)
        *treesOnWay = fewestTrees;
    keepWayClear(fewestTrees);
    return fellTrees(fewestTrees);
}

bool AdvancedAIPlayer::quarryClearsHarborSpot(MapPoint pt) const
{
    if(hasHarborOrSite())
        return false;
    const auto isGranite = [&](MapPoint cur) { return gwb.getNO(cur)->getType() == NodalObjectType::Granite; };
    // Der Steinmetz nimmt zuerst, was am nächsten liegt
    constexpr unsigned kMaxNearer = 8;
    const auto clears = [&](MapPoint hut, MapPoint granite) {
        const unsigned distance = gwb.calcDistance(hut, granite);
        if(distance > nofFarmhand::getWorkRadius(ggs, Job::Stonemason))
            return false;
        return helpers::countIf(collectPoints(hut, distance),
                                [&](MapPoint cur) { return isGranite(cur) && gwb.calcDistance(hut, cur) < distance; })
               <= kMaxNearer;
    };
    return helpers::containsIf(usefulHarbors_, [&](const HarborId harborId) {
        const MapPoint spot = gwb.getHarborPoint(harborId);
        const unsigned owner = gwb.getNode(spot).owner;
        if(!isGranite(spot) || (owner != 0 && !aii.isOwnTerritory(spot)) || !onSameLand(pt, startPositions_[playerId])
           || !clears(pt, spot))
            return false;
        return !helpers::containsIf(positionsOf(BuildingType::Quarry), [&](MapPoint hut) { return clears(hut, spot); });
    });
}

int AdvancedAIPlayer::numHammersForShipwright() const
{
    if(AIParams::get().shipwrightFirst == 0 || stock(Job::Shipwright) > 0 || !hasHarborOrSite())
        return 0;
    // Wartende Baustellen nehmen einen neuen Hammer für ihren Bauarbeiter, bevor die Werft an der Reihe ist
    const int waitingSites = total(BuildingType::Shipyard) > 0 ?
                               std::max(0, static_cast<int>(aii.getBuildingSites().size()) - stock(Job::Builder)) :
                               0;
    return std::max(0, waitingSites + 1 - stock(GoodType::Hammer));
}

void AdvancedAIPlayer::clearBridgeheadSpot(HarborId harborId)
{
    // Ohne Hafen kommt kein Nachschub zu eroberten Gebäuden
    const MapPoint spot = gwb.getHarborPoint(harborId);
    if(AIParams::get().clearBridgehead == 0 || aii.getHarbors().empty() || aii.getNumShips() == 0
       || gwb.getNO(spot)->getBM() != BlockingManner::None || bridgeheadBuildings(harborId) < 2
       || helpers::containsIf(aii.getHarbors(),
                              [&](const nobHarborBuilding* harbor) { return isNextToHarbor(*harbor, spot); }))
        return;
    const nobMilitary* blocking = nullptr;
    for(const MapPoint pt : collectPoints(spot, 2))
    {
        const BlockingManner bm = gwb.getNO(pt)->getBM();
        // Bäume und Steine daneben verhindern den Hafen auch ohne das Gebäude
        if(bm == BlockingManner::Tree || bm == BlockingManner::FlagsAround)
        {
            if(gwb.calcDistance(pt, spot) == 1)
                return;
        } else if(bm == BlockingManner::Building)
        {
            const auto* building = gwb.getSpecObj<nobMilitary>(pt);
            if(blocking || !building || building->getPlayer() != playerId)
                return;
            blocking = building;
        }
    }
    if(!blocking)
        return;
    // Der Platz muss danach noch uns gehören
    unsigned ownDistance = UINT_MAX;
    unsigned enemyDistance = UINT_MAX;
    for(const nobBaseMilitary* building : gwb.lookForMilitaryBuildings(spot, 2))
    {
        const unsigned distance = gwb.calcDistance(building->getPos(), spot);
        if(building == blocking || distance > building->getMilitaryRadius())
            continue;
        unsigned& nearest = building->getPlayer() == playerId ? ownDistance : enemyDistance;
        nearest = std::min(nearest, distance);
    }
    if(ownDistance < enemyDistance)
        aii.DestroyBuilding(blocking);
}

unsigned AdvancedAIPlayer::numStoredSoldiers() const
{
    const auto& warehouses = aii.getStorehouses();
    return std::accumulate(warehouses.begin(), warehouses.end(), 0u,
                           [](unsigned sum, const nobBaseWarehouse* wh) { return sum + wh->getNumSoldiers(); });
}

int AdvancedAIPlayer::stonesForFirstColony() const
{
    // Mit eigenem Granit kommen immer wieder neue Steine nach
    if(total(BuildingType::Quarry) > 0 || total(BuildingType::GraniteMine) > 0 || !hasEnemyOnlyBySea())
        return 0;
    const auto isOverseas = [&](const MapPoint pt) { return !onSameLand(pt, startPositions_[playerId]); };
    if(helpers::containsIf(aii.getHarbors(),
                           [&](const nobHarborBuilding* harbor) { return isOverseas(harbor->getPos()); })
       || std::none_of(usefulHarbors_.begin(), usefulHarbors_.end(), [&](const HarborId harborId) {
              return isOverseas(gwb.getHarborPoint(harborId)) && gwb.isHarborPointFree(harborId, playerId);
          }))
        return 0;
    int stones = BUILDING_COSTS[BuildingType::HarborBuilding].stones;
    if(!hasHarborOrSite())
        stones += BUILDING_COSTS[BuildingType::HarborBuilding].stones;
    if(total(BuildingType::Shipyard) == 0)
        stones += BUILDING_COSTS[BuildingType::Shipyard].stones;
    return stones;
}

bool AdvancedAIPlayer::isHomeWithoutHarbor() const
{
    const MapPoint home = startPositions_[playerId];
    return aii.isOwnTerritory(home) && !aii.getHarbors().empty()
           && !helpers::containsIf(positionsOf(BuildingType::HarborBuilding),
                                   [&](const MapPoint pt) { return onSameLand(pt, home); });
}

bool AdvancedAIPlayer::buildOnHarborSpot()
{
    // Geht der Hafen der Heimat verloren, kommt von dort nichts mehr zu den Kolonien. Deren Baustellen warten dann ewig
    // auf Material und dürfen den neuen Hafen nicht aufhalten
    const bool isHomeCutOff = isHomeWithoutHarbor();
    if(!isHomeCutOff && total(BuildingType::HarborBuilding) > 0)
        return false;
    // Fehlen Steine, nehmen die vielen anderen Bauten dem ersten Hafen sonst stundenlang jeden weg
    const bool isFirst = (aii.getHarbors().empty() || isHomeCutOff) && AIParams::get().firstHarborFirst != 0;
    const bool missesHarborToEnemy = !aii.getHarbors().empty() && !hasHarborToEnemy();
    const bool mayBuildAnywhere = isFirst || canAfford(BuildingType::HarborBuilding);
    if(!mayBuildAnywhere && (!missesHarborToEnemy || AIParams::get().harborToEnemyFirst == 0))
        return false;
    // Nur aus dem Umkreis eines Hafens fahren Soldaten mit. Warten viele im Lager, hilft ein zweiter Hafen
    constexpr unsigned kManyStoredSoldiers = 20;
    const unsigned minDistance =
      AIParams::get().maxHarborGarrison > 0 && hasEnemyOnlyBySea() && numStoredSoldiers() >= kManyStoredSoldiers ?
        BASE_ATTACKING_DISTANCE :
        2 * BASE_ATTACKING_DISTANCE;
    const bool missesHarborToNewLand = !hasHarborToNewLand();
    for(const HarborId harborId : usefulHarbors_)
    {
        const MapPoint pt = gwb.getHarborPoint(harborId);
        if(!aii.isOwnTerritory(pt) || aii.getBuildingQuality(pt) != BuildingQuality::Harbor
           || (isHomeCutOff && !onSameLand(pt, startPositions_[playerId])))
            continue;
        // Ein Hafen ohne Platz für die Werft bekommt nie ein Schiff
        if(shipyardSpot_.isValid() && aii.getNumShips() == 0 && !isShipyardAtHarbor(shipyardSpot_, harborId))
            continue;
        // Weitere Häfen auf demselben Land nur mit Abstand, sonst binden sie bloß Material
        const bool isFirstToEnemy = missesHarborToEnemy && leadsToEnemy(harborId);
        if(!mayBuildAnywhere && !isFirstToEnemy)
            continue;
        const bool isFirstToLand =
          !isFirst && (leadsToNeededGold(harborId) || (missesHarborToNewLand && leadsToNewLand(harborId)));
        if(!isFirstToEnemy && !isFirstToLand
           && std::any_of(aii.getHarbors().begin(), aii.getHarbors().end(), [&](const nobHarborBuilding* harbor) {
                  return onSameLand(harbor->getPos(), pt) && gwb.calcDistance(harbor->getPos(), pt) < minDistance;
              }))
            continue;
        // Für den ersten Hafen lohnt sich auch eine lange Straße
        if(placeAt(BuildingType::HarborBuilding, pt)
           || ((isFirst || isFirstToLand) && placeAt(BuildingType::HarborBuilding, pt, false, kLongConnectRadius)))
            return true;
    }
    return false;
}

namespace {
    constexpr unsigned kShipyardRadius = 7;
    constexpr unsigned kMaxShipyardRadius = 14;
} // namespace

bool AdvancedAIPlayer::needsShipsToExpand() const
{
    return hasEnemyOnlyBySea() || (!hasRoomForMilitary_ && totalMilitary() == 0);
}

void AdvancedAIPlayer::separateHomeIfTrapped()
{
    const AIParams& P = AIParams::get();
    if(P.coloniesWhenTrapped == 0 || isHomeSeparated_ || aii.getHarbors().empty() || aii.getNumShips() == 0
       || hasRoomForMilitary_ || hasEnemyOnlyBySea())
        return;
    // Vielleicht geht es noch weiter, etwa wenn ein Wald gefällt ist oder ein Gegner fällt
    if(totalMilitary() > 0
       && (P.trappedLandGF == 0 || numLandTargets_ > 0
           || currentGF_ < lastMilitarySiteGF_ + static_cast<unsigned>(P.trappedLandGF)))
        return;
    // Fahren die Schiffe nirgendwohin, von wo es zum Gegner geht, bleibt nur der Landweg. Führen sie ans andere Ufer
    // des eigenen Landes, geht es dort auch ohne Seeangriff weiter
    const bool canAttackBySea = ggs.isEnabled(AddonId::SEA_ATTACK) && P.seaAttack != 0;
    const bool hasWayToEnemy = helpers::containsIf(aii.getHarbors(), [&](const nobHarborBuilding* harbor) {
        return helpers::containsIf(harborsAcrossSea(harbor->getHarborPosID()), [&](const HarborId harborId) {
            const MapPoint pt = gwb.getHarborPoint(harborId);
            return !aii.isOwnTerritory(pt) && (canAttackBySea || onSameLand(pt, startPositions_[playerId]))
                   && helpers::containsIf(enemyPositions_, [&](const MapPoint enemyPos) {
                          return enemyPos.isValid() && onSameLand(pt, enemyPos);
                      });
        });
    });
    if(!hasWayToEnemy)
        return;
    isHomeSeparated_ = true;
    const unsigned home = landRegions_[gwb.getIdx(startPositions_[playerId])];
    const unsigned rest = *std::max_element(landRegions_.begin(), landRegions_.end()) + 1;
    RTTR_FOREACH_PT(MapPoint, gwb.getSize())
    {
        const unsigned idx = gwb.getIdx(pt);
        if(aii.isOwnTerritory(pt))
            continue;
        if(landRegions_[idx] == home)
            landRegions_[idx] = rest;
        walkDistances_[idx] = UINT_MAX;
    }
}

bool AdvancedAIPlayer::hasHarborOrSite() const
{
    return !aii.getHarbors().empty() || total(BuildingType::HarborBuilding) > 0;
}

bool AdvancedAIPlayer::isShipyardAtHarbor(MapPoint pt) const
{
    return helpers::containsIf(aii.getHarbors(), [&](const nobHarborBuilding* harbor) {
        return isShipyardAtHarbor(pt, harbor->getHarborPosID());
    });
}

bool AdvancedAIPlayer::isShipyardAtHarbor(MapPoint pt, HarborId harborId) const
{
    const unsigned distance = gwb.calcDistance(pt, gwb.getHarborPoint(harborId));
    if(distance <= kShipyardRadius)
        return true;
    if(distance > kMaxShipyardRadius)
        return false;
    // Weiter weg zählt nur, ob dort Schiffe für diesen Hafen entstehen können
    constexpr unsigned kWorkRadius = 5;          // der Schiffsbauer sucht bis 8
    constexpr unsigned kMaxWalkingDistance = 12; // und geht bis 15
    const MapPoint flagPos = gwb.getNeighbour(pt, Direction::SouthEast);
    return gwb.checkPointsInRadius(
      flagPos, kWorkRadius,
      [&](const MapPoint shipPos, unsigned) {
          const SeaId seaId = gwb.getSeaFromCoastalPoint(shipPos);
          return seaId && gwb.isHarborAtSea(harborId, seaId)
                 && gwb.findHumanPath(flagPos, shipPos, kMaxWalkingDistance);
      },
      false);
}

bool AdvancedAIPlayer::isShoreInReachOfShipyard(MapPoint pt) const
{
    // Auch direkt am Hafen liegt das Ufer manchmal zu weit weg oder ist verbaut. Dann entsteht dort nie ein Schiff.
    // Mehrere Plätze, weil noch Straßen und Bäume dazukommen
    unsigned numMissing = static_cast<unsigned>(std::max(0, AIParams::get().shipSpotsAtYard));
    if(numMissing == 0)
        return true;
    constexpr unsigned kWorkRadius = 8;
    constexpr unsigned kMaxWalkingDistance = 15;
    const MapPoint flagPos = gwb.getNeighbour(pt, Direction::SouthEast);
    return gwb.checkPointsInRadius(
      flagPos, kWorkRadius,
      [&](const MapPoint shipPos, unsigned) {
          const NodalObjectType type = gwb.getNO(shipPos)->getType();
          return aii.isOwnTerritory(shipPos)
                 && (type == NodalObjectType::Nothing || type == NodalObjectType::Environment)
                 && gwb.isCoastalPointToSeaWithHarbor(shipPos) && !gwb.isOnRoad(shipPos)
                 && gwb.findHumanPath(flagPos, shipPos, kMaxWalkingDistance) && --numMissing == 0;
      },
      false);
}

bool AdvancedAIPlayer::leadsToNeededGold(HarborId harborId) const
{
    if(AIParams::get().goldSeaHarbor == 0 || total(BuildingType::GoldMine) > 0)
        return false;
    const std::vector<HarborId> landings = harborsAcrossSea(harborId);
    if(helpers::containsIf(aii.getHarbors(), [&](const nobHarborBuilding* harbor) {
           return helpers::contains(landings, harbor->getHarborPosID());
       }))
        return false;
    return helpers::containsIf(landings, [&](const HarborId landing) {
        const MapPoint spot = gwb.getHarborPoint(landing);
        const auto isFreeGold = [&](const MapPoint pt, unsigned) {
            return gwb.getNode(pt).owner == 0 && onSameLand(pt, spot)
                   && aii.getResourceRating(pt, AIResource::Gold) > 0;
        };
        return colonyValue(landing) > 0 && gwb.checkPointsInRadius(spot, HARBOR_RADIUS, isFreeGold, false);
    });
}

bool AdvancedAIPlayer::leadsToNewLand(HarborId harborId) const
{
    return helpers::contains(harborsToNewLand_, harborId);
}

bool AdvancedAIPlayer::hasHarborToNewLand() const
{
    return helpers::containsIf(
      aii.getHarbors(), [&](const nobHarborBuilding* harbor) { return leadsToNewLand(harbor->getHarborPosID()); });
}

void AdvancedAIPlayer::updateHarborsToNewLand()
{
    harborsToNewLand_.clear();
    if(AIParams::get().landSeaHarbor == 0 || aii.getHarbors().empty() || aii.getNumShips() == 0)
        return;
    std::vector<HarborId> reachable;
    for(const nobHarborBuilding* harbor : aii.getHarbors())
    {
        if(countShipsAtHarbor(harbor->getHarborPosID()) == 0)
            continue;
        for(const HarborId harborId : harborsAcrossSea(harbor->getHarborPosID()))
        {
            if(!helpers::contains(reachable, harborId))
                reachable.push_back(harborId);
        }
    }
    if(helpers::containsIf(reachable, [&](const HarborId harborId) { return colonyValue(harborId) > 0; }))
        return;
    std::vector<HarborId> landings;
    std::copy_if(
      usefulHarbors_.begin(), usefulHarbors_.end(), std::back_inserter(landings),
      [&](const HarborId harborId) { return !helpers::contains(reachable, harborId) && colonyValue(harborId) > 0; });
    std::copy_if(usefulHarbors_.begin(), usefulHarbors_.end(), std::back_inserter(harborsToNewLand_),
                 [&](const HarborId harborId) {
                     const std::vector<HarborId> others = harborsAcrossSea(harborId);
                     return helpers::containsIf(
                       landings, [&](const HarborId landing) { return helpers::contains(others, landing); });
                 });
}

bool AdvancedAIPlayer::needsOwnShipyard(HarborId harborId) const
{
    return !canShipsReach(harborId)
           && (leadsToEnemy(harborId) || leadsToNeededGold(harborId) || leadsToNewLand(harborId))
           && !helpers::containsIf(positionsOf(BuildingType::Shipyard),
                                   [&](const MapPoint yard) { return isShipyardAtHarbor(yard, harborId); });
}

bool AdvancedAIPlayer::hasHarborForShipyardSpot() const
{
    return helpers::containsIf(positionsOf(BuildingType::HarborBuilding), [&](const MapPoint pos) {
        // Sonst nimmt die Straße der Werft dem Hafen den einzigen Anschluss, und ohne ihn nützt sie nichts
        return isShipyardAtHarbor(shipyardSpot_, gwb.getHarborPointID(pos))
               && (AIParams::get().harborRoadFirst == 0
                   || isFlagConnected(gwb.getNeighbour(pos, Direction::SouthEast)));
    });
}

void AdvancedAIPlayer::reserveShipyardSpot()
{
    shipyardSpot_ = MapPoint::invalid();
    if(currentGF_ < clearedShipyardSpotUntil_ && aii.isOwnTerritory(clearedShipyardSpot_))
    {
        shipyardSpot_ = clearedShipyardSpot_;
        return;
    }
    if(usefulHarbors_.empty())
        return;
    const bool isFirst = total(BuildingType::Shipyard) == 0 && aii.getNumShips() == 0;
    if(isFirst ? !needsShipsToExpand() && !hasHarborOrSite() : aii.getNumShips() == 0)
        return;
    constexpr unsigned kManySpots = 10;
    unsigned numSpots = 0;
    bool isSafeSpot = false;
    for(const HarborId harborId : usefulHarbors_)
    {
        const MapPoint harborPos = gwb.getHarborPoint(harborId);
        if(!aii.isOwnTerritory(harborPos)
           || (isFirst ? !onSameLand(harborPos, startPositions_[playerId]) : !needsOwnShipyard(harborId)))
            continue;
        // Steht der Hafen schon, muss die Werft zu ihm passen
        if(isFirst && hasHarborOrSite() && !gwb.getSpecObj<noBaseBuilding>(harborPos) && !isNearPendingSite(harborPos))
            continue;
        const MapPoint harborFlagPos = gwb.getNeighbour(harborPos, Direction::SouthEast);
        // Nach Abstand sortiert, der erste Platz ist also der nächste
        for(const MapPoint pt : collectPoints(harborPos, kMaxShipyardRadius))
        {
            if(!aii.isOwnTerritory(pt) || !canUseBq(aii.getBuildingQuality(pt), BuildingQuality::House)
               || gwb.calcDistance(pt, harborPos) <= 2 || isKnownUnreachable(pt) || isNearPendingSite(pt)
               || gwb.calcDistance(gwb.getNeighbour(pt, Direction::SouthEast), harborPos) <= 1
               || gwb.calcDistance(gwb.getNeighbour(pt, Direction::SouthEast), harborFlagPos) <= 1
               || !isShipyardAtHarbor(pt, harborId) || !isShoreInReachOfShipyard(pt))
                continue;
            // Direkt neben dem Hafen nimmt dessen Bau oft den Platz weg
            constexpr unsigned kSafeDistance = 4;
            if(!shipyardSpot_.isValid() || (!isSafeSpot && gwb.calcDistance(pt, harborPos) >= kSafeDistance))
            {
                shipyardSpot_ = pt;
                isSafeSpot = gwb.calcDistance(pt, harborPos) >= kSafeDistance;
            }
            if(++numSpots >= kManySpots)
            {
                shipyardSpot_ = MapPoint::invalid();
                return;
            }
        }
    }
    if(isFirst && !shipyardSpot_.isValid())
        clearForestForShipyard();
}

void AdvancedAIPlayer::clearForestForShipyard()
{
    const int maxHuts = AIParams::get().shipyardForestHuts;
    constexpr unsigned kInterval = 500;
    if(maxHuts <= 0 || !openingPlaced_ || !aii.canBuildBuildingtype(BuildingType::Shipyard))
        return;
    if(currentGF_ < nextShipyardForestGF_)
    {
        if(forestShipyardSpot_.isValid() && aii.isOwnTerritory(forestShipyardSpot_))
            shipyardSpot_ = forestShipyardSpot_;
        return;
    }
    nextShipyardForestGF_ = currentGF_ + kInterval;
    forestShipyardSpot_ = MapPoint::invalid();
    const std::size_t numNodes = static_cast<std::size_t>(gwb.getWidth()) * gwb.getHeight();
    std::vector<int> blockedByTree(numNodes, 0);
    std::vector<MapPoint> trees;
    std::vector<MapPoint> treesOnSpot;
    for(const MapPoint harborPos : positionsOf(BuildingType::HarborBuilding))
    {
        const HarborId harborId = gwb.getHarborPointID(harborPos);
        if(!helpers::contains(usefulHarbors_, harborId) || !onSameLand(harborPos, startPositions_[playerId]))
            continue;
        for(const MapPoint pt : collectPoints(harborPos, kMaxShipyardRadius))
        {
            const auto obstacles = obstaclesToHouse(pt);
            if(!obstacles || obstacles->empty() || isCutOff(gwb.getNeighbour(pt, Direction::SouthEast))
               || helpers::containsIf(*obstacles, [&](const MapPoint cur) { return !isWoodTree(cur); })
               || !isShipyardAtHarbor(pt, harborId) || !isShoreInReachOfShipyard(pt))
                continue;
            // Je weniger im Weg steht, desto eher ist der Platz frei
            constexpr int kValue = 36;
            const auto numTrees = static_cast<int>(obstacles->size());
            for(const MapPoint tree : *obstacles)
            {
                int& value = blockedByTree[gwb.getIdx(tree)];
                if(value == 0)
                    trees.push_back(tree);
                value += kValue / (numTrees * numTrees);
            }
            if(!forestShipyardSpot_.isValid() || obstacles->size() < treesOnSpot.size())
            {
                forestShipyardSpot_ = pt;
                treesOnSpot = *obstacles;
            }
        }
    }
    shipyardSpot_ = forestShipyardSpot_;
    if(!shipyardSpot_.isValid() || clearObstacles(BuildingType::Woodcutter, trees, blockedByTree, maxHuts)
       || total(BuildingType::Woodcutter) < staffableCount(BuildingType::Woodcutter))
        return;
    // Ohne Schiff wartet am Hafen alles, also muss notfalls ein anderer Holzfäller umziehen
    const auto reachesSpot = [&](const MapPoint hut) {
        constexpr unsigned kWorkRadius = 6;
        return helpers::containsIf(treesOnSpot,
                                   [&](const MapPoint tree) { return gwb.calcDistance(hut, tree) <= kWorkRadius; });
    };
    if(helpers::containsIf(positionsOf(BuildingType::Woodcutter), reachesSpot))
        return;
    const auto& huts = aii.getBuildings(BuildingType::Woodcutter);
    freeAxeOfWorst(std::vector<const nobUsual*>(huts.begin(), huts.end()));
}

std::vector<HarborId> AdvancedAIPlayer::harborsToEnemyAtSeparateSea() const
{
    if(!hasEnemyOnlyBySea())
        return {};
    std::vector<HarborId> harbors;
    for(const nobHarborBuilding* harbor : aii.getHarbors())
    {
        if(leadsToEnemy(harbor->getHarborPosID()))
            harbors.push_back(harbor->getHarborPosID());
    }
    return harbors.size() < aii.getHarbors().size() ? harbors : std::vector<HarborId>{};
}

unsigned AdvancedAIPlayer::countShipsAtHarbor(HarborId harborId) const
{
    return static_cast<unsigned>(std::count_if(aii.getShips().begin(), aii.getShips().end(), [&](const noShip* ship) {
        return gwb.isHarborAtSea(harborId, ship->getSeaID());
    }));
}

bool AdvancedAIPlayer::canShipsReach(HarborId harborId) const
{
    return AIParams::get().shipsPerSea <= 0 || aii.getNumShips() == 0 || countShipsAtHarbor(harborId) > 0;
}

bool AdvancedAIPlayer::hasShipToTarget(HarborId harborId, MapPoint target) const
{
    return AIParams::get().shipsPerSea <= 0 || helpers::containsIf(aii.getShips(), [&](const noShip* ship) {
               return gwb.isHarborAtSea(harborId, ship->getSeaID())
                      && helpers::containsIf(usefulHarbors_, [&](const HarborId landing) {
                             return gwb.isHarborAtSea(landing, ship->getSeaID())
                                    && gwb.calcDistance(gwb.getHarborPoint(landing), target) <= SEAATTACK_DISTANCE;
                         });
           });
}

bool AdvancedAIPlayer::buildShipyardNearHarbor()
{
    // Liegt das Land des Gegners hinter einem weiteren Meer, kommt kein Schiff der ersten Werft dorthin
    for(const nobHarborBuilding* harbor : aii.getHarbors())
    {
        const HarborId harborId = harbor->getHarborPosID();
        if(!needsOwnShipyard(harborId))
            continue;
        if(placeNear(BuildingType::Shipyard, {harbor->getPos()}, kShipyardRadius)
           || placeNear(BuildingType::Shipyard, {harbor->getPos()}, kMaxShipyardRadius))
            return true;
        makeRoomForShipyard({harborId});
    }
    const std::vector<HarborId> separateHarbors = harborsToEnemyAtSeparateSea();
    if(!separateHarbors.empty())
    {
        const std::vector<MapPoint> yards = positionsOf(BuildingType::Shipyard);
        std::vector<MapPoint> centers;
        for(const HarborId harborId : separateHarbors)
        {
            if(std::any_of(yards.begin(), yards.end(),
                           [&](const MapPoint yard) { return isShipyardAtHarbor(yard, harborId); }))
                return false;
            centers.push_back(gwb.getHarborPoint(harborId));
        }
        return placeNear(BuildingType::Shipyard, centers, kShipyardRadius)
               || placeNear(BuildingType::Shipyard, centers, kMaxShipyardRadius);
    }
    std::vector<MapPoint> centers;
    for(const nobHarborBuilding* harbor : aii.getHarbors())
        centers.push_back(harbor->getPos());
    // Eine Werft nur für Boote kann weitab vom Hafen stehen
    const auto& shipyards = aii.getBuildings(BuildingType::Shipyard);
    const bool hasShipyard =
      collectsBoats() ? countSites(BuildingType::Shipyard) + countPendingSites(BuildingType::Shipyard) > 0
                          || std::any_of(shipyards.begin(), shipyards.end(),
                                         [&](const nobUsual* yard) { return isShipyardAtHarbor(yard->getPos()); }) :
                        total(BuildingType::Shipyard) > 0;
    if(hasShipyard)
        return false;
    // Ohne Schiff nützt auch der erste Hafen nichts
    const bool isFirst = aii.getNumShips() == 0 && AIParams::get().firstHarborFirst != 0;
    if(!isFirst && !canAfford(BuildingType::Shipyard))
        return false;
    // Direkt am Hafen ist oft alles verbaut, ohne Werft fährt aber nie ein Schiff
    if(!placeNear(BuildingType::Shipyard, centers, kShipyardRadius)
       && !placeNear(BuildingType::Shipyard, centers, kMaxShipyardRadius))
    {
        if(isFirst)
        {
            std::vector<HarborId> harborIds;
            for(const nobHarborBuilding* harbor : aii.getHarbors())
                harborIds.push_back(harbor->getHarborPosID());
            makeRoomForShipyard(harborIds);
        }
        return false;
    }
    shipyardSpot_ = MapPoint::invalid();
    return true;
}

void AdvancedAIPlayer::makeRoomForShipyard(const std::vector<HarborId>& harborIds)
{
    if(AIParams::get().shipyardClearing == 0 || currentGF_ < clearedShipyardSpotUntil_
       || !aii.canBuildBuildingtype(BuildingType::Shipyard))
        return;
    const auto isInTheWay = [&](const nobUsual* building) {
        const MapPoint pos = building->getPos();
        return helpers::containsIf(harborIds,
                                   [&](const HarborId harborId) { return isShipyardAtHarbor(pos, harborId); })
               && isShoreInReachOfShipyard(pos);
    };
    const nobUsual* best = nullptr;
    int mostOfType = 1;
    for(const BuildingType bt : helpers::enumRange<BuildingType>())
    {
        // Wo ein mittleres Haus steht, passt auch die Werft hin
        if(BUILDING_SIZE[bt] != BuildingQuality::House || BuildingProperties::isMilitary(bt)
           || BuildingProperties::isWareHouse(bt) || countBuildings(bt) <= mostOfType)
            continue;
        for(const nobUsual* building : aii.getBuildings(bt))
        {
            if(!isInTheWay(building))
                continue;
            best = building;
            mostOfType = countBuildings(bt);
            break;
        }
    }
    // Auf kleinen Inseln steht dort das einzige Sägewerk. Ohne Holzfäller nützt es nichts, solange genug Bretter da
    // sind
    constexpr int kBoardsWithoutSawmill = 20;
    if(!best && aii.getNumShips() == 0 && total(BuildingType::Woodcutter) == 0
       && stock(GoodType::Boards) >= kBoardsWithoutSawmill)
    {
        const auto& sawmills = aii.getBuildings(BuildingType::Sawmill);
        const auto it = helpers::findIf(sawmills, isInTheWay);
        if(it != sawmills.end())
            best = *it;
    }
    if(!best)
        return;
    // Der Brand dauert je nach Einstellung bis zu 7400 GF
    constexpr unsigned kReservedGF = 10000;
    clearedShipyardSpot_ = best->getPos();
    clearedShipyardSpotUntil_ = currentGF_ + kReservedGF;
    shipyardSpot_ = clearedShipyardSpot_;
    aii.DestroyBuilding(best->getPos());
}

std::optional<unsigned> AdvancedAIPlayer::missingReserve(const nobBaseWarehouse& wh, const unsigned wanted)
{
    // Einen Soldaten je Rang halten Hauptquartier und Häfen von sich aus zurück, das bleibt so
    constexpr unsigned defaultReserve = 1;
    // Ein Rang genügt. Erst wenn es davon keinen mehr gibt, kommt ein anderer dran
    std::optional<unsigned> claimed;
    unsigned mostCommon = 0;
    for(unsigned rank = 0; rank < NUM_SOLDIER_RANKS; ++rank)
    {
        if(wh.getReserveClaimed(rank) > defaultReserve)
            claimed = rank;
        if(stock(SOLDIER_JOBS[rank]) > stock(SOLDIER_JOBS[mostCommon]))
            mostCommon = rank;
    }
    const auto numInReserve = [&](const unsigned rank) { return *wh.getReserveAvailablePointer(rank); };
    if(claimed && (wanted == 0 || (numInReserve(*claimed) == 0 && stock(SOLDIER_JOBS[*claimed]) == 0)))
    {
        aii.ChangeReserve(wh.getPos(), *claimed, defaultReserve);
        return std::nullopt;
    }
    if(wanted == 0)
        return std::nullopt;
    const unsigned rank = claimed.value_or(mostCommon);
    if(wh.getReserveClaimed(rank) != wanted)
        aii.ChangeReserve(wh.getPos(), rank, wanted);
    return numInReserve(rank) < wanted ? std::optional<unsigned>(rank) : std::nullopt;
}

void AdvancedAIPlayer::guardColonies()
{
    const AIParams& P = AIParams::get();
    if(P.colonyGuard <= 0)
        return;
    const auto isOverseas = [&](const nobBaseWarehouse& wh) {
        return !onSameLand(wh.getPos(), startPositions_[playerId]);
    };
    helpers::EnumArray<unsigned, Job> numAtHome{};
    unsigned totalAtHome = 0;
    for(const nobBaseWarehouse* wh : aii.getStorehouses())
    {
        if(isOverseas(*wh))
            continue;
        for(const Job rank : SOLDIER_JOBS)
            numAtHome[rank] += wh->getNumRealFigures(rank);
        totalAtHome += wh->getNumSoldiers();
    }
    // Die stärksten zuerst
    const auto itStrongest =
      std::find_if(SOLDIER_JOBS.rbegin(), SOLDIER_JOBS.rend(), [&](const Job rank) { return numAtHome[rank] > 0; });
    const bool hasSpare = aii.getNumShips() > 0 && static_cast<int>(totalAtHome) > P.colonyGuardHome;
    // Vorher sind die Schiffe mit Baustoffen für die ersten Gebäude besser ausgelastet
    const auto hasGarrison = [&](const MapPoint pos) {
        return helpers::containsIf(aii.getMilitaryBuildings(), [&](const nobMilitary* building) {
            return !building->isNewBuilt() && onSameLand(building->getPos(), pos);
        });
    };
    // Mit Militärgebäuden daheim kostet die Reserve mehr Siege, als sie rettet
    const unsigned wantedReserve = P.homeReserve > 0 && isHomeSeparated_ && enemyCanLand() ? P.homeReserve : 0;
    const nobHQ* hq = aii.getHeadquarter();
    if(hq)
        missingReserve(*hq, wantedReserve);
    for(const nobHarborBuilding* harbor : aii.getHarbors())
    {
        const bool needsGuard = hasSpare && isOverseas(*harbor) && hasGarrison(harbor->getPos())
                                && static_cast<int>(harbor->getNumSoldiers()) < P.colonyGuard;
        const std::optional<unsigned> reserveRank =
          isOverseas(*harbor) ? std::optional<unsigned>() : missingReserve(*harbor, wantedReserve);
        for(const Job rank : SOLDIER_JOBS)
        {
            const bool shouldCollect = (needsGuard && itStrongest != SOLDIER_JOBS.rend() && rank == *itStrongest)
                                       || (reserveRank && rank == SOLDIER_JOBS[*reserveRank]);
            if(harbor->getInventorySetting(rank).isSet(EInventorySetting::Collect) != shouldCollect)
                aii.SetInventorySetting(harbor->getPos(), rank,
                                        shouldCollect ? InventorySetting(EInventorySetting::Collect) :
                                                        InventorySetting());
        }
    }
}

void AdvancedAIPlayer::manageShipyards()
{
    const AIParams& P = AIParams::get();
    // Entscheiden Landungen die Partie, braucht jede Gruppe ihr eigenes Schiff, dazu kommt der Nachschub
    const bool onlyBySea = P.seaWaves != 0 && hasEnemyOnlyBySea();
    const unsigned maxShips = static_cast<unsigned>(std::max(0, onlyBySea ? P.maxShipsBySea : P.maxShips));
    const unsigned numHarbors = aii.getHarbors().size();
    const unsigned wanted = std::min(maxShips, onlyBySea ? 4 + 2 * numHarbors : 2 + numHarbors);
    // Ohne Platz daheim wächst kaum noch Holz nach. Was übrig ist, brauchen die Kolonien für ihre ersten Holzfäller
    constexpr unsigned kColonyShips = 2;
    const bool needsBoardsForColonies = isHomeSeparated_ && aii.getNumShips() >= kColonyShips
                                        && static_cast<int>(stock(GoodType::Boards)) < P.colonyBoards;
    // Schiffe auf einem anderen Meer nützen im Krieg nichts
    const std::vector<HarborId> separateHarbors = harborsToEnemyAtSeparateSea();
    const auto numShipsToEnemy =
      static_cast<unsigned>(std::count_if(aii.getShips().begin(), aii.getShips().end(), [&](const noShip* ship) {
          return std::any_of(separateHarbors.begin(), separateHarbors.end(),
                             [&](const HarborId harborId) { return gwb.isHarborAtSea(harborId, ship->getSeaID()); });
      }));
    for(const nobUsual* building : aii.getBuildings(BuildingType::Shipyard))
    {
        const auto* shipyard = static_cast<const nobShipYard*>(building);
        const bool isAtSeaToEnemy =
          std::any_of(separateHarbors.begin(), separateHarbors.end(),
                      [&](const HarborId harborId) { return isShipyardAtHarbor(shipyard->getPos(), harborId); });
        const bool hasTooFewAtSea = helpers::containsIf(aii.getHarbors(), [&](const nobHarborBuilding* harbor) {
            const HarborId harborId = harbor->getHarborPosID();
            const unsigned numShips = countShipsAtHarbor(harborId);
            return ((static_cast<int>(numShips) < P.shipsPerSea && leadsToEnemy(harborId))
                    || (numShips == 0 && (leadsToNeededGold(harborId) || leadsToNewLand(harborId))))
                   && isShipyardAtHarbor(shipyard->getPos(), harborId);
        });
        const bool needShips = !needsBoardsForColonies
                               && (hasTooFewAtSea || (isAtSeaToEnemy ? numShipsToEnemy : aii.getNumShips()) < wanted);
        const bool buildShips = !collectsBoats() || (needShips && isShipyardAtHarbor(shipyard->getPos()));
        if((shipyard->getMode() == nobShipYard::Mode::Ships) != buildShips)
            aii.SetShipYardMode(shipyard, buildShips);
        const bool isNeeded = needShips || collectsBoats();
        if(shipyard->isProductionDisabled() == isNeeded)
            aii.SetProductionEnabled(shipyard->getPos(), isNeeded);
    }
}

bool AdvancedAIPlayer::isGarrisonAtHarbor(MapPoint pt) const
{
    return helpers::containsIf(aii.getHarbors(), [&](const nobHarborBuilding* harbor) {
        return gwb.calcDistance(harbor->getPos(), pt) <= BASE_ATTACKING_DISTANCE && onSameLand(harbor->getPos(), pt);
    });
}

bool AdvancedAIPlayer::isNeededAtHarbor(const nobMilitary& building) const
{
    return isGarrisonAtHarbor(building.getPos()) && allowsSeaAttacks() && ggs.isEnabled(AddonId::SEA_ATTACK)
           && missingHarborGarrison() + static_cast<int>(building.getMaxTroopsCt()) - 1 > 0;
}

int AdvancedAIPlayer::missingHarborGarrison() const
{
    // Soldaten im Lager können nicht mitfahren. Sollen sie von den Häfen aus angreifen, bekommen auch sie Platz
    const AIParams& P = AIParams::get();
    int wanted = P.harborGarrison;
    if(P.maxHarborGarrison > wanted && fightsFromHarbors())
        wanted = std::min(wanted + static_cast<int>(numStoredSoldiers()), P.maxHarborGarrison);
    for(const nobMilitary* building : aii.getMilitaryBuildings())
    {
        // Einer bleibt immer zurück
        if(isGarrisonAtHarbor(building->getPos()))
            wanted -= static_cast<int>(building->getMaxTroopsCt()) - 1;
    }
    return wanted;
}

bool AdvancedAIPlayer::buildHarborGarrison()
{
    if(soldiersScarce() || missingHarborGarrison() <= 0)
        return false;
    std::vector<MapPoint> centers;
    for(const nobHarborBuilding* harbor : aii.getHarbors())
        centers.push_back(harbor->getPos());
    // Eins nach dem anderen, damit die Landnahme weitergeht
    for(const noBuildingSite* site : aii.getBuildingSites())
    {
        if(BuildingProperties::isMilitary(site->getBuildingType()) && isGarrisonAtHarbor(site->getPos()))
            return false;
    }
    for(const BuildingType bt : {BuildingType::Fortress, BuildingType::Watchtower})
    {
        if(canAfford(bt) && placeNear(bt, centers, 14))
            return true;
    }
    return false;
}

unsigned AdvancedAIPlayer::bridgeheadBuildings(HarborId harborId) const
{
    const MapPoint spot = gwb.getHarborPoint(harborId);
    if(AIParams::get().bridgeheadHarbor == 0)
        return 0;
    const bool isAtHome = onSameLand(spot, startPositions_[playerId]);
    unsigned numOwn = 0;
    bool enemyNearby = false;
    for(unsigned i = 0; i < gwb.getNumPlayers(); ++i)
    {
        const GamePlayer& other = gwb.getPlayer(i);
        enemyNearby |= i != playerId && other.isUsed() && !other.isDefeated() && enemyPositions_[i].isValid()
                       && aii.isPlayerAttackable(i) && onSameLand(enemyPositions_[i], spot);
    }
    for(const nobMilitary* building : aii.getMilitaryBuildings())
    {
        if(!onSameLand(building->getPos(), spot)
           || gwb.calcDistance(building->getPos(), spot) > 2 * BASE_ATTACKING_DISTANCE
           || (isAtHome && !helpers::contains(cutOffGarrisons_, building->getPos())))
            continue;
        ++numOwn;
        const FrontierDistance distance = building->getFrontierDistance();
        enemyNearby |= distance == FrontierDistance::Near || distance == FrontierDistance::Mid;
    }
    return enemyNearby ? numOwn : 0;
}

bool AdvancedAIPlayer::hasCutOffGarrisonNearby(const MapPoint spot) const
{
    // Solange Angriffe gelingen, kommt der Nachschub mit den Angreifern
    const int stuckGF = AIParams::get().secondBridgeheadGF;
    return stuckGF > 0 && currentGF_ > lastAttackGF_ + stuckGF
           && helpers::containsIf(cutOffGarrisons_, [&](const MapPoint pos) {
                  return gwb.calcDistance(pos, spot) < BASE_ATTACKING_DISTANCE && onSameLand(pos, spot);
              });
}

bool AdvancedAIPlayer::isNextToHarbor(const nobHarborBuilding& harbor, MapPoint spot) const
{
    // Auf dem eigenen Land kann eine eroberte Gegend auch weitab vom eigenen Wegenetz liegen, jenseits des Meeres auch
    // weitab vom ersten Hafen
    return onSameLand(harbor.getPos(), spot)
           && ((!onSameLand(spot, startPositions_[playerId]) && !hasCutOffGarrisonNearby(spot))
               || gwb.calcDistance(harbor.getPos(), spot) < BASE_ATTACKING_DISTANCE);
}

bool AdvancedAIPlayer::needsBridgeheadHarbor(const std::vector<HarborId>& landings) const
{
    return std::any_of(usefulHarbors_.begin(), usefulHarbors_.end(), [&](const HarborId harborId) {
        // Ein Schiff auf einem anderen Meer wartet vergeblich und hält die Expedition auf, die hinkäme
        if(!helpers::contains(landings, harborId))
            return false;
        const MapPoint spot = gwb.getHarborPoint(harborId);
        if(std::any_of(aii.getHarbors().begin(), aii.getHarbors().end(),
                       [&](const nobHarborBuilding* harbor) { return isNextToHarbor(*harbor, spot); }))
            return false; // dort steht schon einer
        // Hat der Gegner dort das Gelände verändert, passt nie wieder ein Hafen hin
        if(aii.isOwnTerritory(spot) && gwb.getNO(spot)->getBM() == BlockingManner::None
           && gwb.getNode(spot).bq != BuildingQuality::Harbor)
            return false;
        return bridgeheadBuildings(harborId) > 0;
    });
}

int AdvancedAIPlayer::colonyValue(HarborId harborId) const
{
    constexpr int kGoldValue = 3;
    const MapPoint spot = gwb.getHarborPoint(harborId);
    if(!gwb.isHarborPointFree(harborId, playerId) || !isFreeHarborSpot(harborId))
        return 0;
    // Am Brückenkopf zählt nicht das Land, sondern der Nachschub: Ohne Hafen bleibt in eroberten
    // Gebäuden je ein Soldat sitzen und kann nicht weiter angreifen
    constexpr int kBridgeheadValue = 1000;
    const unsigned numOwn = bridgeheadBuildings(harborId);
    if(numOwn > 0 && onSameLand(spot, startPositions_[playerId]))
    {
        const bool hasHarbor = helpers::containsIf(
          aii.getHarbors(), [&](const nobHarborBuilding* harbor) { return isNextToHarbor(*harbor, spot); });
        if(hasHarbor)
            return 0;
        // Der Hafen muss nah genug für eine Straße zur abgeschnittenen Besatzung sein
        unsigned distance = 2 * BASE_ATTACKING_DISTANCE;
        for(const MapPoint garrison : cutOffGarrisons_)
            distance = std::min(distance, gwb.calcDistance(garrison, spot));
        return kBridgeheadValue + static_cast<int>(numOwn + 2 * BASE_ATTACKING_DISTANCE - distance);
    }
    // Wo schon ein Hafen in der Nähe steht oder das Land zu Fuß zu haben ist, lohnt sich keine Kolonie. Ein Hafen im
    // Bau geht vielleicht noch verloren, deshalb zählt er nur direkt nebenan
    constexpr unsigned kSiteRadius = 2 * HARBOR_RADIUS;
    const unsigned harborDistance =
      hasCutOffGarrisonNearby(spot) ? BASE_ATTACKING_DISTANCE : 2 * BASE_ATTACKING_DISTANCE;
    if(onSameLand(spot, startPositions_[playerId])
       || helpers::containsIf(positionsOf(BuildingType::HarborBuilding), [&](const MapPoint harborPos) {
              const unsigned minDistance = gwb.getSpecObj<nobHarborBuilding>(harborPos) ? harborDistance : kSiteRadius;
              return onSameLand(harborPos, spot) && gwb.calcDistance(harborPos, spot) < minDistance;
          }))
        return 0;
    if(numOwn > 0)
        return kBridgeheadValue + static_cast<int>(numOwn);
    int value = 0;
    const bool wantsCoal = lacksCoalOverseas();
    for(const MapPoint pt : collectPoints(spot, HARBOR_RADIUS + 6))
    {
        if(gwb.getNode(pt).owner != 0 || !onSameLand(pt, spot))
            continue;
        if(aii.getBuildingQualityAnyOwner(pt) != BuildingQuality::Nothing)
            ++value;
        if(aii.getResourceRating(pt, AIResource::Gold) > 0)
            value += kGoldValue;
        if(wantsCoal && isFreeCoal(pt))
            value += AIParams::get().colonyCoal;
    }
    return value >= AIParams::get().minColonyValue ? value : 0;
}

AdvancedAIPlayer::ColonyTarget AdvancedAIPlayer::bestColony(HarborId start, MapPoint startPos) const
{
    // Ein Schiff fährt in einer Himmelsrichtung immer nur bis zum nächsten freien Hafenplatz. Ist der
    // nichts wert, geht es von dort weiter
    constexpr int kValuePerStop = 10;
    struct Stop
    {
        HarborId harborId;
        MapPoint pos;
        ShipDirection firstDir;
        int numStops;
    };
    // Ein Schiff liegt schon an der Küste. Von einem Hafenplatz aus kommt jedes angrenzende Meer in Frage
    const auto coastalPoints = [this](const Stop& stop) {
        if(stop.pos != gwb.getHarborPoint(stop.harborId))
            return std::vector<MapPoint>{stop.pos};
        std::vector<MapPoint> points;
        std::vector<SeaId> seas;
        for(const Direction dir : helpers::enumRange<Direction>())
        {
            const SeaId sea = gwb.getSeaId(stop.harborId, dir);
            if(!sea || helpers::contains(seas, sea))
                continue;
            seas.push_back(sea);
            points.push_back(gwb.getNeighbour(stop.pos, dir));
        }
        return points;
    };
    ColonyTarget best;
    std::vector<HarborId> seen(1, start);
    std::vector<Stop> stops(1, Stop{start, startPos, ShipDirection::North, 0});
    for(std::size_t i = 0; i < stops.size(); ++i)
    {
        const Stop from = stops[i];
        for(const ShipDirection dir : helpers::enumRange<ShipDirection>())
        {
            for(const MapPoint pos : coastalPoints(from))
            {
                const HarborId next = gwb.getNextFreeHarborPoint(pos, from.harborId, dir, playerId);
                if(!next || helpers::contains(seen, next))
                    continue;
                seen.push_back(next);
                const Stop stop{next, gwb.getHarborPoint(next), i == 0 ? dir : from.firstDir, from.numStops + 1};
                stops.push_back(stop);
                const int value = colonyValue(next);
                if(value > 0 && std::max(1, value - kValuePerStop * from.numStops) > best.value)
                    best = {std::max(1, value - kValuePerStop * from.numStops), stop.firstDir};
            }
        }
    }
    return best;
}

void AdvancedAIPlayer::manageExpeditions()
{
    // Schon vor dem ersten Schiff sammeln: Bretter und Steine sind knapp und brauchen ihre Zeit
    if(aii.getNumShips() == 0 && aii.getBuildings(BuildingType::Shipyard).empty())
        return;
    // Eine nach der anderen: Jede bindet Baumaterial, einen Bauarbeiter und ein Schiff
    bool underWay = std::any_of(aii.getShips().begin(), aii.getShips().end(),
                                [](const noShip* ship) { return ship->isOnExpedition(); });
    const std::vector<HarborId> separateHarbors = harborsToEnemyAtSeparateSea();
    const bool recallsShips = recallsShipsByExpedition();
    for(const nobHarborBuilding* harbor : aii.getHarbors())
    {
        const bool leadsToBridgehead =
          separateHarbors.empty() || helpers::contains(separateHarbors, harbor->getHarborPosID());
        const bool worthwhile =
          canShipsReach(harbor->getHarborPosID())
          && (recallsShips
              || (!underWay
                  && (bestColony(harbor->getHarborPosID(), harbor->getPos()).value > 0
                      || (leadsToBridgehead && needsBridgeheadHarbor(harborsAcrossSea(harbor->getHarborPosID()))))));
        if(harbor->isExpeditionActive())
        {
            if(worthwhile)
                underWay = true;
            else
                aii.StartStopExpedition(harbor, false);
        } else if(worthwhile && canAfford(BuildingType::HarborBuilding))
        {
            aii.StartStopExpedition(harbor, true);
            underWay = true;
        }
    }
}

bool AdvancedAIPlayer::recallsShipsByExpedition() const
{
    // Den Auftrag für die Erkunder bekommt immer das Schiff daheim, und das findet nichts zu erkunden, solange
    // andere vor der fremden Küste liegen. Wartet es auf eine Expedition, kommen auch diese zurück
    return AIParams::get().recallShips >= 2 && isDecidedAtSea() && numShipsHidingCoast() > 0;
}

void AdvancedAIPlayer::directWaitingShips()
{
    if(recallsShipsByExpedition())
        return;
    const std::vector<HarborId> separateHarbors = harborsToEnemyAtSeparateSea();
    for(const noShip* ship : aii.getShips())
    {
        if(!ship->isWaitingForExpeditionInstructions())
            continue;
        const HarborId current = ship->getCurrentHarbor();
        if(ship->isAbleToFoundColony() && colonyValue(current) > 0)
        {
            aii.foundColony(*ship);
            continue;
        }
        const ColonyTarget target = bestColony(current, ship->getPos());
        if(target.value > 0)
            aii.travelToNextSpot(target.firstDir, *ship);
        else if(!needsBridgeheadHarbor(harborsAtSea(ship->getSeaID()))
                || (!separateHarbors.empty()
                    && std::none_of(separateHarbors.begin(), separateHarbors.end(), [&](const HarborId harborId) {
                           return gwb.isHarborAtSea(harborId, ship->getSeaID());
                       })))
            aii.CancelExpedition(*ship);
    }
}

bool AdvancedAIPlayer::hasBridgeheadHarbor() const
{
    return std::any_of(aii.getHarbors().begin(), aii.getHarbors().end(), [&](const nobHarborBuilding* harbor) {
        return bridgeheadBuildings(harbor->getHarborPosID()) > 0;
    });
}

bool AdvancedAIPlayer::hasSuppliedFrontOverseas() const
{
    // Steht der Gegner nur jenseits einer Meerenge nahe, greift von dort niemand an
    const auto hasTarget = [&](const nobMilitary* building) {
        return helpers::containsIf(
          gwb.lookForMilitaryBuildings(building->getPos(), 2), [&](const nobBaseMilitary* target) {
              return aii.isPlayerAttackable(target->getPlayer()) && onSameLand(target->getPos(), building->getPos())
                     && gwb.calcDistance(target->getPos(), building->getPos()) < BASE_ATTACKING_DISTANCE;
          });
    };
    return helpers::containsIf(aii.getMilitaryBuildings(), [&](const nobMilitary* building) {
        return building->getFrontierDistance() == FrontierDistance::Near
               && !onSameLand(building->getPos(), startPositions_[playerId]) && hasTarget(building)
               && helpers::containsIf(aii.getHarbors(), [&](const nobHarborBuilding* harbor) {
                      return onSameLand(harbor->getPos(), building->getPos())
                             && bridgeheadBuildings(harbor->getHarborPosID()) > 0;
                  });
    });
}

bool AdvancedAIPlayer::isFrontOverseasFull() const
{
    return !helpers::containsIf(aii.getMilitaryBuildings(), [&](const nobMilitary* building) {
        return building->getFrontierDistance() == FrontierDistance::Near
               && !onSameLand(building->getPos(), startPositions_[playerId])
               && building->getNumTroops() < building->getMaxTroopsCt();
    });
}

void AdvancedAIPlayer::connectHarborGarrisons()
{
    if(AIParams::get().bridgeheadHarbor == 0)
        return;
    // Daheim droht auf eigenem Land kein Angriff zu Fuß, dort lohnt sich der Anschluss immer
    const bool onlyBySea = hasEnemyOnlyBySea();
    for(const nobHarborBuilding* harbor : aii.getHarbors())
    {
        const bool onlyCutOff = !onlyBySea && onSameLand(harbor->getPos(), startPositions_[playerId]);
        for(const nobMilitary* building : aii.getMilitaryBuildings())
        {
            const MapPoint flagPos = building->getFlagPos();
            if(onlyCutOff
               && (!helpers::contains(cutOffGarrisons_, building->getPos())
                   || gwb.calcDistance(building->getPos(), harbor->getPos()) > 2 * BASE_ATTACKING_DISTANCE))
                continue;
            if(onSameLand(building->getPos(), harbor->getPos()) && !isFlagConnected(flagPos))
                enqueueConnect(flagPos, false);
        }
        if(!onSameLand(harbor->getPos(), startPositions_[playerId]) && currentGF_ >= nextGarrisonNetworksGF_)
        {
            joinGarrisonNetworks(*harbor);
            if(AIParams::get().fellForGarrisons != 0)
                clearWayToGarrisons(*harbor);
        }
    }
    constexpr unsigned kWaitGF = 500;
    if(currentGF_ >= nextGarrisonNetworksGF_)
        nextGarrisonNetworksGF_ = currentGF_ + kWaitGF;
}

void AdvancedAIPlayer::joinGarrisonNetworks(const nobHarborBuilding& harbor)
{
    const std::set<const noRoadNode*> harborNetwork = connectedNodes({harbor.getFlag()}, {});
    std::set<const noRoadNode*> done;
    for(const nobMilitary* building : aii.getMilitaryBuildings())
    {
        const noFlag* flag = building->getFlag();
        if(!flag || done.count(flag) != 0 || harborNetwork.count(flag) != 0
           || !onSameLand(building->getPos(), harbor.getPos()) || isFlagConnected(building->getFlagPos()))
            continue;
        const std::set<const noRoadNode*> network = connectedNodes({flag}, {});
        done.insert(network.begin(), network.end());
        // Ein einzelnes Gebäude sucht sich seinen Weg selbst
        if(network.size() > 1 && joinRoadNetworks(network, harborNetwork))
            return;
    }
}

bool AdvancedAIPlayer::gathersForLanding() const
{
    return currentGF_ < gatheringUntil_;
}

void AdvancedAIPlayer::gatherSoldiersForLanding()
{
    // In vielen kleinen Gebäuden sitzt je ein Soldat, der dort bleiben muss. Dann reicht es trotz Übermacht nie für
    // einen Angriff. Ein aufgegebenes Gebäude füllt ein anderes am Hafen, von dem aus die Soldaten mitfahren können
    const AIParams& P = AIParams::get();
    if(P.seaGatherGF <= 0 || !allowsAttackBySea() || !isSuperior() || !soldiersScarce() || aii.getNumShips() == 0)
        return;
    // Kommt die Armee an Land nicht mehr zum Gegner, bleibt auch dort nur der Weg über See
    const bool isOnlyBySea = hasEnemyOnlyBySea();
    unsigned lastSuccessGF = isOnlyBySea ? nextSeaAttackGF_ : std::max(nextSeaAttackGF_, lastAttackGF_);
    // Ohne genug Soldaten an den Häfen gelingt auch der erste Angriff nie
    if(P.gatherForFirstLanding != 0 && lastSuccessGF == 0)
        lastSuccessGF = firstSeaTargetGF_;
    const auto patienceGF = static_cast<unsigned>(P.seaGatherGF);
    const unsigned calmGF = currentGF_ - std::min(currentGF_, lastSuccessGF);
    constexpr unsigned kGatheringGF = 12000;
    if(lastSuccessGF > 0 && calmGF >= patienceGF && (isOnlyBySea || numSeaTargets_ > 0))
        gatheringUntil_ = currentGF_ + kGatheringGF;
    constexpr unsigned kIntervalGF = 400;
    constexpr unsigned kEnoughStoredSoldiers = 5;
    if(!gathersForLanding() || currentGF_ < nextGatheringGF_ || numStoredSoldiers() >= kEnoughStoredSoldiers)
        return;
    nextGatheringGF_ = currentGF_ + kIntervalGF;
    const auto& buildings = aii.getMilitaryBuildings();
    const auto hasRoomAtHarbor = [&](const nobMilitary& spare) {
        return helpers::containsIf(buildings, [&](const nobMilitary* other) {
            return other != &spare && !other->isNewBuilt() && other->getNumTroops() < other->getMaxTroopsCt()
                   && isGarrisonAtHarbor(other->getPos()) && onSameLand(other->getPos(), spare.getPos())
                   && isFlagConnected(other->getFlagPos());
        });
    };
    // Steht die Armee schon auf dem Land des Gegners, fährt der Nachschub aus jedem Lager dorthin
    const bool suppliesFront = hasSuppliedFrontOverseas();
    const nobMilitary* cheapest = nullptr;
    // Je länger kein Angriff gelingt, desto mehr Land ist er wert
    int lowestLoss = P.dominantHinterland * static_cast<int>(1 + calmGF / patienceGF) + 1;
    for(const nobMilitary* building : buildings)
    {
        if(building->isNewBuilt() || building->getNumTroops() != 1 || building->isUnderAttack()
           || building->getFrontierDistance() == FrontierDistance::Near || !building->isDemolitionAllowed()
           || !isFlagConnected(building->getFlagPos()) || (!suppliesFront && !hasRoomAtHarbor(*building)))
            continue;
        const std::optional<int> loss = landLostWithout(*building, P.relocateForOre);
        if(loss && *loss < lowestLoss)
        {
            cheapest = building;
            lowestLoss = *loss;
        }
    }
    if(cheapest)
        aii.DestroyBuilding(cheapest->getPos());
}

bool AdvancedAIPlayer::allowsAttackBySea() const
{
    return ggs.isEnabled(AddonId::SEA_ATTACK) && AIParams::get().seaAttack != 0;
}

void AdvancedAIPlayer::clearWayToGarrisons(const nobHarborBuilding& harbor)
{
    std::vector<MapPoint> cutOff;
    for(const nobMilitary* building : aii.getMilitaryBuildings())
    {
        if(onSameLand(building->getPos(), harbor.getPos()) && !isFlagConnected(building->getFlagPos())
           && gwb.calcDistance(building->getPos(), harbor.getPos()) <= 2 * BASE_ATTACKING_DISTANCE)
            cutOff.push_back(building->getPos());
    }
    if(!cutOff.empty())
        clearWayToOneOf(cutOff);
}

void AdvancedAIPlayer::manNewHarbors()
{
    if(AIParams::get().manNewHarbor == 0)
        return;
    constexpr unsigned kMaxBuildingGF = 3000;
    const BuildingCost& cost = BUILDING_COSTS[BuildingType::HarborBuilding];
    for(const noBuildingSite* site : aii.getBuildingSites())
    {
        const MapPoint pos = site->getPos();
        // Soldaten ohne Haus irren erst umher, bevor sie ein Lager suchen. Bis dahin ist der Hafen fertig
        if(!site->isHarborBuildingSiteFromSea()
           || site->getUsedBoards() + site->getUsedStones() < cost.boards + cost.stones
           || (pos == mannedHarborPos_ && currentGF_ < mannedHarborGF_ + kMaxBuildingGF))
            continue;
        if(const nobMilitary* garrison = garrisonForNewHarbor(pos))
        {
            mannedHarborPos_ = pos;
            mannedHarborGF_ = currentGF_;
            aii.DestroyBuilding(garrison->getPos());
        }
    }
}

const nobMilitary* AdvancedAIPlayer::garrisonForNewHarbor(const MapPoint pos) const
{
    // Soldaten von daheim brauchen Minuten, ein einzelner Angreifer ist vorher da und zerstört den leeren Hafen
    const nobMilitary* nearest = nullptr;
    unsigned nearestDistance = HARBOR_RADIUS + 2;
    unsigned numGarrisons = 0;
    bool isThreatened = false;
    for(const nobBaseMilitary* building : gwb.lookForMilitaryBuildings(pos, 2))
    {
        if(!onSameLand(building->getPos(), pos))
            continue;
        const unsigned distance = gwb.calcDistance(building->getPos(), pos);
        if(aii.isPlayerAttackable(building->getPlayer()))
            isThreatened |= distance <= 2 * BASE_ATTACKING_DISTANCE;
        else if(building->getPlayer() == playerId && distance <= BASE_ATTACKING_DISTANCE
                && BuildingProperties::isMilitary(building->getBuildingType())
                && static_cast<const nobMilitary*>(building)->getNumTroops() > 0)
        {
            ++numGarrisons;
            if(distance < nearestDistance)
            {
                nearest = static_cast<const nobMilitary*>(building);
                nearestDistance = distance;
            }
        }
    }
    // Angreifen können Soldaten nur aus Militärgebäuden, eines davon muss also bleiben
    return isThreatened && numGarrisons > 1 ? nearest : nullptr;
}

bool AdvancedAIPlayer::isDecidedAtSea() const
{
    // Wartet die Armee an den Häfen, hält sonst schon eine einzige gescheiterte Erkundung sie für immer auf
    if(hasEnemyOnlyBySea() || fightsFromHarbors())
        return true;
    // Bei vielen Inseln behält ein geschlagener Gegner dort Häfen, die nur per Schiff zu finden sind
    const auto numAcrossSea = std::count_if(usefulHarbors_.begin(), usefulHarbors_.end(), [&](const HarborId harborId) {
        return !onSameLand(gwb.getHarborPoint(harborId), startPositions_[playerId]);
    });
    return 2 * static_cast<std::size_t>(numAcrossSea) > usefulHarbors_.size() && isSuperior();
}

unsigned AdvancedAIPlayer::numShipsHidingCoast() const
{
    // Solange noch Seeangriffe laufen, werden die Schiffe dafür gebraucht
    constexpr unsigned kMinCalmGF = 6000;
    if(AIParams::get().recallShips == 0 || currentGF_ < nextSeaAttackGF_ + kMinCalmGF)
        return 0;
    // Nach einem Angriff bleiben Schiffe vor der fremden Küste liegen. Der Hafenplatz ist dann sichtbar, deshalb
    // fährt kein Erkunder mehr hin, aber die Gebäude dahinter sehen sie nicht. Neue Aufträge holen sie zurück
    return static_cast<unsigned>(std::count_if(aii.getShips().begin(), aii.getShips().end(), [&](const noShip* ship) {
        return ship->isIdling() && helpers::containsIf(usefulHarbors_, [&](const HarborId harborId) {
                   const MapPoint spot = gwb.getHarborPoint(harborId);
                   return gwb.calcDistance(ship->getPos(), spot) <= VISUALRANGE_SHIP && !aii.isOwnTerritory(spot);
               });
    }));
}

int AdvancedAIPlayer::missingScoutsForShip() const
{
    const int scoutsForShips = AIParams::get().scoutsForShips;
    if(scoutsForShips == 0 || !allowsSeaAttacks() || !ggs.isEnabled(AddonId::SEA_ATTACK))
        return 0;
    // Steht der Hafen erst, wenn Kohle und Eisen aufgebraucht sind, kommt kein Bogen mehr dazu
    if(aii.getHarbors().empty() && (scoutsForShips < 2 || !hasEnemyOnlyBySea()))
        return 0;
    const int available = stock(Job::Scout) - countBuildings(BuildingType::LookoutTower);
    return std::max(0, static_cast<int>(ggs.getNumScoutsExpedition()) - available);
}

void AdvancedAIPlayer::giveUpLookoutTowerHidingCoast()
{
    // So lange könnten noch Angriffe über See laufen
    constexpr unsigned kMinCalmGF = 6000;
    if(AIParams::get().lookoutsHidingCoast == 0 || !ggs.isEnabled(AddonId::SEA_ATTACK) || aii.getNumShips() == 0
       || currentGF_ < nextSeaAttackGF_ + kMinCalmGF || !isDecidedAtSea())
        return;
    // Erkunder fahren nur zu Hafenplätzen, die nicht zu sehen sind. Angreifbar sind aber die Gebäude dahinter
    const auto hidesEnemy = [&](const nobUsual* tower, const HarborId harborId) {
        const MapPoint spot = gwb.getHarborPoint(harborId);
        if(gwb.calcDistance(tower->getPos(), spot) > VISUALRANGE_LOOKOUTTOWER || aii.isOwnTerritory(spot))
            return false;
        bool hasHiddenEnemy = false;
        for(const nobBaseMilitary* target : gwb.lookForMilitaryBuildings(spot, 2))
        {
            if(!aii.isPlayerAttackable(target->getPlayer())
               || gwb.calcDistance(spot, target->getPos()) > SEAATTACK_DISTANCE)
                continue;
            if(aii.isVisible(target->getPos()))
                return false;
            hasHiddenEnemy = true;
        }
        return hasHiddenEnemy;
    };
    for(const nobUsual* tower : aii.getBuildings(BuildingType::LookoutTower))
    {
        if(helpers::containsIf(usefulHarbors_, [&](const HarborId harborId) { return hidesEnemy(tower, harborId); }))
        {
            aii.DestroyBuilding(tower->getPos());
            return;
        }
    }
}

void AdvancedAIPlayer::giveUpStrandedGarrison()
{
    // So lange könnten noch Angriffe laufen oder ein Hafen zum Nachschub entstehen
    constexpr unsigned kMinCalmGF = 12000;
    if(AIParams::get().strandedGarrisons == 0 || !ggs.isEnabled(AddonId::SEA_ATTACK) || aii.getNumShips() == 0
       || currentGF_ < std::max(nextSeaAttackGF_, lastAttackGF_) + kMinCalmGF || !isDecidedAtSea())
        return;
    for(const nobMilitary* building : aii.getMilitaryBuildings())
    {
        const MapPoint pos = building->getPos();
        const auto isOnSameLand = [&](const noBaseBuilding* other) { return onSameLand(other->getPos(), pos); };
        if(building->getFrontierDistance() != FrontierDistance::Near || building->getNumTroops() != 1
           || onSameLand(pos, startPositions_[playerId]) || helpers::containsIf(aii.getStorehouses(), isOnSameLand)
           || helpers::containsIf(aii.getBuildingSites(), isOnSameLand))
            continue;
        // Weiter im Land kommt auch danach niemand hin
        if(helpers::containsIf(usefulHarbors_, [&](const HarborId harborId) {
               return gwb.calcDistance(gwb.getHarborPoint(harborId), pos) <= SEAATTACK_DISTANCE;
           }))
        {
            aii.DestroyBuilding(pos);
            return;
        }
    }
}

void AdvancedAIPlayer::scoutEnemyCoast()
{
    // Entscheidet sich die Partie an Land, wird nur nebenbei gespäht
    const bool isThorough = isDecidedAtSea();
    // Ein Schiff kommt nur an wenigen Häfen vorbei, dann geht ihm die Reichweite aus
    constexpr unsigned kShipsPerScout = 4;
    // Den Auftrag bekommt das nächste Schiff: Erst wenn alle anderen fahren, kommt auch das liegende zurück
    const auto maxExploring = numShipsHidingCoast() > 0 ?
                                aii.getNumShips() :
                                isThorough ? std::max(1u, aii.getNumShips() / kShipsPerScout) : 1u;
    const auto numExploring = std::count_if(aii.getShips().begin(), aii.getShips().end(),
                                            [](const noShip* ship) { return ship->isOnExplorationExpedition(); });
    if(currentGF_ < nextSeaAttackGF_ || aii.getNumShips() == 0
       || (!isThorough
           && std::none_of(aii.getShips().begin(), aii.getShips().end(),
                           [](const noShip* ship) { return ship->isIdling(); }))
       || static_cast<unsigned>(numExploring) >= maxExploring)
        return;
    // Auf einem anderen Meer als dem zum Gegner gibt es nichts zu erspähen
    const std::vector<HarborId> separateHarbors = harborsToEnemyAtSeparateSea();
    const auto isAtUselessSea = [&](const nobHarborBuilding* harbor) {
        return !canShipsReach(harbor->getHarborPosID())
               || (!separateHarbors.empty() && !helpers::contains(separateHarbors, harbor->getHarborPosID()));
    };
    for(const nobHarborBuilding* harbor : aii.getHarbors())
    {
        if(!harbor->isExplorationExpeditionActive())
            continue;
        if(isAtUselessSea(harbor))
        {
            aii.StartStopExplorationExpedition(harbor->getPos(), false);
            continue;
        }
        // Kommt ein Erkunder nicht an, wartet der Hafen sonst für immer. Andere, die inzwischen mit dem Schiff
        // zurückkamen, nimmt er erst nach einem neuen Start
        constexpr unsigned kMaxWaitGF = 6000;
        const bool mayRestart = isThorough || AIParams::get().recallShips != 0;
        const bool hasScouts = AIParams::get().recallShips != 0 && !harbor->isExplorationExpeditionReady()
                               && harbor->getNumRealFigures(Job::Scout) >= ggs.getNumScoutsExpedition();
        if(hasScouts || (mayRestart && currentGF_ >= explorationStartGF_ + kMaxWaitGF))
            aii.StartStopExplorationExpedition(harbor->getPos(), false);
        return;
    }
    // Erst spähen, wenn auch jemand angreifen könnte. Die letzten Häfen des Gegners sind oft leer
    const int minAttackers = isThorough ? 1 : AIParams::get().seaMinAttackers;
    for(const nobHarborBuilding* harbor : aii.getHarbors())
    {
        if(isAtUselessSea(harbor))
            continue;
        for(const Direction dir : helpers::enumRange<Direction>())
        {
            const SeaId seaId = gwb.getSeaId(harbor->getHarborPosID(), dir);
            if(seaId && static_cast<int>(gwb.getNumSoldiersForSeaAttackAtSea(playerId, seaId)) >= minAttackers)
            {
                if((!isThorough && AIParams::get().scoutsForShips == 0) || !sendScoutsAway(*harbor))
                {
                    aii.StartStopExplorationExpedition(harbor->getPos(), true);
                    explorationStartGF_ = currentGF_;
                }
                return;
            }
        }
    }
}

bool AdvancedAIPlayer::sendScoutsAway(const nobHarborBuilding& harbor)
{
    // Hat der Hafen nur einen Teil der Erkunder oder der Bögen für neue, fordert das Spiel einen Erkunder bei
    // ihm selbst an und wartet dann für immer auf den letzten. Aus anderen Lagern kommen alle
    const unsigned needed = ggs.getNumScoutsExpedition();
    const unsigned scouts = harbor.getNumRealFigures(Job::Scout);
    const unsigned bows = harbor.getNumRealWares(GoodType::Bow);
    if(scouts >= needed || (scouts == 0 && (bows == 0 || bows >= needed)))
        return false;
    // Das Auslagern beginnt nur beim Umschalten, später eingetroffene blieben sonst liegen
    const auto sendAway = [&](const auto what) {
        aii.SetInventorySetting(harbor.getPos(), what, InventorySetting());
        aii.SetInventorySetting(harbor.getPos(), what, EInventorySetting::Send);
    };
    if(scouts > 0)
        sendAway(Job::Scout);
    if(bows > 0)
        sendAway(GoodType::Bow);
    return true;
}

bool AdvancedAIPlayer::canLandNear(const nobBaseMilitary& target) const
{
    // Das Spiel zählt Angreifer schon, wenn die Flagge des Ziels nah genug an der Küste liegt. Den Landeplatz sucht es
    // erst, wenn sie am Hafen ankommen, und zwar vom Gebäude zum Hafenplatz. Ist dieser Weg zu weit, bleiben sie dort
    return !gwb.getHarborPointsAroundMilitaryBuilding(target.getPos()).empty();
}

void AdvancedAIPlayer::updateSeaTargets(const std::vector<const nobBaseMilitary*>& targets)
{
    numSeaTargets_ = 0;
    for(const nobBaseMilitary* target : targets)
    {
        const std::vector<HarborId> landings = gwb.getHarborPointsAroundMilitaryBuilding(target->getPos());
        const bool hasShip = helpers::containsIf(landings, [&](const HarborId landing) {
            return helpers::containsIf(
              aii.getShips(), [&](const noShip* ship) { return gwb.isHarborAtSea(landing, ship->getSeaID()); });
        });
        if(hasShip)
            ++numSeaTargets_;
        else
        {
            for(const HarborId landing : landings)
                if(!helpers::contains(landingsWithoutShip_, landing))
                    landingsWithoutShip_.push_back(landing);
        }
    }
    if(numSeaTargets_ > 0 && firstSeaTargetGF_ == 0)
        firstSeaTargetGF_ = currentGF_;
}

unsigned AdvancedAIPlayer::aidStrength(const nobBaseMilitary& target, const unsigned numAttackers) const
{
    constexpr unsigned kMaxDistance = 14; // von so weit schickt das Spiel Verteidiger
    unsigned numHelpers = 0;
    unsigned strength = 0;
    for(const nobBaseMilitary* other : gwb.lookForMilitaryBuildings(target.getPos(), 2))
    {
        if(other == &target || other->getPlayer() != target.getPlayer()
           || !BuildingProperties::isMilitary(other->getBuildingType()) || !aii.isVisible(other->getPos())
           || gwb.calcDistance(other->getPos(), target.getPos()) > kMaxDistance)
            continue;
        const auto* helper = static_cast<const nobMilitary*>(other);
        const unsigned numTroops = helper->getNumTroops();
        if(numTroops <= 1)
            continue;
        unsigned garrison = 0;
        for(const nofPassiveSoldier& soldier : helper->getTroops())
            garrison += soldierStrength(soldier);
        // Einer bleibt immer zurück
        strength += garrison * (numTroops - 1) / numTroops;
        numHelpers += numTroops - 1;
    }
    // Jedem Angreifer stellt sich höchstens einer entgegen
    if(numHelpers > numAttackers)
        strength = strength * numAttackers / numHelpers;
    return strength * static_cast<unsigned>(std::max(0, AIParams::get().seaAidPct)) / 100;
}

bool AdvancedAIPlayer::trySeaAttack()
{
    const AIParams& P = AIParams::get();
    if(P.seaAttack == 0 || !allowsSeaAttacks() || usefulHarbors_.empty() || currentGF_ < nextSeaAttackGF_
       || aii.getNumShips() == 0 || aii.getHarbors().empty() || !ggs.isEnabled(AddonId::SEA_ATTACK)
       || soldiersAvailable() < P.attackMinSoldiers * static_cast<int>(profile_.attackMinSoldiersPct) / 100)
        return false;
    bool mustShareShip = false;
    bool mustFillShip = false;
    if(P.seaWaves != 0)
    {
        // Ohne Schiff warten die Soldaten nur im Hafen und fehlen für lohnendere Ziele
        const auto numIdle = std::count_if(aii.getShips().begin(), aii.getShips().end(),
                                           [](const noShip* ship) { return ship->isIdling(); });
        // Fahren alle nur Waren, holt das nächste ankommende die Soldaten ab. Das dauert, daher ein Angriff zur Zeit
        const bool hasTransporter =
          isDecidedAtSea() && helpers::containsIf(aii.getShips(), [](const noShip* ship) {
              return !ship->isOnExpedition() && !ship->isOnExplorationExpedition() && !ship->isOnAttackMission();
          });
        const unsigned boardingGF = numIdle > 0 ? 400 : 2000;
        const auto numBoarding = std::count_if(seaTargets_.begin(), seaTargets_.end(), [&](const SeaTarget& target) {
            return currentGF_ < target.gf + boardingGF;
        });
        mustFillShip = numIdle == 0 && isSuperior();
        if(numBoarding >= (numIdle > 0 ? numIdle : (hasTransporter ? 1 : 0)))
        {
            if(P.seaShareShips == 0 || numBoarding == 0 || !isSuperior())
                return false;
            mustShareShip = true;
        }
    }

    std::vector<const nobBaseMilitary*> targets;
    for(const HarborId harborId : usefulHarbors_)
    {
        const MapPoint landing = gwb.getHarborPoint(harborId);
        for(const nobBaseMilitary* target : gwb.lookForMilitaryBuildings(landing, 1))
        {
            if(aii.isPlayerAttackable(target->getPlayer()) && target->isAttackable(playerId)
               && aii.isVisible(target->getPos()) && gwb.calcDistance(landing, target->getPos()) <= SEAATTACK_DISTANCE
               && !helpers::contains(targets, target) && canLandNear(*target))
                targets.push_back(target);
        }
    }

    updateSeaTargets(targets);
    if(mustShareShip)
    {
        // Ein Schiff nimmt alle mit, die am selben Hafenplatz landen wollen
        constexpr unsigned kBoardingGF = 400;
        std::vector<HarborId> landings;
        for(const SeaTarget& boarding : seaTargets_)
        {
            if(currentGF_ < boarding.gf + kBoardingGF)
            {
                const auto near = gwb.getHarborPointsAroundMilitaryBuilding(boarding.pos);
                landings.insert(landings.end(), near.begin(), near.end());
            }
        }
        helpers::eraseIf(targets, [&](const nobBaseMilitary* target) {
            return !helpers::containsIf(gwb.getHarborPointsAroundMilitaryBuilding(target->getPos()),
                                        [&](const HarborId landing) { return helpers::contains(landings, landing); });
        });
    }
    const nobBaseMilitary* best = nullptr;
    unsigned bestRatio = 0;
    unsigned bestAttackers = 0;
    for(const nobBaseMilitary* target : targets)
    {
        auto attackers = gwb.getSoldiersForSeaAttack(playerId, target->getPos());
        // Ohne Schiff auf ihrem Meer warten Angreifer für immer im Hafen. Das Spiel schickt die stärksten zuerst los,
        // es dürfen also höchstens so viele ziehen, bis der erste an einen solchen Hafen käme
        helpers::sort(attackers, [](const auto& lhs, const auto& rhs) {
            const auto key = [](const auto& attacker) {
                return std::make_tuple(-static_cast<int>(attacker.soldier->getRank()), !attacker.soldier->hasArmor(),
                                       attacker.distance, attacker.soldier->getObjId());
            };
            return key(lhs) < key(rhs);
        });
        attackers.erase(helpers::findIf(attackers,
                                        [&](const auto& attacker) {
                                            return !hasShipToTarget(attacker.harbor->getHarborPosID(),
                                                                    target->getPos());
                                        }),
                        attackers.end());
        const bool defended = target->defendersAvailable();
        const bool isMilitary = BuildingProperties::isMilitary(target->getBuildingType());
        unsigned minAttackers = static_cast<unsigned>(std::max(1, P.seaMinAttackers));
        // Einzelne Verteidiger sind die Regel, dafür muss nicht erst eine große Gruppe zusammenkommen
        if(P.seaWaves != 0 && isMilitary)
            minAttackers = std::min(minAttackers, static_cast<const nobMilitary*>(target)->getNumTroops() + 2u);
        if(attackers.empty() || (defended && attackers.size() < minAttackers))
            continue;
        if(P.seaWaves != 0 && helpers::containsIf(seaTargets_, [&](const SeaTarget& previous) {
               return previous.pos == target->getPos() && currentGF_ < previous.gf + kSeaAttackWaitGF;
           }))
            continue;
        std::vector<unsigned> strengths;
        strengths.reserve(attackers.size());
        for(const auto& attacker : attackers)
            strengths.push_back(soldierStrength(*attacker.soldier));
        const unsigned strength = std::accumulate(strengths.begin(), strengths.end(), 0u);
        unsigned defence = 1;
        if(isMilitary)
        {
            for(const nofPassiveSoldier& soldier : static_cast<const nobMilitary*>(target)->getTroops())
                defence += soldierStrength(soldier);
        } else if(defended)
        {
            // Hauptquartier und Hafen: Besatzung ist nicht sichtbar. Nur mit doppelt so vielen
            // Soldaten wie nötig versuchen und lieber Gebäude mit bekannter Besatzung angreifen.
            // Kommen nie so viele zusammen, bringt nur ein Versuch Gewissheit
            const bool mayProbe =
              P.seaProbeAfterGF > 0 && currentGF_ >= nextSeaAttackGF_ + static_cast<unsigned>(P.seaProbeAfterGF);
            if(static_cast<int>(attackers.size()) < (mayProbe ? 1 : 2) * P.seaMinAttackers)
                continue;
            defence = std::max(1u, strength * 100 / static_cast<unsigned>(std::max(1, P.seaStrengthPct)));
        }
        const unsigned aid = aidStrength(*target, attackers.size());
        // Ist die Besatzung nur angenommen, muss die Annahme die Helfer mit abdecken, sonst käme es nie zum Angriff
        defence = isMilitary || !defended ? defence + aid : std::max(defence, aid);
        const unsigned ratio = strength * 100 / defence;
        if(std::getenv("RTTR_AI_DEBUG"))
            std::cerr << "[seatarget] type=" << static_cast<int>(target->getBuildingType()) << " n=" << attackers.size()
                      << " str=" << strength << " def=" << defence << "\n";
        if(ratio >= static_cast<unsigned>(std::max(0, P.seaStrengthPct)) && ratio > bestRatio)
        {
            best = target;
            bestRatio = ratio;
            bestAttackers = attackers.size();
            if(P.seaWaves != 0 && (isMilitary || !defended))
            {
                // Nur so viele losschicken, wie sicher gewinnen und das Gebäude danach füllen, der Rest
                // greift gleich das nächste Ziel an. Es ziehen immer die stärksten los
                constexpr unsigned kSafety = 3;
                std::sort(strengths.begin(), strengths.end(), std::greater<>());
                if(isMilitary)
                    minAttackers =
                      std::max(minAttackers, static_cast<const nobMilitary*>(target)->getMaxTroopsCt() + 2);
                unsigned sent = 0;
                unsigned sentStrength = 0;
                while(sent < strengths.size() && (sent < minAttackers || sentStrength < kSafety * defence))
                    sentStrength += strengths[sent++];
                // Die nächste Welle muss lange auf ein Schiff warten, da soll keines fast leer fahren
                if(mustFillShip)
                    sent = std::max(sent, std::min<unsigned>(attackers.size(), std::max(0, P.seaFullShips)));
                bestAttackers = sent;
            }
        }
    }
    if(std::getenv("RTTR_AI_DEBUG") && !targets.empty())
        std::cerr << "[seaattack] p=" << static_cast<int>(playerId) << " min=" << currentGF_ / 1200
                  << " targets=" << targets.size() << " ratio=" << bestRatio << " attackers=" << bestAttackers << "\n";
    if(!best || !aii.SeaAttack(best->getPos(), bestAttackers, true))
        return false;
    lastContactGF_ = currentGF_;
    // Bis die Soldaten übergesetzt haben, bringt ein zweiter Angriff auf dasselbe Ziel nur Nachzügler
    if(P.seaWaves != 0)
    {
        helpers::eraseIf(seaTargets_,
                         [&](const SeaTarget& previous) { return currentGF_ >= previous.gf + kSeaAttackWaitGF; });
        seaTargets_.push_back({best->getPos(), currentGF_});
        constexpr unsigned kNextWaveGF = 50;
        nextSeaAttackGF_ = currentGF_ + kNextWaveGF;
    } else
        nextSeaAttackGF_ = currentGF_ + kSeaAttackWaitGF;
    return true;
}

} // namespace advai
