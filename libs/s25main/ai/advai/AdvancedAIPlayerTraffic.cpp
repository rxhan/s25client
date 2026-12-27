// AdvancedAIPlayer – Warenstaus vermeiden und auflösen. Siehe AdvancedAIPlayer.h.
//
// Die meisten Waren in einem Stau sind Überschuss auf dem Weg ins Lager. Deshalb halten Betriebe an,
// deren Ware niemand mehr braucht. Wo sich trotzdem Waren stauen, entstehen Entlastungswege und Lager.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "AIParams.h"
#include "AdvancedAIPlayer.h"
#include "EconomyAttack.h"

#include "EconomyModeHandler.h"
#include "GlobalGameSettings.h"
#include "RoadSegment.h"
#include "RttrForeachPt.h"
#include "addons/const_addons.h"
#include "ai/AIInterface.h"
#include "buildings/noBuildingSite.h"
#include "buildings/nobBaseWarehouse.h"
#include "buildings/nobUsual.h"
#include "figures/nofFarmhand.h"
#include "helpers/EnumRange.h"
#include "helpers/containerUtils.h"
#include "pathfinding/FreePathFinder.h"
#include "pathfinding/FreePathFinderImpl.h"
#include "pathfinding/PathConditionRoad.h"
#include "pathfinding/RoadPathFinder.h"
#include "world/GameWorldBase.h"
#include "nodeObjs/noFlag.h"
#include "gameData/BuildingProperties.h"

#include <algorithm>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <map>
#include <set>

namespace advai {

namespace {
    /// Eine Fahne fasst 8 Waren. Ab so vielen stockt der Verkehr
    constexpr unsigned kJammedWares = 6;

    const noFlag* otherFlag(const noFlag& flag, Direction dir)
    {
        const RoadSegment* road = flag.getRoute(dir);
        if(!road)
            return nullptr;
        return dynamic_cast<const noFlag*>(road->getF1() == &flag ? road->getF2() : road->getF1());
    }

