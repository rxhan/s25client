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

void GhostPlayer::Execute(const gc::GameCommandPtr& cmd, const unsigned gf)
{
    // The members of the commands are not accessible, so get them from the serialized command
    Serializer ser;
    cmd->Serialize(ser);
    const auto type = helpers::popEnum<GCType>(ser);
    switch(type)
    {
        case GCType::SetBuildingsite:
        {
            const MapPoint pt = helpers::popPoint<MapPoint>(ser);
            const auto building = helpers::popEnum<BuildingType>(ser);
            if(repair_)
                PlaceSite(pt, building, gf);
            else
            {
                ++stats_.sites;
                cmd->Execute(world_, playerId_);
                if(!aii_.IsBuildingOnNode(pt, building))
                    ++stats_.sitesFailed;
            }
            return;
        }
        case GCType::BuildRoad:
        {
            const MapPoint pt = helpers::popPoint<MapPoint>(ser);
            const bool isBoatRoad = ser.PopBool();
            std::vector<Direction> route(ser.PopUnsignedInt());
            for(Direction& dir : route)
                dir = helpers::popEnum<Direction>(ser);
            if(repair_)
                PlaceRoad(pt, isBoatRoad, route, gf);
            else
            {
                ++stats_.roads;
                cmd->Execute(world_, playerId_);
                if(route.empty() || world_.GetPointRoad(pt, route.front()) == PointRoad::None)
                    ++stats_.roadsFailed;
            }
            return;
        }
        case GCType::Attack:
        {
            const MapPoint pt = helpers::popPoint<MapPoint>(ser);
            const unsigned numSoldiers = ser.PopUnsignedInt();
            if(repair_)
                Attack(pt, numSoldiers, ser.PopBool(), gf);
            else
            {
                ++stats_.attacks;
                if(NumSoldiersForAttack(pt) == 0)
                    ++stats_.attacksFailed;
                cmd->Execute(world_, playerId_);
            }
            return;
        }
        default: break;
    }
    if(!repair_ || !refersToBuilding(type))
    {
        cmd->Execute(world_, playerId_);
        return;
    }
    const MapPoint pt = helpers::popPoint<MapPoint>(ser);
    if(type == GCType::DestroyBuilding || type == GCType::DestroyFlag)
    {
        // The player changed their mind
        helpers::erase_if(pendingSites_, [&](const PendingSite& site) {
            return site.pt == pt || world_.GetNeighbour(site.pt, Direction::SouthEast) == pt;
        });
    }
    const MapPoint newPt = Translate(pt);
    if(newPt == pt)
        cmd->Execute(world_, playerId_);
    else
    {
        gc::Deserializer movedCmd{gc::Deserializer::getCurrentVersion()};
        helpers::pushEnum<uint8_t>(movedCmd, type);
        helpers::pushPoint(movedCmd, newPt);
        while(ser.GetBytesLeft() > 0)
            movedCmd.PushUnsignedChar(ser.PopUnsignedChar());
        gc::GameCommand::Deserialize(movedCmd)->Execute(world_, playerId_);
    }
}

void GhostPlayer::RunGF(const unsigned gf)
{
    if(!repair_ || world_.GetPlayer(playerId_).IsDefeated())
        return;
    if(gf % RETRY_INTERVAL == playerId_)
    {
        RetrySites(gf);
        RetryRoads(gf);
        RetryAttacks(gf);
    }
    if(gf % CONNECT_INTERVAL == playerId_)
        ConnectBuildings(gf);
}

void GhostPlayer::PlaceSite(const MapPoint pt, const BuildingType type, const unsigned gf)
{
    ++stats_.sites;
    moved_.erase(pt);
    moved_.erase(world_.GetNeighbour(pt, Direction::SouthEast));
    helpers::erase_if(pendingSites_, [pt](const PendingSite& site) { return site.pt == pt; });
    if(!TrySite(pt, type))
    {
        ++stats_.sitesRetried;
        pendingSites_.push_back({pt, type, gf});
    }
}

bool GhostPlayer::TrySite(const MapPoint pt, const BuildingType type)
{
    // Do not replace existing buildings of the player
    if(world_.GetNode(pt).owner != playerId_ + 1 || !canUseBq(aii_.GetBuildingQuality(pt), BUILDING_SIZE[type]))
        return false;
    aii_.SetBuildingSite(pt, type);
    Flush();
    return aii_.IsBuildingOnNode(pt, type);
}

