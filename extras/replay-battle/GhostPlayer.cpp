// Copyright (C) 2005 - 2026 Settlers Freaks (sf-team at siedler25.org)
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "GhostPlayer.h"
#include "GamePlayer.h"
#include "buildings/noBaseBuilding.h"
#include "buildings/noBuildingSite.h"
#include "buildings/nobBaseMilitary.h"
#include "buildings/nobBaseWarehouse.h"
#include "buildings/nobMilitary.h"
#include "buildings/nobUsual.h"
#include "helpers/EnumRange.h"
#include "helpers/containerUtils.h"
#include "helpers/serializeEnums.h"
#include "helpers/serializePoint.h"
#include "world/GameWorld.h"
#include "nodeObjs/noFlag.h"
#include "gameData/BuildingConsts.h"
#include "gameData/BuildingProperties.h"
#include "s25util/Serializer.h"
#include <algorithm>
#include <limits>

using gc::GCType;

namespace {
constexpr unsigned GF_PER_MINUTE = 1200;
constexpr unsigned RETRY_INTERVAL = 100;
constexpr unsigned CONNECT_INTERVAL = 600;
/// Look for another spot when the recorded one is still blocked after that time
constexpr unsigned MOVE_SITE_AFTER = GF_PER_MINUTE / 4;
constexpr unsigned MAX_SITE_MOVE_DISTANCE = 3;
constexpr unsigned GIVE_UP_SITE_AFTER = 20 * GF_PER_MINUTE;
constexpr unsigned GIVE_UP_ROAD_AFTER = 3 * GF_PER_MINUTE;
/// Humans sometimes place buildings long before connecting them, so only help out after some time ...
constexpr unsigned CONNECT_AFTER = 2 * GF_PER_MINUTE;
/// ... or earlier if the recorded road could not be built
constexpr unsigned CONNECT_AFTER_FAILED_ROAD = GF_PER_MINUTE / 2;
constexpr unsigned MAX_CONNECT_DISTANCE = 12;
constexpr unsigned GIVE_UP_ATTACK_AFTER = 10 * GF_PER_MINUTE;

/// Commands which refer to a building or a flag. Their recorded position is adapted if the building was moved
bool refersToBuilding(const GCType type)
{
    switch(type)
    {
        case GCType::SetFlag:
        case GCType::DestroyFlag:
        case GCType::DestroyRoad:
        case GCType::UpgradeRoad:
        case GCType::DestroyBuilding:
        case GCType::CallSpecialist:
        case GCType::SetCoinsAllowed:
        case GCType::SetArmorAllowed:
        case GCType::SetProductionEnabled:
        case GCType::SetInventorySetting:
        case GCType::SetAllInventorySettings:
        case GCType::ChangeReserve:
        case GCType::SetShipyardMode:
        case GCType::SetTempleProductionMode:
        case GCType::StartStopExpedition:
        case GCType::StartStopExplorationExpedition:
        case GCType::SetTroopLimit: return true;
        default: return false;
    }
}
} // namespace

GhostPlayer::GhostPlayer(GameWorld& world, const unsigned char playerId, const bool repair)
    : world_(world), playerId_(playerId), repair_(repair), aii_(world, gcs_, playerId)
{}