    /// Richtung, in die die meisten Waren warten
    Direction busiestDirection(const noFlag& flag)
    {
        Direction best = Direction::West;
        unsigned maxWares = 0;
        for(const Direction dir : helpers::enumRange<Direction>())
        {
            const unsigned wares = flag.getNumWaresForRoad(dir);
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
    RTTR_FOREACH_PT(MapPoint, gwb.getSize())
    {
        const auto* flag = gwb.getSpecObj<noFlag>(pt);
        if(!flag || flag->getPlayer() != playerId)
            continue;
        if(flag->getNumWares() >= kJammedWares)
            jammedFlags_.push_back(pt);
        for(const Direction dir : helpers::enumRange<Direction>())
        {
            const RoadSegment* road = flag->getRoute(dir);
            if(road && road->getF1() == flag && road->needDonkey())
                ++missingDonkeys_;
        }
    }
}

int AdvancedAIPlayer::countJammedFlags(MapPoint pt, unsigned radius) const
{
    return static_cast<int>(
      helpers::countIf(jammedFlags_, [&](const MapPoint flagPos) { return gwb.calcDistance(pt, flagPos) <= radius; }));
}

int AdvancedAIPlayer::unusedStock(BuildingType bt) const
{
    // Nur was im Lager liegt, zählt: Bergwerke und andere Betriebe haben selbst einen großen Vorrat
    const auto stored = [this](std::initializer_list<GoodType> goods) {
        int sum = 0;
        for(const nobBaseWarehouse* wh : aii.getStorehouses())
        {
            for(const GoodType good : goods)
                sum += static_cast<int>(wh->getNumRealWares(good));
        }
        return sum;
    };
    switch(bt)
    {
        case BuildingType::Quarry:
        case BuildingType::GraniteMine: return std::min(stored({GoodType::Stones}), uncommittedMaterial().stones);
        case BuildingType::Well: return stored({GoodType::Water});
        case BuildingType::Farm: return stored({GoodType::Grain});
        case BuildingType::Mill: return stored({GoodType::Flour});
        case BuildingType::Bakery:
        case BuildingType::Fishery:
        case BuildingType::Hunter: return stored({GoodType::Bread, GoodType::Fish, GoodType::Meat});
        case BuildingType::IronMine: return stored({GoodType::IronOre});
        case BuildingType::GoldMine: return stored({GoodType::Gold});
        case BuildingType::Mint: return stored({GoodType::Coins});
        default: return 0;
    }
}

void AdvancedAIPlayer::limitSurplus()
{
    const int generalLimit = AIParams::get().surplusLimit;
    if(generalLimit <= 0)
        return;
    // In der Kaserne macht eine Münze aus einem Gefreiten einen General. Mehr Münzen als Gefreite kosten nur
    // Kohle, die den Waffen und damit den nächsten Soldaten fehlt.
    const int spareCoins = keepsPromotionHub() ? AIParams::get().coinSurplusLimit : 0;
    const auto limitFor = [&](BuildingType bt) {
        if(spareCoins > 0 && (bt == BuildingType::Mint || bt == BuildingType::GoldMine))
            return std::min(generalLimit, std::max(spareCoins, stock(Job::Private)));
        return generalLimit;
    };
    // Im Wirtschaftsmodus zählt jede gesammelte Ware, auch wenn sie nur im Lager liegt
    const EconomyModeHandler* economyMode = gwb.getEconHandler();
    GoodImportance importance{};
    if(ggs.objective == GameObjective::EconomyMode && economyMode)
        importance = rateGoods(economyMode->getGoodTypesToCollect());
    for(const BuildingType bt :
        {BuildingType::Quarry, BuildingType::GraniteMine, BuildingType::Well, BuildingType::Farm, BuildingType::Mill,
         BuildingType::Bakery, BuildingType::Fishery, BuildingType::Hunter, BuildingType::IronMine,
         BuildingType::GoldMine, BuildingType::Mint})
    {
        const int limit = limitFor(bt);
        if(economyGoals_.paused[bt])
        {
            hasSurplus_[bt] = false; // Darum kümmert sich pauseForEconomyGoals
            continue;
        }
        // Erst deutlich unter der Grenze weiterarbeiten, sonst gehen die Betriebe ständig an und aus
        const int unused = unusedStock(bt);
        const bool hadSurplus = hasSurplus_[bt];
        hasSurplus_[bt] = rateWorkplace(bt, importance) == 0 && unused > (hadSurplus ? limit / 2 : limit);
        if(hasSurplus_[bt] != hadSurplus && std::getenv("RTTR_AI_DEBUG"))
            std::cerr << "[traffic] p=" << static_cast<int>(playerId) << " gf=" << currentGF_ << " building type "
                      << static_cast<int>(bt) << (hadSurplus ? " continues, " : " pauses, ") << unused << " unused\n";
        for(const nobUsual* building : aii.getBuildings(bt))
        {
            // Wer Platz schafft, arbeitet auch bei vollem Lager weiter
            const bool pause = hasSurplus_[bt] && !helpers::contains(workplaceClearings_, building->getPos());
            if(building->isProductionDisabled() != pause)
                aii.SetProductionEnabled(building->getPos(), !pause);
        }
    }
}

int AdvancedAIPlayer::wantedDonkeyBreeders() const
{
    const int perBreeder = AIParams::get().donkeysPerBreeder;
    constexpr int kMaxBreeders = 3;
    return perBreeder > 0 ? std::min(kMaxBreeders, missingDonkeys_ / perBreeder) : 0;
}

std::vector<AdvancedAIPlayer::RoadLoad> AdvancedAIPlayer::rateRoadLoads() const
{
    // Kürzeste Wege von allen Lagern zu allen Fahnen. Bei gleicher Länge entscheidet der Kartenpunkt,
    // damit das Ergebnis auf jedem Rechner gleich ist
    struct Node
    {
        unsigned distance = std::numeric_limits<unsigned>::max();
        const RoadSegment* toWarehouse = nullptr;
        MapPoint next = MapPoint::invalid();
        unsigned numBuildings = 0;
        bool isDone = false;
    };
    std::map<unsigned, Node> nodes;
    std::set<std::pair<unsigned, unsigned>> open;
    const auto flagOf = [this](const noBaseBuilding& building) {
        return gwb.getSpecObj<noFlag>(gwb.getNeighbour(building.getPos(), Direction::SouthEast));
    };
    std::vector<const noFlag*> flagsByVisit;
    std::map<unsigned, const noFlag*> flags;
    const auto visit = [&](const noFlag& flag, unsigned distance, const RoadSegment* road, MapPoint next) {
        const unsigned idx = gwb.getIdx(flag.getPos());
        Node& node = nodes[idx];
        if(node.isDone || distance >= node.distance)
            return;
        open.erase({node.distance, idx});
        node.distance = distance;
        node.toWarehouse = road;
        node.next = next;
        flags[idx] = &flag;
        open.insert({distance, idx});
    };
    for(const nobBaseWarehouse* wh : aii.getStorehouses())
    {
        if(const noFlag* flag = flagOf(*wh))
            visit(*flag, 0, nullptr, MapPoint::invalid());
    }
    while(!open.empty())
    {
        const auto [distance, idx] = *open.begin();
        open.erase(open.begin());
        nodes[idx].isDone = true;
        const noFlag& flag = *flags[idx];
        flagsByVisit.push_back(&flag);
        for(const Direction dir : helpers::enumRange<Direction>())
        {
            const RoadSegment* road = flag.getRoute(dir);
            const noFlag* next = otherFlag(flag, dir);
            if(next && road->getRoadType() != RoadType::Water)
                visit(*next, distance + road->getLength(), road, flag.getPos());
        }
    }

    const auto addBuilding = [&](const noBaseBuilding& building) {
        const noFlag* flag = flagOf(building);
        const auto it = flag ? nodes.find(gwb.getIdx(flag->getPos())) : nodes.end();
        if(it != nodes.end())
            ++it->second.numBuildings;
    };
    for(const BuildingType bt : helpers::enumRange<BuildingType>())
    {
        if(!BuildingProperties::isUsual(bt))
            continue;
        for(const nobUsual* building : aii.getBuildings(bt))
            addBuilding(*building);
    }
    for(const noBuildingSite* site : aii.getBuildingSites())
        addBuilding(*site);

    // Von außen nach innen aufsummieren
    std::vector<RoadLoad> loads;
    for(auto it = flagsByVisit.rbegin(); it != flagsByVisit.rend(); ++it)
    {
        const Node& node = nodes[gwb.getIdx((*it)->getPos())];
        if(!node.toWarehouse || node.numBuildings == 0)
            continue;
        nodes[gwb.getIdx(node.next)].numBuildings += node.numBuildings;
        loads.push_back({node.toWarehouse, node.numBuildings});
    }
    std::reverse(loads.begin(), loads.end());
    std::stable_sort(loads.begin(), loads.end(),
                     [](const RoadLoad& a, const RoadLoad& b) { return a.numBuildings > b.numBuildings; });
    return loads;
}

void AdvancedAIPlayer::upgradeMainRoads()
{
    const int minLoad = AIParams::get().mainRoadMinLoad;
    if(minLoad <= 0 || !ggs.isEnabled(AddonId::MANUAL_ROAD_ENLARGEMENT))
        return;
    // Von allein bekommt eine Straße erst einen Esel, wenn ihr Träger schon fünf Minuten lang kaum noch
    // nachkommt. Solange Esel im Lager stehen, lohnt sich der Ausbau vorher.
    unsigned freeDonkeys = 0;
    for(const nobBaseWarehouse* wh : aii.getStorehouses())
        freeDonkeys += wh->getNumRealFigures(Job::PackDonkey);
    if(freeDonkeys == 0)
        return;
    for(const RoadLoad& load : rateRoadLoads())
    {
        if(freeDonkeys == 0 || load.numBuildings < static_cast<unsigned>(minLoad))
            break;
        // Ohne Träger kommt auch kein Esel
        if(load.road->getRoadType() != RoadType::Normal || !load.road->hasCarrier(0))
            continue;
        if(aii.UpgradeRoad(load.road->getF1()->getPos(), load.road->getRoute(0)))
        {
            --freeDonkeys;
            if(std::getenv("RTTR_AI_DEBUG"))
                std::cerr << "[traffic] p=" << static_cast<int>(playerId) << " gf=" << currentGF_ << " donkey road "
                          << load.road->getF1()->getPos().x << "," << load.road->getF1()->getPos().y << " for "
                          << load.numBuildings << " buildings\n";
        }
    }
}

bool AdvancedAIPlayer::buildReliefRoad(MapPoint fromFlag)
{
    const auto* from = gwb.getSpecObj<noFlag>(fromFlag);
    if(!from)
        return false;
    const Direction jamDir = busiestDirection(*from);

    // Dem Stau bis zu seinem Ende folgen
    constexpr std::size_t kMaxJamLength = 15;
    std::vector<const noFlag*> jam{from};
    while(jam.size() < kMaxJamLength && (jam.size() == 1 || jam.back()->getNumWares() >= kJammedWares / 2))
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
    RoadPathFinder& pathFinder = gwb.getRoadPathFinder();
    constexpr unsigned kNoLimit = std::numeric_limits<unsigned>::max();
    unsigned jamCost = 0;
    if(!pathFinder.findPath(*from, end, true, kNoLimit, nullptr, &jamCost))
        return false;

    constexpr unsigned kMaxRoadLength = 12;
    constexpr unsigned kMinSaving = 4;
    unsigned bestCost = jamCost;
    std::vector<Direction> bestRoute;
    for(const MapPoint pt : collectPoints(fromFlag, kMaxRoadLength))
    {
        const auto* to = gwb.getSpecObj<noFlag>(pt);
        if(!to || to == from || to->getPlayer() != playerId || (to != &end && to->getNumWares() >= kJammedWares)
           || gwb.isMilitaryBuildingOnNode(gwb.getNeighbour(pt, Direction::NorthWest), true))
            continue;
        const unsigned minLength = gwb.calcDistance(fromFlag, pt);
        if(minLength + kMinSaving >= bestCost)
            break; // Die Punkte sind nach Entfernung sortiert
        unsigned restCost = 0;
        if(to != &end && !pathFinder.findPath(*to, end, true, bestCost - minLength, from->getRoute(jamDir), &restCost))
            continue;
        if(minLength + restCost + kMinSaving >= bestCost)
            continue;
        std::vector<Direction> route;
        unsigned length = 0;
        if(!aii.findFreePathForNewRoad(fromFlag, pt, &route, &length))
            continue;
        avoidFarmland(fromFlag, pt, route, length);
        if(length < 2 || length > kMaxRoadLength || length + restCost + kMinSaving >= bestCost
           || blocksHarborSpot(fromFlag, route) || !canSetFlagsAlong(fromFlag, route))
            continue;
        bestCost = length + restCost;
        bestRoute = std::move(route);
    }
    if(bestRoute.empty())
        return false;
    buildRoad(fromFlag, bestRoute);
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
        start = gwb.getNeighbour(start, dir);
        numPoints = aii.getBuildingQuality(start) == BuildingQuality::Nothing ? numPoints + 1 : 0;
        if(numPoints > kMaxPointsWithoutFlag)
            return false;
    }
    return true;
}

const std::vector<char>& AdvancedAIPlayer::farmland() const
{
    if(farmlandGF_ == currentGF_)
        return farmland_;
    farmlandGF_ = currentGF_;
    farmland_.assign(static_cast<std::size_t>(gwb.getWidth()) * gwb.getHeight(), 0);
    const auto addFarm = [&](MapPoint pos) {
        for(const MapPoint pt : collectPoints(pos, nofFarmhand::getWorkRadius(ggs, Job::Farmer)))
            if(gwb.isOfTerrain(pt, [](const auto& desc) { return desc.isVital(); }))
                farmland_[gwb.getIdx(pt)] = 1;
    };
    for(const nobUsual* farm : aii.getBuildings(BuildingType::Farm))
        addFarm(farm->getPos());
    for(const noBuildingSite* site : aii.getBuildingSites())
        if(site->getBuildingType() == BuildingType::Farm)
            addFarm(site->getPos());
    for(const PendingSite& site : pendingSites_)
        if(site.type == BuildingType::Farm)
            addFarm(site.pos);
    return farmland_;
}

unsigned AdvancedAIPlayer::countFarmland(MapPoint start, const std::vector<Direction>& route) const
{
    if(AIParams::get().farmlandRoadCost <= 0)
        return 0;
    const std::vector<char>& isFarmland = farmland();
    unsigned count = 0;
    for(const Direction dir : route)
    {
        start = gwb.getNeighbour(start, dir);
        count += isFarmland[gwb.getIdx(start)] ? 1 : 0;
    }
    return count;
}

void AdvancedAIPlayer::avoidFarmland(MapPoint start, MapPoint target, std::vector<Direction>& route,
                                     unsigned& length) const
{
    const unsigned numFields = countFarmland(start, route);
    if(numFields == 0)
        return;
    struct Condition : PathConditionRoad<GameWorldBase>
    {
        const AdvancedAIPlayer& ai;
        const std::vector<char>& isFarmland;
        MapPoint start;
        Condition(const AdvancedAIPlayer& ai, MapPoint start)
            : PathConditionRoad<GameWorldBase>(ai.gwb, false), ai(ai), isFarmland(ai.farmland()), start(start)
        {}
        bool isNodeOk(const MapPoint& pt) const
        {
            // Die Fahne eines Hofs liegt selbst in seinen Feldern
            return PathConditionRoad<GameWorldBase>::isNodeOk(pt)
                   && (!isFarmland[ai.gwb.getIdx(pt)] || ai.gwb.calcDistance(start, pt) <= 1);
        }
    };
    std::vector<Direction> detour;
    unsigned detourLength = 0;
    const auto costPerField = static_cast<unsigned>(AIParams::get().farmlandRoadCost);
    const unsigned maxLength = length + costPerField * numFields;
    if(gwb.getFreePathFinder().findPath(start, target, false, maxLength, &detour, &detourLength, nullptr,
                                        Condition(*this, start))
       && detourLength + costPerField * countFarmland(start, detour) < maxLength && !blocksHarborSpot(start, detour))
    {
        route = std::move(detour);
        length = detourLength;
    }
}

void AdvancedAIPlayer::relieveJams()
{
    if(AIParams::get().reliefRoads == 0)
        return;
    // Eine neue Straße braucht Zeit, bis der Träger da ist und die Waren umgeleitet sind
    static constexpr unsigned kWaitGF = 2500;
    constexpr unsigned kMinDistance = 6;
    constexpr unsigned kMaxRoadsPerRun = 3;
    constexpr unsigned kMaxTriesPerRun = 20;
    helpers::eraseIf(reliefRoads_, [this](const ReliefRoad& road) { return currentGF_ - road.gf > kWaitGF; });
    std::vector<MapPoint> flags = jammedFlags_;
    std::stable_sort(flags.begin(), flags.end(), [this](const MapPoint a, const MapPoint b) {
        return gwb.getSpecObj<noFlag>(a)->getNumWares() > gwb.getSpecObj<noFlag>(b)->getNumWares();
    });
    unsigned numRoads = 0, numTries = 0;
    for(const MapPoint pt : flags)
    {
        if(helpers::containsIf(reliefRoads_,
                               [&](const ReliefRoad& road) { return gwb.calcDistance(road.pos, pt) < kMinDistance; }))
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
