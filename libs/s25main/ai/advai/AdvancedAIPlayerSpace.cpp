// AdvancedAIPlayer – sparsamer Umgang mit Bauplätzen. Siehe AdvancedAIPlayer.h.
//
// Auf engem Land gibt es kaum Plätze für mittlere Häuser: Ein einziger Baum daneben lässt nur noch eine Hütte zu,
// Granit nicht einmal die. Ohne diese Plätze fehlen Mühlen, Bäckereien, Schmelzen und Schmieden.
// Deshalb stehen Brunnen nur bei ihren Abnehmern, und was die übrigen Plätze versperrt, wird weggeräumt.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "AIParams.h"
#include "AdvancedAIPlayer.h"

#include "RttrForeachPt.h"
#include "ai/AIInterface.h"
#include "buildings/noBuildingSite.h"
#include "buildings/nobUsual.h"
#include "helpers/containerUtils.h"
#include "world/GameWorldBase.h"
#include "nodeObjs/noBase.h"
#include "gameTypes/BuildingQuality.h"

#include <algorithm>
#include <climits>
#include <cstdlib>
#include <iostream>

namespace advai {

namespace {
    constexpr BuildingType waterConsumers[] = {BuildingType::Bakery, BuildingType::Brewery, BuildingType::DonkeyBreeder,
                                               BuildingType::PigFarm, BuildingType::Vineyard};
    constexpr unsigned kWellDistance = 8; // So nah am Abnehmer gilt ein Brunnen als seiner
} // namespace

int AdvancedAIPlayer::countWaterConsumers() const
{
    int consumers = 0;
    for(const BuildingType bt : waterConsumers)
        consumers += std::max(0, total(bt) - economyGoals_.extra[bt]);
    return consumers;
}

int AdvancedAIPlayer::wantedWells(const int plannedConsumers) const
{
    const int wanted = std::max({1, plannedConsumers, countWaterConsumers()});
    // Abnehmer arbeiten selten durchgehend. Solange Wasser übrig bleibt, genügen die vorhandenen Brunnen
    const int wells = std::max(0, total(BuildingType::Well) - economyGoals_.extra[BuildingType::Well]);
    if(wells > 0 && unusedStock(BuildingType::Well) >= AIParams::get().wellMaxWater)
        return std::min(wanted, wells);
    return wanted;
}

std::vector<MapPoint> AdvancedAIPlayer::wellCenters() const
{
    std::vector<MapPoint> consumers;
    for(const BuildingType bt : waterConsumers)
    {
        const std::vector<MapPoint> positions = positionsOf(bt);
        consumers.insert(consumers.end(), positions.begin(), positions.end());
    }
    if(consumers.empty())
    {
        // Die Bäckerei entsteht später bei der Mühle, und die beim Bauernhof
        const std::vector<MapPoint> mills = positionsOf(BuildingType::Mill);
        return mills.empty() ? positionsOf(BuildingType::Farm) : mills;
    }
    const std::vector<MapPoint> wells = positionsOf(BuildingType::Well);
    std::vector<MapPoint> withoutWell;
    std::copy_if(consumers.begin(), consumers.end(), std::back_inserter(withoutWell), [&](MapPoint pt) {
        return std::none_of(wells.begin(), wells.end(),
                            [&](MapPoint well) { return gwb.calcDistance(pt, well) <= kWellDistance; });
    });
    return withoutWell.empty() ? consumers : withoutWell;
}

void AdvancedAIPlayer::giveUpNeedlessWell()
{
    constexpr unsigned kInterval = 3000;
    const AIParams& P = AIParams::get();
    if(P.wellsAtConsumers == 0 || currentGF_ < nextWellCheckGF_)
        return;
    nextWellCheckGF_ = currentGF_ + kInterval;
    const auto& wells = aii.getBuildings(BuildingType::Well);
    // Hier zählt nur, wer schon da ist, nicht wie in wantedWells auch, wer noch geplant ist
    const int neededWells = std::max(1, countWaterConsumers()) + economyGoals_.extra[BuildingType::Well];
    if(countSites(BuildingType::Well) > 0 || static_cast<int>(wells.size()) <= neededWells
       || unusedStock(BuildingType::Well) < 2 * P.wellMaxWater)
        return;
    std::vector<MapPoint> consumers;
    for(const BuildingType bt : waterConsumers)
    {
        const std::vector<MapPoint> positions = positionsOf(bt);
        consumers.insert(consumers.end(), positions.begin(), positions.end());
    }
    const nobUsual* farthest = nullptr;
    unsigned maxDistance = 0;
    for(const nobUsual* well : wells)
    {
        unsigned distance = UINT_MAX;
        for(const MapPoint pt : consumers)
            distance = std::min(distance, gwb.calcDistance(pt, well->getPos()));
        if(!farthest || distance > maxDistance)
        {
            farthest = well;
            maxDistance = distance;
        }
    }
    aii.DestroyBuilding(farthest->getPos());
}

bool AdvancedAIPlayer::lacksSpotForFirstSawmill() const
{
    constexpr int kUnusedWood = 30;
    return total(BuildingType::Sawmill) == 0 && stock(GoodType::Wood) >= kUnusedWood;
}

bool AdvancedAIPlayer::lacksHouseSpots() const
{
    constexpr unsigned kRecentGF = 1500;
    return AIParams::get().workplaceClearers > 0 && missingHouseSpotGF_
           && currentGF_ - *missingHouseSpotGF_ < kRecentGF;
}

std::optional<std::vector<MapPoint>> AdvancedAIPlayer::obstaclesToHouse(MapPoint pt) const
{
    const MapPoint flag = gwb.getNeighbour(pt, Direction::SouthEast);
    if(!aii.isOwnTerritory(pt) || !aii.isOwnTerritory(flag) || !isBuildableWithoutObstacles(pt) || gwb.isOnRoad(pt))
        return std::nullopt;
    const int altitude = gwb.getNode(pt).altitude;
    for(unsigned i = 0; i < 12; ++i)
    {
        // Wie in BQCalculator: Weiter außen steiles Gelände lässt nur eine Hütte zu
        if(std::abs(gwb.getNode(gwb.getNeighbour2(pt, i)).altitude - altitude) > 2)
            return std::nullopt;
    }
    std::vector<MapPoint> obstacles;
    for(const MapPoint cur : collectPoints(pt, 1))
    {
        const noBase& obj = *gwb.getNO(cur);
        if(obj.getType() == NodalObjectType::Granite || isWoodTree(cur))
            obstacles.push_back(cur);
        else if(obj.getType() == NodalObjectType::Tree || obj.getBM() == BlockingManner::FlagsAround
                || obj.getBM() == BlockingManner::NothingAround || (cur == pt && obj.getBM() != BlockingManner::None)
                || (cur == flag && obj.getBM() != BlockingManner::None && obj.getBM() != BlockingManner::Flag))
            return std::nullopt;
    }
    for(const Direction dir : {Direction::East, Direction::SouthWest})
        if(gwb.getNO(gwb.getNeighbour(pt, dir))->getBM() == BlockingManner::Flag)
            return std::nullopt;
    // Zwei Fahnen dürfen nicht nebeneinander stehen
    if(gwb.getNO(flag)->getBM() != BlockingManner::Flag)
    {
        const auto neighbours = gwb.getNeighbours(flag);
        if(std::any_of(neighbours.begin(), neighbours.end(),
                       [&](MapPoint n) { return gwb.getNO(n)->getBM() == BlockingManner::Flag; }))
            return std::nullopt;
    }
    return obstacles;
}

int AdvancedAIPlayer::farmsForFreeLand() const
{
    const AIParams& P = AIParams::get();
    if(P.landFarms <= 0 || countBuildings(BuildingType::Armory) == 0)
        return 0;
    constexpr unsigned kInterval = 1000;
    if(!freeFarmlandGF_ || currentGF_ - *freeFarmlandGF_ >= kInterval)
    {
        freeFarmlandGF_ = currentGF_;
        freeFarmSpots_ = 0;
        RTTR_FOREACH_PT(MapPoint, gwb.getSize())
        {
            if(aii.isOwnTerritory(pt) && canUseBq(aii.getBuildingQuality(pt), BuildingQuality::Castle))
                ++freeFarmSpots_;
        }
    }
    return std::min(P.landFarms, freeFarmSpots_ / std::max(1, P.spotsPerLandFarm));
}

bool AdvancedAIPlayer::lacksFarmSpots() const
{
    constexpr unsigned kRecentGF = 1500;
    return AIParams::get().workplaceClearers > 0 && missingFarmSpotGF_ && currentGF_ - *missingFarmSpotGF_ < kRecentGF;
}

std::optional<std::vector<MapPoint>> AdvancedAIPlayer::obstaclesToFarm(MapPoint pt) const
{
    auto obstacles = obstaclesToHouse(pt);
    if(!obstacles || isReservedForHarbor(BuildingType::Farm, pt) || !placementAllowed(BuildingType::Farm, pt))
        return std::nullopt;
    // Wie in BQCalculator: Der Anbau großer Häuser braucht Platz
    for(const Direction dir : {Direction::West, Direction::NorthWest, Direction::NorthEast})
        if(gwb.isOnRoad(gwb.getNeighbour(pt, dir)))
            return std::nullopt;
    for(unsigned i = 0; i < 12; ++i)
        if(gwb.getNO(gwb.getNeighbour2(pt, i))->getBM() == BlockingManner::Building)
            return std::nullopt;
    // Auch unter gefällten Bäumen lassen sich Felder anlegen
    constexpr int kMinFields = 12;
    const auto fields = helpers::countIf(collectPoints(pt, 2), [&](MapPoint cur) {
        return isWoodTree(cur) || aii.getResourceRating(cur, AIResource::Plantspace) > 0;
    });
    return fields >= kMinFields ? obstacles : std::nullopt;
}

bool AdvancedAIPlayer::hasSparePickaxe() const
{
    int missingMiners = 0;
    for(const BuildingType bt : {BuildingType::CoalMine, BuildingType::IronMine, BuildingType::GoldMine})
        missingMiners += std::max(0, wantedCount(bt) - total(bt));
    return staffableCount(BuildingType::CoalMine) - total(BuildingType::CoalMine) > missingMiners;
}

void AdvancedAIPlayer::clearWorkplaceSites()
{
    constexpr unsigned kInterval = 500;
    if(currentGF_ < nextWorkplaceClearingGF_)
        return;
    nextWorkplaceClearingGF_ = currentGF_ + kInterval;
    const AIParams& P = AIParams::get();
    // Die ersten Münzen sind mehr wert als mehr Platz
    const bool isMintMissing = total(BuildingType::Mint) == 0 && wantedCount(BuildingType::GoldMine) > 0;
    const bool isLackingHouse = lacksHouseSpots(), isLackingFarm = lacksFarmSpots();
    const bool isLacking = openingPlaced_ && !isMintMissing && (isLackingHouse || isLackingFarm);
    if(isLacking)
    {
        const std::size_t numNodes = static_cast<std::size_t>(gwb.getWidth()) * gwb.getHeight();
        std::vector<int> blockedByTree(numNodes, 0), blockedByGranite(numNodes, 0);
        std::vector<MapPoint> trees, granite;
        const auto addObstacles = [&](const std::optional<std::vector<MapPoint>>& obstacles) {
            if(!obstacles || obstacles->empty())
                return;
            // Je weniger im Weg steht, desto eher ist der Platz frei
            constexpr int kValue = 36;
            for(const MapPoint cur : *obstacles)
            {
                const bool isGranite = gwb.getNO(cur)->getType() == NodalObjectType::Granite;
                int& value = (isGranite ? blockedByGranite : blockedByTree)[gwb.getIdx(cur)];
                if(value == 0)
                    (isGranite ? granite : trees).push_back(cur);
                value += kValue / static_cast<int>(obstacles->size() * obstacles->size());
            }
        };
        RTTR_FOREACH_PT(MapPoint, gwb.getSize())
        {
            if(!aii.isOwnTerritory(pt) || isReservedForMilitary(pt)
               || isCutOff(gwb.getNeighbour(pt, Direction::SouthEast)))
                continue;
            if(isLackingHouse && placementAllowed(BuildingType::Bakery, pt))
                addObstacles(obstaclesToHouse(pt));
            if(isLackingFarm)
                addObstacles(obstaclesToFarm(pt));
        }
        // Wer nichts mehr wegzuräumen hat, macht dem nächsten Platz
        constexpr unsigned kNear = 3;
        helpers::eraseIf(workplaceClearings_, [&](MapPoint hut) {
            const auto isNear = [&](MapPoint pt) { return gwb.calcDistance(hut, pt) <= kNear; };
            return !(helpers::contains(positionsOf(BuildingType::Woodcutter), hut)
                     && helpers::containsIf(trees, isNear))
                   && !(helpers::contains(positionsOf(BuildingType::Quarry), hut)
                        && helpers::containsIf(granite, isNear));
        });
        for(const BuildingType bt : {BuildingType::Woodcutter, BuildingType::Quarry})
        {
            const std::vector<MapPoint> huts = positionsOf(bt);
            const auto numClearing =
              helpers::countIf(workplaceClearings_, [&](MapPoint pt) { return helpers::contains(huts, pt); });
            if(static_cast<int>(numClearing) >= P.workplaceClearers)
                continue;
            const bool isQuarry = bt == BuildingType::Quarry;
            if(isQuarry && !hasSparePickaxe())
                continue;
            if(const auto pos =
                 clearObstacles(bt, isQuarry ? granite : trees, isQuarry ? blockedByGranite : blockedByTree))
                workplaceClearings_.push_back(*pos);
        }
        if(std::getenv("RTTR_AI_DEBUG"))
            std::cerr << "[space] p=" << static_cast<int>(playerId) << " gf=" << currentGF_ << " trees=" << trees.size()
                      << " granite=" << granite.size() << " clearings=" << workplaceClearings_.size() << "\n";
    }

    // Sonst pflanzt der Förster nach, was der Holzfäller gerade wegräumt. Bei Holzmangel zählt das Holz mehr
    constexpr unsigned kForesterDistance = 9;
    if(!isLacking)
        workplaceClearings_.clear();
    if(economyGoals_.paused[BuildingType::Forester])
        return; // Darum kümmert sich pauseForEconomyGoals
    const bool mayPause = isLacking && P.pauseForesters != 0 && !isWoodShort() && !isWoodScarce();
    const bool lacksFirstSawmill = lacksSpotForFirstSawmill();
    // Ohne Platz für ein Militärgebäude gibt es kein neues Land, dann nützen auch die Bretter nichts
    const bool isLackingLand = P.pauseHemmedForester != 0 && isHemmedIn() && !isWoodShort() && !isWoodScarce()
                               && uncommittedMaterial().boards >= P.surplusBoards;
    for(const nobUsual* forester : aii.getBuildings(BuildingType::Forester))
    {
        const MapPoint pos = forester->getPos();
        const bool pause = lacksFirstSawmill || (isLackingLand && isNearBlockingTree(pos))
                           || (mayPause && helpers::containsIf(workplaceClearings_, [&](MapPoint pt) {
                                   return gwb.calcDistance(pt, pos) <= kForesterDistance;
                               }));
        if(pause != forester->isProductionDisabled())
            aii.SetProductionEnabled(pos, !pause);
    }
}

} // namespace advai