void GhostPlayer::execute(const gc::GameCommandPtr& cmd, const unsigned gf)
{
    // The members of the commands are not accessible, so get them from the serialized command
    Serializer ser;
    cmd->serialize(ser);
    const auto type = helpers::popEnum<GCType>(ser);
    switch(type)
    {
        case GCType::SetBuildingsite:
        {
            const MapPoint pt = helpers::popPoint<MapPoint>(ser);
            const auto building = helpers::popEnum<BuildingType>(ser);
            if(repair_)
                placeSite(pt, building, gf);
            else
            {
                ++stats_.sites;
                cmd->execute(world_, playerId_);
                if(!aii_.isBuildingOnNode(pt, building))
                    ++stats_.sitesFailed;
            }
            return;
        }
        case GCType::BuildRoad:
        {
            const MapPoint pt = helpers::popPoint<MapPoint>(ser);
            const bool isBoatRoad = ser.popBool();
            std::vector<Direction> route(ser.popUnsignedInt());
            for(Direction& dir : route)
                dir = helpers::popEnum<Direction>(ser);
            if(repair_)
                placeRoad(pt, isBoatRoad, route, gf);
            else
            {
                ++stats_.roads;
                cmd->execute(world_, playerId_);
                if(route.empty() || world_.getPointRoad(pt, route.front()) == PointRoad::None)
                    ++stats_.roadsFailed;
            }
            return;
        }
        case GCType::Attack:
        {
            const MapPoint pt = helpers::popPoint<MapPoint>(ser);
            const unsigned numSoldiers = ser.popUnsignedInt();
            if(repair_)
                Attack(pt, numSoldiers, ser.popBool(), gf);
            else
            {
                ++stats_.attacks;
                if(numSoldiersForAttack(pt) == 0)
                    ++stats_.attacksFailed;
                cmd->execute(world_, playerId_);
            }
            return;
        }
        default: break;
    }
    if(!repair_ || !refersToBuilding(type))
    {
        cmd->execute(world_, playerId_);
        return;
    }
    const MapPoint pt = helpers::popPoint<MapPoint>(ser);
    if(type == GCType::DestroyBuilding || type == GCType::DestroyFlag)
    {
        // The player changed their mind
        helpers::eraseIf(pendingSites_, [&](const PendingSite& site) {
            return site.pt == pt || world_.getNeighbour(site.pt, Direction::SouthEast) == pt;
        });
    }
    const MapPoint newPt = translate(pt);
    if(newPt == pt)
        cmd->execute(world_, playerId_);
    else
    {
        gc::Deserializer movedCmd{gc::Deserializer::getCurrentVersion()};
        helpers::pushEnum<uint8_t>(movedCmd, type);
        helpers::pushPoint(movedCmd, newPt);
        while(ser.getBytesLeft() > 0)
            movedCmd.pushUnsignedChar(ser.popUnsignedChar());
        gc::GameCommand::deserialize(movedCmd)->execute(world_, playerId_);
    }
}

void GhostPlayer::runGF(const unsigned gf)
{
    if(!repair_ || world_.getPlayer(playerId_).isDefeated())
        return;
    if(gf % RETRY_INTERVAL == playerId_)
    {
        retrySites(gf);
        retryRoads(gf);
        retryAttacks(gf);
    }
    if(gf % CONNECT_INTERVAL == playerId_)
        connectBuildings(gf);
}

void GhostPlayer::placeSite(const MapPoint pt, const BuildingType type, const unsigned gf)
{
    ++stats_.sites;
    moved_.erase(pt);
    moved_.erase(world_.getNeighbour(pt, Direction::SouthEast));
    helpers::eraseIf(pendingSites_, [pt](const PendingSite& site) { return site.pt == pt; });
    if(!trySite(pt, type))
    {
        ++stats_.sitesRetried;
        pendingSites_.push_back({pt, type, gf});
    }
}

bool GhostPlayer::trySite(const MapPoint pt, const BuildingType type)
{
    // Do not replace existing buildings of the player
    if(world_.getNode(pt).owner != playerId_ + 1 || !canUseBq(aii_.getBuildingQuality(pt), BUILDING_SIZE[type]))
        return false;
    aii_.SetBuildingSite(pt, type);
    flush();
    return aii_.isBuildingOnNode(pt, type);
}

void GhostPlayer::retrySites(const unsigned gf)
{
    helpers::eraseIf(pendingSites_, [&](const PendingSite& site) {
        if(trySite(site.pt, site.type))
            return true;
        const unsigned age = gf - site.firstTry;
        if(age >= MOVE_SITE_AFTER && world_.getNode(site.pt).owner == playerId_ + 1)
        {
            // Sorted by distance
            for(const MapPoint pt : world_.getPointsInRadius(site.pt, MAX_SITE_MOVE_DISTANCE))
            {
                if(!trySite(pt, site.type))
                    continue;
                ++stats_.sitesMoved;
                failedRoadEnds_.insert(world_.getNeighbour(pt, Direction::SouthEast));
                moved_[site.pt] = pt;
                moved_[world_.getNeighbour(site.pt, Direction::SouthEast)] =
                  world_.getNeighbour(pt, Direction::SouthEast);
                return true;
            }
        }
        if(age < GIVE_UP_SITE_AFTER)
            return false;
        ++stats_.sitesFailed;
        return true;
    });
}

