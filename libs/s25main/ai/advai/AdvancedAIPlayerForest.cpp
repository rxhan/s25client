// AdvancedAIPlayer – Wald und Granit als Hindernis. Siehe AdvancedAIPlayer.h.
//
// Auf engem Land gibt es nur wenige Plätze für Militärgebäude. Stehen dort überall Bäume, Granit oder eigene
// Betriebe, kommt die Expansion zum Erliegen, bis sie weggeräumt sind.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "AIParams.h"
#include "AdvancedAIPlayer.h"

#include "RttrForeachPt.h"
#include "ai/AIInterface.h"
#include "buildings/noBuildingSite.h"
#include "buildings/nobHQ.h"
#include "buildings/nobMilitary.h"
#include "buildings/nobUsual.h"
#include "helpers/containerUtils.h"
#include "world/GameWorldBase.h"
#include "gameTypes/BuildingQuality.h"
#include "gameData/BuildingConsts.h"
#include "gameData/BuildingProperties.h"
#include "gameData/TerrainDesc.h"

#include <algorithm>
#include <cstdlib>
#include <numeric>

namespace advai {

bool AdvancedAIPlayer::isBuildableWithoutObstacles(MapPoint pt) const
{
    for(const DescIdx<TerrainDesc> terrain : gwb.GetTerrainsAround(pt))
        if(!gwb.GetDescription().get(terrain).Is(ETerrain::Buildable))
            return false;
    // Wie in BQCalculator: Die Flagge darf kaum höher liegen, die Nachbarn nicht zu steil sein
    const int altitude = gwb.GetNode(pt).altitude;
    if(gwb.GetNode(gwb.GetNeighbour(pt, Direction::SouthEast)).altitude > altitude + 1)
        return false;
    const auto neighbours = gwb.GetNeighbours(pt);
    return std::all_of(neighbours.begin(), neighbours.end(),
                       [&](MapPoint n) { return std::abs(gwb.GetNode(n).altitude - altitude) <= 3; });
}

std::vector<MapPoint> AdvancedAIPlayer::positionsOf(BuildingType bt) const
{
    std::vector<MapPoint> result;
    for(const nobUsual* bld : aii.GetBuildings(bt))
        result.push_back(bld->GetPos());
    for(const noBuildingSite* site : aii.GetBuildingSites())
        if(site->GetBuildingType() == bt)
            result.push_back(site->GetPos());
    for(const PendingSite& site : pendingSites_)
        if(site.type == bt)
            result.push_back(site.pos);
    return result;
}

std::vector<MapPoint> AdvancedAIPlayer::possibleMilitarySites() const
{
    constexpr unsigned kClaimRadius = 8; // Baracke
    constexpr unsigned kFrontDepth = 4;
    std::vector<MapPoint> military;
    if(const nobHQ* hq = aii.GetHeadquarter())
        military.push_back(hq->GetPos());
    for(const nobMilitary* mb : aii.GetMilitaryBuildings())
        military.push_back(mb->GetPos());
    for(const noBuildingSite* site : aii.GetBuildingSites())
        if(BuildingProperties::IsMilitary(site->GetBuildingType()))
            military.push_back(site->GetPos());
    for(const PendingSite& site : pendingSites_)
        if(BuildingProperties::IsMilitary(site.type))
            military.push_back(site.pos);
    const unsigned spacing = militarySpacing();

    std::vector<MapPoint> result;
    RTTR_FOREACH_PT(MapPoint, gwb.GetSize())
    {
        if(!aii.IsOwnTerritory(pt) || !isBuildableWithoutObstacles(pt)
           || !aii.IsOwnTerritory(gwb.GetNeighbour(pt, Direction::SouthEast)))
            continue;
        const std::vector<MapPoint> nearby = collectPoints(pt, kFrontDepth);
        if(std::all_of(nearby.begin(), nearby.end(), [&](MapPoint n) { return aii.IsOwnTerritory(n); })
           || std::any_of(military.begin(), military.end(),
                          [&](MapPoint other) { return gwb.CalcDistance(pt, other) < spacing; })
           || gwb.IsMilitaryBuildingNearNode(pt, playerId))
            continue;
        const std::vector<MapPoint> area = collectPoints(pt, kClaimRadius);
        const auto landGain = std::count_if(area.begin(), area.end(), [&](MapPoint n) {
            return gwb.GetNode(n).owner == 0 && isBuildableWithoutObstacles(n);
        });
        if(landGain >= AIParams::get().minExpansionLandGain)
            result.push_back(pt);
    }
    return result;
}

void AdvancedAIPlayer::clearMilitarySites(bool foundMilitarySite)
{
    const int maxHuts = AIParams::get().siteClearers;
    constexpr unsigned kInterval = 500;
    if(maxHuts <= 0 || !openingPlaced_ || currentGF_ < nextSiteClearingGF_)
        return;
    blockingTrees_.clear();
    // Mit untätiger Armee rodet clearForestAhead. Ohne Soldaten oder Material fehlt es nicht am Platz
    if(foundMilitarySite || hasIdleArmy() || spreadsSoldiersTooThin()
       || totalMilitary() >= soldiersAvailable() + kUnmannedReserve || !canAfford(BuildingType::Barracks))
        return;
    nextSiteClearingGF_ = currentGF_ + kInterval;

    const auto isTree = [&](MapPoint pt) { return gwb.GetNO(pt)->GetType() == NodalObjectType::Tree; };
    const auto isGranite = [&](MapPoint pt) { return gwb.GetNO(pt)->GetType() == NodalObjectType::Granite; };
    // Je Hindernis: so viele Plätze für Militärgebäude versperrt es
    const std::size_t numNodes = static_cast<std::size_t>(gwb.GetWidth()) * gwb.GetHeight();
    std::vector<int> blockedByTree(numNodes, 0), blockedByGranite(numNodes, 0);
    std::vector<MapPoint> trees, granite;
    const auto add = [&](std::vector<int>& numBlocked, std::vector<MapPoint>& obstacles, MapPoint pt) {
        if(numBlocked[gwb.GetIdx(pt)]++ == 0)
            obstacles.push_back(pt);
    };
    const std::vector<MapPoint> sites = possibleMilitarySites();
    for(const MapPoint pt : sites)
    {
        const MapPoint flag = gwb.GetNeighbour(pt, Direction::SouthEast);
        if(canUseBq(aii.GetBuildingQuality(pt), BuildingQuality::Hut))
        {
            if(!isKnownUnreachable(pt))
                return; // Hier lässt sich noch bauen
            // Zum freien Platz führt keine Straße
            for(const MapPoint n : collectPoints(flag, 2))
                if(isTree(n))
                    add(blockedByTree, trees, n);
            continue;
        }
        for(const MapPoint n : {pt, flag})
            if(isTree(n))
                add(blockedByTree, trees, n);
        for(const MapPoint n : collectPoints(pt, 1))
            if(isGranite(n))
                add(blockedByGranite, granite, n);
    }
    blockingTrees_ = trees;

    clearObstacles(BuildingType::Woodcutter, trees, blockedByTree, maxHuts);
    clearObstacles(BuildingType::Quarry, granite, blockedByGranite, maxHuts);
    giveUpBlockingBuilding(sites);
}

void AdvancedAIPlayer::giveUpBlockingBuilding(const std::vector<MapPoint>& sites)
{
    constexpr unsigned kInterval = 6000; // Feuer, Neubau des Militärgebäudes und Umzug des Betriebs brauchen Zeit
    if(AIParams::get().giveUpForMilitary == 0 || currentGF_ < nextGiveUpGF_)
        return;
    // Billig und an anderer Stelle schnell ersetzt
    const auto cost = [](BuildingType bt) { return BUILDING_COSTS[bt].boards + BUILDING_COSTS[bt].stones; };
    const nobUsual* best = nullptr;
    for(const BuildingType bt :
        {BuildingType::Woodcutter, BuildingType::Forester, BuildingType::Quarry, BuildingType::Fishery,
         BuildingType::Hunter, BuildingType::Well, BuildingType::Farm, BuildingType::Mill, BuildingType::Sawmill})
    {
        // Das einzige seiner Art hält die Versorgung am Laufen
        if(countBuildings(bt) < 2)
            continue;
        for(const nobUsual* bld : aii.GetBuildings(bt))
            if(helpers::contains(sites, bld->GetPos()) && (!best || cost(bt) < cost(best->GetBuildingType())))
                best = bld;
    }
    if(!best)
        return;
    nextGiveUpGF_ = currentGF_ + kInterval;
    vacatedSite_ = best->GetPos();
    aii.DestroyBuilding(best);
}

bool AdvancedAIPlayer::isVacatedForMilitary(MapPoint pt) const
{
    return vacatedSite_.isValid() && currentGF_ < nextGiveUpGF_ && gwb.CalcDistance(pt, vacatedSite_) <= 2;
}

void AdvancedAIPlayer::clearObstacles(BuildingType bt, std::vector<MapPoint> obstacles,
                                      const std::vector<int>& numBlockedSites, int maxHuts)
{
    if(obstacles.empty() || !aii.CanBuildBuildingtype(bt) || !canAfford(bt) || total(bt) >= staffableCount(bt))
        return;
    constexpr unsigned kWorkRadius = 6;
    constexpr unsigned kMinSpacing = 4;
    constexpr int kMinValue = 3;
    constexpr int kMaxTries = 8;
    const auto type = bt == BuildingType::Quarry ? NodalObjectType::Granite : NodalObjectType::Tree;

    // Was vorhandene Hütten schon wegräumen
    const std::vector<MapPoint> huts = positionsOf(bt);
    const auto covers = [&](MapPoint hut, MapPoint obstacle) { return gwb.CalcDistance(hut, obstacle) <= kWorkRadius; };
    const auto numClearing = std::count_if(huts.begin(), huts.end(), [&](MapPoint hut) {
        return std::any_of(obstacles.begin(), obstacles.end(), [&](MapPoint pt) { return covers(hut, pt); });
    });
    if(numClearing >= maxHuts)
        return;
    helpers::erase_if(obstacles, [&](MapPoint pt) {
        return std::any_of(huts.begin(), huts.end(), [&](MapPoint hut) { return covers(hut, pt); });
    });

    std::vector<char> seen(numBlockedSites.size(), 0);
    std::vector<std::pair<int, MapPoint>> spots;
    for(const MapPoint obstacle : obstacles)
    {
        for(const MapPoint pt : collectPoints(obstacle, kWorkRadius))
        {
            char& alreadySeen = seen[gwb.GetIdx(pt)];
            if(alreadySeen)
                continue;
            alreadySeen = 1;
            if(!aii.IsOwnTerritory(pt) || !canUseBq(aii.GetBuildingQuality(pt), BuildingQuality::Hut)
               || isKnownUnreachable(pt) || isNearPendingSite(pt) || isReservedForHarbor(bt, pt)
               || isCutOff(gwb.GetNeighbour(pt, Direction::SouthEast)) || !placementAllowed(bt, pt)
               || std::any_of(huts.begin(), huts.end(),
                              [&](MapPoint hut) { return gwb.CalcDistance(pt, hut) < kMinSpacing; }))
                continue;
            const std::vector<MapPoint> area = collectPoints(pt, kWorkRadius);
            const int value = std::accumulate(
              area.begin(), area.end(), 0, [&](int sum, MapPoint n) { return sum + numBlockedSites[gwb.GetIdx(n)]; });
            if(value < kMinValue)
                continue;
            // Je weniger sonst noch herumsteht, desto schneller ist der Platz frei
            const auto numObstacles = static_cast<int>(
              std::count_if(area.begin(), area.end(), [&](MapPoint n) { return gwb.GetNO(n)->GetType() == type; }));
            spots.emplace_back(value * 100 / (numObstacles + 5), pt);
        }
    }
    std::stable_sort(spots.begin(), spots.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    int tries = 0;
    for(const auto& spot : spots)
    {
        if(placeAt(bt, spot.second))
            return;
        unreachableSites_[gwb.GetIdx(spot.second)] = currentGF_;
        if(++tries >= kMaxTries)
            return;
    }
}

bool AdvancedAIPlayer::isNearBlockingTree(MapPoint pt) const
{
    constexpr unsigned kForesterRadius = 7;
    return std::any_of(blockingTrees_.begin(), blockingTrees_.end(),
                       [&](MapPoint tree) { return gwb.CalcDistance(pt, tree) <= kForesterRadius; });
}

} // namespace advai