void GhostPlayer::RetrySites(const unsigned gf)
{
    helpers::erase_if(pendingSites_, [&](const PendingSite& site) {
        if(TrySite(site.pt, site.type))
            return true;
        const unsigned age = gf - site.firstTry;
        if(age >= MOVE_SITE_AFTER && world_.GetNode(site.pt).owner == playerId_ + 1)
        {
            // Sorted by distance
            for(const MapPoint pt : world_.GetPointsInRadius(site.pt, MAX_SITE_MOVE_DISTANCE))
            {
                if(!TrySite(pt, site.type))
                    continue;
                ++stats_.sitesMoved;
                failedRoadEnds_.insert(world_.GetNeighbour(pt, Direction::SouthEast));
                moved_[site.pt] = pt;
                moved_[world_.GetNeighbour(site.pt, Direction::SouthEast)] =
                  world_.GetNeighbour(pt, Direction::SouthEast);
                return true;
            }
        }
        if(age < GIVE_UP_SITE_AFTER)
            return false;
        ++stats_.sitesFailed;
        return true;
    });
}

void GhostPlayer::PlaceRoad(const MapPoint pt, const bool isBoatRoad, const std::vector<Direction>& route,
                            const unsigned gf)
{
    ++stats_.roads;
    const PendingRoad road{pt, isBoatRoad, route, gf};
    if(!TryRoad(road) && (isBoatRoad || !TryDetour(road)))
    {
        ++stats_.roadsRetried;
        pendingRoads_.push_back(road);
    }
}

bool GhostPlayer::TryRoad(const PendingRoad& road)
{
    if(road.route.empty() || !world_.GetSpecObj<noFlag>(road.pt))
        return false;
    if(world_.GetPointRoad(road.pt, road.route.front()) != PointRoad::None)
        return true; // Already built, possibly by connecting the building
    aii_.BuildRoad(road.pt, road.isBoatRoad, road.route);
    Flush();
    return world_.GetPointRoad(road.pt, road.route.front()) != PointRoad::None;
}

bool GhostPlayer::TryDetour(const PendingRoad& road)
{
    MapPoint end = road.pt;
    for(const Direction dir : road.route)
        end = world_.GetNeighbour(end, dir);
    for(const MapPoint pt : {road.pt, end})
    {
        if(!world_.GetSpecObj<noFlag>(pt))
        {
            aii_.SetFlag(pt);
            Flush();
        }
        const noFlag* flag = world_.GetSpecObj<noFlag>(pt);
        if(!flag || flag->GetPlayer() != playerId_)
            return false;
    }
    std::vector<Direction> route;
    if(!aii_.FindFreePathForNewRoad(road.pt, end, &route) || route.size() > 2 * road.route.size() + 2)
        return false;
    ++stats_.detours;
    BuildRoadWithFlags(road.pt, route);
    return true;
}

void GhostPlayer::BuildRoadWithFlags(const MapPoint start, const std::vector<Direction>& route)
{
    aii_.BuildRoad(start, false, route);
    MapPoint pt = start;
    for(unsigned i = 0; i + 1 < route.size(); ++i)
    {
        pt = world_.GetNeighbour(pt, route[i]);
        if(i % 2 == 1)
            aii_.SetFlag(pt);
    }
    Flush();
}

void GhostPlayer::RetryRoads(const unsigned gf)
{
    helpers::erase_if(pendingRoads_, [&](const PendingRoad& road) {
        if(TryRoad(road) || (!road.isBoatRoad && TryDetour(road)))
            return true;
        if(gf - road.firstTry < GIVE_UP_ROAD_AFTER)
            return false;
        ++stats_.roadsFailed;
        failedRoadEnds_.insert(road.pt);
        MapPoint end = road.pt;
        for(const Direction dir : road.route)
            end = world_.GetNeighbour(end, dir);
        failedRoadEnds_.insert(end);
        return true;
    });
}

void GhostPlayer::ConnectBuildings(const unsigned gf)
{
    std::map<MapPoint, unsigned, MapPointLess> unconnected;
    const auto check = [&](const noBaseBuilding& building) {
        const MapPoint flagPt = building.GetFlagPos();
        const noFlag* flag = world_.GetSpecObj<noFlag>(flagPt);
        if(!flag || IsConnected(*flag))
            return;
        const auto itFirstSeen = unconnected_.find(flagPt);
        const unsigned firstSeen = (itFirstSeen == unconnected_.end()) ? gf : itFirstSeen->second;
        const unsigned delay = helpers::contains(failedRoadEnds_, flagPt) ? CONNECT_AFTER_FAILED_ROAD : CONNECT_AFTER;
        if(gf - firstSeen >= delay && Connect(flagPt))
            ++stats_.connected;
        else
            unconnected[flagPt] = firstSeen;
    };
    const BuildingRegister& buildings = world_.GetPlayer(playerId_).GetBuildingRegister();
    for(const noBuildingSite* site : buildings.GetBuildingSites())
        check(*site);
    for(const nobMilitary* building : buildings.GetMilitaryBuildings())
        check(*building);
    for(const auto type : helpers::enumRange<BuildingType>())
    {
        if(BuildingProperties::IsUsual(type))
        {
            for(const nobUsual* building : buildings.GetBuildings(type))
                check(*building);
        }
    }
    unconnected_ = std::move(unconnected);
}

