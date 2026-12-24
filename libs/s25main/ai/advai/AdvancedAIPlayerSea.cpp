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
#include "buildings/nobHarborBuilding.h"
#include "buildings/nobMilitary.h"
#include "buildings/nobShipYard.h"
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
#include "gameData/BuildingProperties.h"
#include "gameData/MilitaryConsts.h"

#include <algorithm>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <numeric>

namespace advai {

namespace {
    /// So lange dauert es etwa, bis die Soldaten übergesetzt haben
    constexpr unsigned kSeaAttackWaitGF = 1500;
} // namespace

void AdvancedAIPlayer::calcLandRegions()
{
    landRegions_.assign(static_cast<std::size_t>(gwb.GetWidth()) * gwb.GetHeight(), 0);
    const PathConditionReachable condition(gwb);
    unsigned numRegions = 0;
    std::vector<MapPoint> queue;
    RTTR_FOREACH_PT(MapPoint, gwb.GetSize())
    {
        if(landRegions_[gwb.GetIdx(pt)] != 0 || !condition.IsNodeOk(pt))
            continue;
        landRegions_[gwb.GetIdx(pt)] = ++numRegions;
        queue.assign(1, pt);
        while(!queue.empty())
        {
            const MapPoint cur = queue.back();
            queue.pop_back();
            for(const Direction dir : helpers::enumRange<Direction>())
            {
                const MapPoint next = gwb.GetNeighbour(cur, dir);
                unsigned& region = landRegions_[gwb.GetIdx(next)];
                if(region != 0 || !condition.IsNodeOk(next) || !condition.IsEdgeOk(cur, dir))
                    continue;
                region = numRegions;
                queue.push_back(next);
            }
        }
    }

    usefulHarbors_.clear();
    for(const auto harborId : helpers::idRange<HarborId>(gwb.GetNumHarborPoints()))
    {
        if(!harborsAcrossSea(harborId).empty())
            usefulHarbors_.push_back(harborId);
    }
}

bool AdvancedAIPlayer::onSameLand(MapPoint a, MapPoint b) const
{
    const unsigned region = landRegions_[gwb.GetIdx(a)];
    return region != 0 && region == landRegions_[gwb.GetIdx(b)];
}

std::vector<HarborId> AdvancedAIPlayer::harborsAcrossSea(HarborId harborId) const
{
    std::vector<HarborId> result;
    for(const Direction dir : helpers::enumRange<Direction>())
    {
        const SeaId seaId = gwb.GetSeaId(harborId, dir);
        if(!seaId)
            continue;
        for(const auto other : helpers::idRange<HarborId>(gwb.GetNumHarborPoints()))
        {
            if(other != harborId && gwb.IsHarborAtSea(other, seaId) && !helpers::contains(result, other))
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
        if(!onSameLand(gwb.GetHarborPoint(own), startPositions_[playerId]))
            continue;
        const std::vector<HarborId> landings = harborsAcrossSea(own);
        if(std::any_of(landings.begin(), landings.end(),
                       [&](const HarborId landing) { return onSameLand(gwb.GetHarborPoint(landing), target); }))
            return true;
    }
    return false;
}

void AdvancedAIPlayer::updateEnemyPositions()
{
    const auto isOwnedBy = [&](MapPoint pt, unsigned player) { return gwb.GetNode(pt).owner == player + 1; };
    constexpr unsigned kIntervalGF = 1000;
    if(currentGF_ < nextEnemyPositionsGF_)
        return;
    nextEnemyPositionsGF_ = currentGF_ + kIntervalGF;
    for(unsigned i = 0; i < gwb.GetNumPlayers(); ++i)
    {
        MapPoint& position = enemyPositions_[i];
        if(i == playerId || !position.isValid() || gwb.GetPlayer(i).IsDefeated() || isOwnedBy(position, i))
            continue;
        MapPoint remaining = MapPoint::Invalid();
        RTTR_FOREACH_PT(MapPoint, gwb.GetSize())
        {
            if(!isOwnedBy(pt, i) || landRegions_[gwb.GetIdx(pt)] == 0)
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
    for(const nobMilitary* building : aii.GetMilitaryBuildings())
        (isFlagConnected(building->GetFlagPos()) ? connected : cutOffGarrisons_).push_back(building->GetPos());
    // In der Nähe des eigenen Wegenetzes reicht eine Straße
    helpers::erase_if(cutOffGarrisons_, [&](const MapPoint pos) {
        return helpers::contains_if(
          connected, [&](const MapPoint other) { return gwb.CalcDistance(pos, other) < BASE_ATTACKING_DISTANCE; });
    });
}

bool AdvancedAIPlayer::hasEnemyOnlyBySea() const
{
    bool bySea = false;
    for(unsigned i = 0; i < gwb.GetNumPlayers(); ++i)
    {
        const GamePlayer& other = gwb.GetPlayer(i);
        if(i == playerId || !other.isUsed() || other.IsDefeated() || !enemyPositions_[i].isValid()
           || !aii.IsPlayerAttackable(i))
            continue;
        if(onSameLand(startPositions_[playerId], enemyPositions_[i]))
            return false;
        bySea |= isReachableBySea(enemyPositions_[i]);
    }
    return bySea;
}

bool AdvancedAIPlayer::isFreeHarborSpot(HarborId harborId) const
{
    return !aii.IsBuildingOnNode(gwb.GetHarborPoint(harborId), BuildingType::HarborBuilding);
}

std::vector<MapPoint> AdvancedAIPlayer::harborSpotsToClaim() const
{
    std::vector<MapPoint> spots;
    if(usefulHarbors_.empty() || !aii.GetHarbors().empty() || total(BuildingType::HarborBuilding) > 0
       || (!hasEnemyOnlyBySea() && static_cast<int>(numMilitary()) < AIParams::get().seaMinMilitaryLand))
        return spots;
    for(const HarborId harborId : usefulHarbors_)
    {
        const MapPoint pt = gwb.GetHarborPoint(harborId);
        if(!onSameLand(pt, startPositions_[playerId]))
            continue;
        if(aii.IsOwnTerritory(pt))
        {
            if(aii.GetBuildingQuality(pt) == BuildingQuality::Harbor)
                return {}; // einer reicht für den Anfang
            // Direkt an der Grenze lässt sich nichts bauen: Das eigene Land muss noch darüber hinaus
            if(aii.GetBuildingQualityAnyOwner(pt) == BuildingQuality::Harbor)
                spots.push_back(pt);
        } else if(gwb.GetNode(pt).owner == 0)
            spots.push_back(pt);
    }
    return spots;
}

bool AdvancedAIPlayer::isReservedForHarbor(BuildingType bt, MapPoint pt) const
{
    if(bt == BuildingType::HarborBuilding)
        return false;
    // Förster und Höfe stellen auch ihre Umgebung mit Bäumen und Feldern zu
    const unsigned radius = bt == BuildingType::Forester ? 8 : bt == BuildingType::Farm ? 5 : 2;
    return std::any_of(usefulHarbors_.begin(), usefulHarbors_.end(), [&](const HarborId harborId) {
        const MapPoint spot = gwb.GetHarborPoint(harborId);
        return (gwb.CalcDistance(pt, spot) <= radius || ruinsHarborGround(gwb, bt, pt, spot))
               && isFreeHarborSpot(harborId);
    });
}

bool AdvancedAIPlayer::hasEnoughSitesOverseas() const
{
    const int limit = AIParams::get().maxSitesOverseas;
    if(limit <= 0)
        return false;
    const auto isOverseas = [&](MapPoint pt, BuildingType bt) {
        return !BuildingProperties::IsMilitary(bt) && !onSameLand(pt, startPositions_[playerId]);
    };
    const auto numSites =
      std::count_if(aii.GetBuildingSites().begin(), aii.GetBuildingSites().end(),
                    [&](const noBuildingSite* site) { return isOverseas(site->GetPos(), site->GetBuildingType()); });
    const auto numPending = std::count_if(pendingSites_.begin(), pendingSites_.end(),
                                          [&](const PendingSite& site) { return isOverseas(site.pos, site.type); });
    return numSites + numPending >= limit;
}

bool AdvancedAIPlayer::isNeededForHarbor(MapPoint pt) const
{
    return std::any_of(usefulHarbors_.begin(), usefulHarbors_.end(), [&](const HarborId harborId) {
        const MapPoint spot = gwb.GetHarborPoint(harborId);
        if(gwb.CalcDistance(pt, spot) > 1 || !isFreeHarborSpot(harborId))
            return false;
        // Große Gebäude belegen auch die drei Punkte links und oben. Rechts und links unten verhindern
        // Flaggen jedes Gebäude, dort darf deshalb kein Weg entlang. Frei bleibt nur die Hafenflagge
        return pt != gwb.GetNeighbour(spot, Direction::SouthEast);
    });
}

bool AdvancedAIPlayer::isNextToHarborFlag(MapPoint pt) const
{
    return std::any_of(usefulHarbors_.begin(), usefulHarbors_.end(), [&](const HarborId harborId) {
        const MapPoint flagPos = gwb.GetNeighbour(gwb.GetHarborPoint(harborId), Direction::SouthEast);
        return gwb.CalcDistance(pt, flagPos) == 1 && isFreeHarborSpot(harborId);
    });
}

bool AdvancedAIPlayer::blocksHarborSpot(MapPoint start, const std::vector<Direction>& route) const
{
    // Der Weg von der Hafenflagge selbst darf neben dem Hafenplatz entlang, an der Küste geht es oft nicht anders
    if(usefulHarbors_.empty()
       || std::any_of(usefulHarbors_.begin(), usefulHarbors_.end(), [&](const HarborId harborId) {
              return start == gwb.GetNeighbour(gwb.GetHarborPoint(harborId), Direction::SouthEast);
          }))
        return false;
    MapPoint pt = start;
    for(const Direction dir : route)
    {
        pt = gwb.GetNeighbour(pt, dir);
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
        bool IsNodeOk(const MapPoint& pt) const
        {
            return PathConditionRoad<GameWorldBase>::IsNodeOk(pt) && !ai.isNeededForHarbor(pt);
        }
    };
    route.clear();
    return !isNeededForHarbor(target)
           && gwb.GetFreePathFinder().FindPath(start, target, false, 100, &route, &length, nullptr, Condition(*this));
}

void AdvancedAIPlayer::runSea()
{
    if(usefulHarbors_.empty())
        return;

    const AIParams& P = AIParams::get();
    updateEnemyPositions();
    updateCutOffGarrisons();
    clearHarborSpots();
    if(numMilitary() >= (hasEnemyOnlyBySea() ? P.seaMinMilitary : P.seaMinMilitaryLand))
        buildOnHarborSpot();
    if(aii.GetHarbors().empty())
        return;
    buildShipyardNearHarbor();
    manageShipyards();
    directWaitingShips();
    manageExpeditions();
    connectHarborGarrisons();
    if(P.seaAttack != 0 && ggs.isEnabled(AddonId::SEA_ATTACK) && profile_.attack)
    {
        buildHarborGarrison();
        scoutEnemyCoast();
    }
    if(std::getenv("RTTR_AI_DEBUG"))
    {
        unsigned waiting = 0, expedition = 0, exploring = 0, attacking = 0;
        for(const noShip* ship : aii.GetShips())
        {
            waiting += ship->IsWaitingForExpeditionInstructions();
            expedition += ship->IsOnExpedition();
            exploring += ship->IsOnExplorationExpedition();
            attacking += ship->IsOnAttackMission();
        }
        std::cerr << "[sea] p=" << static_cast<int>(playerId) << " min=" << currentGF_ / 1200
                  << " harbors=" << aii.GetHarbors().size() << " ships=" << aii.GetNumShips() << " waiting=" << waiting
                  << " expedition=" << expedition << " exploring=" << exploring << " attacking=" << attacking << "\n";
    }
}

void AdvancedAIPlayer::clearHarborSpots()
{
    for(const HarborId harborId : usefulHarbors_)
    {
        const MapPoint spot = gwb.GetHarborPoint(harborId);
        if(!aii.IsOwnTerritory(spot) || !isFreeHarborSpot(harborId)
           || aii.GetBuildingQuality(spot) == BuildingQuality::Harbor)
            continue;
        // Bis dorthin reicht auch die Umgebung der Hafenflagge
        for(const MapPoint pt : collectPoints(spot, 2))
        {
            const noFlag* flag = gwb.GetSpecObj<noFlag>(pt);
            const MapPoint buildingPt = gwb.GetNeighbour(pt, Direction::NorthWest);
            if(flag && flag->GetPlayer() == playerId && (isNeededForHarbor(pt) || isNextToHarborFlag(pt))
               && !gwb.GetSpecObj<noBuilding>(buildingPt) && !gwb.GetSpecObj<noBuildingSite>(buildingPt))
                aii.DestroyFlag(flag);
        }
    }
}

unsigned AdvancedAIPlayer::numStoredSoldiers() const
{
    const auto& warehouses = aii.GetStorehouses();
    return std::accumulate(warehouses.begin(), warehouses.end(), 0u,
                           [](unsigned sum, const nobBaseWarehouse* wh) { return sum + wh->GetNumSoldiers(); });
}

bool AdvancedAIPlayer::buildOnHarborSpot()
{
    if(total(BuildingType::HarborBuilding) > 0 || !canAfford(BuildingType::HarborBuilding))
        return false;
    // Nur aus dem Umkreis eines Hafens fahren Soldaten mit. Warten viele im Lager, hilft ein zweiter Hafen
    constexpr unsigned kManyStoredSoldiers = 20;
    const unsigned minDistance =
      AIParams::get().maxHarborGarrison > 0 && hasEnemyOnlyBySea() && numStoredSoldiers() >= kManyStoredSoldiers ?
        BASE_ATTACKING_DISTANCE :
        2 * BASE_ATTACKING_DISTANCE;
    for(const HarborId harborId : usefulHarbors_)
    {
        const MapPoint pt = gwb.GetHarborPoint(harborId);
        if(!aii.IsOwnTerritory(pt) || aii.GetBuildingQuality(pt) != BuildingQuality::Harbor)
            continue;
        // Weitere Häfen auf demselben Land nur mit Abstand, sonst binden sie bloß Material
        if(std::any_of(aii.GetHarbors().begin(), aii.GetHarbors().end(), [&](const nobHarborBuilding* harbor) {
               return onSameLand(harbor->GetPos(), pt) && gwb.CalcDistance(harbor->GetPos(), pt) < minDistance;
           }))
            continue;
        if(placeAt(BuildingType::HarborBuilding, pt))
            return true;
    }
    return false;
}

bool AdvancedAIPlayer::isShipyardAtHarbor(MapPoint pt) const
{
    const auto& harbors = aii.GetHarbors();
    return std::any_of(harbors.begin(), harbors.end(),
                       [&](const nobHarborBuilding* harbor) { return gwb.CalcDistance(pt, harbor->GetPos()) <= 7; });
}

bool AdvancedAIPlayer::buildShipyardNearHarbor()
{
    std::vector<MapPoint> centers;
    for(const nobHarborBuilding* harbor : aii.GetHarbors())
        centers.push_back(harbor->GetPos());
    // Eine Werft nur für Boote kann weitab vom Hafen stehen
    const auto& shipyards = aii.GetBuildings(BuildingType::Shipyard);
    const bool hasShipyard =
      collectsBoats() ? countSites(BuildingType::Shipyard) + countPendingSites(BuildingType::Shipyard) > 0
                          || std::any_of(shipyards.begin(), shipyards.end(),
                                         [&](const nobUsual* yard) { return isShipyardAtHarbor(yard->GetPos()); }) :
                        total(BuildingType::Shipyard) > 0;
    if(hasShipyard || !canAfford(BuildingType::Shipyard))
        return false;
    return placeNear(BuildingType::Shipyard, centers, 7);
}

void AdvancedAIPlayer::manageShipyards()
{
    const AIParams& P = AIParams::get();
    // Entscheiden Landungen die Partie, braucht jede Gruppe ihr eigenes Schiff, dazu kommt der Nachschub
    const bool onlyBySea = P.seaWaves != 0 && hasEnemyOnlyBySea();
    const unsigned maxShips = static_cast<unsigned>(std::max(0, onlyBySea ? P.maxShipsBySea : P.maxShips));
    const unsigned numHarbors = aii.GetHarbors().size();
    const unsigned wanted = std::min(maxShips, onlyBySea ? 4 + 2 * numHarbors : 2 + numHarbors);
    const bool needShips = aii.GetNumShips() < wanted;
    for(const nobUsual* building : aii.GetBuildings(BuildingType::Shipyard))
    {
        const auto* shipyard = static_cast<const nobShipYard*>(building);
        const bool buildShips = !collectsBoats() || (needShips && isShipyardAtHarbor(shipyard->GetPos()));
        if((shipyard->GetMode() == nobShipYard::Mode::Ships) != buildShips)
            aii.SetShipYardMode(shipyard, buildShips);
        const bool isNeeded = needShips || collectsBoats();
        if(shipyard->IsProductionDisabled() == isNeeded)
            aii.SetProductionEnabled(shipyard->GetPos(), isNeeded);
    }
}

bool AdvancedAIPlayer::buildHarborGarrison()
{
    if(soldiersScarce())
        return false;
    std::vector<MapPoint> centers;
    for(const nobHarborBuilding* harbor : aii.GetHarbors())
        centers.push_back(harbor->GetPos());
    const auto isAtHarbor = [&](MapPoint pt) {
        return std::any_of(centers.begin(), centers.end(), [&](MapPoint harbor) {
            return gwb.CalcDistance(harbor, pt) <= BASE_ATTACKING_DISTANCE && onSameLand(harbor, pt);
        });
    };
    int places = 0;
    for(const nobMilitary* building : aii.GetMilitaryBuildings())
    {
        // Einer bleibt immer zurück
        if(isAtHarbor(building->GetPos()))
            places += static_cast<int>(building->GetMaxTroopsCt()) - 1;
    }
    // Soldaten im Lager können nicht mitfahren. Ist der Gegner nur per Schiff zu erreichen, bekommen auch sie Platz
    const AIParams& P = AIParams::get();
    int wanted = P.harborGarrison;
    if(P.maxHarborGarrison > wanted && hasEnemyOnlyBySea())
        wanted = std::min(wanted + static_cast<int>(numStoredSoldiers()), P.maxHarborGarrison);
    if(places >= wanted)
        return false;
    // Eins nach dem anderen, damit die Landnahme weitergeht
    for(const noBuildingSite* site : aii.GetBuildingSites())
    {
        if(BuildingProperties::IsMilitary(site->GetBuildingType()) && isAtHarbor(site->GetPos()))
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
    const MapPoint spot = gwb.GetHarborPoint(harborId);
    if(AIParams::get().bridgeheadHarbor == 0)
        return 0;
    const bool isAtHome = onSameLand(spot, startPositions_[playerId]);
    unsigned numOwn = 0;
    bool enemyNearby = false;
    for(unsigned i = 0; i < gwb.GetNumPlayers(); ++i)
    {
        const GamePlayer& other = gwb.GetPlayer(i);
        enemyNearby |= i != playerId && other.isUsed() && !other.IsDefeated() && enemyPositions_[i].isValid()
                       && aii.IsPlayerAttackable(i) && onSameLand(enemyPositions_[i], spot);
    }
    for(const nobMilitary* building : aii.GetMilitaryBuildings())
    {
        if(!onSameLand(building->GetPos(), spot)
           || gwb.CalcDistance(building->GetPos(), spot) > 2 * BASE_ATTACKING_DISTANCE
           || (isAtHome && !helpers::contains(cutOffGarrisons_, building->GetPos())))
            continue;
        ++numOwn;
        const FrontierDistance distance = building->GetFrontierDistance();
        enemyNearby |= distance == FrontierDistance::Near || distance == FrontierDistance::Mid;
    }
    return enemyNearby ? numOwn : 0;
}

bool AdvancedAIPlayer::isNextToHarbor(const nobHarborBuilding& harbor, MapPoint spot) const
{
    // Auf dem eigenen Land kann eine eroberte Gegend auch weitab vom eigenen Wegenetz liegen
    return onSameLand(harbor.GetPos(), spot)
           && (!onSameLand(spot, startPositions_[playerId])
               || gwb.CalcDistance(harbor.GetPos(), spot) < BASE_ATTACKING_DISTANCE);
}

bool AdvancedAIPlayer::needsBridgeheadHarbor() const
{
    return std::any_of(usefulHarbors_.begin(), usefulHarbors_.end(), [&](const HarborId harborId) {
        const MapPoint spot = gwb.GetHarborPoint(harborId);
        if(std::any_of(aii.GetHarbors().begin(), aii.GetHarbors().end(),
                       [&](const nobHarborBuilding* harbor) { return isNextToHarbor(*harbor, spot); }))
            return false; // dort steht schon einer
        // Hat der Gegner dort das Gelände verändert, passt nie wieder ein Hafen hin
        if(aii.IsOwnTerritory(spot) && gwb.GetNO(spot)->GetBM() == BlockingManner::None
           && gwb.GetNode(spot).bq != BuildingQuality::Harbor)
            return false;
        return bridgeheadBuildings(harborId) > 0;
    });
}

int AdvancedAIPlayer::colonyValue(HarborId harborId) const
{
    constexpr int kGoldValue = 3;
    const MapPoint spot = gwb.GetHarborPoint(harborId);
    if(!gwb.IsHarborPointFree(harborId, playerId) || !isFreeHarborSpot(harborId))
        return 0;
    // Am Brückenkopf zählt nicht das Land, sondern der Nachschub: Ohne Hafen bleibt in eroberten
    // Gebäuden je ein Soldat sitzen und kann nicht weiter angreifen
    constexpr int kBridgeheadValue = 1000;
    const unsigned numOwn = bridgeheadBuildings(harborId);
    if(numOwn > 0 && onSameLand(spot, startPositions_[playerId]))
    {
        const bool hasHarbor = helpers::contains_if(
          aii.GetHarbors(), [&](const nobHarborBuilding* harbor) { return isNextToHarbor(*harbor, spot); });
        return hasHarbor ? 0 : kBridgeheadValue + static_cast<int>(numOwn);
    }
    // Wo schon ein Hafen in der Nähe steht oder das Land zu Fuß zu haben ist, lohnt sich keine Kolonie
    if(onSameLand(spot, startPositions_[playerId])
       || std::any_of(aii.GetHarbors().begin(), aii.GetHarbors().end(), [&](const nobHarborBuilding* harbor) {
              return onSameLand(harbor->GetPos(), spot)
                     && gwb.CalcDistance(harbor->GetPos(), spot) < 2 * BASE_ATTACKING_DISTANCE;
          }))
        return 0;
    if(numOwn > 0)
        return kBridgeheadValue + static_cast<int>(numOwn);
    int value = 0;
    for(const MapPoint pt : collectPoints(spot, HARBOR_RADIUS + 6))
    {
        if(gwb.GetNode(pt).owner != 0 || !onSameLand(pt, spot))
            continue;
        if(aii.GetBuildingQualityAnyOwner(pt) != BuildingQuality::Nothing)
            ++value;
        if(aii.GetResourceRating(pt, AIResource::Gold) > 0)
            value += kGoldValue;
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
    ColonyTarget best;
    std::vector<HarborId> seen(1, start);
    std::vector<Stop> stops(1, Stop{start, startPos, ShipDirection::North, 0});
    for(std::size_t i = 0; i < stops.size(); ++i)
    {
        const Stop from = stops[i];
        for(const ShipDirection dir : helpers::enumRange<ShipDirection>())
        {
            const HarborId next = gwb.GetNextFreeHarborPoint(from.pos, from.harborId, dir, playerId);
            if(!next || helpers::contains(seen, next))
                continue;
            seen.push_back(next);
            const Stop stop{next, gwb.GetHarborPoint(next), i == 0 ? dir : from.firstDir, from.numStops + 1};
            stops.push_back(stop);
            const int value = colonyValue(next);
            if(value > 0 && std::max(1, value - kValuePerStop * from.numStops) > best.value)
                best = {std::max(1, value - kValuePerStop * from.numStops), stop.firstDir};
        }
    }
    return best;
}

void AdvancedAIPlayer::manageExpeditions()
{
    // Schon vor dem ersten Schiff sammeln: Bretter und Steine sind knapp und brauchen ihre Zeit
    if(aii.GetNumShips() == 0 && aii.GetBuildings(BuildingType::Shipyard).empty())
        return;
    // Eine nach der anderen: Jede bindet Baumaterial, einen Bauarbeiter und ein Schiff
    bool underWay = std::any_of(aii.GetShips().begin(), aii.GetShips().end(),
                                [](const noShip* ship) { return ship->IsOnExpedition(); });
    for(const nobHarborBuilding* harbor : aii.GetHarbors())
    {
        const bool worthwhile =
          !underWay && (bestColony(harbor->GetHarborPosID(), harbor->GetPos()).value > 0 || needsBridgeheadHarbor());
        if(harbor->IsExpeditionActive())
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

void AdvancedAIPlayer::directWaitingShips()
{
    for(const noShip* ship : aii.GetShips())
    {
        if(!ship->IsWaitingForExpeditionInstructions())
            continue;
        const HarborId current = ship->GetCurrentHarbor();
        if(ship->IsAbleToFoundColony() && colonyValue(current) > 0)
        {
            aii.FoundColony(*ship);
            continue;
        }
        const ColonyTarget target = bestColony(current, ship->GetPos());
        if(target.value > 0)
            aii.TravelToNextSpot(target.firstDir, *ship);
        else if(!needsBridgeheadHarbor())
            aii.CancelExpedition(*ship);
    }
}

bool AdvancedAIPlayer::hasBridgeheadHarbor() const
{
    return std::any_of(aii.GetHarbors().begin(), aii.GetHarbors().end(), [&](const nobHarborBuilding* harbor) {
        return bridgeheadBuildings(harbor->GetHarborPosID()) > 0;
    });
}

void AdvancedAIPlayer::connectHarborGarrisons()
{
    if(AIParams::get().bridgeheadHarbor == 0)
        return;
    // Daheim droht auf eigenem Land kein Angriff zu Fuß, dort lohnt sich der Anschluss immer
    const bool onlyBySea = hasEnemyOnlyBySea();
    for(const nobHarborBuilding* harbor : aii.GetHarbors())
    {
        const bool onlyCutOff = !onlyBySea && onSameLand(harbor->GetPos(), startPositions_[playerId]);
        for(const nobMilitary* building : aii.GetMilitaryBuildings())
        {
            const MapPoint flagPos = building->GetFlagPos();
            if(onlyCutOff
               && (!helpers::contains(cutOffGarrisons_, building->GetPos())
                   || gwb.CalcDistance(building->GetPos(), harbor->GetPos()) > 2 * BASE_ATTACKING_DISTANCE))
                continue;
            if(onSameLand(building->GetPos(), harbor->GetPos()) && !isFlagConnected(flagPos))
                enqueueConnect(flagPos, false);
        }
        if(!onSameLand(harbor->GetPos(), startPositions_[playerId]) && currentGF_ >= nextGarrisonNetworksGF_)
            joinGarrisonNetworks(*harbor);
    }
    constexpr unsigned kWaitGF = 500;
    if(currentGF_ >= nextGarrisonNetworksGF_)
        nextGarrisonNetworksGF_ = currentGF_ + kWaitGF;
}

void AdvancedAIPlayer::joinGarrisonNetworks(const nobHarborBuilding& harbor)
{
    const std::set<const noRoadNode*> harborNetwork = connectedNodes({harbor.GetFlag()}, {});
    std::set<const noRoadNode*> done;
    for(const nobMilitary* building : aii.GetMilitaryBuildings())
    {
        const noFlag* flag = building->GetFlag();
        if(!flag || done.count(flag) != 0 || harborNetwork.count(flag) != 0
           || !onSameLand(building->GetPos(), harbor.GetPos()) || isFlagConnected(building->GetFlagPos()))
            continue;
        const std::set<const noRoadNode*> network = connectedNodes({flag}, {});
        done.insert(network.begin(), network.end());
        // Ein einzelnes Gebäude sucht sich seinen Weg selbst
        if(network.size() > 1 && joinRoadNetworks(network, harborNetwork))
            return;
    }
}

bool AdvancedAIPlayer::isDecidedAtSea() const
{
    if(hasEnemyOnlyBySea())
        return true;
    // Bei vielen Inseln behält ein geschlagener Gegner dort Häfen, die nur per Schiff zu finden sind
    const auto numAcrossSea = std::count_if(usefulHarbors_.begin(), usefulHarbors_.end(), [&](const HarborId harborId) {
        return !onSameLand(gwb.GetHarborPoint(harborId), startPositions_[playerId]);
    });
    return 2 * static_cast<std::size_t>(numAcrossSea) > usefulHarbors_.size() && isSuperior();
}

void AdvancedAIPlayer::scoutEnemyCoast()
{
    // Entscheidet sich die Partie an Land, wird nur nebenbei gespäht
    const bool isThorough = isDecidedAtSea();
    // Ein Schiff kommt nur an wenigen Häfen vorbei, dann geht ihm die Reichweite aus
    constexpr unsigned kShipsPerScout = 4;
    const auto maxExploring = isThorough ? std::max(1u, aii.GetNumShips() / kShipsPerScout) : 1u;
    const auto numExploring = std::count_if(aii.GetShips().begin(), aii.GetShips().end(),
                                            [](const noShip* ship) { return ship->IsOnExplorationExpedition(); });
    if(currentGF_ < nextSeaAttackGF_ || aii.GetNumShips() == 0
       || (!isThorough
           && std::none_of(aii.GetShips().begin(), aii.GetShips().end(),
                           [](const noShip* ship) { return ship->IsIdling(); }))
       || static_cast<unsigned>(numExploring) >= maxExploring)
        return;
    for(const nobHarborBuilding* harbor : aii.GetHarbors())
    {
        if(!harbor->IsExplorationExpeditionActive())
            continue;
        // Kommt ein Erkunder nicht an, wartet der Hafen sonst für immer
        constexpr unsigned kMaxWaitGF = 6000;
        if(isThorough && currentGF_ >= explorationStartGF_ + kMaxWaitGF)
            aii.StartStopExplorationExpedition(harbor->GetPos(), false);
        return;
    }
    // Erst spähen, wenn auch jemand angreifen könnte. Die letzten Häfen des Gegners sind oft leer
    const int minAttackers = isThorough ? 1 : AIParams::get().seaMinAttackers;
    for(const nobHarborBuilding* harbor : aii.GetHarbors())
    {
        for(const Direction dir : helpers::enumRange<Direction>())
        {
            const SeaId seaId = gwb.GetSeaId(harbor->GetHarborPosID(), dir);
            if(seaId && static_cast<int>(gwb.GetNumSoldiersForSeaAttackAtSea(playerId, seaId)) >= minAttackers)
            {
                if(!isThorough || !sendScoutsAway(*harbor))
                {
                    aii.StartStopExplorationExpedition(harbor->GetPos(), true);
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
    const unsigned needed = ggs.GetNumScoutsExpedition();
    const unsigned scouts = harbor.GetNumRealFigures(Job::Scout);
    const unsigned bows = harbor.GetNumRealWares(GoodType::Bow);
    if(scouts >= needed || (scouts == 0 && (bows == 0 || bows >= needed)))
        return false;
    // Das Auslagern beginnt nur beim Umschalten, später eingetroffene blieben sonst liegen
    const auto sendAway = [&](const auto what) {
        aii.SetInventorySetting(harbor.GetPos(), what, InventorySetting());
        aii.SetInventorySetting(harbor.GetPos(), what, EInventorySetting::Send);
    };
    if(scouts > 0)
        sendAway(Job::Scout);
    if(bows > 0)
        sendAway(GoodType::Bow);
    return true;
}

bool AdvancedAIPlayer::trySeaAttack()
{
    const AIParams& P = AIParams::get();
    if(P.seaAttack == 0 || !allowsSeaAttacks() || usefulHarbors_.empty() || currentGF_ < nextSeaAttackGF_
       || aii.GetNumShips() == 0 || aii.GetHarbors().empty() || !ggs.isEnabled(AddonId::SEA_ATTACK)
       || soldiersAvailable() < P.attackMinSoldiers * static_cast<int>(profile_.attackMinSoldiersPct) / 100)
        return false;
    if(P.seaWaves != 0)
    {
        // Ohne Schiff warten die Soldaten nur im Hafen und fehlen für lohnendere Ziele
        const auto numIdle = std::count_if(aii.GetShips().begin(), aii.GetShips().end(),
                                           [](const noShip* ship) { return ship->IsIdling(); });
        // Fahren alle nur Waren, holt das nächste ankommende die Soldaten ab. Das dauert, daher ein Angriff zur Zeit
        const bool hasTransporter =
          isDecidedAtSea() && helpers::contains_if(aii.GetShips(), [](const noShip* ship) {
              return !ship->IsOnExpedition() && !ship->IsOnExplorationExpedition() && !ship->IsOnAttackMission();
          });
        const unsigned boardingGF = numIdle > 0 ? 400 : 2000;
        const auto numBoarding = std::count_if(seaTargets_.begin(), seaTargets_.end(), [&](const SeaTarget& target) {
            return currentGF_ < target.gf + boardingGF;
        });
        if(numBoarding >= (numIdle > 0 ? numIdle : (hasTransporter ? 1 : 0)))
            return false;
    }

    std::vector<const nobBaseMilitary*> targets;
    for(const HarborId harborId : usefulHarbors_)
    {
        const MapPoint landing = gwb.GetHarborPoint(harborId);
        for(const nobBaseMilitary* target : gwb.LookForMilitaryBuildings(landing, 1))
        {
            if(aii.IsPlayerAttackable(target->GetPlayer()) && target->IsAttackable(playerId)
               && aii.IsVisible(target->GetPos()) && gwb.CalcDistance(landing, target->GetPos()) <= SEAATTACK_DISTANCE
               && !helpers::contains(targets, target))
                targets.push_back(target);
        }
    }

    const nobBaseMilitary* best = nullptr;
    unsigned bestRatio = 0;
    unsigned bestAttackers = 0;
    for(const nobBaseMilitary* target : targets)
    {
        const auto attackers = gwb.GetSoldiersForSeaAttack(playerId, target->GetPos());
        const bool defended = target->DefendersAvailable();
        const bool isMilitary = BuildingProperties::IsMilitary(target->GetBuildingType());
        unsigned minAttackers = static_cast<unsigned>(std::max(1, P.seaMinAttackers));
        // Einzelne Verteidiger sind die Regel, dafür muss nicht erst eine große Gruppe zusammenkommen
        if(P.seaWaves != 0 && isMilitary)
            minAttackers = std::min(minAttackers, static_cast<const nobMilitary*>(target)->GetNumTroops() + 2u);
        if(attackers.empty() || (defended && attackers.size() < minAttackers))
            continue;
        if(P.seaWaves != 0 && helpers::contains_if(seaTargets_, [&](const SeaTarget& previous) {
               return previous.pos == target->GetPos() && currentGF_ < previous.gf + kSeaAttackWaitGF;
           }))
            continue;
        std::vector<unsigned> strengths;
        for(const auto& attacker : attackers)
            strengths.push_back(soldierStrength(attacker.soldier->GetRank()));
        const unsigned strength = std::accumulate(strengths.begin(), strengths.end(), 0u);
        unsigned defence = 1;
        if(isMilitary)
        {
            for(const nofPassiveSoldier& soldier : static_cast<const nobMilitary*>(target)->GetTroops())
                defence += soldierStrength(soldier.GetRank());
        } else if(defended)
        {
            // Hauptquartier und Hafen: Besatzung ist nicht sichtbar. Nur mit doppelt so vielen
            // Soldaten wie nötig versuchen und lieber Gebäude mit bekannter Besatzung angreifen.
            if(static_cast<int>(attackers.size()) < 2 * P.seaMinAttackers)
                continue;
            defence = std::max(1u, strength * 100 / static_cast<unsigned>(std::max(1, P.seaStrengthPct)));
        }
        const unsigned ratio = strength * 100 / defence;
        if(std::getenv("RTTR_AI_DEBUG"))
            std::cerr << "[seatarget] type=" << static_cast<int>(target->GetBuildingType()) << " n=" << attackers.size()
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
                      std::max(minAttackers, static_cast<const nobMilitary*>(target)->GetMaxTroopsCt() + 2);
                unsigned sent = 0;
                unsigned sentStrength = 0;
                while(sent < strengths.size() && (sent < minAttackers || sentStrength < kSafety * defence))
                    sentStrength += strengths[sent++];
                bestAttackers = sent;
            }
        }
    }
    if(std::getenv("RTTR_AI_DEBUG") && !targets.empty())
        std::cerr << "[seaattack] p=" << static_cast<int>(playerId) << " min=" << currentGF_ / 1200
                  << " targets=" << targets.size() << " ratio=" << bestRatio << " attackers=" << bestAttackers << "\n";
    if(!best || !aii.SeaAttack(best->GetPos(), bestAttackers, true))
        return false;
    lastContactGF_ = currentGF_;
    // Bis die Soldaten übergesetzt haben, bringt ein zweiter Angriff auf dasselbe Ziel nur Nachzügler
    if(P.seaWaves != 0)
    {
        helpers::erase_if(seaTargets_,
                          [&](const SeaTarget& previous) { return currentGF_ >= previous.gf + kSeaAttackWaitGF; });
        seaTargets_.push_back({best->GetPos(), currentGF_});
        constexpr unsigned kNextWaveGF = 50;
        nextSeaAttackGF_ = currentGF_ + kNextWaveGF;
    } else
        nextSeaAttackGF_ = currentGF_ + kSeaAttackWaitGF;
    return true;
}

} // namespace advai