void GhostPlayer::placeRoad(const MapPoint pt, const bool isBoatRoad, const std::vector<Direction>& route,
                            const unsigned gf)
{
    ++stats_.roads;
    const PendingRoad road{pt, isBoatRoad, route, gf};
    if(!tryRoad(road) && (isBoatRoad || !tryDetour(road)))
    {
        ++stats_.roadsRetried;
        pendingRoads_.push_back(road);
    }
}

bool GhostPlayer::tryRoad(const PendingRoad& road)
{
    if(road.route.empty() || !world_.getSpecObj<noFlag>(road.pt))
        return false;
    if(world_.getPointRoad(road.pt, road.route.front()) != PointRoad::None)
        return true; // Already built, possibly by connecting the building
    aii_.BuildRoad(road.pt, road.isBoatRoad, road.route);
    flush();
    return world_.getPointRoad(road.pt, road.route.front()) != PointRoad::None;
}

bool GhostPlayer::tryDetour(const PendingRoad& road)
{
    MapPoint end = road.pt;
    for(const Direction dir : road.route)
        end = world_.getNeighbour(end, dir);
    for(const MapPoint pt : {road.pt, end})
    {
        if(!world_.getSpecObj<noFlag>(pt))
        {
            aii_.SetFlag(pt);
            flush();
        }
        const noFlag* flag = world_.getSpecObj<noFlag>(pt);
        if(!flag || flag->getPlayer() != playerId_)
            return false;
    }
    std::vector<Direction> route;
    if(!aii_.findFreePathForNewRoad(road.pt, end, &route) || route.size() > 2 * road.route.size() + 2)
        return false;
    ++stats_.detours;
    buildRoadWithFlags(road.pt, route);
    return true;
}

void GhostPlayer::buildRoadWithFlags(const MapPoint start, const std::vector<Direction>& route)
{
    aii_.BuildRoad(start, false, route);
    MapPoint pt = start;
    for(unsigned i = 0; i + 1 < route.size(); ++i)
    {
        pt = world_.getNeighbour(pt, route[i]);
        if(i % 2 == 1)
            aii_.SetFlag(pt);
    }
    flush();
}

void GhostPlayer::retryRoads(const unsigned gf)
{
    helpers::eraseIf(pendingRoads_, [&](const PendingRoad& road) {
        if(tryRoad(road) || (!road.isBoatRoad && tryDetour(road)))
            return true;
        if(gf - road.firstTry < GIVE_UP_ROAD_AFTER)
            return false;
        ++stats_.roadsFailed;
        failedRoadEnds_.insert(road.pt);
        MapPoint end = road.pt;
        for(const Direction dir : road.route)
            end = world_.getNeighbour(end, dir);
        failedRoadEnds_.insert(end);
        return true;
    });
}

void GhostPlayer::connectBuildings(const unsigned gf)
{
    std::map<MapPoint, unsigned, MapPointLess> unconnected;
    const auto check = [&](const noBaseBuilding& building) {
        const MapPoint flagPt = building.getFlagPos();
        const noFlag* flag = world_.getSpecObj<noFlag>(flagPt);
        if(!flag || isConnected(*flag))
            return;
        const auto itFirstSeen = unconnected_.find(flagPt);
        const unsigned firstSeen = (itFirstSeen == unconnected_.end()) ? gf : itFirstSeen->second;
        const unsigned delay = helpers::contains(failedRoadEnds_, flagPt) ? CONNECT_AFTER_FAILED_ROAD : CONNECT_AFTER;
        if(gf - firstSeen >= delay && connect(flagPt))
            ++stats_.connected;
        else
            unconnected[flagPt] = firstSeen;
    };
    const BuildingRegister& buildings = world_.getPlayer(playerId_).getBuildingRegister();
    for(const noBuildingSite* site : buildings.getBuildingSites())
        check(*site);
    for(const nobMilitary* building : buildings.getMilitaryBuildings())
        check(*building);
    for(const auto type : helpers::enumRange<BuildingType>())
    {
        if(BuildingProperties::isUsual(type))
        {
            for(const nobUsual* building : buildings.getBuildings(type))
                check(*building);
        }
    }
    unconnected_ = std::move(unconnected);
}

