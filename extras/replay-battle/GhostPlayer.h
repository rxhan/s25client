// Copyright (C) 2005 - 2026 Settlers Freaks (sf-team at siedler25.org)
//
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "GameCommand.h"
#include "GameCommands.h"
#include "ai/AIInterface.h"
#include "gameTypes/BuildingType.h"
#include "gameTypes/Direction.h"
#include "gameTypes/MapCoordinates.h"
#include <map>
#include <set>
#include <vector>

class GameWorld;
class noFlag;

/// Replays the recorded commands of a human player.
///
/// As soon as the game differs from the recorded one, some commands do not fit anymore: A tree stands on the building
/// spot, a road is blocked by a carrier's flag or the attacked building does not exist. A human would react to that, so
/// the ghost does the obvious: try again, use a spot close by, connect the building to the road network and attack the
/// next enemy building instead. It does not take decisions of its own beyond that.
class GhostPlayer
{
public:
    struct Stats
    {
        unsigned sites = 0, sitesRetried = 0, sitesMoved = 0, sitesFailed = 0;
        unsigned roads = 0, roadsRetried = 0, roadsFailed = 0, detours = 0, connected = 0;
        unsigned attacks = 0, attacksRedirected = 0, attacksFailed = 0;
    };

    /// @param repair Adapt commands which cannot be executed. Otherwise they are executed exactly as recorded
    GhostPlayer(GameWorld& world, unsigned char playerId, bool repair);

    void execute(const gc::GameCommandPtr& cmd, unsigned gf);
    /// To be called every GF
    void runGF(unsigned gf);

    const Stats& getStats() const { return stats_; }

private:
    struct PendingSite
    {
        MapPoint pt;
        BuildingType type;
        unsigned firstTry;
    };
    struct PendingRoad
    {
        MapPoint pt;
        bool isBoatRoad;
        std::vector<Direction> route;
        unsigned firstTry;
    };

    struct PendingAttack
    {
        MapPoint pt;
        unsigned numSoldiers;
        bool strong;
        unsigned firstTry;
    };

    void placeSite(MapPoint pt, BuildingType type, unsigned gf);
    void placeRoad(MapPoint pt, bool isBoatRoad, const std::vector<Direction>& route, unsigned gf);
    void Attack(MapPoint pt, unsigned numSoldiers, bool strong, unsigned gf);
    /// Attack the building or the closest one that can be attacked
    bool tryAttack(const PendingAttack& attack);
    void retryAttacks(unsigned gf);
    bool trySite(MapPoint pt, BuildingType type);
    bool tryRoad(const PendingRoad& road);
    /// Build a road between the same points on another way
    bool tryDetour(const PendingRoad& road);
    void buildRoadWithFlags(MapPoint start, const std::vector<Direction>& route);
    void retrySites(unsigned gf);
    void retryRoads(unsigned gf);
    /// connect all buildings without access to a warehouse
    void connectBuildings(unsigned gf);
    bool isConnected(const noFlag& flag) const;
    bool connect(MapPoint flagPt);
    unsigned numSoldiersForAttack(MapPoint target) const;
    /// execute all commands issued via the interface
    void flush();
    MapPoint translate(MapPoint pt) const;

    GameWorld& world_;
    const unsigned char playerId_;
    const bool repair_;
    std::vector<gc::GameCommandPtr> gcs_;
    AIInterface aii_;
    std::vector<PendingSite> pendingSites_;
    std::vector<PendingRoad> pendingRoads_;
    std::vector<PendingAttack> pendingAttacks_;
    /// Recorded position -> Used position of buildings and their flags
    std::map<MapPoint, MapPoint, MapPointLess> moved_;
    /// Position of a flag of an unconnected building -> GF it was seen first
    std::map<MapPoint, unsigned, MapPointLess> unconnected_;
    /// Ends of roads which could not be built
    std::set<MapPoint, MapPointLess> failedRoadEnds_;
    Stats stats_;
};
