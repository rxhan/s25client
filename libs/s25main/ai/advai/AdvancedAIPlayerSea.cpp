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
#include "nodeObjs/noShip.h"
#include "gameTypes/ShipDirection.h"
#include "gameData/BuildingProperties.h"
#include "gameData/MilitaryConsts.h"

#include <algorithm>
#include <cstdlib>
#include <iostream>

namespace advai {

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

bool AdvancedAIPlayer::hasEnemyOnlyBySea() const
{
    bool bySea = false;
    for(unsigned i = 0; i < gwb.GetNumPlayers(); ++i)
    {
        const GamePlayer& other = gwb.GetPlayer(i);
        if(i == playerId || !other.isUsed() || other.IsDefeated() || !startPositions_[i].isValid()
           || !aii.IsPlayerAttackable(i))
            continue;
        if(onSameLand(startPositions_[playerId], startPositions_[i]))
            return false;
        bySea |= isReachableBySea(startPositions_[i]);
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
        return gwb.CalcDistance(pt, gwb.GetHarborPoint(harborId)) <= radius && isFreeHarborSpot(harborId);
    });
}

bool AdvancedAIPlayer::isNeededForHarbor(MapPoint pt) const
{
    return std::any_of(usefulHarbors_.begin(), usefulHarbors_.end(), [&](const HarborId harborId) {
        const MapPoint spot = gwb.GetHarborPoint(harborId);
        if(gwb.CalcDistance(pt, spot) > 1 || !isFreeHarborSpot(harborId))
            return false;
        // Große Gebäude belegen auch die drei Punkte links und oben
        return pt == spot || pt == gwb.GetNeighbour(spot, Direction::West)
               || pt == gwb.GetNeighbour(spot, Direction::NorthWest)
               || pt == gwb.GetNeighbour(spot, Direction::NorthEast);
    });
}