bool GhostPlayer::IsConnected(const noFlag& flag) const
{
    for(const nobBaseWarehouse* warehouse : aii_.GetStorehouses())
    {
        const noFlag* warehouseFlag = warehouse->GetFlag();
        if(warehouseFlag == &flag || aii_.FindPathOnRoads(flag, *warehouseFlag))
            return true;
    }
    return false;
}

bool GhostPlayer::Connect(const MapPoint flagPt)
{
    std::vector<Direction> bestRoute;
    unsigned bestLength = std::numeric_limits<unsigned>::max();
    for(const MapPoint pt : world_.GetPointsInRadius(flagPt, MAX_CONNECT_DISTANCE))
    {
        // Points are sorted by distance
        if(world_.CalcDistance(pt, flagPt) >= bestLength)
            break;
        const noFlag* target = world_.GetSpecObj<noFlag>(pt);
        if(!target || target->GetPlayer() != playerId_)
            continue;
        std::vector<Direction> route;
        unsigned length;
        if(aii_.FindFreePathForNewRoad(flagPt, pt, &route, &length) && length < bestLength && IsConnected(*target))
        {
            bestLength = length;
            bestRoute = std::move(route);
        }
    }
    if(bestRoute.empty())
        return false;
    BuildRoadWithFlags(flagPt, bestRoute);
    return true;
}

void GhostPlayer::Attack(const MapPoint pt, const unsigned numSoldiers, const bool strong, const unsigned gf)
{
    ++stats_.attacks;
    const PendingAttack attack{pt, numSoldiers, strong, gf};
    if(!TryAttack(attack))
        pendingAttacks_.push_back(attack);
}

bool GhostPlayer::TryAttack(const PendingAttack& attack)
{
    MapPoint target = attack.pt;
    if(NumSoldiersForAttack(target) == 0)
    {
        // Use the closest building that can be attacked
        target = MapPoint::Invalid();
        unsigned bestDistance = std::numeric_limits<unsigned>::max();
        const auto check = [&](const nobBaseMilitary& building) {
            const unsigned distance = world_.CalcDistance(attack.pt, building.GetPos());
            if(distance < bestDistance && NumSoldiersForAttack(building.GetPos()) > 0)
            {
                bestDistance = distance;
                target = building.GetPos();
            }
        };
        for(unsigned i = 0; i < world_.GetNumPlayers(); ++i)
        {
            if(i == playerId_ || !world_.GetPlayer(i).isUsed() || !aii_.IsPlayerAttackable(i))
                continue;
            const BuildingRegister& buildings = world_.GetPlayer(i).GetBuildingRegister();
            for(const nobMilitary* building : buildings.GetMilitaryBuildings())
                check(*building);
            for(const nobBaseWarehouse* building : buildings.GetStorehouses())
            {
                if(const auto* base = world_.GetSpecObj<nobBaseMilitary>(building->GetPos()))
                    check(*base);
            }
        }
        if(!target.isValid())
            return false;
        ++stats_.attacksRedirected;
    }
    aii_.Attack(target, attack.numSoldiers, attack.strong);
    Flush();
    return true;
}

void GhostPlayer::RetryAttacks(const unsigned gf)
{
    helpers::erase_if(pendingAttacks_, [&](const PendingAttack& attack) {
        if(TryAttack(attack))
            return true;
        if(gf - attack.firstTry < GIVE_UP_ATTACK_AFTER)
            return false;
        ++stats_.attacksFailed;
        return true;
    });
}

unsigned GhostPlayer::NumSoldiersForAttack(const MapPoint target) const
{
    const auto* building = world_.GetSpecObj<nobBaseMilitary>(target);
    if(!building || building->GetPlayer() == playerId_ || !aii_.IsPlayerAttackable(building->GetPlayer())
       || !building->IsAttackable(playerId_) || !aii_.IsVisible(target))
        return 0;
    unsigned result = 0;
    for(const nobBaseMilitary* own : world_.LookForMilitaryBuildings(target, 3))
    {
        if(own->GetPlayer() == playerId_ && BuildingProperties::IsMilitary(own->GetBuildingType()))
            result += static_cast<const nobMilitary*>(own)->GetNumSoldiersForAttack(target);
    }
    return result;
}

void GhostPlayer::Flush()
{
    for(const gc::GameCommandPtr& gc : gcs_)
        gc->Execute(world_, playerId_);
    gcs_.clear();
}

MapPoint GhostPlayer::Translate(const MapPoint pt) const
{
    const auto it = moved_.find(pt);
    return it == moved_.end() ? pt : it->second;
}
