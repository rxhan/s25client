// AdvancedAIPlayer – Wald und Granit als Hindernis. Siehe AdvancedAIPlayer.h.
//
// Auf engem Land gibt es nur wenige Plätze für Militärgebäude. Stehen dort überall Bäume, Granit oder eigene
// Betriebe, kommt die Expansion zum Erliegen, bis sie weggeräumt sind.
//
// Holz ist aber auch die Grundlage von allem: Sind die Bäume in Reichweite der Holzfäller gefällt und kein
// Förster pflanzt nach, gibt es keine Bretter mehr, und ohne Bretter auch keinen neuen Holzfäller.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "AIParams.h"
#include "AdvancedAIPlayer.h"

#include "RttrForeachPt.h"
#include "ai/AIInterface.h"
#include "buildings/noBuildingSite.h"
#include "buildings/nobHQ.h"
#include "buildings/nobHarborBuilding.h"
#include "buildings/nobMilitary.h"
#include "buildings/nobUsual.h"
#include "figures/nofForester.h"
#include "helpers/EnumRange.h"
#include "helpers/containerUtils.h"
#include "pathfinding/PathConditionHuman.h"
#include "pathfinding/PathConditionReachable.h"
#include "world/GameWorldBase.h"
#include "nodeObjs/noTree.h"
#include "gameTypes/BuildingQuality.h"
#include "gameData/BuildingConsts.h"
#include "gameData/BuildingProperties.h"
#include "gameData/TerrainDesc.h"

#include <algorithm>
#include <array>
#include <climits>
#include <cstdlib>
#include <deque>
#include <numeric>
#include <queue>
#include <tuple>
#include <unordered_map>