bool AdvancedAIPlayer::blocksHarborSpot(MapPoint start, const std::vector<Direction>& route) const
{
    if(usefulHarbors_.empty())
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
    if(numMilitary() >= (hasEnemyOnlyBySea() ? P.seaMinMilitary : P.seaMinMilitaryLand))
        buildOnHarborSpot();
    if(aii.GetHarbors().empty())
        return;
    buildShipyardNearHarbor();
    manageShipyards();
    directWaitingShips();
    manageExpeditions();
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

bool AdvancedAIPlayer::buildOnHarborSpot()
{
    if(total(BuildingType::HarborBuilding) > 0 || !canAfford(BuildingType::HarborBuilding))
        return false;
    for(const HarborId harborId : usefulHarbors_)
    {
        const MapPoint pt = gwb.GetHarborPoint(harborId);
        if(!aii.IsOwnTerritory(pt) || aii.GetBuildingQuality(pt) != BuildingQuality::Harbor)
            continue;
        // Weitere Häfen auf demselben Land nur mit Abstand, sonst binden sie bloß Material
        if(std::any_of(aii.GetHarbors().begin(), aii.GetHarbors().end(), [&](const nobHarborBuilding* harbor) {
               return onSameLand(harbor->GetPos(), pt)
                      && gwb.CalcDistance(harbor->GetPos(), pt) < 2 * BASE_ATTACKING_DISTANCE;
           }))
            continue;
        if(placeAt(BuildingType::HarborBuilding, pt))
            return true;
    }
    return false;
}

bool AdvancedAIPlayer::buildShipyardNearHarbor()
{
    if(total(BuildingType::Shipyard) > 0 || !canAfford(BuildingType::Shipyard))
        return false;
    std::vector<MapPoint> centers;
    for(const nobHarborBuilding* harbor : aii.GetHarbors())
        centers.push_back(harbor->GetPos());
    return placeNear(BuildingType::Shipyard, centers, 7);
}

void AdvancedAIPlayer::manageShipyards()
{
    const unsigned wanted = std::min<unsigned>(std::max(0, AIParams::get().maxShips), 2 + aii.GetHarbors().size());
    const bool needShips = aii.GetNumShips() < wanted;
    for(const nobUsual* building : aii.GetBuildings(BuildingType::Shipyard))
    {
        const auto* shipyard = static_cast<const nobShipYard*>(building);
        if(shipyard->GetMode() != nobShipYard::Mode::Ships)
            aii.SetShipYardMode(shipyard, true);
        if(shipyard->IsProductionDisabled() == needShips)
            aii.SetProductionEnabled(shipyard->GetPos(), needShips);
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
    if(places >= AIParams::get().harborGarrison)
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

int AdvancedAIPlayer::colonyValue(HarborId harborId) const
{
    constexpr int kGoldValue = 3;
    const MapPoint spot = gwb.GetHarborPoint(harborId);
    if(!gwb.IsHarborPointFree(harborId, playerId) || !isFreeHarborSpot(harborId))
        return 0;
    // Wo schon ein Hafen in der Nähe steht oder das Land zu Fuß zu haben ist, lohnt sich keine Kolonie
    if(onSameLand(spot, startPositions_[playerId])
       || std::any_of(aii.GetHarbors().begin(), aii.GetHarbors().end(), [&](const nobHarborBuilding* harbor) {
              return onSameLand(harbor->GetPos(), spot)
                     && gwb.CalcDistance(harbor->GetPos(), spot) < 2 * BASE_ATTACKING_DISTANCE;
          }))
        return 0;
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
        const bool worthwhile = !underWay && bestColony(harbor->GetHarborPosID(), harbor->GetPos()).value > 0;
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
        else
            aii.CancelExpedition(*ship);
    }
}

void AdvancedAIPlayer::scoutEnemyCoast()
{
    if(currentGF_ < nextSeaAttackGF_
       || std::none_of(aii.GetShips().begin(), aii.GetShips().end(),
                       [](const noShip* ship) { return ship->IsIdling(); })
       || std::any_of(aii.GetShips().begin(), aii.GetShips().end(),
                      [](const noShip* ship) { return ship->IsOnExplorationExpedition(); }))
        return;
    for(const nobHarborBuilding* harbor : aii.GetHarbors())
    {
        if(harbor->IsExplorationExpeditionActive())
            return;
    }
    // Erst spähen, wenn auch jemand angreifen könnte
    for(const nobHarborBuilding* harbor : aii.GetHarbors())
    {
        for(const Direction dir : helpers::enumRange<Direction>())
        {
            const SeaId seaId = gwb.GetSeaId(harbor->GetHarborPosID(), dir);
            if(seaId
               && static_cast<int>(gwb.GetNumSoldiersForSeaAttackAtSea(playerId, seaId))
                    >= AIParams::get().seaMinAttackers)
            {
                aii.StartStopExplorationExpedition(harbor->GetPos(), true);
                return;
            }
        }
    }
}

bool AdvancedAIPlayer::trySeaAttack()
{
    const AIParams& P = AIParams::get();
    if(P.seaAttack == 0 || !profile_.attack || usefulHarbors_.empty() || currentGF_ < nextSeaAttackGF_
       || aii.GetNumShips() == 0 || aii.GetHarbors().empty() || !ggs.isEnabled(AddonId::SEA_ATTACK)
       || soldiersAvailable() < P.attackMinSoldiers * static_cast<int>(profile_.attackMinSoldiersPct) / 100)
        return false;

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
        if(attackers.empty() || (defended && static_cast<int>(attackers.size()) < P.seaMinAttackers))
            continue;
        unsigned strength = 0;
        for(const auto& attacker : attackers)
            strength += soldierStrength(attacker.soldier->GetRank());
        unsigned defence = 1;
        if(BuildingProperties::IsMilitary(target->GetBuildingType()))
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
        }
    }
    if(std::getenv("RTTR_AI_DEBUG") && !targets.empty())
        std::cerr << "[seaattack] p=" << static_cast<int>(playerId) << " min=" << currentGF_ / 1200
                  << " targets=" << targets.size() << " ratio=" << bestRatio << " attackers=" << bestAttackers << "\n";
    if(!best || !aii.SeaAttack(best->GetPos(), bestAttackers, true))
        return false;
    // Bis die Soldaten übergesetzt haben, bringt ein zweiter Angriff nur einzelne Nachzügler
    constexpr unsigned kWaitGF = 1500;
    nextSeaAttackGF_ = currentGF_ + kWaitGF;
    return true;
}

} // namespace advai