bool GhostPlayer::isConnected(const noFlag& flag) const
{
    for(const nobBaseWarehouse* warehouse : aii_.getStorehouses())
    {
        const noFlag* warehouseFlag = warehouse->getFlag();
        if(warehouseFlag == &flag || aii_.findPathOnRoads(flag, *warehouseFlag))
            return true;
    }
    return false;
}

bool GhostPlayer::connect(const MapPoint flagPt)
{
    std::vector<Direction> bestRoute;
    unsigned bestLength = std::numeric_limits<unsigned>::max();
    for(const MapPoint pt : world_.getPointsInRadius(flagPt, MAX_CONNECT_DISTANCE))
    {
        // Points are sorted by distance
        if(world_.calcDistance(pt, flagPt) >= bestLength)
            break;
        const noFlag* target = world_.getSpecObj<noFlag>(pt);
        if(!target || target->getPlayer() != playerId_)
            continue;
        std::vector<Direction> route;
        unsigned length;
        if(aii_.findFreePathForNewRoad(flagPt, pt, &route, &length) && length < bestLength && isConnected(*target))
        {
            bestLength = length;
            bestRoute = std::move(route);
        }
    }
    if(bestRoute.empty())
        return false;
    buildRoadWithFlags(flagPt, bestRoute);
    return true;
}

void GhostPlayer::Attack(const MapPoint pt, const unsigned numSoldiers, const bool strong, const unsigned gf)
{
    ++stats_.attacks;
    const PendingAttack attack{pt, numSoldiers, strong, gf};
    if(!tryAttack(attack))
        pendingAttacks_.push_back(attack);
}

bool GhostPlayer::tryAttack(const PendingAttack& attack)
{
    MapPoint target = attack.pt;
    if(numSoldiersForAttack(target) == 0)
    {
        // Use the closest building that can be attacked
        target = MapPoint::invalid();
        unsigned bestDistance = std::numeric_limits<unsigned>::max();
        const auto check = [&](const nobBaseMilitary& building) {
            const unsigned distance = world_.calcDistance(attack.pt, building.getPos());
            if(distance < bestDistance && numSoldiersForAttack(building.getPos()) > 0)
            {
                bestDistance = distance;
                target = building.getPos();
            }
        };
        for(unsigned i = 0; i < world_.getNumPlayers(); ++i)
        {
            if(i == playerId_ || !world_.getPlayer(i).isUsed() || !aii_.isPlayerAttackable(i))
                continue;
            const BuildingRegister& buildings = world_.getPlayer(i).getBuildingRegister();
            for(const nobMilitary* building : buildings.getMilitaryBuildings())
                check(*building);
            for(const nobBaseWarehouse* building : buildings.getStorehouses())
            {
                if(const auto* base = world_.getSpecObj<nobBaseMilitary>(building->getPos()))
                    check(*base);
            }
        }
        if(!target.isValid())
            return false;
        ++stats_.attacksRedirected;
    }
    aii_.Attack(target, attack.numSoldiers, attack.strong);
    flush();
    return true;
}

void GhostPlayer::retryAttacks(const unsigned gf)
{
    helpers::eraseIf(pendingAttacks_, [&](const PendingAttack& attack) {
        if(tryAttack(attack))
            return true;
        if(gf - attack.firstTry < GIVE_UP_ATTACK_AFTER)
            return false;
        ++stats_.attacksFailed;
        return true;
    });
}

unsigned GhostPlayer::numSoldiersForAttack(const MapPoint target) const
{
    const auto* building = world_.getSpecObj<nobBaseMilitary>(target);
    if(!building || building->getPlayer() == playerId_ || !aii_.isPlayerAttackable(building->getPlayer())
       || !building->isAttackable(playerId_) || !aii_.isVisible(target))
        return 0;
    unsigned result = 0;
    for(const nobBaseMilitary* own : world_.lookForMilitaryBuildings(target, 3))
    {
        if(own->getPlayer() == playerId_ && BuildingProperties::isMilitary(own->getBuildingType()))
            result += static_cast<const nobMilitary*>(own)->getNumSoldiersForAttack(target);
    }
    return result;
}

void GhostPlayer::flush()
{
    for(const gc::GameCommandPtr& gc : gcs_)
        gc->execute(world_, playerId_);
    gcs_.clear();
}

MapPoint GhostPlayer::translate(const MapPoint pt) const
{
    const auto it = moved_.find(pt);
    return it == moved_.end() ? pt : it->second;
}