namespace advai {

bool AdvancedAIPlayer::isBuildableWithoutObstacles(MapPoint pt) const
{
    for(const DescIdx<TerrainDesc> terrain : gwb.getTerrainsAround(pt))
        if(!gwb.getDescription().get(terrain).is(ETerrain::Buildable))
            return false;
    // Wie in BQCalculator: Die Flagge darf kaum höher liegen, die Nachbarn nicht zu steil sein
    const int altitude = gwb.getNode(pt).altitude;
    if(gwb.getNode(gwb.getNeighbour(pt, Direction::SouthEast)).altitude > altitude + 1)
        return false;
    const auto neighbours = gwb.getNeighbours(pt);
    return std::all_of(neighbours.begin(), neighbours.end(),
                       [&](MapPoint n) { return std::abs(gwb.getNode(n).altitude - altitude) <= 3; });
}

std::vector<MapPoint> AdvancedAIPlayer::positionsOf(BuildingType bt) const
{
    std::vector<MapPoint> result;
    if(bt == BuildingType::HarborBuilding)
    {
        for(const nobHarborBuilding* harbor : aii.getHarbors())
            result.push_back(harbor->getPos());
    } else
    {
        for(const nobUsual* bld : aii.getBuildings(bt))
            result.push_back(bld->getPos());
    }
    for(const noBuildingSite* site : aii.getBuildingSites())
        if(site->getBuildingType() == bt)
            result.push_back(site->getPos());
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
    if(const nobHQ* hq = aii.getHeadquarter())
        military.push_back(hq->getPos());
    for(const nobMilitary* mb : aii.getMilitaryBuildings())
        military.push_back(mb->getPos());
    for(const noBuildingSite* site : aii.getBuildingSites())
        if(BuildingProperties::isMilitary(site->getBuildingType()))
            military.push_back(site->getPos());
    for(const PendingSite& site : pendingSites_)
        if(BuildingProperties::isMilitary(site.type))
            military.push_back(site.pos);
    const unsigned spacing = militarySpacing();

    std::vector<MapPoint> result;
    RTTR_FOREACH_PT(MapPoint, gwb.getSize())
    {
        if(!aii.isOwnTerritory(pt) || !isBuildableWithoutObstacles(pt)
           || !aii.isOwnTerritory(gwb.getNeighbour(pt, Direction::SouthEast)))
            continue;
        const std::vector<MapPoint> nearby = collectPoints(pt, kFrontDepth);
        if(std::all_of(nearby.begin(), nearby.end(), [&](MapPoint n) { return aii.isOwnTerritory(n); })
           || std::any_of(military.begin(), military.end(),
                          [&](MapPoint other) { return gwb.calcDistance(pt, other) < spacing; })
           || !isMilitaryAllowedAt(pt))
            continue;
        const std::vector<MapPoint> area = collectPoints(pt, kClaimRadius);
        const auto landGain = std::count_if(area.begin(), area.end(), [&](MapPoint n) {
            return gwb.getNode(n).owner == 0 && isBuildableWithoutObstacles(n);
        });
        if(landGain >= AIParams::get().minExpansionLandGain)
            result.push_back(pt);
    }
    return result;
}

bool AdvancedAIPlayer::isHemmedIn() const
{
    constexpr int kFewMilitary = 4;
    return !hasRoomForMilitary_ && totalMilitary() < kFewMilitary;
}

constexpr unsigned kWoodcutterRadius = 6;

std::vector<char> AdvancedAIPlayer::treesInReach() const
{
    std::vector<MapPoint> huts = positionsOf(BuildingType::Woodcutter);
    updateRoadLand();
    RTTR_FOREACH_PT(MapPoint, gwb.getSize())
    {
        if(aii.isOwnTerritory(pt) && canUseBq(aii.getBuildingQuality(pt), BuildingQuality::Hut)
           && !isKnownUnreachable(pt) && !isCutOff(gwb.getNeighbour(pt, Direction::SouthEast)))
            huts.push_back(pt);
    }
    std::vector<char> result(static_cast<std::size_t>(gwb.getWidth()) * gwb.getHeight(), 0);
    for(const MapPoint hut : huts)
        for(const MapPoint pt : collectPoints(hut, kWoodcutterRadius))
            result[gwb.getIdx(pt)] = 1;
    return result;
}

std::vector<MapPoint> AdvancedAIPlayer::waysThroughForest() const
{
    const std::size_t numNodes = static_cast<std::size_t>(gwb.getWidth()) * gwb.getHeight();
    std::vector<MapPoint> previous(numNodes, MapPoint::invalid());
    std::vector<unsigned> numTrees(numNodes, UINT_MAX);
    std::deque<MapPoint> queue;
    updateRoadLand();
    RTTR_FOREACH_PT(MapPoint, gwb.getSize())
    {
        if(roadLand_[gwb.getIdx(pt)])
        {
            numTrees[gwb.getIdx(pt)] = 0;
            queue.push_back(pt);
        }
    }
    const PathConditionReachable condition(gwb);
    while(!queue.empty())
    {
        const MapPoint pt = queue.front();
        queue.pop_front();
        for(const Direction dir : helpers::enumRange<Direction>())
        {
            const MapPoint next = gwb.getNeighbour(pt, dir);
            if(!aii.isOwnTerritory(next) || gwb.getNode(next).boundary_stones[BorderStonePos::OnPoint]
               || !condition.isNodeOk(next) || !condition.isEdgeOk(pt, dir))
                continue;
            const bool isTree = gwb.getNO(next)->getType() == NodalObjectType::Tree;
            const unsigned newNumTrees = numTrees[gwb.getIdx(pt)] + (isTree ? 1 : 0);
            if(newNumTrees >= numTrees[gwb.getIdx(next)])
                continue;
            numTrees[gwb.getIdx(next)] = newNumTrees;
            previous[gwb.getIdx(next)] = pt;
            // Der Weg mit den wenigsten Bäumen kommt zuerst dran
            if(isTree)
                queue.push_back(next);
            else
                queue.push_front(next);
        }
    }
    return previous;
}

std::vector<MapPoint> AdvancedAIPlayer::shortestWaysWithFelling(const std::vector<char>& firstTrees) const
{
    constexpr unsigned kTreeCost = 3;
    struct Node
    {
        unsigned cost;
        unsigned idx;
        MapPoint pt;
        bool isBehindTree;
        bool operator>(const Node& other) const { return std::tie(cost, idx) > std::tie(other.cost, other.idx); }
    };
    const std::size_t numNodes = static_cast<std::size_t>(gwb.getWidth()) * gwb.getHeight();
    std::vector<MapPoint> previous(numNodes, MapPoint::invalid());
    std::vector<unsigned> costs(numNodes, UINT_MAX);
    std::priority_queue<Node, std::vector<Node>, std::greater<>> queue;
    for(const noRoadNode* node : connectedNodes({}))
    {
        const unsigned idx = gwb.getIdx(node->getPos());
        costs[idx] = 0;
        queue.push({0, idx, node->getPos(), false});
    }
    const PathConditionReachable condition(gwb);
    while(!queue.empty())
    {
        const Node cur = queue.top();
        queue.pop();
        if(cur.cost > costs[cur.idx])
            continue;
        for(const Direction dir : helpers::enumRange<Direction>())
        {
            const MapPoint next = gwb.getNeighbour(cur.pt, dir);
            const unsigned nextIdx = gwb.getIdx(next);
            const bool isTree = isWoodTree(next);
            const BlockingManner manner = gwb.getNO(next)->getBM();
            // Nur am Ziel steht schon eine Flagge, an Häusern, Granit und Straßen geht es nicht weiter
            const bool isFlag = manner == BlockingManner::Flag;
            if(!isFlag && (gwb.isOnRoad(next) || (manner != BlockingManner::None && !isTree)))
                continue;
            const unsigned cost = cur.cost + 1 + (isTree ? kTreeCost : 0);
            if(cost >= costs[nextIdx] || !aii.isOwnTerritory(next)
               || gwb.getNode(next).boundary_stones[BorderStonePos::OnPoint] || !condition.isNodeOk(next)
               || !condition.isEdgeOk(cur.pt, dir) || (isTree && !cur.isBehindTree && !firstTrees[nextIdx]))
                continue;
            costs[nextIdx] = cost;
            previous[nextIdx] = cur.pt;
            if(!isFlag)
                queue.push({cost, nextIdx, next, cur.isBehindTree || isTree});
        }
    }
    return previous;
}

void AdvancedAIPlayer::keepWayClear(const std::vector<MapPoint>& treesOnWay)
{
    constexpr unsigned kWorkRadius = 6;
    if(treesOnWay.empty())
        return;
    for(const MapPoint woodcutter : positionsOf(BuildingType::Woodcutter))
    {
        if(helpers::containsIf(treesOnWay,
                               [&](MapPoint tree) { return gwb.calcDistance(woodcutter, tree) <= kWorkRadius; }))
            wayClearers_.push_back(woodcutter);
    }
    if(wayClearers_.empty())
    {
        freeWoodcutterForWay();
        return;
    }
    for(const nobUsual* forester : aii.getBuildings(BuildingType::Forester))
    {
        if(isNearWayClearer(forester->getPos()))
        {
            aii.DestroyBuilding(forester->getPos());
            return;
        }
    }
}

void AdvancedAIPlayer::freeWoodcutterForWay()
{
    constexpr unsigned kInterval = 3000; // bis der Holzfäller zurück und die neue Hütte fertig ist
    constexpr std::size_t kMinWoodcutters = 5;
    const auto& woodcutters = aii.getBuildings(BuildingType::Woodcutter);
    // Nur wenn keine Axt mehr übrig ist
    if(currentGF_ < nextGiveUpGF_ || woodcutters.size() < kMinWoodcutters
       || total(BuildingType::Woodcutter) < staffableCount(BuildingType::Woodcutter))
        return;
    const nobUsual* worst =
      *std::min_element(woodcutters.begin(), woodcutters.end(), [](const nobUsual* lhs, const nobUsual* rhs) {
          return lhs->getProductivity() < rhs->getProductivity();
      });
    nextGiveUpGF_ = currentGF_ + kInterval;
    // Sonst nimmt sich die Axt der nächste Holzfäller, der irgendwo entsteht
    axesForFrontUntilGF_ = std::max(axesForFrontUntilGF_, currentGF_ + kInterval);
    aii.DestroyBuilding(worst->getPos());
}

bool AdvancedAIPlayer::isNearWayClearer(MapPoint pt) const
{
    constexpr unsigned kMinDistance = 8;
    return helpers::containsIf(wayClearers_,
                               [&](MapPoint clearer) { return gwb.calcDistance(pt, clearer) <= kMinDistance; });
}

void AdvancedAIPlayer::clearMilitarySites(bool foundMilitarySite)
{
    const int maxHuts = AIParams::get().siteClearers;
    constexpr unsigned kInterval = 500;
    if(maxHuts <= 0 || !openingPlaced_ || currentGF_ < nextSiteClearingGF_)
        return;
    blockingTrees_.clear();
    wayClearers_.clear();
    // Ohne Soldaten oder Material fehlt es nicht am Platz
    if(foundMilitarySite || spreadsSoldiersTooThin() || totalMilitary() >= soldiersAvailable() + kUnmannedReserve
       || !canAfford(BuildingType::Barracks))
        return;
    nextSiteClearingGF_ = currentGF_ + kInterval;

    const auto isTree = [&](MapPoint pt) { return gwb.getNO(pt)->getType() == NodalObjectType::Tree; };
    const auto isGranite = [&](MapPoint pt) { return gwb.getNO(pt)->getType() == NodalObjectType::Granite; };
    // Je Hindernis: so viele Plätze für Militärgebäude versperrt es
    const std::size_t numNodes = static_cast<std::size_t>(gwb.getWidth()) * gwb.getHeight();
    std::vector<int> blockedByTree(numNodes, 0), blockedByGranite(numNodes, 0);
    std::vector<MapPoint> trees, granite;
    const auto add = [&](std::vector<int>& numBlocked, std::vector<MapPoint>& obstacles, MapPoint pt) {
        if(numBlocked[gwb.getIdx(pt)]++ == 0)
            obstacles.push_back(pt);
    };
    std::vector<MapPoint> sites = possibleMilitarySites();
    // Wartet eine Armee, zählen nur Plätze, die näher am Gegner liegen
    if(hasIdleArmy() && !isHemmedIn())
    {
        const std::vector<unsigned> enemyDistances = walkDistancesToEnemy();
        unsigned closest = UINT_MAX;
        for(const nobMilitary* mb : aii.getMilitaryBuildings())
            if(!isCutOff(mb->getFlagPos()))
                closest = std::min(closest, enemyDistances[gwb.getIdx(mb->getFlagPos())]);
        helpers::eraseIf(sites, [&](const MapPoint pt) { return enemyDistances[gwb.getIdx(pt)] >= closest; });
    }
    // Vorher fehlen die Holzfäller an anderer Stelle
    constexpr int kSurplusBoards = 40;
    const bool clearsWay = isHemmedIn() || uncommittedMaterial().boards >= kSurplusBoards;
    std::vector<MapPoint> treesOnWay;
    std::vector<MapPoint> previousOnWay; // vom Wegenetz her, nur bei Bedarf berechnet
    for(const MapPoint pt : sites)
    {
        const MapPoint flag = gwb.getNeighbour(pt, Direction::SouthEast);
        if(canUseBq(aii.getBuildingQuality(pt), BuildingQuality::Hut))
        {
            // Der freie Platz liegt vielleicht nur am anderen Ufer
            if(!isKnownUnreachable(pt) && !(clearsWay && isCutOff(flag)) && !isHemmedIn())
                return; // Hier lässt sich noch bauen
            if(clearsWay && isCutOff(flag))
            {
                // Eine Schneise durch den Wald genügt
                if(previousOnWay.empty())
                    previousOnWay = waysThroughForest();
                for(MapPoint n = flag; n.isValid(); n = previousOnWay[gwb.getIdx(n)])
                {
                    if(isTree(n))
                    {
                        add(blockedByTree, trees, n);
                        treesOnWay.push_back(n);
                    }
                }
                continue;
            }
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
    keepWayClear(treesOnWay);

    if(isHemmedIn() && AIParams::get().clearWayFirst != 0 && !treesOnWay.empty())
    {
        clearOnlyWay(treesOnWay);
        return;
    }
    // Bleibt für die Hütten selbst kein Platz, steht alles still, bis der Wald ihnen einen freigibt
    const int fullGF = AIParams::get().fellAtFullLandGF;
    if(fullGF > 0 && !hasRoomForMilitary_ && !trees.empty()
       && currentGF_ >= lastMilitarySiteGF_ + static_cast<unsigned>(fullGF))
    {
        helpers::eraseIf(sites,
                         [&](const MapPoint pt) { return helpers::containsIf(collectPoints(pt, 1), isGranite); });
        // Erreicht keine Hütte den Rand des Waldes, muss erst Platz für eine her
        if(!clearWayToOneOf(sites))
            fellTrees(trees);
        return;
    }
    clearObstacles(BuildingType::Woodcutter, trees, blockedByTree, maxHuts);
    clearObstacles(BuildingType::Quarry, granite, blockedByGranite, maxHuts);
    giveUpBlockingBuilding(sites);
}

int AdvancedAIPlayer::freeIronInReach(const BuildingType bt, const MapPoint pt) const
{
    unsigned size = 0;
    if(bt == BuildingType::Fortress)
        size = 3;
    else if(bt == BuildingType::Watchtower)
        size = 2;
    else if(bt == BuildingType::Guardhouse)
        size = 1;
    // Am Rand des neuen Landes lässt sich kein Bergwerk bauen
    const unsigned radius = MILITARY_RADIUS[size] - 1;
    return static_cast<int>(helpers::countIf(collectPoints(pt, radius), [&](const MapPoint cur) {
        return gwb.getNode(cur).owner == 0 && aii.getResourceRating(cur, AIResource::Ironore) > 0;
    }));
}

bool AdvancedAIPlayer::blocksSiteAtIron(const MapPoint pt) const
{
    return siteAtIron_.isValid() && gwb.calcDistance(pt, siteAtIron_) <= kMinMilitarySpacing
           && freeIronInReach(BuildingType::Guardhouse, pt) < AIParams::get().ironSiteFields;
}

bool AdvancedAIPlayer::claimIronFrom(const std::vector<MapPoint>& points)
{
    std::vector<std::pair<int, std::pair<BuildingType, MapPoint>>> spots;
    for(const MapPoint pt : points)
    {
        if(isKnownUnreachable(pt) || isNearPendingSite(pt) || isCutOff(gwb.getNeighbour(pt, Direction::SouthEast)))
            continue;
        // Die kleinen sind schneller fertig
        constexpr int kSizeCost = 3;
        int extraCost = 0;
        for(const BuildingType bt :
            {BuildingType::Barracks, BuildingType::Guardhouse, BuildingType::Watchtower, BuildingType::Fortress})
        {
            const int numFields = freeIronInReach(bt, pt);
            if(numFields >= AIParams::get().ironSiteFields && aii.canBuildBuildingtype(bt)
               && canUseBq(aii.getBuildingQuality(pt), BUILDING_SIZE[bt]) && !isReservedForHarbor(bt, pt))
                spots.emplace_back(numFields - extraCost, std::make_pair(bt, pt));
            extraCost += kSizeCost;
        }
    }
    std::stable_sort(spots.begin(), spots.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    constexpr std::size_t kMaxTries = 10;
    for(std::size_t i = 0; i < std::min(spots.size(), kMaxTries); ++i)
    {
        if(placeAt(spots[i].second.first, spots[i].second.second))
            return true;
    }
    return false;
}

void AdvancedAIPlayer::clearSiteAtIron()
{
    const int minFields = AIParams::get().ironSiteFields;
    constexpr unsigned kInterval = 500;
    if(minFields <= 0 || !openingPlaced_ || currentGF_ < nextIronSiteGF_)
        return;
    nextIronSiteGF_ = currentGF_ + kInterval;
    siteAtIron_ = MapPoint::invalid();
    if(totalMilitary() >= soldiersAvailable() || !lacksOre(BuildingType::IronMine, AIResource::Ironore)
       || (AIParams::get().gatherBeforeExpanding > 1 && gathersForLanding()))
        return;
    const auto reachesIron = [&](const BuildingType bt, const MapPoint pt) {
        return BuildingProperties::isMilitary(bt) && freeIronInReach(bt, pt) >= minFields;
    };
    if(helpers::containsIf(
         aii.getBuildingSites(),
         [&](const noBuildingSite* site) { return reachesIron(site->getBuildingType(), site->getPos()); })
       || helpers::containsIf(aii.getMilitaryBuildings(),
                              [&](const nobMilitary* building) {
                                  return building->isNewBuilt()
                                         && reachesIron(building->getBuildingType(), building->getPos());
                              })
       || helpers::containsIf(pendingSites_, [&](const PendingSite& site) { return reachesIron(site.type, site.pos); }))
        return;

    std::vector<MapPoint> spots;
    RTTR_FOREACH_PT(MapPoint, gwb.getSize())
    {
        if(aii.isOwnTerritory(pt) && aii.isOwnTerritory(gwb.getNeighbour(pt, Direction::SouthEast))
           && isBuildableWithoutObstacles(pt) && isMilitaryAllowedAt(pt)
           && freeIronInReach(BuildingType::Fortress, pt) >= minFields)
            spots.push_back(pt);
    }
    if(claimIronFrom(spots))
        return;

    const std::size_t numNodes = static_cast<std::size_t>(gwb.getWidth()) * gwb.getHeight();
    std::vector<int> blockedByTree(numNodes, 0), blockedByGranite(numNodes, 0);
    std::vector<MapPoint> trees, granite;
    std::size_t fewestObstacles = 0;
    for(const MapPoint pt : spots)
    {
        if(freeIronInReach(BuildingType::Guardhouse, pt) < minFields)
            continue;
        std::vector<MapPoint> obstacles;
        for(const MapPoint n : {pt, gwb.getNeighbour(pt, Direction::SouthEast)})
            if(isWoodTree(n))
                obstacles.push_back(n);
        for(const MapPoint n : collectPoints(pt, 1))
            if(gwb.getNO(n)->getType() == NodalObjectType::Granite)
                obstacles.push_back(n);
        constexpr int kValue = 36; // Für eine Hütte genügt schon ein Hindernis
        for(const MapPoint n : obstacles)
        {
            const bool isGranite = gwb.getNO(n)->getType() == NodalObjectType::Granite;
            int& value = (isGranite ? blockedByGranite : blockedByTree)[gwb.getIdx(n)];
            if(value == 0)
                (isGranite ? granite : trees).push_back(n);
            value += kValue / static_cast<int>(obstacles.size());
        }
        if(!obstacles.empty() && (!siteAtIron_.isValid() || obstacles.size() < fewestObstacles))
        {
            siteAtIron_ = pt;
            fewestObstacles = obstacles.size();
        }
    }
    clearObstacles(BuildingType::Woodcutter, trees, blockedByTree, 1, true);
    clearObstacles(BuildingType::Quarry, granite, blockedByGranite, 1, true);
}

void AdvancedAIPlayer::clearWayToCoal()
{
    constexpr unsigned kInterval = 400; // Eine frei gewordene Axt nimmt sich sonst der nächste Holzfäller
    constexpr int kMinCoal = 20;        // Für weniger lohnt sich das Roden nicht
    if(AIParams::get().fellForCoal == 0 || currentGF_ < nextCoalWayGF_)
        return;
    nextCoalWayGF_ = currentGF_ + kInterval;
    treesBeforeCoal_.clear();
    if(total(BuildingType::CoalMine) >= total(BuildingType::Ironsmelter) || !hasEnemyOnlyBySea())
        return;
    const BuildingType coalMine = BuildingType::CoalMine;
    std::vector<MapPoint> sites;
    RTTR_FOREACH_PT(MapPoint, gwb.getSize())
    {
        if(!aii.isOwnTerritory(pt) || aii.getResourceRating(pt, AIResource::Coal) <= 0
           || !canUseBq(aii.getBuildingQuality(pt), BuildingQuality::Mine) || minableOre(coalMine, pt) < kMinCoal)
            continue;
        std::vector<Direction> route;
        if(planConnection(gwb.getNeighbour(pt, Direction::SouthEast), route, nullptr, nullptr, kConnectRadius,
                          &coalMine, needsSlowRoadToCoal()))
            return;
        sites.push_back(pt);
    }
    if(!sites.empty())
        clearWayToOneOf(sites, &treesBeforeCoal_);
}

/// Mindestens so viele versperrte Plätze muss eine Hütte erreichen, damit sie sich dort lohnt
constexpr int kMinValue = 3;

void AdvancedAIPlayer::clearOnlyWay(const std::vector<MapPoint>& treesOnWay)
{
    // Ein einziger Baum in einer Engstelle hält alles auf, andere Plätze helfen dann nicht
    if(fellTrees(treesOnWay))
        return;
    // Auch auf den Plätzen für die Hütte stehen womöglich Bäume, die eine andere Hütte erreicht
    std::vector<MapPoint> treesOnSpots;
    for(const MapPoint tree : treesOnWay)
    {
        for(const MapPoint spot : collectPoints(tree, kWoodcutterRadius))
        {
            const MapPoint flag = gwb.getNeighbour(spot, Direction::SouthEast);
            if(!aii.isOwnTerritory(spot) || !isBuildableWithoutObstacles(spot) || isCutOff(flag))
                continue;
            for(const MapPoint pt : {spot, flag})
                if(gwb.getNO(pt)->getType() == NodalObjectType::Tree)
                    treesOnSpots.push_back(pt);
        }
    }
    fellTrees(treesOnSpots);
}

bool AdvancedAIPlayer::fellTrees(const std::vector<MapPoint>& trees)
{
    if(trees.empty())
        return false;
    const auto reachesTree = [&](MapPoint pt) {
        return helpers::containsIf(trees,
                                   [&](MapPoint tree) { return gwb.calcDistance(pt, tree) <= kWoodcutterRadius; });
    };
    if(helpers::containsIf(positionsOf(BuildingType::Woodcutter), reachesTree))
        return true;
    std::vector<int> values(static_cast<std::size_t>(gwb.getWidth()) * gwb.getHeight(), 0);
    std::vector<MapPoint> obstacles;
    for(const MapPoint tree : trees)
    {
        int& value = values[gwb.getIdx(tree)];
        if(value == 0)
            obstacles.push_back(tree);
        value += kMinValue;
    }
    if(clearObstacles(BuildingType::Woodcutter, obstacles, values, 1) || currentGF_ < nextGiveUpGF_)
        return true;
    // Bleibt kein Platz, muss dort ein anderer Betrieb weichen
    for(const BuildingType bt : {BuildingType::Forester, BuildingType::Fishery, BuildingType::Hunter,
                                 BuildingType::Well, BuildingType::Quarry, BuildingType::Farm})
    {
        const auto& buildings = aii.getBuildings(bt);
        const auto it = std::find_if(buildings.begin(), buildings.end(),
                                     [&](const nobUsual* bld) { return reachesTree(bld->getPos()); });
        if(it == buildings.end())
            continue;
        constexpr unsigned kInterval = 6000; // Feuer und Bau der neuen Hütte brauchen Zeit
        nextGiveUpGF_ = currentGF_ + kInterval;
        vacatedSite_ = (*it)->getPos();
        aii.DestroyBuilding(*it);
        return true;
    }
    return false;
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
        // Das einzige seiner Art hält die Versorgung am Laufen, ein Sägewerk braucht zwei Holzfäller
        const int needed = AIParams::get().woodPlan != 0 && bt == BuildingType::Woodcutter ? 2 : 1;
        if(countBuildings(bt) <= needed && !isHemmedIn())
            continue;
        for(const nobUsual* bld : aii.getBuildings(bt))
            if(helpers::contains(sites, bld->getPos()) && (!best || cost(bt) < cost(best->getBuildingType())))
                best = bld;
    }
    if(!best)
        return;
    nextGiveUpGF_ = currentGF_ + kInterval;
    vacatedSite_ = best->getPos();
    aii.DestroyBuilding(best);
}

bool AdvancedAIPlayer::isVacatedForMilitary(MapPoint pt) const
{
    return vacatedSite_.isValid() && currentGF_ < nextGiveUpGF_ && gwb.calcDistance(pt, vacatedSite_) <= 2;
}

bool AdvancedAIPlayer::hasFreeHouseSpot() const
{
    RTTR_FOREACH_PT(MapPoint, gwb.getSize())
    {
        if(aii.isOwnTerritory(pt) && canUseBq(aii.getBuildingQuality(pt), BuildingQuality::House)
           && !isReservedForMilitary(pt) && !isNearPendingSite(pt))
            return true;
    }
    return false;
}

void AdvancedAIPlayer::reserveMilitarySpots()
{
    const AIParams& P = AIParams::get();
    if(P.reservedMilitarySpots <= 0 || militarySpotsGF_ == currentGF_)
        return;
    militarySpotsGF_ = currentGF_;
    militarySpots_.clear();
    const int numMilitaryBlds = totalMilitary();
    if(numMilitaryBlds >= P.reserveSpotsUntilMilitary || numMilitaryBlds >= soldiersAvailable())
        return;

    constexpr unsigned kClaimRadius = 8; // Baracke
    std::vector<std::pair<int, MapPoint>> spots;
    for(const MapPoint pt : possibleMilitarySites())
    {
        if(aii.getBuildingQuality(pt) < BuildingQuality::Hut || aii.getBuildingQuality(pt) == BuildingQuality::Mine
           || isKnownUnreachable(pt) || isCutOff(gwb.getNeighbour(pt, Direction::SouthEast)))
            continue;
        const std::vector<MapPoint> land = collectPoints(pt, kClaimRadius);
        const auto landGain =
          std::count_if(land.begin(), land.end(), [&](MapPoint n) { return gwb.getNode(n).owner == 0; });
        spots.emplace_back(static_cast<int>(landGain), pt);
    }
    std::stable_sort(spots.begin(), spots.end(),
                     [](const auto& lhs, const auto& rhs) { return lhs.first > rhs.first; });
    for(const auto& spot : spots)
    {
        if(static_cast<int>(militarySpots_.size()) >= P.reservedMilitarySpots)
            break;
        if(!helpers::containsIf(militarySpots_,
                                [&](MapPoint other) { return gwb.calcDistance(spot.second, other) < P.milSpacing; }))
            militarySpots_.push_back(spot.second);
    }
}

bool AdvancedAIPlayer::isReservedForMilitary(MapPoint pt) const
{
    constexpr unsigned kRadius = 2; // Auch die Nachbarn eines großen Hauses kosten den Platz
    if(siteAtIron_.isValid() && gwb.calcDistance(pt, siteAtIron_) <= kRadius)
        return true;
    return helpers::containsIf(militarySpots_, [&](MapPoint spot) { return gwb.calcDistance(pt, spot) <= kRadius; });
}

bool AdvancedAIPlayer::isFirstMintUrgent() const
{
    const AIParams& P = AIParams::get();
    return P.firstMintMinGold > 0 && total(BuildingType::Mint) == 0 && stock(GoodType::Gold) >= P.firstMintMinGold
           && stock(GoodType::Coal) >= P.firstMintMinGold && numMilitary() >= P.firstMintMinMilitary;
}

bool AdvancedAIPlayer::isFirstBreweryUrgent() const
{
    const int minSwords = AIParams::get().swordsForBrewerySpot;
    return minSwords > 0 && total(BuildingType::Brewery) == 0
           && stock(GoodType::Sword) - stock(GoodType::Beer) >= minSwords;
}

void AdvancedAIPlayer::buildFirstBrewery()
{
    constexpr auto brewery = BuildingType::Brewery;
    // Zu früh nimmt sie den ersten Bergwerken und Schmelzen die Bretter weg
    if(countBuildings(BuildingType::Ironsmelter) < AIParams::get().breweryMinSmelters && !isFirstBreweryUrgent())
        return;
    if(AIParams::get().swordsForBrewerySpot == 0 || total(brewery) > 0 || desiredCount(brewery) <= 0
       || !canAfford(brewery) || buildBuilding(brewery) || !isFirstBreweryUrgent() || currentGF_ < nextGiveUpGF_)
        return;
    // Ohne Bier nützt keine Schmiede etwas, von den anderen genügt vorerst einer
    giveUpSurplusOf({BuildingType::Armory, BuildingType::Metalworks, BuildingType::Mill, BuildingType::Bakery,
                     BuildingType::Sawmill});
}

void AdvancedAIPlayer::buildFirstMint()
{
    constexpr auto mint = BuildingType::Mint;
    constexpr int kUnusedGold = 5;
    if(total(mint) > 0 || desiredCount(mint) <= 0 || std::min(stock(GoodType::Gold), usableCoal()) < kUnusedGold
       || !canAfford(mint) || buildBuilding(mint) || currentGF_ < nextGiveUpGF_)
        return;
    giveUpSurplusOf({BuildingType::Sawmill, BuildingType::Mill, BuildingType::Bakery});
}

void AdvancedAIPlayer::buildFirstArmory()
{
    constexpr auto armory = BuildingType::Armory;
    constexpr int kUnusedIron = 5;
    if(total(armory) > 0 || desiredCount(armory) <= 0 || stock(GoodType::Iron) < kUnusedIron || !canAfford(armory)
       || buildBuilding(armory) || currentGF_ < nextGiveUpGF_)
        return;
    giveUpSurplusOf({BuildingType::Ironsmelter, BuildingType::Sawmill, BuildingType::Mill, BuildingType::Bakery});
}

void AdvancedAIPlayer::giveUpSurplusOf(const std::vector<BuildingType>& types)
{
    for(const BuildingType bt : types)
    {
        const auto& buildings = aii.getBuildings(bt);
        if(buildings.size() < 2)
            continue;
        const nobUsual* worst =
          *std::min_element(buildings.begin(), buildings.end(), [](const nobUsual* lhs, const nobUsual* rhs) {
              return lhs->getProductivity() < rhs->getProductivity();
          });
        constexpr unsigned kWaitGF = 6000; // bis der Platz frei ist
        aii.DestroyBuilding(worst->getPos());
        nextGiveUpGF_ = currentGF_ + kWaitGF;
        return;
    }
}

std::optional<MapPoint> AdvancedAIPlayer::clearObstacles(BuildingType bt, std::vector<MapPoint> obstacles,
                                                         const std::vector<int>& numBlockedSites, int maxHuts,
                                                         const bool isUrgent)
{
    if(obstacles.empty() || !aii.canBuildBuildingtype(bt) || (!isUrgent && !canAfford(bt)))
        return std::nullopt;
    const bool hasWorker = total(bt) < staffableCount(bt);
    // Fehlt nur der Platz und nicht das Material, bringt eine Hütte dort mehr als irgendwo sonst
    const int minBoards = isHemmedIn() ? AIParams::get().movingHutBoardsHemmedIn : AIParams::get().movingHutBoards;
    if(!hasWorker
       && (minBoards <= 0 || uncommittedMaterial().boards < minBoards || currentGF_ < nextGiveUpGF_
           || countBuildings(bt) < 2))
        return std::nullopt;
    constexpr unsigned kWorkRadius = 6;
    // Ohne neues Land geht gar nichts weiter, dann darf es auch der Platz neben einer anderen Hütte sein
    const unsigned minSpacing = isHemmedIn() ? 2 : 4;
    constexpr int kMaxTries = 8;
    const auto type = bt == BuildingType::Quarry ? NodalObjectType::Granite : NodalObjectType::Tree;

    // Je Entfernung vom Platz: So viel steht näher und kommt zuerst dran, s. nofFarmhand
    using NumNearer = std::array<int, kWorkRadius + 1>;
    const auto countNearer = [&](MapPoint pos) {
        NumNearer result{};
        for(const MapPoint pt : collectPoints(pos, kWorkRadius - 1))
            if(gwb.getNO(pt)->getType() == type)
                ++result[gwb.calcDistance(pos, pt) + 1];
        std::partial_sum(result.begin(), result.end(), result.begin());
        return result;
    };

    // Was vorhandene Hütten schon wegräumen
    constexpr int kMaxNearer = 8;
    const std::vector<MapPoint> huts = positionsOf(bt);
    std::unordered_map<unsigned, NumNearer> nearerThan;
    for(const MapPoint hut : huts)
        nearerThan.emplace(gwb.getIdx(hut), countNearer(hut));
    const auto covers = [&](MapPoint hut, MapPoint obstacle) {
        const unsigned distance = gwb.calcDistance(hut, obstacle);
        return distance <= kWorkRadius && nearerThan.at(gwb.getIdx(hut))[distance] <= kMaxNearer;
    };
    std::vector<MapPoint> clearingHuts;
    std::copy_if(huts.begin(), huts.end(), std::back_inserter(clearingHuts), [&](MapPoint hut) {
        return std::any_of(obstacles.begin(), obstacles.end(), [&](MapPoint pt) { return covers(hut, pt); });
    });
    if(static_cast<int>(clearingHuts.size()) >= maxHuts)
        return std::nullopt;
    helpers::eraseIf(obstacles, [&](MapPoint pt) {
        return std::any_of(huts.begin(), huts.end(), [&](MapPoint hut) { return covers(hut, pt); });
    });

    std::vector<char> seen(numBlockedSites.size(), 0);
    std::vector<std::pair<int, MapPoint>> spots;
    for(const MapPoint obstacle : obstacles)
    {
        for(const MapPoint pt : collectPoints(obstacle, kWorkRadius))
        {
            char& alreadySeen = seen[gwb.getIdx(pt)];
            if(alreadySeen)
                continue;
            alreadySeen = 1;
            if(!aii.isOwnTerritory(pt) || !canUseBq(aii.getBuildingQuality(pt), BuildingQuality::Hut)
               || isKnownUnreachable(pt) || isNearPendingSite(pt) || isReservedForHarbor(bt, pt)
               || (bt == BuildingType::Quarry && isVacatedForMilitary(pt))
               || isCutOff(gwb.getNeighbour(pt, Direction::SouthEast)) || !placementAllowed(bt, pt)
               || std::any_of(huts.begin(), huts.end(),
                              [&](MapPoint hut) { return gwb.calcDistance(pt, hut) < minSpacing; }))
                continue;
            const std::vector<MapPoint> area = collectPoints(pt, kWorkRadius);
            const int value = std::accumulate(
              area.begin(), area.end(), 0, [&](int sum, MapPoint n) { return sum + numBlockedSites[gwb.getIdx(n)]; });
            if(value < kMinValue)
                continue;
            // Was weiter weg steht, kommt erst nach allem anderen dran
            const NumNearer numNearer = countNearer(pt);
            int score = 0;
            for(const MapPoint n : area)
                score += numBlockedSites[gwb.getIdx(n)] * 100 / (numNearer[gwb.calcDistance(pt, n)] + 5);
            spots.emplace_back(score, pt);
        }
    }
    if(spots.empty() && type == NodalObjectType::Tree && !obstacles.empty() && clearingHuts.empty())
    {
        giveUpForesterForHut(numBlockedSites);
        return std::nullopt;
    }
    if(!hasWorker)
    {
        if(!spots.empty())
            giveUpHutExcept(bt, clearingHuts);
        return std::nullopt;
    }
    std::stable_sort(spots.begin(), spots.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    int tries = 0;
    for(const auto& spot : spots)
    {
        if(placeAt(bt, spot.second))
            return spot.second;
        unreachableSites_[gwb.getIdx(spot.second)] = currentGF_;
        if(++tries >= kMaxTries)
            break;
    }
    return std::nullopt;
}

void AdvancedAIPlayer::giveUpForesterForHut(const std::vector<int>& numBlockedSites)
{
    const auto& foresters = aii.getBuildings(BuildingType::Forester);
    if(AIParams::get().giveUpForesterHemmedIn == 0 || !isHemmedIn() || foresters.size() < 2
       || currentGF_ < nextGiveUpGF_)
        return;
    constexpr unsigned kWorkRadius = 6;
    constexpr unsigned kInterval = 6000; // Feuer und Bau der neuen Hütte brauchen Zeit
    int bestValue = kMinValue - 1;
    const nobUsual* best = nullptr;
    for(const nobUsual* forester : foresters)
    {
        const std::vector<MapPoint> area = collectPoints(forester->getPos(), kWorkRadius);
        const int value = std::accumulate(area.begin(), area.end(), 0,
                                          [&](int sum, MapPoint n) { return sum + numBlockedSites[gwb.getIdx(n)]; });
        if(value > bestValue)
        {
            bestValue = value;
            best = forester;
        }
    }
    if(!best)
        return;
    nextGiveUpGF_ = currentGF_ + kInterval;
    vacatedSite_ = best->getPos();
    aii.DestroyBuilding(best);
}

void AdvancedAIPlayer::giveUpHutExcept(BuildingType bt, const std::vector<MapPoint>& neededHuts)
{
    constexpr unsigned kInterval = 6000; // bis der Arbeiter die neue Hütte erreicht hat
    const nobUsual* worst = nullptr;
    for(const nobUsual* hut : aii.getBuildings(bt))
    {
        if(!helpers::contains(neededHuts, hut->getPos())
           && (!worst || hut->getProductivity() < worst->getProductivity()))
            worst = hut;
    }
    if(!worst)
        return;
    nextGiveUpGF_ = currentGF_ + kInterval;
    aii.DestroyBuilding(worst);
}

bool AdvancedAIPlayer::isNearBlockingTree(MapPoint pt) const
{
    constexpr unsigned kForesterRadius = 7;
    const auto isNear = [&](const MapPoint tree) { return gwb.calcDistance(pt, tree) <= kForesterRadius; };
    return helpers::containsIf(blockingTrees_, isNear) || helpers::containsIf(treesBeforeCoal_, isNear);
}

bool AdvancedAIPlayer::canPlantTree(MapPoint pt) const
{
    return nofForester::getNewTreePointQuality(gwb, pt, playerId) != nofFarmhand::PointQuality::NotPossible;
}

bool AdvancedAIPlayer::isWoodTree(MapPoint pt) const
{
    const auto* tree = gwb.getSpecObj<noTree>(pt);
    return tree && tree->producesWood();
}

std::vector<MapPoint> AdvancedAIPlayer::pointsInReach(const MapPoint pos, const unsigned radius) const
{
    constexpr unsigned kMaxDetour = 2; // so weit darf der Weg aus dem Umkreis herausführen
    constexpr unsigned kMaxWay = 20;   // wie nofFarmhand
    const unsigned maxDistance = radius + kMaxDetour;
    const PathConditionHuman condition(gwb);
    // Kleines Feld um die Hütte statt der ganzen Karte, das läuft für jeden möglichen Bauplatz
    const std::vector<MapPoint> area = collectPoints(pos, maxDistance);
    std::unordered_map<unsigned, unsigned> way;
    way.reserve(area.size());
    for(const MapPoint pt : area)
        way.emplace(gwb.getIdx(pt), UINT_MAX);

    std::vector<MapPoint> result;
    std::vector<MapPoint> queue = {gwb.getNeighbour(pos, Direction::SouthEast)};
    way[gwb.getIdx(queue.front())] = 1;
    for(std::size_t i = 0; i < queue.size(); ++i)
    {
        const MapPoint pt = queue[i];
        const unsigned nextWay = way[gwb.getIdx(pt)] + 1;
        if(gwb.calcDistance(pt, pos) <= radius)
            result.push_back(pt);
        // Häuser und Granit versperren den Weg
        if(nextWay > kMaxWay || (i > 0 && !condition.isNodeOk(pt)))
            continue;
        for(const Direction dir : helpers::enumRange<Direction>())
        {
            const MapPoint next = gwb.getNeighbour(pt, dir);
            const auto it = way.find(gwb.getIdx(next));
            if(it == way.end() || it->second != UINT_MAX || !condition.isEdgeOk(pt, dir))
                continue;
            it->second = nextWay;
            queue.push_back(next);
        }
    }
    return result;
}

AdvancedAIPlayer::WoodArea AdvancedAIPlayer::woodAreaOfForester(MapPoint pos) const
{
    const MapPoint flag = gwb.getNeighbour(pos, Direction::SouthEast);
    WoodArea result;
    for(const MapPoint pt : pointsInReach(pos, nofFarmhand::getWorkRadius(ggs, Job::Forester)))
    {
        if(isWoodTree(pt))
            ++result.trees;
        else if(gwb.calcDistance(pt, pos) > 1 && pt != flag && canPlantTree(pt))
            ++result.plantSpots;
    }
    return result;
}

int AdvancedAIPlayer::woodcutterValue(MapPoint pos) const
{
    const unsigned radius = nofFarmhand::getWorkRadius(ggs, Job::Woodcutter);
    std::vector<MapPoint> others = positionsOf(BuildingType::Woodcutter);
    helpers::eraseIf(others, [&](MapPoint other) { return gwb.calcDistance(pos, other) > 2 * radius; });
    std::vector<MapPoint> foresters = positionsOf(BuildingType::Forester);
    helpers::eraseIf(foresters, [&](MapPoint forester) { return gwb.calcDistance(pos, forester) > radius; });
    double value = 0;
    for(const MapPoint pt : pointsInReach(pos, radius))
    {
        // Wo ein Förster arbeitet, steht bald auch auf den freien Plätzen etwas
        if(!isWoodTree(pt) && (foresters.empty() || !canPlantTree(pt)))
            continue;
        const auto sharing = std::count_if(others.begin(), others.end(),
                                           [&](MapPoint other) { return gwb.calcDistance(pt, other) <= radius; });
        value += 1. / static_cast<double>(1 + sharing);
    }
    return static_cast<int>(value);
}

int AdvancedAIPlayer::foresterValue(MapPoint pos) const
{
    const unsigned radius = nofFarmhand::getWorkRadius(ggs, Job::Forester);
    std::vector<MapPoint> others = positionsOf(BuildingType::Forester);
    helpers::eraseIf(others, [&](MapPoint other) { return gwb.calcDistance(pos, other) > 2 * radius; });
    const std::vector<MapPoint> woodcutters = positionsOf(BuildingType::Woodcutter);
    double value = 0;
    for(const MapPoint pt : pointsInReach(pos, radius))
    {
        if(gwb.calcDistance(pt, pos) <= 1 || !canPlantTree(pt))
            continue;
        const auto sharing = std::count_if(others.begin(), others.end(),
                                           [&](MapPoint other) { return gwb.calcDistance(pt, other) <= radius; });
        value += 1. / static_cast<double>(1 + sharing);
    }
    // Was er pflanzt, soll auch jemand fällen
    const bool hasWoodcutter = std::any_of(woodcutters.begin(), woodcutters.end(),
                                           [&](MapPoint other) { return gwb.calcDistance(pos, other) <= radius; });
    constexpr int kWoodcutterBonus = 5;
    return static_cast<int>(value) + (hasWoodcutter ? kWoodcutterBonus : 0);
}

double AdvancedAIPlayer::woodcuttersAtForester(const MapPoint pos) const
{
    const unsigned radius = nofFarmhand::getWorkRadius(ggs, Job::Forester);
    const std::vector<MapPoint> foresters = positionsOf(BuildingType::Forester);
    double result = 0;
    for(const MapPoint woodcutter : positionsOf(BuildingType::Woodcutter))
    {
        if(gwb.calcDistance(pos, woodcutter) > radius)
            continue;
        const auto numOthers = helpers::countIf(
          foresters, [&](MapPoint other) { return other != pos && gwb.calcDistance(other, woodcutter) <= radius; });
        result += 1. / static_cast<double>(1 + numOthers);
    }
    return result;
}

bool AdvancedAIPlayer::hasEnoughWoodcutters(const MapPoint foresterPos) const
{
    const int minWoodcutters = AIParams::get().foresterMinWoodcutters;
    if(minWoodcutters <= 0)
        return true;
    // Fehlt Holz, zählt jeder Baum. Mit nur einem Holzfäller genügt dieser
    const int needed = isWoodShort() || isWoodScarce() ? 1 : minWoodcutters;
    const unsigned radius = nofFarmhand::getWorkRadius(ggs, Job::Forester);
    const auto numNear = helpers::countIf(positionsOf(BuildingType::Woodcutter), [&](MapPoint woodcutter) {
        return gwb.calcDistance(foresterPos, woodcutter) <= radius;
    });
    if(static_cast<int>(numNear) < std::min(needed, total(BuildingType::Woodcutter)))
        return false;
    constexpr double kRounding = 0.01; // Summe von Brüchen
    return std::min(needed, total(BuildingType::Woodcutter)) < minWoodcutters
           || woodcuttersAtForester(foresterPos) + kRounding >= AIParams::get().foresterWoodcutterShare / 100.;
}

bool AdvancedAIPlayer::isNearLonelyForester(const MapPoint woodcutterPos) const
{
    const unsigned radius = nofFarmhand::getWorkRadius(ggs, Job::Forester);
    return helpers::containsIf(positionsOf(BuildingType::Forester), [&](MapPoint forester) {
        return gwb.calcDistance(forester, woodcutterPos) <= radius
               && woodcuttersAtForester(forester) < AIParams::get().foresterMinWoodcutters;
    });
}

void AdvancedAIPlayer::giveUpLonelyForester()
{
    constexpr unsigned kLonelyGF = 6000; // so lange kann noch ein Holzfäller dazukommen
    constexpr double kFewWoodcutters = 0.9;
    std::map<unsigned, unsigned> lonely;
    const nobUsual* useless = nullptr;
    if(AIParams::get().giveUpLonelyForesters != 0 && openingPlaced_ && !isWoodShort() && !isWoodScarce()
       && countBuildings(BuildingType::Forester) > 1)
    {
        for(const nobUsual* forester : aii.getBuildings(BuildingType::Forester))
        {
            if(woodcuttersAtForester(forester->getPos()) >= kFewWoodcutters)
                continue;
            const unsigned idx = gwb.getIdx(forester->getPos());
            const auto it = lonelyForesters_.find(idx);
            const unsigned since = it == lonelyForesters_.end() ? currentGF_ : it->second;
            lonely[idx] = since;
            if(currentGF_ - since >= kLonelyGF)
                useless = forester;
        }
    }
    lonelyForesters_ = std::move(lonely);
    if(useless)
        aii.DestroyBuilding(useless->getPos());
}

int AdvancedAIPlayer::reachableWood() const
{
    if(reachableWoodGF_ == currentGF_)
        return reachableWood_;
    const unsigned radius = nofFarmhand::getWorkRadius(ggs, Job::Woodcutter);
    constexpr int kWoodPerForester = 10;
    std::vector<char> seen(static_cast<std::size_t>(gwb.getWidth()) * gwb.getHeight(), 0);
    int wood = 0;
    const std::vector<MapPoint> woodcutters = positionsOf(BuildingType::Woodcutter);
    for(const MapPoint woodcutter : woodcutters)
    {
        for(const MapPoint pt : pointsInReach(woodcutter, radius))
        {
            char& alreadySeen = seen[gwb.getIdx(pt)];
            if(alreadySeen || !isWoodTree(pt))
                continue;
            alreadySeen = 1;
            ++wood;
        }
    }
    for(const nobUsual* forester : aii.getBuildings(BuildingType::Forester))
    {
        constexpr unsigned kProductive = 30;
        if(forester->getProductivity() >= kProductive
           && std::any_of(woodcutters.begin(), woodcutters.end(),
                          [&](MapPoint pt) { return gwb.calcDistance(pt, forester->getPos()) <= radius; }))
            wood += kWoodPerForester;
    }
    reachableWood_ = wood;
    reachableWoodGF_ = currentGF_;
    return wood;
}

int AdvancedAIPlayer::boardOutlook() const
{
    return uncommittedMaterial().boards + stock(GoodType::Wood) + reachableWood();
}

bool AdvancedAIPlayer::canMakeBoards() const
{
    return staffableCount(BuildingType::Woodcutter) > 0 && staffableCount(BuildingType::Sawmill) > 0;
}

bool AdvancedAIPlayer::isWoodShort() const
{
    return AIParams::get().woodPlan != 0 && canMakeBoards() && boardOutlook() < AIParams::get().woodReserve;
}

bool AdvancedAIPlayer::isWoodScarce() const
{
    return total(BuildingType::Woodcutter) > 0 && boardOutlook() < AIParams::get().woodScarce;
}

bool AdvancedAIPlayer::hasLostSawmills() const
{
    // Fand das erste bei der Eröffnung keinen Platz, sind die Bretter inzwischen oft für anderes verplant
    return AIParams::get().replaceLastSawmill != 0 && staffableCount(BuildingType::Sawmill) > 0
           && ((openingPlaced_ && countBuildings(BuildingType::Sawmill) < sawmillsToKeep_)
               || lacksSpotForFirstSawmill());
}

bool AdvancedAIPlayer::needsNewSawmill() const
{
    return (hasLostSawmills() && total(BuildingType::Sawmill) < std::max(1, sawmillsToKeep_)) || hasUnsawnWood();
}

bool AdvancedAIPlayer::hasUnsawnWood() const
{
    constexpr BuildingType bt = BuildingType::Sawmill;
    const int glut = AIParams::get().woodGlut;
    const int numSawmills = countBuildings(bt);
    // Ohne Platz für das Sägewerk hielte die Rücklage nur andere Gebäude auf
    constexpr unsigned kRecentGF = 1500;
    const bool lacksSpot = missingSawmillSpotGF_ && currentGF_ - *missingSawmillSpotGF_ < kRecentGF;
    return !lacksSpot && glut > 0 && numSawmills > 0 && total(bt) == numSawmills
           && stock(GoodType::Wood) >= glut * numSawmills
           && numSawmills < std::min(desiredCount(bt), staffableCount(bt));
}

bool AdvancedAIPlayer::needsFirstForester() const
{
    return canMakeBoards() && total(BuildingType::Forester) == 0 && total(BuildingType::Woodcutter) > 0
           && boardOutlook() < AIParams::get().foresterMinWood && desiredCount(BuildingType::Forester) > 0;
}

int AdvancedAIPlayer::countSuppliedSawmills() const
{
    const int sawmills = countBuildings(BuildingType::Sawmill);
    const int woodPerSawmill = AIParams::get().woodPerSuppliedSawmill;
    if(woodPerSawmill <= 0)
        return sawmills;
    const auto& woodcutters = aii.getBuildings(BuildingType::Woodcutter);
    const auto numWorking = static_cast<int>(
      std::count_if(woodcutters.begin(), woodcutters.end(), [](const nobUsual* bld) { return bld->hasWorker(); }));
    return std::min(sawmills, (numWorking + 1) / 2 + stock(GoodType::Wood) / woodPerSawmill);
}

void AdvancedAIPlayer::endEmergencyProgram()
{
    // Im Notfallprogramm liefern die Lager Bretter und Steine nur noch an Holzfäller und Sägewerke. Es endet erst, wenn
    // beide stehen, auch wenn sie dort kaum etwas zu tun haben
    constexpr unsigned kEmergencyWares = 10;
    const auto isLow = [&](const GoodType good) {
        const auto& warehouses = aii.getStorehouses();
        return std::accumulate(
                 warehouses.begin(), warehouses.end(), 0u,
                 [&](const unsigned sum, const nobBaseWarehouse* wh) { return sum + wh->getNumRealWares(good); })
               <= kEmergencyWares;
    };
    const MapPoint home = startPositions_[playerId];
    if(!aii.isOwnTerritory(home) || (!isLow(GoodType::Boards) && !isLow(GoodType::Stones)))
        return;
    constexpr unsigned kSearchRadius = 15;
    for(const BuildingType bt : {BuildingType::Woodcutter, BuildingType::Sawmill})
    {
        if(total(bt) > 0 || staffableCount(bt) <= 0)
            continue;
        for(const MapPoint pt : collectPoints(home, kSearchRadius))
        {
            if(aii.isOwnTerritory(pt) && canUseBq(aii.getBuildingQuality(pt), BUILDING_SIZE[bt]) && placeAt(bt, pt))
                break;
        }
    }
}

void AdvancedAIPlayer::saveMaterialForSawmill()
{
    auto [boards, stones] = uncommittedMaterial();
    if(needsNewSawmill())
    {
        boards -= BUILDING_COSTS[BuildingType::Sawmill].boards;
        stones -= BUILDING_COSTS[BuildingType::Sawmill].stones;
        // Im Notfallprogramm warten andere Baustellen vergeblich auf Bretter und belegen nur den Platz
        constexpr int kEmergencyBoards = 10;
        if(total(BuildingType::Sawmill) == 0 && stock(GoodType::Boards) <= kEmergencyBoards)
        {
            const auto& sites = aii.getBuildingSites();
            const auto it = std::find_if(sites.begin(), sites.end(), [](const noBuildingSite* site) {
                const BuildingType bt = site->getBuildingType();
                return bt != BuildingType::HarborBuilding && bt != BuildingType::Shipyard
                       && canUseBq(BUILDING_SIZE[bt], BuildingQuality::House)
                       && site->getBoards() + site->getUsedBoards() + site->getStones() == 0;
            });
            if(it != sites.end())
            {
                aii.DestroyBuilding((*it)->getPos());
                return;
            }
        }
    }
    for(const noBuildingSite* site : aii.getBuildingSites())
    {
        if(boards >= 0 && stones >= 0)
            return;
        const BuildingType bt = site->getBuildingType();
        // Was schon auf der Baustelle liegt, ginge verloren
        if(bt == BuildingType::Sawmill || site->getBoards() + site->getUsedBoards() + site->getStones() > 0)
            continue;
        const BuildingCost& cost = BUILDING_COSTS[bt];
        if((boards < 0 && cost.boards > 0) || (stones < 0 && cost.stones > 0))
        {
            aii.DestroyBuilding(site->getPos());
            boards += cost.boards;
            stones += cost.stones;
        }
    }
}

void AdvancedAIPlayer::chooseFrontWarehouse()
{
    const unsigned wantedStock = static_cast<unsigned>(std::max(0, AIParams::get().frontStock));
    // Was unterwegs ist, zählt noch nicht zum Bestand. Erst wenn es angekommen ist, darf mehr kommen
    constexpr unsigned kIntervalGF = 12000;
    if(wantedStock == 0 || currentGF_ < nextFrontStockGF_)
        return;
    frontWarehouse_ = MapPoint::invalid();
    constexpr unsigned kRetryGF = 1000;
    nextFrontStockGF_ = currentGF_ + kRetryGF;
    if(hasEnemyOnlyBySea() || !isSuperior())
        return;
    const auto& warehouses = aii.getStorehouses();
    const auto numBoards = [](const nobBaseWarehouse* wh) { return wh->getNumRealWares(GoodType::Boards); };
    const auto largest = std::max_element(warehouses.begin(), warehouses.end(), [&](const auto* lhs, const auto* rhs) {
        return numBoards(lhs) < numBoards(rhs);
    });
    if(largest == warehouses.end() || numBoards(*largest) < 4 * wantedStock)
        return;
    const std::vector<unsigned> enemyDistances = walkDistancesToEnemy();
    // Nur wenn der Weg vom großen Lager wirklich lang ist
    constexpr unsigned kMinAdvantage = 40;
    unsigned closest = enemyDistances[gwb.getIdx((*largest)->getFlagPos())];
    if(closest == UINT_MAX || closest <= kMinAdvantage)
        return;
    closest -= kMinAdvantage;
    const nobBaseWarehouse* best = nullptr;
    for(const nobBaseWarehouse* wh : warehouses)
    {
        const unsigned distance = enemyDistances[gwb.getIdx(wh->getFlagPos())];
        if(distance < closest && isFlagConnected(wh->getFlagPos()))
        {
            closest = distance;
            best = wh;
        }
    }
    if(!best || numBoards(best) >= wantedStock)
        return;
    frontWarehouse_ = best->getPos();
    // Jedes Lager bestellt alle 80 GF nur eine Ware, egal wie viele Sorten es sammelt
    constexpr unsigned kOrderGF = 80;
    frontStockUntilGF_ = currentGF_ + 2 * wantedStock * kOrderGF;
    nextFrontStockGF_ = currentGF_ + kIntervalGF;
}

void AdvancedAIPlayer::spreadBuildingMaterial()
{
    const unsigned reserve = static_cast<unsigned>(std::max(0, AIParams::get().reserveStock));
    if(reserve == 0)
        return;
    chooseFrontWarehouse();
    // Häfen brauchen das Material selbst, für Schiffe und Expeditionen
    const bool isAllowed = !hasEnemyOnlyBySea() && total(BuildingType::HarborBuilding) == 0;
    for(const GoodType good : {GoodType::Boards, GoodType::Stones})
    {
        const nobBaseWarehouse* largest = nullptr;
        const nobBaseWarehouse* second = nullptr;
        for(const nobBaseWarehouse* wh : aii.getStorehouses())
        {
            if(!largest || wh->getNumRealWares(good) > largest->getNumRealWares(good))
                std::swap(largest, wh);
            if(wh && isFlagConnected(wh->getFlagPos())
               && (!second || wh->getNumRealWares(good) > second->getNumRealWares(good)))
                second = wh;
        }
        // Erst, wenn der Bau dadurch nicht ins Stocken gerät
        const bool isNeeded = isAllowed && second && second->getNumRealWares(good) < reserve
                              && largest->getNumRealWares(good) >= 4 * reserve;
        for(const nobBaseWarehouse* wh : aii.getStorehouses())
        {
            const bool isAtFront = frontWarehouse_.isValid() && wh->getPos() == frontWarehouse_;
            if(wh->getBuildingType() == BuildingType::HarborBuilding && !isAtFront)
                continue;
            const bool fillsFront =
              isAtFront && currentGF_ < frontStockUntilGF_
              && largest->getNumRealWares(good) >= static_cast<unsigned>(AIParams::get().frontStock);
            const InventorySetting desired = fillsFront || (isNeeded && wh == second) ?
                                               InventorySetting(EInventorySetting::Collect) :
                                               InventorySetting();
            if(wh->getInventorySetting(good) != desired)
                aii.SetInventorySetting(wh->getPos(), good, desired);
        }
    }
}

void AdvancedAIPlayer::manageWoodSupply()
{
    endEmergencyProgram();
    spreadBuildingMaterial();
    if(AIParams::get().woodPlan == 0)
        return;
    // Von wenigen Sägewerken fällt auch ohne Not mal eines weg. Dann nur um das letzte kümmern
    constexpr int kManySawmills = 4;
    const int sawmills = countBuildings(BuildingType::Sawmill);
    sawmillsToKeep_ = std::max(sawmillsToKeep_, sawmills >= kManySawmills ? 2 : std::min(1, sawmills));
    // Auf kleinen Inseln war für das erste Sägewerk vielleicht kein Platz. Ohne eines bekommen andere Baustellen aber
    // keine Bretter mehr, sobald nur noch wenige da sind
    if(needsShipsToExpand() && hasHarborOrSite())
        sawmillsToKeep_ = std::max(sawmillsToKeep_, 1);
    if(hasLostSawmills())
        saveMaterialForSawmill();
    constexpr unsigned kIdleGF = 3000;
    constexpr unsigned kOpeningGF = 6000; // so lange kommen die Bretter für den Eröffnungsplan noch zusammen
    std::map<unsigned, unsigned> idle;
    const nobUsual* useless = nullptr;
    for(const nobUsual* forester : aii.getBuildings(BuildingType::Forester))
    {
        if(forester->getProductivity() > 0 || !forester->hasWorker()
           || woodAreaOfForester(forester->getPos()).capacity() >= AIParams::get().foresterMinCapacity)
            continue;
        const unsigned idx = gwb.getIdx(forester->getPos());
        const auto it = idleForesters_.find(idx);
        const unsigned since = it == idleForesters_.end() ? currentGF_ : it->second;
        idle[idx] = since;
        if(currentGF_ - since >= kIdleGF)
            useless = forester;
    }
    idleForesters_ = std::move(idle);
    if(useless)
        aii.DestroyBuilding(useless->getPos());
    else
        giveUpLonelyForester();

    // Jedes Brett, das jetzt noch auf eine andere Baustelle geht, fehlt für den nächsten Holzfäller
    const bool isOpening = !openingPlaced_ && currentGF_ < kOpeningGF && total(BuildingType::Woodcutter) > 0;
    if(isOpening || !isWoodShort()
       || uncommittedMaterial().boards >= static_cast<int>(BUILDING_COSTS[BuildingType::Woodcutter].boards))
        return;
    for(const noBuildingSite* site : aii.getBuildingSites())
    {
        const BuildingType bt = site->getBuildingType();
        if(bt == BuildingType::Woodcutter || bt == BuildingType::Forester || bt == BuildingType::Sawmill
           || BUILDING_COSTS[bt].boards == 0 || site->getBoards() + site->getUsedBoards() > 0)
            continue;
        aii.DestroyBuilding(site->getPos());
        break;
    }
}

} // namespace advai
