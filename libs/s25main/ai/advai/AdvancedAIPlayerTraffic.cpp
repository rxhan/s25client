// AdvancedAIPlayer – Warenstaus vermeiden und auflösen. Siehe AdvancedAIPlayer.h.
//
// Die meisten Waren in einem Stau sind Überschuss auf dem Weg ins Lager. Deshalb halten Betriebe an,
// deren Ware niemand mehr braucht. Wo sich trotzdem Waren stauen, entstehen Entlastungswege und Lager.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "AIParams.h"
#include "AdvancedAIPlayer.h"

#include "RoadSegment.h"
#include "RttrForeachPt.h"
#include "ai/AIInterface.h"
#include "buildings/nobUsual.h"
#include "helpers/EnumRange.h"
#include "helpers/containerUtils.h"
#include "pathfinding/RoadPathFinder.h"
#include "world/GameWorldBase.h"
#include "nodeObjs/noFlag.h"

#include <algorithm>
#include <cstdlib>
#include <iostream>

namespace advai {

namespace {
    /// Eine Fahne fasst 8 Waren. Ab so vielen stockt der Verkehr
    constexpr unsigned kJammedWares = 6;
    /// So viele Waren hat ein Betrieb etwa auf Vorrat oder unterwegs, ohne dass sie überflüssig sind
    constexpr int kWaresPerConsumer = 8;

    const noFlag* otherFlag(const noFlag& flag, Direction dir)
    {
        const RoadSegment* road = flag.GetRoute(dir);
        if(!road)
            return nullptr;
        return dynamic_cast<const noFlag*>(road->GetF1() == &flag ? road->GetF2() : road->GetF1());
    }

    /// Richtung, in die die meisten Waren warten
    Direction busiestDirection(const noFlag& flag)
    {
        Direction best = Direction::West;
        unsigned maxWares = 0;
        for(const Direction dir : helpers::enumRange<Direction>())
        {
            const unsigned wares = flag.GetNumWaresForRoad(dir);
            if(wares > maxWares)
            {
                maxWares = wares;
                best = dir;
            }
        }
        return best;
    }
} // namespace

void AdvancedAIPlayer::surveyTraffic()
{
    jammedFlags_.clear();
    missingDonkeys_ = 0;
    RTTR_FOREACH_PT(MapPoint, gwb.GetSize())
    {
        const auto* flag = gwb.GetSpecObj<noFlag>(pt);
        if(!flag || flag->GetPlayer() != playerId)
            continue;
        if(flag->GetNumWares() >= kJammedWares)
            jammedFlags_.push_back(pt);
        for(const Direction dir : helpers::enumRange<Direction>())
        {
            const RoadSegment* road = flag->GetRoute(dir);
            if(road && road->GetF1() == flag && road->NeedDonkey())
                ++missingDonkeys_;
        }
    }
}

int AdvancedAIPlayer::countJammedFlags(MapPoint pt, unsigned radius) const
{
    return static_cast<int>(helpers::count_if(
      jammedFlags_, [&](const MapPoint flagPos) { return gwb.CalcDistance(pt, flagPos) <= radius; }));
}

int AdvancedAIPlayer::unusedStock(BuildingType bt) const
{
    const auto reserve = [this](std::initializer_list<BuildingType> consumers) {
        int numConsumers = 0;
        for(const BuildingType consumer : consumers)
            numConsumers += countBuildings(consumer);
        return numConsumers * kWaresPerConsumer;
    };
    switch(bt)
    {
        case BuildingType::Quarry:
        case BuildingType::GraniteMine: return uncommittedMaterial().stones;
        case BuildingType::Well:
            return stock(GoodType::Water)
                   - reserve({BuildingType::Bakery, BuildingType::Brewery, BuildingType::PigFarm,
                              BuildingType::DonkeyBreeder});
        case BuildingType::Farm:
            return stock(GoodType::Grain)
                   - reserve(
                     {BuildingType::Mill, BuildingType::Brewery, BuildingType::PigFarm, BuildingType::DonkeyBreeder});
        case BuildingType::Mill: return stock(GoodType::Flour) - reserve({BuildingType::Bakery});
        case BuildingType::Bakery:
        case BuildingType::Fishery:
        case BuildingType::Hunter:
            return stock(GoodType::Bread) + stock(GoodType::Fish) + stock(GoodType::Meat)
                   - reserve({BuildingType::CoalMine, BuildingType::IronMine, BuildingType::GoldMine,
                              BuildingType::GraniteMine});
        case BuildingType::IronMine: return stock(GoodType::IronOre) - reserve({BuildingType::Ironsmelter});
        case BuildingType::GoldMine: return stock(GoodType::Gold) - reserve({BuildingType::Mint});
        default: return 0;
    }
}

void AdvancedAIPlayer::limitSurplus()
{
    const int limit = AIParams::get().surplusLimit;
    if(limit <= 0)
        return;
    for(const BuildingType bt :
        {BuildingType::Quarry, BuildingType::GraniteMine, BuildingType::Well, BuildingType::Farm, BuildingType::Mill,
         BuildingType::Bakery, BuildingType::Fishery, BuildingType::Hunter, BuildingType::IronMine,
         BuildingType::GoldMine})
    {
        // Erst deutlich unter der Grenze weiterarbeiten, sonst gehen die Betriebe ständig an und aus
        const int unused = unusedStock(bt);
        hasSurplus_[bt] = unused > (hasSurplus_[bt] ? limit / 2 : limit);
        for(const nobUsual* building : aii.GetBuildings(bt))
        {
            if(building->IsProductionDisabled() != hasSurplus_[bt])
                aii.SetProductionEnabled(building->GetPos(), !hasSurplus_[bt]);
        }
    }
}

int AdvancedAIPlayer::wantedDonkeyBreeders() const
{
    const int perBreeder = AIParams::get().donkeysPerBreeder;
    constexpr int kMaxBreeders = 3;
    return perBreeder > 0 ? std::min(kMaxBreeders, missingDonkeys_ / perBreeder) : 0;
}

bool AdvancedAIPlayer::buildReliefRoad(MapPoint fromFlag)
{
    const noFlag* from = gwb.GetSpecObj<noFlag>(fromFlag);
    if(!from)
        return false;
    const Direction jamDir = busiestDirection(*from);

    // Dem Stau bis zu seinem Ende folgen
    constexpr std::size_t kMaxJamLength = 15;
    std::vector<const noFlag*> jam{from};
    while(jam.size() < kMaxJamLength && (jam.size() == 1 || jam.back()->GetNumWares() >= kJammedWares / 2))
    {
        const noFlag* next = otherFlag(*jam.back(), busiestDirection(*jam.back()));
        if(!next || helpers::contains(jam, next))
            break;
        jam.push_back(next);
    }
    if(jam.size() < 2)
        return false;
    const noFlag& end = *jam.back();

    // Die Kosten im Warenmodus steigen mit den wartenden Waren. Genau danach wählen die Waren ihren Weg
    RoadPathFinder& pathFinder = gwb.GetRoadPathFinder();
    constexpr unsigned kNoLimit = std::numeric_limits<unsigned>::max();
    unsigned jamCost = 0;
    if(!pathFinder.FindPath(*from, end, true, kNoLimit, nullptr, &jamCost))
        return false;

    constexpr unsigned kMaxRoadLength = 12;
    constexpr unsigned kMinSaving = 4;
    unsigned bestCost = jamCost;
    std::vector<Direction> bestRoute;
    for(const MapPoint pt : collectPoints(fromFlag, kMaxRoadLength))
    {
        const noFlag* to = gwb.GetSpecObj<noFlag>(pt);
        if(!to || to == from || to->GetPlayer() != playerId || (to != &end && to->GetNumWares() >= kJammedWares)
           || gwb.IsMilitaryBuildingOnNode(gwb.GetNeighbour(pt, Direction::NorthWest), true))
            continue;
        const unsigned minLength = gwb.CalcDistance(fromFlag, pt);
        if(minLength + kMinSaving >= bestCost)
            break; // Die Punkte sind nach Entfernung sortiert
        unsigned restCost = 0;
        if(to != &end
           && !pathFinder.FindPath(*to, end, true, bestCost - minLength, from->GetRoute(jamDir), &restCost))
            continue;
        if(minLength + restCost + kMinSaving >= bestCost)
            continue;
        std::vector<Direction> route;
        unsigned length = 0;
        if(!aii.FindFreePathForNewRoad(fromFlag, pt, &route, &length) || length < 2 || length > kMaxRoadLength
           || length + restCost + kMinSaving >= bestCost || blocksHarborSpot(fromFlag, route)
           || !canSetFlagsAlong(fromFlag, route))
            continue;
        bestCost = length + restCost;
        bestRoute = std::move(route);
    }
    if(bestRoute.empty())
        return false;
    aii.BuildRoad(fromFlag, false, bestRoute);
    setFlagsAlongRoad(fromFlag, bestRoute);
    if(std::getenv("RTTR_AI_DEBUG"))
        std::cerr << "[traffic] p=" << static_cast<int>(playerId) << " gf=" << currentGF_ << " relief road "
                  << fromFlag.x << "," << fromFlag.y << " len=" << bestRoute.size() << " cost " << jamCost << " -> "
                  << bestCost << "\n";
    return true;
}

bool AdvancedAIPlayer::canSetFlagsAlong(MapPoint start, const std::vector<Direction>& route) const
{
    // Ohne Zwischenfahnen trägt nur ein einziger Träger auf dem ganzen Weg
    constexpr unsigned kMaxPointsWithoutFlag = 2;
    unsigned numPoints = 0;
    for(const Direction dir : route)
    {
        start = gwb.GetNeighbour(start, dir);
        numPoints = aii.GetBuildingQuality(start) == BuildingQuality::Nothing ? numPoints + 1 : 0;
        if(numPoints > kMaxPointsWithoutFlag)
            return false;
    }
    return true;
}

void AdvancedAIPlayer::relieveJams()
{
    if(AIParams::get().reliefRoads == 0)
        return;
    // Eine neue Straße braucht Zeit, bis der Träger da ist und die Waren umgeleitet sind
    constexpr unsigned kWaitGF = 2500;
    constexpr unsigned kMinDistance = 6;
    constexpr unsigned kMaxRoadsPerRun = 3;
    constexpr unsigned kMaxTriesPerRun = 20;
    helpers::erase_if(reliefRoads_,
                      [this](const ReliefRoad& road) { return currentGF_ - road.gf > kWaitGF; });
    std::vector<MapPoint> flags = jammedFlags_;
    std::stable_sort(flags.begin(), flags.end(), [this](const MapPoint a, const MapPoint b) {
        return gwb.GetSpecObj<noFlag>(a)->GetNumWares() > gwb.GetSpecObj<noFlag>(b)->GetNumWares();
    });
    unsigned numRoads = 0, numTries = 0;
    for(const MapPoint pt : flags)
    {
        if(helpers::contains_if(reliefRoads_, [&](const ReliefRoad& road) {
               return gwb.CalcDistance(road.pos, pt) < kMinDistance;
           }))
            continue;
        if(buildReliefRoad(pt))
        {
            reliefRoads_.push_back({pt, currentGF_});
            ++numRoads;
        }
        if(numRoads >= kMaxRoadsPerRun || ++numTries >= kMaxTriesPerRun)
            break;
    }
}

} // namespace advai
