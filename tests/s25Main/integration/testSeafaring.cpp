// Copyright (C) 2005 - 2026 Settlers Freaks (sf-team at siedler25.org)
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "GamePlayer.h"
#include "PointOutput.h"
#include "RttrForeachPt.h"
#include "Ware.h"
#include "ai/advai/AdvancedAIPlayer.h"
#include "ai/advai/HarborGround.h"
#include "buildings/noBuildingSite.h"
#include "buildings/nobHarborBuilding.h"
#include "buildings/nobMilitary.h"
#include "buildings/nobShipYard.h"
#include "buildings/nobUsual.h"
#include "factories/BuildingFactory.h"
#include "figures/nofAttacker.h"
#include "figures/nofFarmhand.h"
#include "figures/nofPassiveSoldier.h"
#include "helpers/IdRange.h"
#include "helpers/Range.h"
#include "helpers/containerUtils.h"
#include "pathfinding/FindPathForRoad.h"
#include "pathfinding/RoadPathFinder.h"
#include "postSystem/PostBox.h"
#include "postSystem/ShipPostMsg.h"
#include "worldFixtures/SeaWorldWithGCExecution.h"
#include "worldFixtures/initGameRNG.hpp"
#include "worldFixtures/terrainHelpers.h"
#include "world/MapLoader.h"
#include "nodeObjs/noFlag.h"
#include "nodeObjs/noGranite.h"
#include "nodeObjs/noShip.h"
#include "nodeObjs/noStaticObject.h"
#include "nodeObjs/noTree.h"
#include "gameTypes/GameTypesOutput.h"
#include "gameTypes/Resource.h"
#include "gameData/BuildingProperties.h"
#include "gameData/MilitaryConsts.h"
#include "gameData/SettingTypeConv.h"
#include "gameData/WorldDescription.h"
#include "rttr/test/testHelpers.hpp"
#include <boost/test/unit_test.hpp>
#include <array>
#include <functional>
#include <iterator>
#include <set>

// LCOV_EXCL_START
#define RTTR_ENUM_OUTPUT(EnumName)                                                \
    static std::ostream& operator<<(std::ostream& out, const EnumName e)          \
    {                                                                             \
        return out << #EnumName "::" << static_cast<unsigned>(rttr::enumCast(e)); \
    }

RTTR_ENUM_OUTPUT(nobShipYard::Mode)
// LCOV_EXCL_STOP

namespace {

using SmallSeaWorld = WorldFixture<CreateSeaWorld, 2, SmallSeaWorldDefault<2>::width, SmallSeaWorldDefault<2>::height>;

std::vector<Direction> findRoadPath(const MapPoint fromPt, const MapPoint toPt, const GameWorldBase& world)
{
    return findPathForRoad(world, fromPt, toPt, false);
}
/// Helper to extract only the destinations(harbors) from the connections list
std::set<const noRoadNode*> toHarbors(const std::vector<nobHarborBuilding::ShipConnection>& connections)
{
    std::set<const noRoadNode*> res;
    std::transform(connections.begin(), connections.end(), std::inserter(res, res.begin()),
                   [](const auto& con) { return con.dest; });
    return res;
}
} // namespace

BOOST_AUTO_TEST_SUITE(SeafaringTestSuite)

BOOST_FIXTURE_TEST_CASE(HarborPlacing, SeaWorldWithGCExecution<>)
{
    const GamePlayer& player = world.getPlayer(curPlayer);
    const BuildingRegister& buildings = player.getBuildingRegister();
    const MapPoint hqPos = player.getHQPos();
    const SeaId seaId(1);
    const HarborId hbId(1);
    const MapPoint hbPos = world.getHarborPoint(hbId);
    BOOST_TEST_REQUIRE(world.calcDistance(hqPos, hbPos) < HQ_RADIUS);

    auto* harbor = dynamic_cast<nobHarborBuilding*>(
      BuildingFactory::createBuilding(world, BuildingType::HarborBuilding, hbPos, curPlayer, Nation::Romans));
    BOOST_TEST_REQUIRE(harbor);
    BOOST_TEST_REQUIRE(world.isHarborAtSea(hbId, seaId));
    BOOST_TEST_REQUIRE(buildings.getHarbors().size() == 1u); //-V807
    BOOST_TEST_REQUIRE(buildings.getHarbors().front() == harbor);
    // A harbor is also a storehouse
    BOOST_TEST_REQUIRE(buildings.getStorehouses().size() == 2u);
    BOOST_TEST_REQUIRE(buildings.getHarbors().back() == harbor);
    BOOST_TEST_REQUIRE(world.getNode(MapPoint(0, 0)).seaId == seaId);
    BOOST_TEST_REQUIRE(world.getSeaId(hbId, Direction::NorthEast) == seaId);

    const std::vector<Direction> road = findRoadPath(world.getNeighbour(hqPos, Direction::SouthEast),
                                                     world.getNeighbour(hbPos, Direction::SouthEast), world);
    BOOST_TEST_REQUIRE(!road.empty());
}

BOOST_FIXTURE_TEST_CASE(ShipConnections, SmallSeaWorld)
{
    unsigned curPlayer = 0;
    const auto createHarbor = [this, &curPlayer](HarborId hbId) -> nobHarborBuilding& {
        MapPoint hbPos = world.getHarborPoint(hbId);
        auto* harbor = static_cast<nobHarborBuilding*>(
          BuildingFactory::createBuilding(world, BuildingType::HarborBuilding, hbPos, curPlayer, Nation::Romans));
        BOOST_TEST_REQUIRE(harbor);
        return *harbor;
    };
    /* Layout of harbors (1 inner + 1 outer sea)
     *       1
     *       2
     * 3  4      5  6
     *       7
     *       8
     */
    // I.e.:
    constexpr SeaId sea1(1);
    constexpr SeaId sea2(2);
    BOOST_TEST(world.isHarborAtSea(HarborId(1), sea1));
    BOOST_TEST(world.isHarborAtSea(HarborId(3), sea1));
    BOOST_TEST(world.isHarborAtSea(HarborId(6), sea1));
    BOOST_TEST(world.isHarborAtSea(HarborId(8), sea1));

    BOOST_TEST(world.isHarborAtSea(HarborId(2), sea2));
    BOOST_TEST(world.isHarborAtSea(HarborId(4), sea2));
    BOOST_TEST(world.isHarborAtSea(HarborId(5), sea2));
    BOOST_TEST(world.isHarborAtSea(HarborId(7), sea2));

    const auto& hb1 = createHarbor(HarborId(1));
    // No other harbor
    BOOST_TEST(hb1.getShipConnections().empty());
    const auto& hb2 = createHarbor(HarborId(2));
    // Different seas
    BOOST_TEST(hb1.getShipConnections().empty());
    BOOST_TEST(hb2.getShipConnections().empty());
    using harbors_t = std::set<const noRoadNode*>;
    // 3 and 1 share sea
    const auto& hb3 = createHarbor(HarborId(3));
    BOOST_TEST(toHarbors(hb1.getShipConnections()) == harbors_t{&hb3});
    BOOST_TEST(hb2.getShipConnections().empty());
    BOOST_TEST(toHarbors(hb3.getShipConnections()) == harbors_t{&hb1});
    // 2,4,5 share sea
    const auto& hb4 = createHarbor(HarborId(4));
    const auto& hb5 = createHarbor(HarborId(5));
    BOOST_TEST(toHarbors(hb1.getShipConnections()) == harbors_t{&hb3});
    BOOST_TEST(toHarbors(hb2.getShipConnections()) == (harbors_t{&hb4, &hb5}));
    BOOST_TEST(toHarbors(hb3.getShipConnections()) == harbors_t{&hb1});
    BOOST_TEST(toHarbors(hb4.getShipConnections()) == (harbors_t{&hb2, &hb5}));
    BOOST_TEST(toHarbors(hb5.getShipConnections()) == (harbors_t{&hb2, &hb4}));
}

BOOST_FIXTURE_TEST_CASE(ShipBuilding, SeaWorldWithGCExecution<>)
{
    addStartResources();
    initGameRNG();

    const GamePlayer& player = world.getPlayer(curPlayer);
    const MapPoint hqPos = player.getHQPos();
    const MapPoint hqFlagPos = world.getNeighbour(hqPos, Direction::SouthEast);
    const HarborId hbId(1);
    const MapPoint hbPos = world.getHarborPoint(hbId);
    const MapPoint shipyardPos(hqPos.x + 3, hqPos.y - 5);

    auto* harbor = dynamic_cast<nobHarborBuilding*>(
      BuildingFactory::createBuilding(world, BuildingType::HarborBuilding, hbPos, curPlayer, Nation::Romans));
    BOOST_TEST_REQUIRE(harbor);
    std::vector<Direction> road = findRoadPath(hqFlagPos, world.getNeighbour(hbPos, Direction::SouthEast), world);
    BOOST_TEST_REQUIRE(!road.empty());
    this->BuildRoad(hqFlagPos, false, road);
    MapPoint curPt = hqFlagPos;
    for(auto i : road)
    {
        curPt = world.getNeighbour(curPt, i);
        this->SetFlag(curPt);
    }
    BOOST_TEST_REQUIRE(world.getBQ(shipyardPos, curPlayer) == BuildingQuality::Castle);
    auto* shipYard = dynamic_cast<nobShipYard*>(
      BuildingFactory::createBuilding(world, BuildingType::Shipyard, shipyardPos, curPlayer, Nation::Romans));
    BOOST_TEST_REQUIRE(shipYard);
    road = findRoadPath(hqFlagPos, world.getNeighbour(shipyardPos, Direction::SouthEast), world);
    BOOST_TEST_REQUIRE(!road.empty());
    this->BuildRoad(hqFlagPos, false, road);
    BOOST_TEST_REQUIRE(shipYard->getMode() == nobShipYard::Mode::Boats); //-V522
    this->SetShipYardMode(shipyardPos, false);
    BOOST_TEST_REQUIRE(shipYard->getMode() == nobShipYard::Mode::Boats);
    this->SetShipYardMode(shipyardPos, true);
    BOOST_TEST_REQUIRE(shipYard->getMode() == nobShipYard::Mode::Ships);
    this->SetShipYardMode(shipyardPos, true);
    BOOST_TEST_REQUIRE(shipYard->getMode() == nobShipYard::Mode::Ships);
    this->SetShipYardMode(shipyardPos, false);
    BOOST_TEST_REQUIRE(shipYard->getMode() == nobShipYard::Mode::Boats);
    this->SetShipYardMode(shipyardPos, true);
    BOOST_TEST_REQUIRE(shipYard->getMode() == nobShipYard::Mode::Ships);

    world.getPostMgr().addPostBox(curPlayer);
    PostBox& postBox = *world.getPostMgr().getPostBox(curPlayer);
    postBox.clear();
    // Ship building takes 10 steps with ~500 GFs each. +600 GF to let wares and people reach the site
    RTTR_EXEC_TILL(5600, postBox.getNumMsgs() > 0);
    // There should be a msg telling the player about the new ship
    BOOST_TEST_REQUIRE(postBox.getNumMsgs() == 1u);
    const auto* msg = dynamic_cast<const ShipPostMsg*>(postBox.getMsg(0));
    BOOST_TEST_REQUIRE(msg);
    BOOST_TEST_REQUIRE(player.getNumShips() == 1u);
    BOOST_TEST_REQUIRE(player.getShips().size() == 1u);
    noShip* ship = player.getShipByID(0);
    BOOST_TEST_REQUIRE(ship);
    BOOST_TEST_REQUIRE(player.getShipID(*ship) == 0u);
}

template<unsigned T_numPlayers = 3, unsigned T_hbId = 1, unsigned T_width = SeaWorldDefault::width,
         unsigned T_height = SeaWorldDefault::height>
struct ShipReadyFixture : public SeaWorldWithGCExecution<T_numPlayers, T_width, T_height>
{
    using Parent = SeaWorldWithGCExecution<T_numPlayers, T_width, T_height>;
    using Parent::curPlayer;
    using Parent::world;

    PostBox* postBox;
    ShipReadyFixture()
    {
        GamePlayer& player = world.getPlayer(curPlayer);
        const MapPoint hqPos = player.getHQPos();
        const MapPoint hqFlagPos = world.getNeighbour(hqPos, Direction::SouthEast);
        const MapPoint hbPos = world.getHarborPoint(HarborId(T_hbId));
        world.getPostMgr().addPostBox(curPlayer);
        postBox = world.getPostMgr().getPostBox(curPlayer);

        auto* harbor = dynamic_cast<nobHarborBuilding*>(
          BuildingFactory::createBuilding(world, BuildingType::HarborBuilding, hbPos, curPlayer, Nation::Romans));
        BOOST_TEST_REQUIRE(harbor);
        world.recalcBQAroundPointBig(hbPos);
        std::vector<Direction> road = findRoadPath(hqFlagPos, world.getNeighbour(hbPos, Direction::SouthEast), world);
        BOOST_TEST_REQUIRE(!road.empty());
        this->BuildRoad(hqFlagPos, false, road);
        MapPoint curPt = hqFlagPos;
        for(auto& i : road)
        {
            curPt = world.getNeighbour(curPt, i);
            this->SetFlag(curPt);
        }

        MapPoint shipPos(hbPos.x, hbPos.y - 3);
        if(!world.isSeaPoint(shipPos))
            shipPos.y += 6;
        BOOST_TEST_REQUIRE(world.isSeaPoint(shipPos));
        auto& ship = world.addFigure(shipPos, std::make_unique<noShip>(shipPos, curPlayer));
        player.registerShip(ship);

        BOOST_TEST_REQUIRE(player.getNumShips() == 1u);
        postBox->clear();
        initGameRNG();
    }

    ShipDirection getShipDir(const noShip& ship, HarborId targetHbId) const
    {
        for(const auto dir : helpers::enumRange<ShipDirection>())
        {
            if(world.getNextFreeHarborPoint(ship.getPos(), ship.getCurrentHarbor(), dir, ship.getPlayerId())
               == targetHbId)
                return dir;
        }
        BOOST_TEST_FAIL("No dir found");                    // LCOV_EXCL_LINE
        BOOST_UNREACHABLE_RETURN(ShipDirection::NorthWest); // LCOV_EXCL_LINE
    }
};

BOOST_FIXTURE_TEST_CASE(ExplorationExpedition, ShipReadyFixture<>)
{
    curPlayer = 0;
    addStartResources();
    const GamePlayer& player = world.getPlayer(curPlayer);
    const noShip& ship = ensureNonNull(player.getShipByID(0));
    const nobHarborBuilding& harbor = *player.getBuildingRegister().getHarbors().front();
    const MapPoint hbPos = harbor.getPos();
    const HarborId hbId = world.getHarborPointID(hbPos);
    BOOST_TEST_REQUIRE(ship.isIdling());
    BOOST_TEST_REQUIRE(!harbor.isExplorationExpeditionActive());
    this->StartStopExplorationExpedition(hbPos, true);
    BOOST_TEST_REQUIRE(harbor.isExplorationExpeditionActive());
    // Expedition not ready, ship still idling
    BOOST_TEST_REQUIRE(ship.isIdling());

    // Wait till scouts arrive
    RTTR_EXEC_TILL(380, !ship.isIdling());
    BOOST_TEST_REQUIRE(ship.isGoingToHarbor(harbor));
    BOOST_TEST_REQUIRE(ship.getTargetHarbor() == hbId);
    BOOST_TEST_REQUIRE(player.getShipsToHarbor(harbor) == 1u);

    // No available scouts
    BOOST_TEST_REQUIRE(harbor.getNumRealFigures(Job::Scout) == 0u);
    // Stop it
    this->StartStopExplorationExpedition(hbPos, true);
    BOOST_TEST_REQUIRE(harbor.isExplorationExpeditionActive());
    this->StartStopExplorationExpedition(hbPos, false);
    BOOST_TEST_REQUIRE(!harbor.isExplorationExpeditionActive());
    this->StartStopExplorationExpedition(hbPos, false);
    BOOST_TEST_REQUIRE(!harbor.isExplorationExpeditionActive());
    // Scouts available again
    BOOST_TEST_REQUIRE(harbor.getNumRealFigures(Job::Scout) == 3u);

    // Let ship arrive
    RTTR_EXEC_TILL(180, ship.isIdling());
    BOOST_TEST_REQUIRE(!ship.isGoingToHarbor(harbor));
    BOOST_TEST_REQUIRE(player.getShipsToHarbor(harbor) == 0u);
    BOOST_TEST_REQUIRE(!ship.getTargetHarbor());
    BOOST_TEST_REQUIRE(!ship.getHomeHarbor());

    // We want the ship to only scout unexplored harbors, so set all but one to visible
    world.getNodeWriteable(world.getHarborPoint(HarborId(6))).fow[curPlayer].visibility = Visibility::Visible; //-V807
    // Team visibility, so set one to own team
    world.getPlayer(curPlayer).team = Team::Team1;
    world.getPlayer(1).team = Team::Team1;
    world.getPlayer(curPlayer).makeStartPacts();
    world.getPlayer(1).makeStartPacts();
    world.getNodeWriteable(world.getHarborPoint(HarborId(3))).fow[1].visibility = Visibility::Visible;
    HarborId targetHbId(8);

    // Start again (everything is here)
    this->StartStopExplorationExpedition(hbPos, true);
    // ...so we can start right now
    BOOST_TEST_REQUIRE(ship.isOnExplorationExpedition());
    // Load and start
    RTTR_SKIP_GFS(202);
    BOOST_TEST_REQUIRE(ship.getHomeHarbor() == hbId);
    BOOST_TEST_REQUIRE(ship.getTargetHarbor() == targetHbId);

    unsigned distance = world.calcDistance(hbPos, world.getHarborPoint(targetHbId));
    // Let the ship scout the harbor
    RTTR_EXEC_TILL(distance * 2 * 20, !ship.isMoving());
    BOOST_TEST_REQUIRE(ship.isOnExplorationExpedition());
    BOOST_TEST_REQUIRE(world.calcDistance(world.getHarborPoint(targetHbId), ship.getPos()) <= 2u);
    // Now the ship waits and will select the next harbor. We allow another one:
    HarborId nextHbId(6);
    world.getNodeWriteable(world.getHarborPoint(nextHbId)).fow[curPlayer].visibility = Visibility::FogOfWar;
    RTTR_EXEC_TILL(350, ship.isMoving());
    BOOST_TEST_REQUIRE(ship.getHomeHarbor() == hbId);
    BOOST_TEST_REQUIRE(ship.getTargetHarbor() == nextHbId);
    distance = world.calcDistance(ship.getPos(), world.getHarborPoint(nextHbId));
    // Let the ship scout the harbor
    RTTR_EXEC_TILL(distance * 2 * 20, !ship.isMoving());
    BOOST_TEST_REQUIRE(ship.isOnExplorationExpedition());
    BOOST_TEST_REQUIRE(world.calcDistance(world.getHarborPoint(nextHbId), ship.getPos()) <= 2u);

    // Now disallow the first harbor so ship returns home
    world.getNodeWriteable(world.getHarborPoint(targetHbId)).fow[curPlayer].visibility = Visibility::Visible;

    RTTR_EXEC_TILL(350, ship.isMoving());
    BOOST_TEST_REQUIRE(ship.getHomeHarbor() == hbId);
    BOOST_TEST_REQUIRE(ship.getTargetHarbor() == hbId);

    distance = world.calcDistance(ship.getPos(), world.getHarborPoint(hbId));
    // And at some time it should return home
    RTTR_EXEC_TILL(distance * 2 * 20 + 200, ship.isIdling());
    const SeaId seaId(1);
    BOOST_TEST_REQUIRE(ship.getSeaID() == seaId);
    BOOST_TEST_REQUIRE(ship.getPos() == world.getCoastalPoint(hbId, seaId));

    // Now try to start an expedition but all harbors are explored -> Load, Unload, Idle
    world.getNodeWriteable(world.getHarborPoint(nextHbId)).fow[curPlayer].visibility = Visibility::Visible;
    this->StartStopExplorationExpedition(hbPos, true);
    BOOST_TEST_REQUIRE(ship.isOnExplorationExpedition());
    RTTR_EXEC_TILL(2 * 200 + 5, ship.isIdling());
}

BOOST_FIXTURE_TEST_CASE(DestroyHomeOnExplExp, ShipReadyFixture<2>)
{
    addStartResources();
    curPlayer = 0;
    const GamePlayer& player = world.getPlayer(curPlayer);
    const noShip& ship = ensureNonNull(player.getShipByID(0));
    const nobHarborBuilding& harbor = *player.getBuildingRegister().getHarbors().front();
    const MapPoint hbPos = harbor.getPos();
    const HarborId hbId = world.getHarborPointID(hbPos);
    unsigned numScouts = player.getInventory()[Job::Scout]; //-V807
    BOOST_TEST_REQUIRE(ship.isIdling());

    // We want the ship to only scout unexplored harbors, so set all but one to visible
    world.getPlayer(curPlayer).team = Team::Team1;
    world.getPlayer(1).team = Team::Team1;
    world.getPlayer(curPlayer).makeStartPacts();
    world.getPlayer(1).makeStartPacts();

    world.getNodeWriteable(world.getHarborPoint(HarborId(6))).fow[1].visibility = Visibility::Visible;
    world.getNodeWriteable(world.getHarborPoint(HarborId(3))).fow[1].visibility = Visibility::Visible;
    HarborId targetHbId(8);
    this->StartStopExplorationExpedition(hbPos, true);

    // Start it
    RTTR_EXEC_TILL(600, ship.isOnExplorationExpedition() && ship.isMoving());
    // Incorporate recruitment
    BOOST_TEST_REQUIRE(player.getInventory()[Job::Scout] >= numScouts);
    numScouts = player.getInventory()[Job::Scout];

    BOOST_TEST_REQUIRE(ship.getHomeHarbor() == hbId);
    BOOST_TEST_REQUIRE(ship.getTargetHarbor() == targetHbId);

    // Run till ship is coming back
    RTTR_EXEC_TILL(1000, ship.getTargetHarbor() == hbId);
    // Avoid that it goes back to that point
    world.getNodeWriteable(world.getHarborPoint(targetHbId)).fow[1].visibility = Visibility::Visible;

    // Destroy home harbor
    world.destroyNO(hbPos);
    RTTR_EXEC_TILL(2000, ship.isLost());
    BOOST_TEST_REQUIRE(!ship.isMoving());

    MapPoint newHbPos = world.getHarborPoint(HarborId(6));
    auto* newHarbor = dynamic_cast<nobHarborBuilding*>(
      BuildingFactory::createBuilding(world, BuildingType::HarborBuilding, newHbPos, curPlayer, Nation::Romans));

    BOOST_TEST_REQUIRE(!ship.isLost());
    BOOST_TEST_REQUIRE(ship.isMoving());
    RTTR_EXEC_TILL(1200, ship.isIdling());
    BOOST_TEST(player.getInventory()[Job::Scout] == numScouts);
    BOOST_TEST(newHarbor->getNumRealFigures(Job::Scout) == newHarbor->getNumVisualFigures(Job::Scout)); //-V522
    BOOST_TEST(newHarbor->getNumRealFigures(Job::Scout)
                 + world.getSpecObj<nobBaseWarehouse>(player.getHQPos())->getNumRealFigures(Job::Scout)
               == numScouts);
}

BOOST_FIXTURE_TEST_CASE(Expedition, ShipReadyFixture<>)
{
    addStartResources();
    const GamePlayer& player = world.getPlayer(curPlayer);
    const noShip& ship = ensureNonNull(player.getShipByID(0));
    const nobHarborBuilding& harbor = *player.getBuildingRegister().getHarbors().front();
    const MapPoint hbPos = harbor.getPos();
    BOOST_TEST_REQUIRE(ship.isIdling());
    BOOST_TEST_REQUIRE(!harbor.isExpeditionActive());
    this->StartStopExpedition(hbPos, true);
    BOOST_TEST_REQUIRE(harbor.isExpeditionActive());
    // Expedition not ready, ship still idling
    BOOST_TEST_REQUIRE(ship.isIdling());

    // Wait till wares arrive
    RTTR_EXEC_TILL(3400, !ship.isIdling());
    // Expedition ready, ship ordered
    BOOST_TEST_REQUIRE(ship.isGoingToHarbor(harbor));
    BOOST_TEST_REQUIRE(player.getShipsToHarbor(harbor) == 1u);

    // No available boards
    BOOST_TEST_REQUIRE(harbor.getNumRealWares(GoodType::Boards) == 0u);
    // Stop it
    this->StartStopExpedition(hbPos, true);
    BOOST_TEST_REQUIRE(harbor.isExpeditionActive());
    this->StartStopExpedition(hbPos, false);
    BOOST_TEST_REQUIRE(!harbor.isExpeditionActive());
    this->StartStopExpedition(hbPos, false);
    BOOST_TEST_REQUIRE(!harbor.isExpeditionActive());
    // Boards available again
    BOOST_TEST_REQUIRE(harbor.getNumRealWares(GoodType::Boards) > 0u);

    // Let ship arrive
    RTTR_EXEC_TILL(180, ship.isIdling());
    BOOST_TEST_REQUIRE(!ship.isGoingToHarbor(harbor));
    BOOST_TEST_REQUIRE(player.getShipsToHarbor(harbor) == 0u);

    // Start again (everything is here)
    this->StartStopExpedition(hbPos, true);
    // ...so we can start right now
    BOOST_TEST_REQUIRE(ship.isOnExpedition());

    // Wait for ship to be "loaded"
    RTTR_EXEC_TILL(200, ship.isWaitingForExpeditionInstructions());
    // Ship should be waiting for expedition instructions (where to go) and player should have received a message
    BOOST_TEST_REQUIRE(ship.getCurrentHarbor() == harbor.getHarborPosID());
    BOOST_TEST_REQUIRE(postBox->getNumMsgs() == 1u);
    const auto* msg = dynamic_cast<const ShipPostMsg*>(postBox->getMsg(0));
    BOOST_TEST_REQUIRE(msg);
    BOOST_TEST_REQUIRE(msg->getPos() == ship.getPos()); //-V522

    // Harbor pos taken by other player
    this->travelToNextSpot(ShipDirection::SouthEast, player.getShipID(ship));
    BOOST_TEST_REQUIRE(ship.isWaitingForExpeditionInstructions());

    // Last free one (far south -> North is closer)
    this->travelToNextSpot(ShipDirection::North, player.getShipID(ship));
    BOOST_TEST_REQUIRE(!ship.isWaitingForExpeditionInstructions());
    BOOST_TEST_REQUIRE(ship.isMoving());

    unsigned gfsToDest;
    RTTR_EXEC_TILL_CT_GF(1000, ship.isWaitingForExpeditionInstructions(), gfsToDest);
    HarborId hbId(8);
    BOOST_TEST_REQUIRE(ship.getCurrentHarbor() == hbId);
    BOOST_TEST_REQUIRE(world.calcDistance(ship.getPos(), world.getHarborPoint(hbId)) == 1u);

    // Cancel expedition -> Ship is going back to harbor
    this->CancelExpedition(player.getShipID(ship));
    BOOST_TEST_REQUIRE(ship.isMoving());
    // Let ship arrive and unload
    RTTR_EXEC_TILL(gfsToDest + 300, ship.isIdling());

    // Start again (everything is here)
    this->StartStopExpedition(hbPos, true);
    BOOST_TEST_REQUIRE(ship.isOnExpedition());

    // Wait for ship to be "loaded"
    RTTR_EXEC_TILL(200, ship.isWaitingForExpeditionInstructions());
    BOOST_TEST_REQUIRE(ship.getCurrentHarbor() == harbor.getHarborPosID());

    // Try to found colony -> Fail
    this->foundColony(player.getShipID(ship));
    BOOST_TEST_REQUIRE(ship.isWaitingForExpeditionInstructions());
    // Go back to free spot
    this->travelToNextSpot(ShipDirection::North, player.getShipID(ship));
    BOOST_TEST_REQUIRE(!ship.isWaitingForExpeditionInstructions());
    for(unsigned gf = 0; gf < 2; gf++)
    {
        // Send commands that should be ignored as ship is not expecting them
        this->foundColony(player.getShipID(ship));
        BOOST_TEST_REQUIRE(ship.isMoving());
        this->travelToNextSpot(ShipDirection::South, player.getShipID(ship));
        this->CancelExpedition(player.getShipID(ship));
        BOOST_TEST_REQUIRE(ship.isMoving());
        this->em.executeNextGF();
    }
    // Go to destination
    postBox->clear();
    RTTR_SKIP_GFS(gfsToDest);
    BOOST_TEST_REQUIRE(ship.isWaitingForExpeditionInstructions());
    // This should again trigger a message
    msg = dynamic_cast<const ShipPostMsg*>(postBox->getMsg(0));
    BOOST_TEST_REQUIRE(msg);
    BOOST_TEST_REQUIRE(msg->getPos() == ship.getPos());
    // And now we can found a new colony
    this->foundColony(player.getShipID(ship));
    // Ship is free again
    BOOST_TEST_REQUIRE(ship.isIdling());
    const noBuildingSite* newHarbor = world.getSpecObj<noBuildingSite>(world.getHarborPoint(hbId));
    BOOST_TEST_REQUIRE(newHarbor);
    BOOST_TEST_REQUIRE(world.isHarborBuildingSiteFromSea(newHarbor));
    // And it should be completed after some time
    RTTR_EXEC_TILL(5000, player.getBuildingRegister().getHarbors().size() > 1); //-V807
    BOOST_TEST_REQUIRE(player.getBuildingRegister().getHarbors().size() == 2u);
}

using ShipReadyFixtureBig = ShipReadyFixture<1, 2, 64, 800>;

BOOST_FIXTURE_TEST_CASE(LongDistanceTravel, ShipReadyFixtureBig)
{
    const GamePlayer& player = world.getPlayer(curPlayer);
    const noShip& ship = ensureNonNull(player.getShipByID(0));
    nobHarborBuilding& harbor = *player.getBuildingRegister().getHarbors().front();
    const MapPoint hbPos = harbor.getPos();
    // Go to opposite one
    const HarborId targetHbId(7);
    // Make sure that the other harbor is far away
    BOOST_TEST_REQUIRE(world.getMinHarborDistance(harbor.getHarborPosID(), targetHbId) > 600u);
    // Add some scouts
    harbor.addToInventory(PeopleCounts::make(Job::Scout, 20), true);
    // We want the ship to only scout unexplored harbors, so set all but one to visible
    for(const auto i : helpers::idRange<HarborId>(world.getNumHarborPoints()))
        world.getNodeWriteable(world.getHarborPoint(i)).fow[curPlayer].visibility = Visibility::Visible;
    world.getNodeWriteable(world.getHarborPoint(targetHbId)).fow[curPlayer].visibility = Visibility::Invisible;
    // Start an exploration expedition
    this->StartStopExplorationExpedition(hbPos, true);
    BOOST_TEST_REQUIRE(harbor.isExplorationExpeditionActive());
    // Wait till ship has arrived and starts loading
    RTTR_EXEC_TILL(100, ship.isOnExplorationExpedition());
    // Wait till ship has loaded scouts
    RTTR_EXEC_TILL(200, ship.isMoving());
    BOOST_TEST_REQUIRE(ship.getTargetHarbor() == targetHbId);
}

namespace {
template<unsigned T_numPlayers = 2, unsigned T_width = SmallSeaWorldDefault<T_numPlayers>::width,
         unsigned T_height = SmallSeaWorldDefault<T_numPlayers>::height>
struct ShipAndHarborsReadyFixture :
    public WorldFixture<CreateWaterWorld, T_numPlayers, T_width, T_height>,
    public GCExecutor
{
public:
    using Parent = WorldFixture<CreateWaterWorld, T_numPlayers, T_width, T_height>;
    using Parent::world;

    GameWorld& getWorld() override { return world; }

    nobHarborBuilding& createHarbor(HarborId hbPosId)
    {
        MapPoint hbPos = world.getHarborPoint(hbPosId);
        auto* harbor = static_cast<nobHarborBuilding*>(
          BuildingFactory::createBuilding(world, BuildingType::HarborBuilding, hbPos, curPlayer, Nation::Romans));
        BOOST_TEST_REQUIRE(harbor);
        GoodsAndPeopleCounts goods;
        goods[GoodType::Wood] = 10;
        goods[Job::Woodcutter] = 10;
        harbor->addToInventory(goods, true);
        return *harbor;
    }

    ShipAndHarborsReadyFixture()
    {
        GamePlayer& player = world.getPlayer(curPlayer);
        createHarbor(HarborId(1));
        createHarbor(HarborId(2));

        MapPoint hbPos = world.getHarborPoint(HarborId(1));
        MapPoint shipPos = world.makeMapPoint(hbPos - Position(2, 0));
        BOOST_TEST_REQUIRE(world.isSeaPoint(shipPos));
        auto& ship = world.addFigure(shipPos, std::make_unique<noShip>(shipPos, curPlayer));
        player.registerShip(ship);

        BOOST_TEST_REQUIRE(player.getNumShips() == 1u);
    }
};

void destroyBldAndFire(GameWorldBase& world, const MapPoint& pos)
{
    world.destroyNO(pos);
    // Remove fire
    world.destroyNO(pos);
    // Remove burned wh if existing
    for(noBase& fig : world.getFigures(pos))
    {
        if(fig.getGOT() == GO_Type::Burnedwarehouse)
        {
            // Remove go-out event (not automatically done as the burned wh is never removed)
            const GameEvent* ev = static_cast<TestEventManager&>(world.getEvMgr()).getObjEvents(fig).front();
            world.getEvMgr().removeEvent(ev);
            world.removeFigure(pos, fig)->destroy();
            break;
        }
    }
}
} // namespace

BOOST_FIXTURE_TEST_CASE(harborDestroyed, ShipAndHarborsReadyFixture<1>)
{
    const GamePlayer& player = world.getPlayer(curPlayer);
    const noShip& ship = *player.getShipByID(0);
    constexpr HarborId hb1Id(1);
    constexpr HarborId hb2Id(2);
    constexpr HarborId hb3Id(3);
    const MapPoint hb1Pos = world.getHarborPoint(hb1Id);
    const MapPoint hb2Pos = world.getHarborPoint(hb2Id);
    const MapPoint hb3Pos = world.getHarborPoint(hb3Id);

    // Order goods
    SetInventorySetting(hb2Pos, GoodType::Wood, EInventorySetting::Collect);
    SetInventorySetting(hb2Pos, Job::Woodcutter, EInventorySetting::Collect);

    // Destroy home before load -> Abort after ship reaches harbor
    RTTR_EXEC_TILL(90, ship.isMoving());
    destroyBldAndFire(world, hb1Pos);
    RTTR_EXEC_TILL(10, !ship.isMoving());
    BOOST_TEST_REQUIRE(ship.isIdling());

    // Destroy home during load -> Continue
    createHarbor(hb1Id);
    // Just wait for re-order event and instantly go to loading as ship does not need to move
    RTTR_EXEC_TILL(90, ship.isLoading());
    destroyBldAndFire(world, hb1Pos);
    BOOST_TEST_REQUIRE(ship.isLoading());
    BOOST_TEST_REQUIRE(!ship.getHomeHarbor());
    RTTR_EXEC_TILL(300, ship.isUnloading());
    constexpr SeaId seaId(1);
    BOOST_TEST_REQUIRE(ship.getPos() == world.getCoastalPoint(hb2Id, seaId));
    RTTR_EXEC_TILL(200, ship.isIdling());

    // Destroy destination before load -> Abort after ship reaches harbor
    createHarbor(hb1Id);
    RTTR_EXEC_TILL(90, ship.isMoving());
    destroyBldAndFire(world, hb2Pos);
    RTTR_EXEC_TILL(200, !ship.isMoving());
    BOOST_TEST_REQUIRE(ship.isIdling());

    // Destroy destination during load -> Unload again
    createHarbor(hb2Id);
    // Order goods
    SetInventorySetting(hb2Pos, GoodType::Wood, EInventorySetting::Collect);
    SetInventorySetting(hb2Pos, Job::Woodcutter, EInventorySetting::Collect);
    RTTR_EXEC_TILL(300, ship.isLoading());
    destroyBldAndFire(world, hb2Pos);
    BOOST_TEST_REQUIRE(ship.isUnloading());
    RTTR_EXEC_TILL(200, ship.isIdling());

    // Destroy destination during driving -> Go back and unload
    createHarbor(hb2Id);
    // Order goods
    SetInventorySetting(hb2Pos, GoodType::Wood, EInventorySetting::Collect);
    SetInventorySetting(hb2Pos, Job::Woodcutter, EInventorySetting::Collect);
    RTTR_EXEC_TILL(300, ship.isLoading());
    RTTR_EXEC_TILL(200, ship.isMoving());
    BOOST_TEST_REQUIRE(ship.getHomeHarbor() == hb1Id);
    BOOST_TEST_REQUIRE(ship.getTargetHarbor() == hb2Id);
    destroyBldAndFire(world, hb2Pos);
    RTTR_EXEC_TILL(10, ship.getTargetHarbor() == hb1Id);
    RTTR_EXEC_TILL(20, ship.isUnloading());
    BOOST_TEST_REQUIRE(ship.getPos() == world.getCoastalPoint(hb1Id, seaId));
    RTTR_EXEC_TILL(200, ship.isIdling());

    // Destroy destination during unloading -> Go back and unload
    createHarbor(hb2Id);
    // Order goods
    SetInventorySetting(hb2Pos, GoodType::Wood, EInventorySetting::Collect);
    SetInventorySetting(hb2Pos, Job::Woodcutter, EInventorySetting::Collect);
    RTTR_EXEC_TILL(700, ship.isUnloading());
    BOOST_TEST_REQUIRE(ship.getHomeHarbor() == hb1Id);
    BOOST_TEST_REQUIRE(ship.getTargetHarbor() == hb2Id);
    destroyBldAndFire(world, hb2Pos);
    RTTR_EXEC_TILL(10, ship.getTargetHarbor() == hb1Id);
    RTTR_EXEC_TILL(200, ship.isUnloading());
    BOOST_TEST_REQUIRE(ship.getPos() == world.getCoastalPoint(hb1Id, seaId));
    RTTR_EXEC_TILL(200, ship.isIdling());

    // Destroy both during unloading -> Go to 3rd and unload
    createHarbor(hb2Id);
    createHarbor(hb3Id);
    // Order goods
    SetInventorySetting(hb2Pos, GoodType::Wood, EInventorySetting::Collect);
    SetInventorySetting(hb2Pos, Job::Woodcutter, EInventorySetting::Collect);
    RTTR_EXEC_TILL(700, ship.isUnloading());
    BOOST_TEST_REQUIRE(ship.getHomeHarbor() == hb1Id);
    BOOST_TEST_REQUIRE(ship.getTargetHarbor() == hb2Id);
    destroyBldAndFire(world, hb1Pos);
    destroyBldAndFire(world, hb2Pos);
    RTTR_EXEC_TILL(10, ship.getTargetHarbor() == HarborId(3));
    // Destroy last ->
    destroyBldAndFire(world, hb3Pos);
    RTTR_EXEC_TILL(10, ship.isLost());
    BOOST_TEST_REQUIRE(!ship.getHomeHarbor());
    BOOST_TEST_REQUIRE(!ship.getTargetHarbor());
    createHarbor(hb1Id);
    BOOST_TEST_REQUIRE(ship.isMoving());
    BOOST_TEST_REQUIRE(ship.getHomeHarbor() == hb1Id);
    BOOST_TEST_REQUIRE(ship.getTargetHarbor() == hb1Id);
}

// Dimensions must be large enough so path tolerances get too small
using ShipReadyFixtureLarger = ShipReadyFixture<1, 2, 90, 260>;
BOOST_FIXTURE_TEST_CASE(IncreasedPathLengthWhenHarborDestroyed, ShipReadyFixtureLarger)
{
    // Edge case: Path to harbor longer than any direct connection
    /*
     *     2
     *     W
     *    WLW
     *    WLW
     *   WWLWW
     * 4WLLLLLW5
     *   WWLWW
     *   WWLWW
     *     7
     */
    // Shortest path 4->5 is over south, ship might be between 2 & 4 => still finds path to 5
    constexpr HarborId hbIdTop(2);
    constexpr HarborId hbIdLeft(4);
    constexpr HarborId hbIdRight(5);
    constexpr HarborId hbIdBottom(7);
    const MapPoint hbTopPos = world.getHarborPoint(hbIdTop);
    const MapPoint hbLeftPos = world.getHarborPoint(hbIdLeft);
    const MapPoint hbRightPos = world.getHarborPoint(hbIdRight);
    const MapPoint hbBottomPos = world.getHarborPoint(hbIdBottom);
    // Sanity check expected geometry, ensured by fixture
    BOOST_TEST_REQUIRE(hbLeftPos.x < hbRightPos.x);
    BOOST_TEST_REQUIRE(hbLeftPos.y == hbRightPos.y);
    BOOST_TEST_REQUIRE(hbTopPos.y < hbLeftPos.y);
    BOOST_TEST_REQUIRE(hbLeftPos.y < hbBottomPos.y);
    const unsigned yDiff = hbLeftPos.y - hbTopPos.y;
    BOOST_TEST_REQUIRE(yDiff >= 4u * 3u); // So divisions below yield noticeable difference
    const auto t = getLandTerrain(world.getDescription(), ETerrain::Buildable);
    for(const auto y : helpers::range(hbLeftPos.y - yDiff * 3u / 4u, hbLeftPos.y + yDiff / 2u))
    {
        auto& node = world.getNodeWriteable(MapPoint(hbTopPos.x, y));
        node.t1 = node.t2 = t;
    }
    constexpr auto horStripHeight = 2u;
    // Horizontal land strip to avoid short cuts
    for(const auto y : helpers::range(hbLeftPos.y - horStripHeight, hbLeftPos.y + horStripHeight))
    {
        for(const auto x : helpers::range(hbLeftPos.x + 4, hbRightPos.x - 4))
        {
            auto& node = world.getNodeWriteable(MapPoint(x, y));
            node.t1 = node.t2 = t;
        }
    }
    MapLoader::initSeasAndHarbors(world);
    // Harbors unchanged
    BOOST_TEST_REQUIRE(world.getHarborPointID(hbTopPos) == hbIdTop);
    BOOST_TEST_REQUIRE(world.getHarborPointID(hbLeftPos) == hbIdLeft);
    BOOST_TEST_REQUIRE(world.getHarborPointID(hbRightPos) == hbIdRight);
    BOOST_TEST_REQUIRE(world.getHarborPointID(hbBottomPos) == hbIdBottom);

    const GamePlayer& player = world.getPlayer(curPlayer);
    const noShip& ship = ensureNonNull(player.getShipByID(0));
    const SeaId seaId = ship.getSeaID();

    // Start shipment to left harbor
    nobHarborBuilding& topHarbor = *player.getBuildingRegister().getHarbors().front();
    BuildingFactory::createBuilding(world, BuildingType::HarborBuilding, hbLeftPos, curPlayer, Nation::Romans);

    topHarbor.addToInventory(GoodCounts::make(GoodType::Wood, 10), true);
    SetInventorySetting(hbLeftPos, GoodType::Wood, EInventorySetting::Collect);

    RTTR_EXEC_TILL(90, ship.isLoading());
    BOOST_TEST_REQUIRE(ship.getPos() == world.getCoastalPoint(hbIdTop, seaId));
    RTTR_EXEC_TILL(400, ship.isMoving());
    BOOST_TEST_REQUIRE(ship.getTargetHarbor() == hbIdLeft);
    const auto leftCoastPt = world.getCoastalPoint(hbIdLeft, seaId);

    // Wait till ship is close to left harbor
    constexpr auto extraDist = 16u; // Choosen to be larger than a magic number used as tolerance
    RTTR_EXEC_TILL(2000, world.calcDistance(ship.getPos(), leftCoastPt) < extraDist * 2);

    // Destroy home so it cannot go back, then target harbor
    destroyBldAndFire(world, hbTopPos);
    destroyBldAndFire(world, hbLeftPos);
    RTTR_EXEC_TILL(10, ship.isLost());
    BOOST_TEST_REQUIRE(!ship.getHomeHarbor());
    BOOST_TEST_REQUIRE(!ship.getTargetHarbor());

    // Building harbor at right makes ship go there even though distance is (too) long
    unsigned len;
    BOOST_TEST_REQUIRE(
      world.findShipPath(ship.getPos(), world.getCoastalPoint(hbIdRight, seaId), unsigned(-1), nullptr, &len));
    const auto hbDistance = world.getMinHarborDistance(hbIdLeft, hbIdRight);
    // Reproducer requires the path to be longer than the direct distance and other connections
    BOOST_TEST_REQUIRE(len > hbDistance + extraDist);
    BOOST_TEST_REQUIRE(hbDistance > world.getMinHarborDistance(hbIdRight, hbIdTop));
    BOOST_TEST_REQUIRE(hbDistance > world.getMinHarborDistance(hbIdRight, hbIdBottom));
    BuildingFactory::createBuilding(world, BuildingType::HarborBuilding, hbRightPos, curPlayer, Nation::Romans);
    BOOST_TEST_REQUIRE(ship.isMoving());
    BOOST_TEST_REQUIRE(ship.getHomeHarbor() == hbIdRight);
    BOOST_TEST_REQUIRE(ship.getTargetHarbor() == hbIdRight);
}

struct MockWare : Ware
{
    static bool destroyed;
    MockWare(GoodType type, noBaseBuilding* goal, noRoadNode* location) : Ware(type, goal, location)
    {
        destroyed = false;
    }
    ~MockWare() { destroyed = true; }
};
bool MockWare::destroyed = false;

BOOST_FIXTURE_TEST_CASE(AddWareWithUnreachableGoalToHarbor, ShipAndHarborsReadyFixture<1>)
{
    // Recreate issue sensitive to timing:
    // 1. Ware almost at harbor flag and should be shipped -> will be carried into building
    // 2. Goal becomes unreachable (e.g. road removed)
    // 3. Ware reaches harbor and needs to be carried into a storehouse
    // 4. Harbor itself does not accept the ware so another storehouse must be found
    GamePlayer& player = world.getPlayer(curPlayer);
    const auto& harbors = player.getBuildingRegister().getHarbors();
    BOOST_TEST_REQUIRE(harbors.size() >= 2u);
    nobHarborBuilding& harbor1 = *harbors.front();
    nobHarborBuilding& harbor2 = **(++harbors.begin());
    auto* wh = static_cast<nobBaseWarehouse*>(BuildingFactory::createBuilding(
      world, BuildingType::Storehouse, harbor2.getPos() + MapPoint(2, 0), curPlayer, Nation::Romans));
    BOOST_TEST_REQUIRE(wh);
    buildRoadForBlds(harbor2.getPos(), wh->getPos());
    constexpr auto goodType = GoodType::Wood;

    // Sanity check: Move from harbor1 to wh (over harbor2)
    auto ware = std::make_unique<MockWare>(goodType, wh, &harbor1);
    auto* warePtr = ware.get();
    ware->carry(harbor1);
    auto numVisWaresBefore = harbor1.getNumVisualWares(goodType);
    auto numRealWaresBefore = harbor1.getNumRealWares(goodType);
    harbor1.addWare(std::move(ware));
    BOOST_TEST(harbor1.getNumVisualWares(goodType) == numVisWaresBefore + 1u);
    // Wares that will be moved out are only in visual count
    BOOST_TEST(harbor1.getNumRealWares(goodType) == numRealWaresBefore);
    BOOST_TEST_REQUIRE(!MockWare::destroyed);
    BOOST_TEST(warePtr->getGoal() == wh);
    BOOST_TEST(warePtr->getNextDir() == RoadPathDirection::Ship);

    // Add ware with unreachable goal -> Added to harbor
    // First fully disconnect 2nd harbor -> Only reachable via ship
    for(const auto d : helpers::enumRange<Direction>())
    {
        if(d != Direction::NorthWest)
            DestroyRoad(harbor2.getFlagPos(), d);
    }
    ware = std::make_unique<MockWare>(goodType, wh, &harbor1);
    ware->carry(harbor1);
    numVisWaresBefore = harbor1.getNumVisualWares(goodType);
    numRealWaresBefore = harbor1.getNumRealWares(goodType);
    harbor1.addWare(std::move(ware));
    BOOST_TEST(harbor1.getNumVisualWares(goodType) == numVisWaresBefore + 1u);
    BOOST_TEST(harbor1.getNumRealWares(goodType) == numRealWaresBefore + 1u);
    BOOST_TEST(MockWare::destroyed);

    // Same but disallow harbor as goal -> Find another storehouse
    SetInventorySetting(harbor1.getPos(), goodType, EInventorySetting::Stop);
    ware = std::make_unique<MockWare>(goodType, wh, &harbor1);
    ware->carry(harbor1);
    warePtr = ware.get();
    numVisWaresBefore = harbor1.getNumVisualWares(goodType);
    numRealWaresBefore = harbor1.getNumRealWares(goodType);
    harbor1.addWare(std::move(ware));
    BOOST_TEST(harbor1.getNumVisualWares(goodType) == numVisWaresBefore + 1u);
    BOOST_TEST(harbor1.getNumRealWares(goodType) == numRealWaresBefore);
    BOOST_TEST_REQUIRE(!MockWare::destroyed);
    BOOST_TEST(warePtr->getGoal() == &harbor2);

    // If no other storehouse is available take it anyway
    SetInventorySetting(harbor2.getPos(), goodType, EInventorySetting::Stop);
    ware = std::make_unique<MockWare>(goodType, wh, &harbor1);
    ware->carry(harbor1);
    numVisWaresBefore = harbor1.getNumVisualWares(goodType);
    numRealWaresBefore = harbor1.getNumRealWares(goodType);
    harbor1.addWare(std::move(ware));
    BOOST_TEST(harbor1.getNumVisualWares(goodType) == numVisWaresBefore + 1u);
    BOOST_TEST(harbor1.getNumRealWares(goodType) == numRealWaresBefore + 1u);
    BOOST_TEST(MockWare::destroyed);
}

BOOST_FIXTURE_TEST_CASE(GoToNeighborHarbor, ShipReadyFixture<1>)
{
    const GamePlayer& player = world.getPlayer(curPlayer);
    const noShip& ship = ensureNonNull(player.getShipByID(0));
    nobHarborBuilding& homeHarbor = *player.getBuildingRegister().getHarbors().front();
    const MapPoint homeHbPos = homeHarbor.getPos();
    GoodsAndPeopleCounts expWares;
    expWares[Job::Builder] = 1;
    expWares[GoodType::Boards] = 20;
    expWares[GoodType::Stones] = 20;
    homeHarbor.addToInventory(expWares, true);

    /* A ship might get stuck when targeting a harbor (2) SE of the current harbor (1): Issue #1784
       Harbors are at NE coast of island, (1) directly at sea, (2) one node inland:
      ________
      _____H1 C
      ______H2__
      ____________
     Coastal point of (1) is E, coastal point of (2) is NE -> Same point
    So going to that harbor involves no movement which breaks assumptions.
    */

    // Put the harbors up into the sea so we can control the coastal point
    const MapPoint harborPos = homeHbPos + MapPoint(7, -3);                       // (1)
    const MapPoint nbHbPos = world.getNeighbour(harborPos, Direction::SouthEast); // (2)
    const MapPoint otherHbPos = world.makeMapPoint(homeHbPos - Point(3, 0));      // Unrelated harbor
    const std::vector<MapPoint> harborPoints = {harborPos, nbHbPos, otherHbPos};
    for(const MapPoint p : harborPoints)
        world.getNodeWriteable(p).bq = BuildingQuality::Harbor;
    // These nodes and 3 left of it get land terrain (below)
    const std::array nodes{
      world.getNeighbour(world.getNeighbour(harborPos, Direction::NorthEast), Direction::NorthEast),
      world.getNeighbour(harborPos, Direction::NorthWest), harborPos, nbHbPos};
    for(auto p : nodes)
    {
        for([[maybe_unused]] auto i : helpers::range(2))
        {
            auto& node = world.getNodeWriteable(p);
            node.t1 = node.t2 = getLandTerrain(world.getDescription());
            p = world.getNeighbour(p, Direction::West);
        }
    }
    const auto coastPoint = world.getNeighbour(harborPos, Direction::East);
    // And the coastal point
    {
        auto& node = world.getNodeWriteable(world.getNeighbour(coastPoint, Direction::NorthWest));
        node.t1 = getLandTerrain(world.getDescription());
    }
    MapLoader::initSeasAndHarbors(world, harborPoints);

    const auto harborId = world.getHarborPointID(harborPos);
    const auto nbHbId = world.getHarborPointID(nbHbPos);
    BOOST_TEST_REQUIRE(harborId.isValid());
    BOOST_TEST_REQUIRE(nbHbId.isValid());
    const auto seaId = world.getSeaId(harborId, Direction::East);
    BOOST_TEST_REQUIRE(seaId.isValid());
    BOOST_TEST_REQUIRE(world.getCoastalPoint(harborId, seaId) == coastPoint);
    const auto nbSeaId = world.getSeaId(nbHbId, Direction::NorthEast);
    BOOST_TEST_REQUIRE(nbSeaId == seaId);
    BOOST_TEST_REQUIRE(world.getCoastalPoint(nbHbId, seaId) == coastPoint);

    this->StartStopExpedition(homeHbPos, true);
    BOOST_TEST_REQUIRE(homeHarbor.isExpeditionActive());
    // Wait till ship has loaded wares and is ready
    RTTR_EXEC_TILL(500, ship.isWaitingForExpeditionInstructions());

    this->travelToNextSpot(this->getShipDir(ship, harborId), player.getShipID(ship));
    BOOST_TEST_REQUIRE(!ship.isWaitingForExpeditionInstructions());
    BOOST_TEST_REQUIRE(ship.isMoving());
    BOOST_TEST_REQUIRE(ship.getTargetHarbor() == harborId);

    RTTR_EXEC_TILL(500, ship.isWaitingForExpeditionInstructions());
    BOOST_TEST_REQUIRE(ship.getPos() == coastPoint);

    this->travelToNextSpot(this->getShipDir(ship, nbHbId), player.getShipID(ship));
    BOOST_TEST_REQUIRE(ship.getTargetHarbor() == nbHbId);
    // Already there
    BOOST_TEST(ship.isWaitingForExpeditionInstructions());
    BOOST_TEST(ship.getPos() == coastPoint);

    // Can move
    const auto otherHarborId = world.getHarborPointID(otherHbPos);
    BOOST_TEST_REQUIRE(otherHarborId.isValid());
    // Precondition that any ship dir will be found
    BOOST_TEST_REQUIRE(world.isHarborAtSea(otherHarborId, seaId));
    this->travelToNextSpot(this->getShipDir(ship, otherHarborId), player.getShipID(ship));
    BOOST_TEST_REQUIRE(ship.getTargetHarbor() == otherHarborId);
    // Moving
    BOOST_TEST_REQUIRE(ship.isMoving());
}

// The ship waits at the home harbor first and needs a destination from the AI
BOOST_FIXTURE_TEST_CASE(AdvancedAIFoundsColony, ShipAndHarborsReadyFixture<2>)
{
    initGameRNG();
    // Free the other island
    const MapPoint islandPos = world.getPlayer(1).getHQPos();
    destroyBldAndFire(world, islandPos);
    BOOST_TEST_REQUIRE(world.getNode(islandPos).owner == 0u);

    const BuildingRegister& buildings = world.getPlayer(curPlayer).getBuildingRegister();
    GoodsAndPeopleCounts goods;
    goods[GoodType::Boards] = 200;
    goods[GoodType::Stones] = 200;
    goods[Job::Builder] = 5;
    for(nobHarborBuilding* harbor : buildings.getHarbors())
    {
        harbor->addToInventory(goods, true);
        // Creating the building directly doesn't do that
        world.recalcBQAroundPointBig(harbor->getPos());
    }

    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    bool isExpeditionActive = false;
    for(unsigned gf = 0; gf < 10000 && buildings.getHarbors().size() < 3u; gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
        // The harbor under construction is enough for the island
        const bool hasSite = helpers::containsIf(buildings.getBuildingSites(), [](const noBuildingSite* site) {
            return site->getBuildingType() == BuildingType::HarborBuilding;
        });
        isExpeditionActive |=
          hasSite && helpers::containsIf(buildings.getHarbors(), [](const nobHarborBuilding* harbor) {
              return harbor->isExpeditionActive();
          });
    }
    BOOST_TEST(!isExpeditionActive);
    BOOST_TEST(buildings.getHarbors().size() == 3u);
    BOOST_TEST(world.getNode(islandPos).owner == curPlayer + 1u);
}

// Conquered buildings on the enemy's island are cut off, only a harbor there can bring reinforcements
namespace {
/// We conquered a building on the island of the enemy, who keeps the other side of it
struct BridgeheadFixture : ShipAndHarborsReadyFixture<2>
{
    const MapPoint islandPos;
    nobMilitary* bridgehead;
    advai::AdvancedAIPlayer ai;

    explicit BridgeheadFixture(const bool isSplitByWater = false, const bool knowsEnemy = false)
        : islandPos(prepareIsland(isSplitByWater)), bridgehead(nullptr), ai(curPlayer, world, AI::Level::Hard)
    {
        initGameRNG();
        if(knowsEnemy)
            runUntil(50, [] { return false; });
        // Split the island: West is conquered, East belongs to the enemy
        occupy(world.makeMapPoint(islandPos + Position(5, 0)), BuildingType::Barracks, 1);
        destroyBldAndFire(world, islandPos);
        bridgehead = occupy(world.makeMapPoint(islandPos - Position(4, 0)), BuildingType::Watchtower, curPlayer);
        BOOST_TEST_REQUIRE(bridgehead->getNumTroops() == 1u);
        BOOST_TEST_REQUIRE(!world.getPlayer(1).isDefeated());

        GoodsAndPeopleCounts goods;
        goods[GoodType::Boards] = 200;
        goods[GoodType::Stones] = 200;
        goods[Job::Builder] = 5;
        goods[Job::Helper] = 50;
        goods[Job::Private] = 50;
        for(nobHarborBuilding* harbor : getHarbors())
        {
            harbor->addToInventory(goods, true);
            world.recalcBQAroundPointBig(harbor->getPos());
        }
    }

    MapPoint prepareIsland(const bool isSplitByWater)
    {
        const MapPoint hqPos = world.getPlayer(1).getHQPos();
        if(isSplitByWater)
        {
            const auto water = world.getNode(MapPoint(0, 0)).t1;
            for(const int x : {1, 2, 3})
            {
                for(int y = -10; y <= 10; ++y)
                {
                    MapNode& node = world.getNodeWriteable(world.makeMapPoint(hqPos + Position(x, y)));
                    node.t1 = node.t2 = water;
                }
            }
            BOOST_TEST_REQUIRE(MapLoader::initSeasAndHarbors(world));
            world.initAfterLoad();
        }
        return hqPos;
    }

    const std::list<nobHarborBuilding*>& getHarbors() const
    {
        return world.getPlayer(curPlayer).getBuildingRegister().getHarbors();
    }

    bool hasHarborOnIsland() const
    {
        return helpers::containsIf(getHarbors(), [&](const nobHarborBuilding* harbor) {
            return world.calcDistance(harbor->getPos(), islandPos) <= 8u;
        });
    }

    nobMilitary* occupy(const MapPoint pos, const BuildingType type, const unsigned char player,
                        const unsigned numSoldiers = 1, const unsigned rank = 0)
    {
        auto* bld =
          static_cast<nobMilitary*>(BuildingFactory::createBuilding(world, type, pos, player, Nation::Romans));
        for(unsigned i = 0; i < numSoldiers; i++)
        {
            auto& soldier = world.addFigure(pos, std::make_unique<nofPassiveSoldier>(pos, player, bld, bld, rank));
            world.getPlayer(player).increaseInventoryJob(soldier.getJobType(), 1);
            soldier.walkToGoal();
        }
        return bld;
    }

    template<class T_Predicate>
    void runUntil(unsigned maxGFs, T_Predicate&& predicate)
    {
        for(unsigned gf = 0; gf < maxGFs && !predicate(); gf++)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
        }
    }
};
} // namespace

BOOST_FIXTURE_TEST_CASE(AdvancedAISuppliesBridgehead, BridgeheadFixture)
{
    runUntil(30000, [&] { return bridgehead->getNumTroops() >= 3u; });
    BOOST_TEST(hasHarborOnIsland());
    BOOST_TEST(bridgehead->getNumTroops() >= 3u);
}

// A second conquered building is too close to the only harbor spot
BOOST_FIXTURE_TEST_CASE(AdvancedAIRemovesGarrisonBlockingHarborOfBridgehead, BridgeheadFixture)
{
    MapPoint spot = MapPoint::invalid();
    for(const HarborId harborId : helpers::idRange<HarborId>(world.getNumHarborPoints()))
    {
        if(world.calcDistance(world.getHarborPoint(harborId), islandPos) <= 8u
           && world.getNode(world.getHarborPoint(harborId)).owner == curPlayer + 1)
            spot = world.getHarborPoint(harborId);
    }
    BOOST_TEST_REQUIRE(spot.isValid());
    BOOST_TEST_REQUIRE(world.getBQ(spot, curPlayer) == BuildingQuality::Harbor);
    const std::vector<MapPoint> pts = world.getPointsInRadius(spot, 2);
    const auto itPos = helpers::findIf(pts, [&](const MapPoint pt) {
        return world.calcDistance(pt, spot) == 2 && canUseBq(world.getBQ(pt, curPlayer), BuildingQuality::Hut);
    });
    BOOST_TEST_REQUIRE((itPos != pts.end()));
    const MapPoint blockingPos = *itPos;
    occupy(blockingPos, BuildingType::Barracks, curPlayer);
    world.recalcBQAroundPointBig(blockingPos);
    BOOST_TEST_REQUIRE(world.getBQ(spot, curPlayer) != BuildingQuality::Harbor);

    runUntil(30000, [&] { return hasHarborOnIsland(); });
    BOOST_TEST(!world.getSpecObj<nobMilitary>(blockingPos));
    BOOST_TEST(hasHarborOnIsland());
}

// Soldiers waiting at the harbors for a target at the coast are needed next to the last enemy
BOOST_FIXTURE_TEST_CASE(AdvancedAISendsSoldiersFromCoastToFrontOverseas, BridgeheadFixture)
{
    runUntil(30000, [&] { return hasHarborOnIsland(); });
    BOOST_TEST_REQUIRE(hasHarborOnIsland());
    MapPoint enemyPos = MapPoint::invalid();
    for(const MapPoint pt : world.getPointsInRadius(bridgehead->getPos(), 17))
    {
        if(world.calcDistance(pt, bridgehead->getPos()) >= 11 && world.getNode(pt).bq >= BuildingQuality::Hut
           && world.findHumanPath(pt, bridgehead->getPos(), 25))
            enemyPos = pt;
    }
    BOOST_TEST_REQUIRE(enemyPos.isValid());
    // Strong enough to hold the building
    occupy(enemyPos, BuildingType::Barracks, curPlayer + 1, 2, 4);
    BOOST_TEST_REQUIRE((bridgehead->getFrontierDistance() == FrontierDistance::Near));
    constexpr unsigned coastSetting = 6;
    const GamePlayer& player = world.getPlayer(curPlayer);
    BOOST_TEST_REQUIRE(bridgehead->getNumTroops() < bridgehead->getMaxTroopsCt());
    runUntil(8000, [&] { return player.getMilitarySetting(coastSetting) == 0u; });
    BOOST_TEST_REQUIRE((bridgehead->getFrontierDistance() == FrontierDistance::Near));
    BOOST_TEST(player.getMilitarySetting(coastSetting) == 0u);

    // If there is no room left at the front, the others are more useful at the harbors than in the warehouse
    GoodsAndPeopleCounts army;
    army[Job::Private] = 60;
    world.getSpecObj<nobBaseWarehouse>(player.getHQPos())->addToInventory(army, true);
    runUntil(20000, [&] { return bridgehead->getNumTroops() == bridgehead->getMaxTroopsCt(); });
    BOOST_TEST_REQUIRE(bridgehead->getNumTroops() == bridgehead->getMaxTroopsCt());
    runUntil(4000, [&] { return player.getMilitarySetting(coastSetting) > 0u; });
    BOOST_TEST(player.getMilitarySetting(coastSetting) > 0u);
}

// But not if nobody can walk from there to the enemy
struct SplitIslandFixture : BridgeheadFixture
{
    SplitIslandFixture() : BridgeheadFixture(true) {}
};
BOOST_FIXTURE_TEST_CASE(AdvancedAIKeepsSoldiersAtCoastWithoutTargetOverseas, SplitIslandFixture)
{
    runUntil(30000, [&] { return hasHarborOnIsland(); });
    BOOST_TEST_REQUIRE(hasHarborOnIsland());
    runUntil(8000, [&] { return false; });
    BOOST_TEST_REQUIRE((bridgehead->getFrontierDistance() == FrontierDistance::Near));
    constexpr unsigned coastSetting = 6;
    BOOST_TEST(world.getPlayer(curPlayer).getMilitarySetting(coastSetting) > 0u);
}

// Without a harbor nobody can help a single soldier overseas. If the building is gone, the enemy returns to the coast
struct KnownEnemyFixture : BridgeheadFixture
{
    KnownEnemyFixture() : BridgeheadFixture(false, true) {}
};
BOOST_FIXTURE_TEST_CASE(AdvancedAIGivesUpStrandedGarrison, KnownEnemyFixture)
{
    ggs.setSelection(AddonId::SEA_ATTACK, 0);
    for(const HarborId harborId : helpers::idRange<HarborId>(world.getNumHarborPoints()))
    {
        const MapPoint spot = world.getHarborPoint(harborId);
        if(world.calcDistance(spot, islandPos) > 15)
            continue;
        // Too steep for a harbor
        world.getNodeWriteable(world.getNeighbour(spot, Direction::SouthEast)).altitude += 3;
        world.recalcBQAroundPointBig(spot);
        BOOST_TEST_REQUIRE((world.getBQ(spot, curPlayer) != BuildingQuality::Harbor));
    }
    const MapPoint pos = bridgehead->getPos();
    const auto isGivenUp = [&] { return !world.getSpecObj<nobMilitary>(pos); };
    runUntil(11000, isGivenUp);
    BOOST_TEST(!isGivenUp());
    runUntil(8000, isGivenUp);
    BOOST_TEST(isGivenUp());
}

// The enemy is too strong for the front overseas, but maybe not for more soldiers from the harbors
BOOST_FIXTURE_TEST_CASE(AdvancedAIKeepsSoldiersAtCoastIfFrontOverseasIsStuck, KnownEnemyFixture)
{
    ggs.setSelection(AddonId::SEA_ATTACK, 0);
    auto* enemy = world.getSpecObj<nobMilitary>(world.makeMapPoint(islandPos + Position(5, 0)));
    BOOST_TEST_REQUIRE(enemy);
    for(unsigned i = enemy->getNumTroops(); i < enemy->getMaxTroopsCt(); i++)
    {
        auto& soldier =
          world.addFigure(enemy->getPos(), std::make_unique<nofPassiveSoldier>(enemy->getPos(), 1, enemy, enemy, 4));
        world.getPlayer(1).increaseInventoryJob(soldier.getJobType(), 1);
        soldier.walkToGoal();
    }
    runUntil(30000, [&] { return hasHarborOnIsland(); });
    BOOST_TEST_REQUIRE(hasHarborOnIsland());
    constexpr unsigned coastSetting = 6;
    // Even without any success at the front it takes some time
    runUntil(7000, [&] { return false; });
    BOOST_TEST_REQUIRE((bridgehead->getFrontierDistance() == FrontierDistance::Near));
    BOOST_TEST(world.getPlayer(curPlayer).getMilitarySetting(coastSetting) > 0u);
}

// The harbors at the outer sea can't supply conquered land at the inner sea, so their expedition must not block the
// other
using TwoSeasFixture = SeaWorldWithGCExecution<3, 120, 120>;
BOOST_FIXTURE_TEST_CASE(AdvancedAIFoundsBridgeheadHarborFromTheRightSea, TwoSeasFixture)
{
    initGameRNG();
    const MapPoint conqueredPos = world.getPlayer(1).getHQPos();
    const std::array harborPoints{world.getHarborPoint(HarborId(1)), world.getHarborPoint(HarborId(2))};
    const MapPoint spot = world.getHarborPoint(HarborId(4));
    // Without the outer harbors on the left and right only the inner sea leads there
    for(const MapPoint outerSpot : {world.getHarborPoint(HarborId(3)), world.getHarborPoint(HarborId(6))})
    {
        for(const MapPoint pt : world.getPointsInRadiusWithCenter(outerSpot, 3))
        {
            MapNode& node = world.getNodeWriteable(pt);
            node.t1 = node.t2 = getLandTerrain(world.getDescription());
        }
    }
    BOOST_TEST_REQUIRE(MapLoader::initSeasAndHarbors(world));
    BOOST_TEST_REQUIRE(world.getNumHarborPoints() == 6u);

    destroyBldAndFire(world, conqueredPos);
    auto& garrison = static_cast<nobMilitary&>(
      *BuildingFactory::createBuilding(world, BuildingType::Watchtower, conqueredPos, curPlayer, Nation::Romans));
    auto& soldier = world.addFigure(
      conqueredPos, std::make_unique<nofPassiveSoldier>(conqueredPos, curPlayer, &garrison, &garrison, 0));
    GamePlayer& player = world.getPlayer(curPlayer);
    player.increaseInventoryJob(soldier.getJobType(), 1);
    soldier.walkToGoal();
    world.recalcBQAroundPointBig(spot);
    BOOST_TEST_REQUIRE(world.getBQ(spot, curPlayer) == BuildingQuality::Harbor);

    GoodsAndPeopleCounts goods;
    goods[GoodType::Boards] = 200;
    goods[GoodType::Stones] = 200;
    goods[Job::Builder] = 5;
    goods[Job::Helper] = 50;
    for(const unsigned i : helpers::range(2u))
    {
        auto& harbor = static_cast<nobHarborBuilding&>(*BuildingFactory::createBuilding(
          world, BuildingType::HarborBuilding, harborPoints[i], curPlayer, Nation::Romans));
        harbor.addToInventory(goods, true);
        world.recalcBQAroundPointBig(harborPoints[i]);
        const HarborId harborId(i + 1);
        SeaId seaId;
        for(const Direction dir : helpers::enumRange<Direction>())
            seaId = seaId ? seaId : world.getSeaId(harborId, dir);
        const MapPoint shipPos = world.getCoastalPoint(harborId, seaId);
        player.registerShip(world.addFigure(shipPos, std::make_unique<noShip>(shipPos, curPlayer)));
    }
    BOOST_TEST_REQUIRE(player.getShipByID(0)->getSeaID() != player.getShipByID(1)->getSeaID());

    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 10000 && !world.getSpecObj<nobHarborBuilding>(spot); gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST(world.getSpecObj<nobHarborBuilding>(spot));
}

// The enemy started at the outer sea, where the only ship is, but his last building is at the inner sea
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsShipyardAtSeaOfTarget, TwoSeasFixture)
{
    initGameRNG();
    ggs.setSelection(AddonId::SEA_ATTACK, 0);
    const MapPoint conqueredPos = world.getPlayer(2).getHQPos();
    const std::array harborPoints{world.getHarborPoint(HarborId(1)), world.getHarborPoint(HarborId(2))};
    for(const MapPoint landlockedSpot : {world.getHarborPoint(HarborId(4)), world.getHarborPoint(HarborId(6))})
    {
        for(const MapPoint pt : world.getPointsInRadiusWithCenter(landlockedSpot, 3))
        {
            MapNode& node = world.getNodeWriteable(pt);
            node.t1 = node.t2 = getLandTerrain(world.getDescription());
        }
    }
    // Nobody can walk from the start of the enemy to the inner sea
    const DescIdx<TerrainDesc> rock = world.getDescription().terrain.find(
      [](const TerrainDesc& desc) { return desc.kind != TerrainKind::Water && !desc.is(ETerrain::Walkable); });
    BOOST_TEST_REQUIRE(!!rock);
    const MapPoint enemyStart = world.getPlayer(1).getHQPos();
    for(const MapPoint pt : world.getPointsInRadius(enemyStart, 11))
    {
        if(world.calcDistance(pt, enemyStart) >= 10 && !world.isWaterPoint(pt))
        {
            MapNode& node = world.getNodeWriteable(pt);
            node.t1 = node.t2 = rock;
        }
    }
    BOOST_TEST_REQUIRE(MapLoader::initSeasAndHarbors(world));
    BOOST_TEST_REQUIRE(world.getNumHarborPoints() == 6u);
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto runUntil = [&](const unsigned maxGFs, const auto& condition) {
        for(unsigned gf = 0; gf < maxGFs && !condition(); gf++)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
        }
    };
    // The AI has to know where the enemy started
    runUntil(50, [] { return false; });
    destroyBldAndFire(world, conqueredPos);
    auto& garrison = static_cast<nobMilitary&>(
      *BuildingFactory::createBuilding(world, BuildingType::Barracks, conqueredPos, 1, Nation::Romans));
    auto& soldier =
      world.addFigure(conqueredPos, std::make_unique<nofPassiveSoldier>(conqueredPos, 1, &garrison, &garrison, 0));
    world.getPlayer(1).increaseInventoryJob(soldier.getJobType(), 1);
    soldier.walkToGoal();
    for(const MapPoint pt : world.getPointsInRadiusWithCenter(conqueredPos, 2))
        world.getNodeWriteable(pt).fow[curPlayer].visibility = Visibility::Visible;

    GoodsAndPeopleCounts goods;
    goods[GoodType::Boards] = 200;
    goods[GoodType::Stones] = 200;
    goods[Job::Builder] = 5;
    goods[Job::Helper] = 50;
    goods[Job::Private] = 20;
    GamePlayer& player = world.getPlayer(curPlayer);
    for(const MapPoint pt : harborPoints)
    {
        auto& harbor = static_cast<nobHarborBuilding&>(
          *BuildingFactory::createBuilding(world, BuildingType::HarborBuilding, pt, curPlayer, Nation::Romans));
        harbor.addToInventory(goods, true);
        world.recalcBQAroundPointBig(pt);
    }
    SeaId outerSea;
    for(const Direction dir : helpers::enumRange<Direction>())
        outerSea = outerSea ? outerSea : world.getSeaId(HarborId(1), dir);
    const MapPoint shipPos = world.getCoastalPoint(HarborId(1), outerSea);
    player.registerShip(world.addFigure(shipPos, std::make_unique<noShip>(shipPos, curPlayer)));

    // One shipyard is usually enough
    const MapPoint yardPos = world.makeMapPoint(harborPoints[0] + Position(4, 0));
    BuildingFactory::createBuilding(world, BuildingType::Shipyard, yardPos, curPlayer, Nation::Romans);
    world.recalcBQAroundPointBig(yardPos);

    const auto hasShipyardAtInnerSea = [&] {
        const auto isNear = [&](const noBaseBuilding* building) {
            return building->getBuildingType() == BuildingType::Shipyard
                   && world.calcDistance(building->getPos(), harborPoints[1]) <= 7;
        };
        const BuildingRegister& buildings = player.getBuildingRegister();
        return helpers::containsIf(buildings.getBuildingSites(), isNear)
               || helpers::containsIf(buildings.getBuildings(BuildingType::Shipyard), isNear);
    };
    runUntil(10000, hasShipyardAtInnerSea);
    BOOST_TEST(hasShipyardAtInnerSea());
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIGivesUpHinterlandForFrontOverseas, ShipAndHarborsReadyFixture<2>)
{
    initGameRNG();
    ggs.setSelection(AddonId::SEA_ATTACK, 0);
    const MapPoint islandPos = world.getPlayer(1).getHQPos();
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto runUntil = [&](const unsigned maxGFs, const auto& condition) {
        for(unsigned gf = 0; gf < maxGFs && !condition(); gf++)
        {
            em.executeNextGF();
            // The AI compares the strength with the help of the statistics
            if(gf % 750 == 0)
            {
                for(unsigned i = 0; i < world.getNumPlayers(); i++)
                    world.getPlayer(i).statisticStep();
            }
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
        }
    };
    // The AI has to know where the enemy started
    runUntil(50, [] { return false; });
    const auto occupy = [this](const MapPoint pos, const BuildingType type, const unsigned char player,
                               const unsigned numSoldiers) {
        auto* bld =
          static_cast<nobMilitary*>(BuildingFactory::createBuilding(world, type, pos, player, Nation::Romans));
        for(unsigned i = 0; i < numSoldiers; i++)
        {
            auto& soldier = world.addFigure(pos, std::make_unique<nofPassiveSoldier>(pos, player, bld, bld, 4));
            world.getPlayer(player).increaseInventoryJob(soldier.getJobType(), 1);
            soldier.walkToGoal();
        }
        bld->lookForEnemyBuildings();
    };
    occupy(world.makeMapPoint(islandPos + Position(5, 0)), BuildingType::Fortress, 1, 5);
    destroyBldAndFire(world, islandPos);
    occupy(world.makeMapPoint(islandPos - Position(4, 0)), BuildingType::Watchtower, curPlayer, 4);
    const GamePlayer& player = world.getPlayer(curPlayer);
    const BuildingRegister& buildings = player.getBuildingRegister();
    // The headquarters holds the same land
    const MapPoint homePos = world.makeMapPoint(player.getHQPos() + Position(3, 0));
    occupy(homePos, BuildingType::Barracks, curPlayer, 1);
    world.initAfterLoad();
    world.BuildRoad(curPlayer, false, world.getNeighbour(homePos, Direction::SouthEast),
                    std::vector<Direction>(3, Direction::West));
    BOOST_TEST_REQUIRE(world.getPointRoad(world.getNeighbour(homePos, Direction::SouthEast), Direction::West)
                       != PointRoad::None);

    GoodsAndPeopleCounts goods;
    goods[GoodType::Boards] = 200;
    goods[GoodType::Stones] = 200;
    goods[Job::Builder] = 5;
    goods[Job::Helper] = 50;
    goods[Job::Private] = 300;
    for(nobHarborBuilding* harbor : buildings.getHarbors())
        harbor->addToInventory(goods, true);
    // With so few soldiers the enemy won't land although there is a harbor
    MapPoint enemyHarbor = MapPoint::invalid();
    for(const HarborId harborId : helpers::idRange<HarborId>(world.getNumHarborPoints()))
    {
        const MapPoint spot = world.getHarborPoint(harborId);
        if(world.getNode(spot).owner == 2)
            enemyHarbor = spot;
    }
    BOOST_TEST_REQUIRE(enemyHarbor.isValid());
    auto* harborOfEnemy = static_cast<nobHarborBuilding*>(
      BuildingFactory::createBuilding(world, BuildingType::HarborBuilding, enemyHarbor, 1, Nation::Romans));
    GoodsAndPeopleCounts defenders;
    defenders[Job::General] = 5;
    harborOfEnemy->addToInventory(defenders, true);

    const auto isGivenUp = [&] {
        return !helpers::containsIf(buildings.getMilitaryBuildings(),
                                    [&](const nobMilitary* bld) { return bld->getPos() == homePos; });
    };
    runUntil(30000, isGivenUp);
    BOOST_TEST_REQUIRE(!world.getPlayer(1).isDefeated());
    BOOST_TEST(world.getSpecObj<nobHarborBuilding>(enemyHarbor));
    BOOST_TEST(isGivenUp());
}

namespace {
struct GarrisonsAtHarborFixture : ShipAndHarborsReadyFixture<2>
{
    /// Does the AI give up one of the buildings with a single soldier if it can see an enemy building at the coast?
    bool givesUpGarrison(unsigned numSoldiersInTower, unsigned numDefenders);
    /// Military sites of the AI while it gathers soldiers and there is iron next to its land
    unsigned numSitesNextToIron = 0;
};

bool GarrisonsAtHarborFixture::givesUpGarrison(const unsigned numSoldiersInTower, const unsigned numDefenders)
{
    initGameRNG();
    ggs.setSelection(AddonId::SEA_ATTACK, 0);
    const GamePlayer& player = world.getPlayer(curPlayer);
    const BuildingRegister& buildings = player.getBuildingRegister();
    // More land next to the territory of the AI with a mountain in it
    constexpr unsigned kMountainRadius = 2;
    const auto land = world.getNode(player.getHQPos()).t1;
    const auto mountain = world.getDescription().terrain.find(
      [](const TerrainDesc& desc) { return desc.kind == TerrainKind::Mountain && desc.is(ETerrain::Mineable); });
    BOOST_TEST_REQUIRE(!!mountain);
    const MapPoint mountainPos = world.makeMapPoint(player.getHQPos() + Position(10, 10));
    for(const MapPoint pt : world.getPointsInRadiusWithCenter(mountainPos, 5))
    {
        const bool isMountain = world.calcDistance(pt, mountainPos) <= kMountainRadius;
        world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = isMountain ? mountain : land;
    }
    world.initAfterLoad();
    GoodsAndPeopleCounts goods;
    goods[GoodType::Boards] = 200;
    goods[GoodType::Stones] = 200;
    goods[Job::Builder] = 5;
    goods[Job::Helper] = 50;
    for(nobHarborBuilding* harbor : buildings.getHarbors())
        harbor->addToInventory(goods, true);
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto runUntil = [&](const unsigned maxGFs, const auto& condition) {
        for(unsigned gf = 0; gf < maxGFs && !condition(); gf++)
        {
            em.executeNextGF();
            // The AI compares the strength with the help of the statistics
            if(gf % 750 == 0)
            {
                for(unsigned i = 0; i < world.getNumPlayers(); i++)
                    world.getPlayer(i).statisticStep();
            }
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
        }
    };
    // The AI has to know where the enemy started
    runUntil(50, [] { return false; });
    const auto occupy = [this](const MapPoint pos, const BuildingType type, const unsigned char owner,
                               const unsigned numSoldiers, const unsigned char rank) {
        auto* bld = static_cast<nobMilitary*>(BuildingFactory::createBuilding(world, type, pos, owner, Nation::Romans));
        for(unsigned i = 0; i < numSoldiers; i++)
        {
            auto& soldier = world.addFigure(pos, std::make_unique<nofPassiveSoldier>(pos, owner, bld, bld, rank));
            world.getPlayer(owner).increaseInventoryJob(soldier.getJobType(), 1);
            soldier.walkToGoal();
        }
        return bld;
    };
    std::vector<MapPoint> garrisons;
    for(const int x : {-4, -2, 2, 4})
    {
        garrisons.push_back(world.makeMapPoint(player.getHQPos() + Position(x, 0)));
        occupy(garrisons.back(), BuildingType::Barracks, curPlayer, 1, 4);
    }
    // Only these soldiers can take part in the first attack
    const auto* tower = occupy(world.makeMapPoint(player.getHQPos() + Position(0, -4)), BuildingType::Watchtower,
                               curPlayer, numSoldiersInTower, 4);
    // The headquarters of the enemy is too strong, but not the building next to it
    GoodsAndPeopleCounts defenders;
    defenders[Job::General] = numDefenders;
    world.getSpecObj<nobBaseWarehouse>(world.getPlayer(1).getHQPos())->addToInventory(defenders, true);
    const MapPoint target = world.makeMapPoint(world.getPlayer(1).getHQPos() - Position(4, 0));
    occupy(target, BuildingType::Barracks, 1, 1, 0);
    for(const MapPoint pt : world.getPointsInRadiusWithCenter(target, 2))
        world.getNodeWriteable(pt).fow[curPlayer].visibility = Visibility::Visible;
    world.initAfterLoad();
    // One road along the flags of all buildings
    const MapPoint firstFlag = world.getNeighbour(garrisons.front(), Direction::SouthEast);
    const std::vector<Direction> route(2, Direction::East);
    for(const int x : {0, 2, 4, 6})
    {
        const MapPoint start = world.makeMapPoint(firstFlag + Position(x, 0));
        world.BuildRoad(curPlayer, false, start, route);
    }
    BOOST_TEST_REQUIRE(world.getPointRoad(world.makeMapPoint(firstFlag + Position(6, 0)), Direction::East)
                       != PointRoad::None);
    const auto isAnyGivenUp = [&] {
        return helpers::containsIf(garrisons, [&](const MapPoint pos) { return !world.getSpecObj<nobMilitary>(pos); });
    };
    if(numSoldiersInTower > 1)
    {
        runUntil(2000, [&] { return tower->getNumTroops() < numSoldiersInTower; });
        BOOST_TEST_REQUIRE(tower->getNumTroops() < numSoldiersInTower);
        // The attack fails, so there is no front overseas which needs the soldiers
        destroyBldAndFire(world, target);
    } else
    {
        // Enough soldiers for an attack, but everywhere only one
        for(const int x : {-4, -2, 0, 2, 4})
            occupy(world.makeMapPoint(player.getHQPos() + Position(x, 3)), BuildingType::Barracks, curPlayer, 1, 4);
    }
    runUntil(20000, isAnyGivenUp);
    for(const MapPoint pt : world.getPointsInRadiusWithCenter(mountainPos, kMountainRadius))
        world.setResource(pt, Resource(ResourceType::Iron, 7));
    // With fewer buildings left there are enough soldiers for new ones
    runUntil(1500, [] { return false; });
    numSitesNextToIron = helpers::countIf(buildings.getBuildingSites(), [](const noBuildingSite* site) {
        return BuildingProperties::isMilitary(site->getBuildingType());
    });
    return isAnyGivenUp();
}
} // namespace

// With a single soldier in each building nobody can go aboard, however strong the army is
BOOST_FIXTURE_TEST_CASE(AdvancedAIGathersSoldiersForLanding, GarrisonsAtHarborFixture)
{
    BOOST_TEST(givesUpGarrison(4, 5));
}

// That is also the case before the very first attack
BOOST_FIXTURE_TEST_CASE(AdvancedAIGathersSoldiersForFirstLanding, GarrisonsAtHarborFixture)
{
    BOOST_TEST(givesUpGarrison(1, 5));
    // New buildings would take the soldiers, even if they claim the only iron
    BOOST_TEST(numSitesNextToIron == 0u);
}

using ShipReadyFixtureLongWay = ShipReadyFixture<2, 1, 100, 102>;

// Too far away for a road, although it is on the same land
BOOST_FIXTURE_TEST_CASE(AdvancedAISuppliesDistantGarrisonsOnItsLand, ShipReadyFixtureLongWay)
{
    const GamePlayer& player = world.getPlayer(curPlayer);
    const BuildingRegister& buildings = player.getBuildingRegister();
    const MapPoint spot = world.getHarborPoint(HarborId(3));
    const auto occupy = [this](const MapPoint pos, const BuildingType type, const unsigned char owner) {
        auto* bld = static_cast<nobMilitary*>(BuildingFactory::createBuilding(world, type, pos, owner, Nation::Romans));
        auto& soldier = world.addFigure(pos, std::make_unique<nofPassiveSoldier>(pos, owner, bld, bld, 0));
        world.getPlayer(owner).increaseInventoryJob(soldier.getJobType(), 1);
        soldier.walkToGoal();
        return bld;
    };
    // The enemy keeps a building nearby
    occupy(world.makeMapPoint(spot + Position(4, 14)), BuildingType::Barracks, 1);
    const MapPoint enemyHQPos = world.getPlayer(1).getHQPos();
    destroyBldAndFire(world, enemyHQPos);
    const nobMilitary* garrison =
      occupy(world.makeMapPoint(spot + Position(4, 4)), BuildingType::Watchtower, curPlayer);
    BOOST_TEST_REQUIRE(garrison->getNumTroops() == 1u);
    BOOST_TEST_REQUIRE(!world.getPlayer(1).isDefeated());

    GoodsAndPeopleCounts goods;
    goods[GoodType::Boards] = 200;
    goods[GoodType::Stones] = 200;
    goods[Job::Builder] = 5;
    goods[Job::Helper] = 50;
    goods[Job::Private] = 50;
    buildings.getHarbors().front()->addToInventory(goods, true);

    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 30000 && garrison->getNumTroops() < 3u; gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST(helpers::containsIf(buildings.getHarbors(),
                                   [&](const nobHarborBuilding* harbor) { return harbor->getPos() == spot; }));
    BOOST_TEST(garrison->getNumTroops() >= 3u);
}

// The harbor would order the missing scout from itself and wait forever
BOOST_FIXTURE_TEST_CASE(AdvancedAIExploresWithTooFewScoutsInHarbor, ShipReadyFixture<2>)
{
    ggs.setSelection(AddonId::SEA_ATTACK, 0);
    const GamePlayer& player = world.getPlayer(curPlayer);
    // Separate the land at the top with our HQ from the rest, so only ships reach the enemy
    const auto water = world.getNode(MapPoint(0, 0)).t1;
    for(const MapCoord y : {player.getHQPos().y + 10, player.getHQPos().y + 11, player.getHQPos().y + 12})
    {
        for(MapPoint pt(0, y); pt.x < world.getWidth(); ++pt.x)
            world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = water;
    }
    world.initAfterLoad();
    auto* harbor = player.getBuildingRegister().getHarbors().front();
    BOOST_TEST_REQUIRE(ggs.getNumScoutsExpedition() == 3u);
    GoodsAndPeopleCounts goods;
    goods[Job::Scout] = 2;
    harbor->addToInventory(goods, true);
    goods = GoodsAndPeopleCounts();
    goods[GoodType::Bow] = 1;
    goods[Job::Helper] = 50;
    world.getSpecObj<nobBaseWarehouse>(player.getHQPos())->addToInventory(goods, true);
    // Exploring is only useful if there is somebody who can attack
    for(const int x : {-6, 6})
    {
        const MapPoint milPos = world.makeMapPoint(harbor->getPos() + Position(x, 0));
        auto* bld = static_cast<nobMilitary*>(
          BuildingFactory::createBuilding(world, BuildingType::Watchtower, milPos, curPlayer, Nation::Romans));
        for(unsigned i = 0; i < 6; i++)
        {
            auto& soldier =
              world.addFigure(milPos, std::make_unique<nofPassiveSoldier>(milPos, curPlayer, bld, bld, 0));
            world.getPlayer(curPlayer).increaseInventoryJob(soldier.getJobType(), 1);
            soldier.walkToGoal();
        }
    }

    const noShip& ship = *player.getShipByID(0);
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 20000 && !ship.isOnExplorationExpedition(); gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST(ship.isOnExplorationExpedition());
}

namespace {
/// Only ships reach the enemy and there are soldiers and scouts at the harbor
struct SeaExplorationFixture : ShipReadyFixture<2>
{
    const GamePlayer& player;

    explicit SeaExplorationFixture(unsigned numScouts = 6) : player(world.getPlayer(curPlayer))
    {
        ggs.setSelection(AddonId::SEA_ATTACK, 0);
        // Separate the land at the top with our HQ from the rest
        const auto water = world.getNode(MapPoint(0, 0)).t1;
        for(const MapCoord y : {player.getHQPos().y + 10, player.getHQPos().y + 11, player.getHQPos().y + 12})
        {
            for(MapPoint pt(0, y); pt.x < world.getWidth(); ++pt.x)
                world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = water;
        }
        world.initAfterLoad();
        auto* harbor = player.getBuildingRegister().getHarbors().front();
        BOOST_TEST_REQUIRE(ggs.getNumScoutsExpedition() == 3u);
        GoodsAndPeopleCounts goods;
        goods[Job::Scout] = numScouts;
        harbor->addToInventory(goods, true);
        // Exploring is only useful if there is somebody who can attack
        for(const int x : {-6, 6})
        {
            const MapPoint milPos = world.makeMapPoint(harbor->getPos() + Position(x, 0));
            auto* bld = static_cast<nobMilitary*>(
              BuildingFactory::createBuilding(world, BuildingType::Watchtower, milPos, curPlayer, Nation::Romans));
            for(unsigned i = 0; i < 6; i++)
            {
                auto& soldier =
                  world.addFigure(milPos, std::make_unique<nofPassiveSoldier>(milPos, curPlayer, bld, bld, 0));
                world.getPlayer(curPlayer).increaseInventoryJob(soldier.getJobType(), 1);
                soldier.walkToGoal();
            }
        }
    }

    noShip& addShip(const MapPoint pos)
    {
        auto& ship = world.addFigure(pos, std::make_unique<noShip>(pos, curPlayer));
        world.getPlayer(curPlayer).registerShip(ship);
        return ship;
    }

    template<class T_Predicate>
    void runUntil(unsigned maxGFs, T_Predicate&& predicate)
    {
        advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
        for(unsigned gf = 0; gf < maxGFs && !predicate(); gf++)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
        }
    }
};

struct SeaExplorationFewScoutsFixture : SeaExplorationFixture
{
    SeaExplorationFewScoutsFixture() : SeaExplorationFixture(2) {}
};
} // namespace

// One ship passes only a few harbors before it returns
BOOST_FIXTURE_TEST_CASE(AdvancedAIExploresWithSeveralShips, SeaExplorationFixture)
{
    const MapPoint shipPos = player.getShipByID(0)->getPos();
    while(player.getNumShips() < 8u)
        addShip(shipPos);

    const auto numExploring = [&]() {
        return std::count_if(player.getShips().begin(), player.getShips().end(),
                             [](const noShip* ship) { return ship->isOnExplorationExpedition(); });
    };
    runUntil(20000, [&] { return numExploring() >= 2; });
    BOOST_TEST(numExploring() == 2);
}

// Scouts skip visible harbor spots, but an idle ship doesn't see the buildings behind them
BOOST_FIXTURE_TEST_CASE(AdvancedAIRecallsShipsFromForeignCoast, SeaExplorationFixture)
{
    const SeaId seaId = player.getShipByID(0)->getSeaID();
    MapPoint coastPt;
    for(const HarborId harborId : helpers::idRange<HarborId>(world.getNumHarborPoints()))
    {
        if(world.getNode(world.getHarborPoint(harborId)).owner == 0 && world.isHarborAtSea(harborId, seaId))
            coastPt = world.getCoastalPoint(harborId, seaId);
    }
    BOOST_TEST_REQUIRE(coastPt.isValid());
    const noShip& ship = addShip(coastPt);
    // With a strong enemy there won't be an attack for which the ship is required
    GoodsAndPeopleCounts goods;
    goods[Job::General] = 100;
    for(unsigned i = 0; i < world.getNumPlayers(); i++)
    {
        if(i != curPlayer)
            world.getSpecObj<nobBaseWarehouse>(world.getPlayer(i).getHQPos())->addToInventory(goods, true);
    }
    RTTR_SKIP_GFS(6000);
    BOOST_TEST_REQUIRE(ship.isIdling());
    runUntil(3000, [&] { return !ship.isIdling(); });
    BOOST_TEST(!ship.isIdling());
}

// Same for a lookout tower which sees the harbor spot but not the enemy behind it
BOOST_FIXTURE_TEST_CASE(AdvancedAIGivesUpLookoutTowerHidingCoast, SeaExplorationFixture)
{
    const MapPoint enemyPos = world.getPlayer(curPlayer + 1).getHQPos();
    MapPoint spot = world.getHarborPoint(HarborId(1));
    for(const HarborId harborId : helpers::idRange<HarborId>(world.getNumHarborPoints()))
    {
        const MapPoint curSpot = world.getHarborPoint(harborId);
        if(world.calcDistance(curSpot, enemyPos) < world.calcDistance(spot, enemyPos))
            spot = curSpot;
    }
    MapPoint towerPos = MapPoint::invalid();
    for(const MapPoint pt : world.getPointsInRadius(spot, 18))
    {
        if(world.calcDistance(pt, enemyPos) >= 23 && world.getNode(pt).bq >= BuildingQuality::Hut)
            towerPos = pt;
    }
    BOOST_TEST_REQUIRE(towerPos.isValid());
    BuildingFactory::createBuilding(world, BuildingType::LookoutTower, towerPos, curPlayer, Nation::Romans);
    // Too strong for an attack when a ship passes by
    GoodsAndPeopleCounts goods;
    goods[Job::General] = 100;
    world.getSpecObj<nobBaseWarehouse>(enemyPos)->addToInventory(goods, true);
    // The whole map is visible at first
    ggs.exploration = Exploration::FogOfWar;
    world.getNodeWriteable(enemyPos).fow[curPlayer].visibility = Visibility::FogOfWar;
    const auto isGivenUp = [&] { return !world.getSpecObj<nobUsual>(towerPos); };
    BOOST_TEST_REQUIRE(!isGivenUp());
    runUntil(9000, isGivenUp);
    BOOST_TEST(isGivenUp());
}

// Only the ship at home gets the scouts, so they have to come back all at once
BOOST_FIXTURE_TEST_CASE(AdvancedAIRecallsAllShipsFromForeignCoast, SeaExplorationFixture)
{
    const SeaId seaId = player.getShipByID(0)->getSeaID();
    MapPoint coastPt;
    for(const HarborId harborId : helpers::idRange<HarborId>(world.getNumHarborPoints()))
    {
        if(world.getNode(world.getHarborPoint(harborId)).owner == 0 && world.isHarborAtSea(harborId, seaId))
            coastPt = world.getCoastalPoint(harborId, seaId);
    }
    BOOST_TEST_REQUIRE(coastPt.isValid());
    for(unsigned i = 0; i < 3; i++)
        addShip(coastPt);
    GoodsAndPeopleCounts goods;
    goods[GoodType::Boards] = 200;
    goods[GoodType::Stones] = 200;
    goods[Job::Builder] = 10;
    player.getBuildingRegister().getHarbors().front()->addToInventory(goods, true);
    // With a strong enemy there won't be an attack for which the ships are required
    goods = GoodsAndPeopleCounts();
    goods[Job::General] = 100;
    for(unsigned i = 0; i < world.getNumPlayers(); i++)
    {
        if(i != curPlayer)
            world.getSpecObj<nobBaseWarehouse>(world.getPlayer(i).getHQPos())->addToInventory(goods, true);
    }
    RTTR_SKIP_GFS(6000);
    const auto areBack = [&] {
        return !helpers::containsIf(player.getShips(), [&](const noShip* ship) { return ship->getPos() == coastPt; });
    };
    BOOST_TEST_REQUIRE(!areBack());
    // Later they leave for an attack anyway
    runUntil(5800, areBack);
    BOOST_TEST(areBack());
}

// The harbor orders the missing scout from itself and doesn't use any others which arrive later
BOOST_FIXTURE_TEST_CASE(AdvancedAIRestartsExplorationWaitingForScouts, SeaExplorationFewScoutsFixture)
{
    auto* harbor = player.getBuildingRegister().getHarbors().front();
    harbor->startExplorationExpedition();
    BOOST_TEST_REQUIRE(harbor->isExplorationExpeditionActive());
    GoodsAndPeopleCounts goods;
    goods[Job::Scout] = ggs.getNumScoutsExpedition();
    harbor->addToInventory(goods, true);
    BOOST_TEST_REQUIRE(!harbor->isExplorationExpeditionReady());

    const noShip& ship = *player.getShipByID(0);
    runUntil(5000, [&] { return ship.isOnExplorationExpedition(); });
    BOOST_TEST(ship.isOnExplorationExpedition());
}

// On an island without enemies new land with coal is worth more than soldiers guarding the old one
BOOST_FIXTURE_TEST_CASE(AdvancedAIExpandsToCoalOnItsIsland, SeaWorldWithGCExecution<2>)
{
    initGameRNG();
    ggs.setSelection(AddonId::SEA_ATTACK, 0);
    const MapPoint hqPos = world.getPlayer(curPlayer).getHQPos();
    // Separate the land at the top with our HQ from the rest
    const auto water = world.getNode(MapPoint(0, 0)).t1;
    for(const MapCoord y : {hqPos.y + 10, hqPos.y + 11, hqPos.y + 12})
    {
        for(MapPoint pt(0, y); pt.x < world.getWidth(); ++pt.x)
            world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = water;
    }
    const auto mountain = world.getDescription().terrain.find(
      [](const TerrainDesc& desc) { return desc.kind == TerrainKind::Mountain && desc.is(ETerrain::Mineable); });
    BOOST_TEST_REQUIRE(!!mountain);
    const std::vector<MapPoint> mountainPts =
      world.getPointsInRadiusWithCenter(world.makeMapPoint(hqPos + Position(14, 0)), 3);
    for(const MapPoint& pt : mountainPts)
        world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = mountain;
    world.initAfterLoad();

    GoodsAndPeopleCounts goods;
    goods[GoodType::Boards] = 200;
    goods[GoodType::Stones] = 200;
    goods[Job::Helper] = 50;
    goods[Job::Private] = 28;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    // Too many military buildings for the few soldiers
    for(const int x : {-20, -18, -16, -14, -12, -10})
    {
        for(const int y : {-5, -2, 1, 4})
        {
            BuildingFactory::createBuilding(world, BuildingType::Barracks, world.makeMapPoint(hqPos + Position(x, y)),
                                            curPlayer, Nation::Romans);
        }
    }
    BuildingFactory::createBuilding(world, BuildingType::Ironsmelter, world.makeMapPoint(hqPos + Position(-4, 0)),
                                    curPlayer, Nation::Romans);

    const BuildingRegister& buildings = world.getPlayer(curPlayer).getBuildingRegister();
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto addsMilitary = [&]() {
        for(unsigned gf = 0; gf < 3000; gf++)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
            if(helpers::containsIf(buildings.getBuildingSites(), [](const noBuildingSite* site) {
                   return BuildingProperties::isMilitary(site->getBuildingType());
               }))
                return true;
        }
        return false;
    };
    BOOST_TEST(!addsMilitary());
    for(const MapPoint& pt : mountainPts)
        world.setResource(pt, Resource(ResourceType::Coal, 7));
    BOOST_TEST(addsMilitary());
}

// The only way from the harbor to the road network ends at the flag of a military building
BOOST_FIXTURE_TEST_CASE(AdvancedAIConnectsHarborToMilitaryFlag, SeaWorldWithGCExecution<2>)
{
    initGameRNG();
    ggs.setSelection(AddonId::SEA_ATTACK, 0);
    const MapPoint hqPos = world.getPlayer(curPlayer).getHQPos();
    const MapPoint hqFlagPos = world.getNeighbour(hqPos, Direction::SouthEast);
    const MapPoint harborPos = world.getHarborPoint(HarborId(2));
    BOOST_TEST_REQUIRE(harborPos.y > hqFlagPos.y + 3);

    // A short road without space for further flags leads to the military building
    const std::vector<Direction> road{Direction::SouthEast, Direction::SouthEast, Direction::SouthWest};
    const MapPoint gap = world.getNeighbour(hqFlagPos, road[0]);
    MapPoint milFlagPos = hqFlagPos;
    for(const Direction dir : road)
        milFlagPos = world.getNeighbour(milFlagPos, dir);
    const MapPoint milPos = world.getNeighbour(milFlagPos, Direction::NorthWest);
    const auto occupy = [this](const MapPoint pos) {
        auto* bld = static_cast<nobMilitary*>(
          BuildingFactory::createBuilding(world, BuildingType::Barracks, pos, curPlayer, Nation::Romans));
        auto& soldier = world.addFigure(pos, std::make_unique<nofPassiveSoldier>(pos, curPlayer, bld, bld, 0));
        world.getPlayer(curPlayer).increaseInventoryJob(soldier.getJobType(), 1);
        soldier.walkToGoal();
    };
    occupy(milPos);
    // Harbors are only built after some land is claimed
    for(const int x : {-16, -13, -10, 10, 13, 16})
        occupy(world.makeMapPoint(hqPos + Position(x, 0)));
    this->BuildRoad(hqFlagPos, false, road);
    BOOST_TEST_REQUIRE(world.getPointRoad(hqFlagPos, road[0]) != PointRoad::None);
    // Neither the enemy nor the other harbor spot are reachable by land
    const auto water = world.getNode(MapPoint(0, 0)).t1;
    for(const MapCoord y : {hqPos.y + 10, hqPos.y + 11, hqPos.y + 12})
    {
        for(MapPoint pt(0, y); pt.x < world.getWidth(); ++pt.x)
            world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = water;
    }
    const MapPoint otherHarborPos = world.getHarborPoint(HarborId(1));
    world.setNO(otherHarborPos, new noStaticObject(otherHarborPos, 500));
    // Everything else at the height of the first road point is blocked
    for(MapPoint pt(0, gap.y); pt.x < world.getWidth(); ++pt.x)
    {
        if(pt != gap && !world.isSeaPoint(pt))
        {
            world.destroyNO(pt, false);
            world.setNO(pt, new noStaticObject(pt, 500));
        }
    }
    world.initAfterLoad();

    GoodsAndPeopleCounts goods;
    goods[GoodType::Boards] = 100;
    goods[GoodType::Stones] = 100;
    goods[Job::Builder] = 5;
    goods[Job::Helper] = 50;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    BOOST_TEST_REQUIRE(world.getBQ(harborPos, curPlayer) == BuildingQuality::Harbor);

    const BuildingRegister& buildings = world.getPlayer(curPlayer).getBuildingRegister();
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 15000 && buildings.getHarbors().empty(); gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST(buildings.getHarbors().size() == 1u);
}

// There is no other place for the harbor, so the road may be a bit longer than to other buildings
BOOST_FIXTURE_TEST_CASE(AdvancedAIConnectsHarborByLongRoadWithoutFlags, SeaWorldWithGCExecution<2>)
{
    initGameRNG();
    ggs.setSelection(AddonId::SEA_ATTACK, 0);
    const MapPoint hqPos = world.getPlayer(curPlayer).getHQPos();
    const MapPoint hqFlagPos = world.getNeighbour(hqPos, Direction::SouthEast);
    const MapPoint harborPos = world.getHarborPoint(HarborId(2));
    BOOST_TEST_REQUIRE(harborPos.y > hqFlagPos.y + 3);

    const std::vector<Direction> road{Direction::SouthEast, Direction::SouthWest};
    const MapPoint gap = world.getNeighbour(hqFlagPos, road[0]);
    MapPoint milFlagPos = hqFlagPos;
    for(const Direction dir : road)
        milFlagPos = world.getNeighbour(milFlagPos, dir);
    const MapPoint milPos = world.getNeighbour(milFlagPos, Direction::NorthWest);
    const auto occupy = [this](const MapPoint pos) {
        auto* bld = static_cast<nobMilitary*>(
          BuildingFactory::createBuilding(world, BuildingType::Barracks, pos, curPlayer, Nation::Romans));
        auto& soldier = world.addFigure(pos, std::make_unique<nofPassiveSoldier>(pos, curPlayer, bld, bld, 0));
        world.getPlayer(curPlayer).increaseInventoryJob(soldier.getJobType(), 1);
        soldier.walkToGoal();
    };
    occupy(milPos);
    // Harbors are only built after some land is claimed
    for(const int x : {-16, -13, -10, 10, 13, 16})
        occupy(world.makeMapPoint(hqPos + Position(x, 0)));
    this->BuildRoad(hqFlagPos, false, road);
    BOOST_TEST_REQUIRE(world.getPointRoad(hqFlagPos, road[0]) != PointRoad::None);
    // Neither the enemy nor the other harbor spot are reachable by land
    const auto water = world.getNode(MapPoint(0, 0)).t1;
    for(const MapCoord y : {hqPos.y + 10, hqPos.y + 11, hqPos.y + 12})
    {
        for(MapPoint pt(0, y); pt.x < world.getWidth(); ++pt.x)
            world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = water;
    }
    const MapPoint otherHarborPos = world.getHarborPoint(HarborId(1));
    world.setNO(otherHarborPos, new noStaticObject(otherHarborPos, 500));
    // Only a single way leads to the harbor. Its last but one point has no space for a flag
    const MapPoint harborFlagPos = world.getNeighbour(harborPos, Direction::SouthEast);
    const std::array<MapPoint, 4> harborPts{harborPos, world.getNeighbour(harborPos, Direction::West),
                                            world.getNeighbour(harborPos, Direction::NorthWest),
                                            world.getNeighbour(harborPos, Direction::NorthEast)};
    for(const MapPoint pt : harborPts)
        world.setNO(pt, new noStaticObject(pt, 500));
    std::vector<MapPoint> way;
    MapPoint curPos = harborFlagPos;
    for(const Direction dir : findRoadPath(harborFlagPos, milFlagPos, world))
    {
        curPos = world.getNeighbour(curPos, dir);
        way.push_back(curPos);
    }
    for(const MapPoint pt : harborPts)
        world.destroyNO(pt);
    BOOST_TEST_REQUIRE(way.size() == 5u);
    for(MapCoord y = gap.y; y <= harborFlagPos.y; ++y)
    {
        for(MapPoint pt(0, y); pt.x < world.getWidth(); ++pt.x)
        {
            if(pt != gap && pt != milPos && pt != harborFlagPos && !helpers::contains(way, pt) && !world.isSeaPoint(pt)
               && !helpers::contains(harborPts, pt))
            {
                world.destroyNO(pt, false);
                world.setNO(pt, new noStaticObject(pt, 500));
            }
        }
    }
    world.initAfterLoad();

    GoodsAndPeopleCounts goods;
    goods[GoodType::Boards] = 100;
    goods[GoodType::Stones] = 100;
    goods[Job::Builder] = 5;
    goods[Job::Helper] = 50;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    BOOST_TEST_REQUIRE(world.getBQ(harborPos, curPlayer) == BuildingQuality::Harbor);

    const BuildingRegister& buildings = world.getPlayer(curPlayer).getBuildingRegister();
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 15000 && buildings.getHarbors().empty(); gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST(buildings.getHarbors().size() == 1u);
}

// Other construction sites would use up all stones otherwise, and no attack is possible without a ship
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsFirstHarborDespiteLackOfStones, SeaWorldWithGCExecution<2>)
{
    initGameRNG();
    ggs.setSelection(AddonId::SEA_ATTACK, 0);
    const MapPoint hqPos = world.getPlayer(curPlayer).getHQPos();
    // The enemy is only reachable by sea
    const auto water = world.getNode(MapPoint(0, 0)).t1;
    for(const MapCoord y : {hqPos.y + 10, hqPos.y + 11, hqPos.y + 12})
    {
        for(MapPoint pt(0, y); pt.x < world.getWidth(); ++pt.x)
            world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = water;
    }
    // Harbors are only built after some land is claimed
    for(const int x : {-16, -13, -10, 10, 13, 16})
    {
        const MapPoint pos = world.makeMapPoint(hqPos + Position(x, 0));
        auto* bld = static_cast<nobMilitary*>(
          BuildingFactory::createBuilding(world, BuildingType::Barracks, pos, curPlayer, Nation::Romans));
        auto& soldier = world.addFigure(pos, std::make_unique<nofPassiveSoldier>(pos, curPlayer, bld, bld, 0));
        world.getPlayer(curPlayer).increaseInventoryJob(soldier.getJobType(), 1);
        soldier.walkToGoal();
    }
    world.initAfterLoad();

    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq->getNumRealWares(GoodType::Stones) == 0u);
    GoodsAndPeopleCounts goods;
    goods[GoodType::Boards] = 100;
    goods[Job::Builder] = 5;
    goods[Job::Planer] = 5;
    goods[Job::Helper] = 50;
    hq->addToInventory(goods, true);

    const BuildingRegister& buildings = world.getPlayer(curPlayer).getBuildingRegister();
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto hasSite = [&] {
        return helpers::containsIf(buildings.getBuildingSites(), [](const noBuildingSite* site) {
            return site->getBuildingType() == BuildingType::HarborBuilding;
        });
    };
    for(unsigned gf = 0; gf < 5000 && !hasSite(); gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST(hasSite());
}

namespace {
/// Island with so little space that no military building fits
struct SmallIslandFixture : SeaWorldWithGCExecution<2>
{
    const MapPoint harborPos = world.getHarborPoint(HarborId(2));
    /// The only place for a workshop
    MapPoint workshopPos = MapPoint::invalid();

    explicit SmallIslandFixture(const bool isEnemyOnSameLand = false)
    {
        initGameRNG();
        ggs.setSelection(AddonId::SEA_ATTACK, 0);
        const MapPoint hqPos = world.getPlayer(curPlayer).getHQPos();
        // The enemy is only reachable by sea
        const auto water = world.getNode(MapPoint(0, 0)).t1;
        for(const MapCoord y : {hqPos.y + 10, hqPos.y + 11, hqPos.y + 12})
        {
            if(isEnemyOnSameLand)
                break;
            for(MapPoint pt(0, y); pt.x < world.getWidth(); ++pt.x)
                world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = water;
        }
        world.initAfterLoad();
        BOOST_TEST_REQUIRE(world.getBQ(harborPos, curPlayer) == BuildingQuality::Harbor);
        for(const MapPoint pt : world.getPointsInRadius(harborPos, 7))
        {
            if(world.calcDistance(pt, harborPos) >= 5 && canUseBq(world.getBQ(pt, curPlayer), BuildingQuality::House))
            {
                workshopPos = pt;
                break;
            }
        }
        BOOST_TEST_REQUIRE(workshopPos.isValid());
        // Roads to both places, everything else is blocked
        const MapPoint hqFlagPos = world.getNeighbour(hqPos, Direction::SouthEast);
        for(const MapPoint pt : {workshopPos, harborPos})
        {
            // Not across the building
            world.setNO(pt, new noStaticObject(pt, 500));
            const MapPoint flagPos = world.getNeighbour(pt, Direction::SouthEast);
            this->SetFlag(flagPos);
            const std::vector<Direction> road = findRoadPath(hqFlagPos, flagPos, world);
            BOOST_TEST_REQUIRE(!road.empty(), "No road to " << pt);
            this->BuildRoad(hqFlagPos, false, road);
            world.destroyNO(pt);
            world.recalcBQAroundPointBig(pt);
        }
        BOOST_TEST_REQUIRE(world.getBQ(harborPos, curPlayer) == BuildingQuality::Harbor);
        blockOtherSpots(2);
        const MapPoint enemyFlagPos =
          world.getNeighbour(world.getPlayer(curPlayer + 1).getHQPos(), Direction::SouthEast);
        BOOST_TEST_REQUIRE(world.findHumanPath(hqFlagPos, enemyFlagPos, 200).hasValue() == isEnemyOnSameLand);
        BOOST_TEST_REQUIRE(world.getBQ(harborPos, curPlayer) == BuildingQuality::Harbor);
        BOOST_TEST_REQUIRE(canUseBq(world.getBQ(workshopPos, curPlayer), BuildingQuality::House));
    }

    /// Only the harbor spot and the workshop can be built on, but one can still walk everywhere
    void blockOtherSpots(const unsigned freeRadiusAroundHarbor)
    {
        // A spot without room for the flag can't be built on, so every second line from north-east to south-west can
        // stay free
        for(const bool everySecondLine : {true, false})
        {
            RTTR_FOREACH_PT(MapPoint, world.getSize())
            {
                if(everySecondLine && (pt.x + (pt.y + 1) / 2) % 2 != 0)
                    continue;
                if(pt != workshopPos && world.calcDistance(pt, harborPos) > freeRadiusAroundHarbor
                   && world.calcDistance(pt, workshopPos) > 1 && canUseBq(world.getNode(pt).bq, BuildingQuality::Hut))
                {
                    world.setNO(pt, new noStaticObject(pt, 500));
                    world.recalcBQAroundPointBig(pt);
                }
            }
        }
    }

    void addGoods(const unsigned boards)
    {
        GoodsAndPeopleCounts goods;
        goods[GoodType::Boards] = boards;
        goods[GoodType::Stones] = 100;
        goods[GoodType::Saw] = 1;
        goods[Job::Woodcutter] = 1;
        goods[Job::Builder] = 5;
        goods[Job::Planer] = 5;
        goods[Job::Helper] = 50;
        world.getSpecObj<nobBaseWarehouse>(world.getPlayer(curPlayer).getHQPos())->addToInventory(goods, true);
    }

    bool hasSiteOrBuilding(const BuildingType bt) const
    {
        const BuildingRegister& buildings = world.getPlayer(curPlayer).getBuildingRegister();
        return (bt == BuildingType::HarborBuilding ? !buildings.getHarbors().empty() :
                                                     !buildings.getBuildings(bt).empty())
               || helpers::containsIf(buildings.getBuildingSites(),
                                      [bt](const noBuildingSite* site) { return site->getBuildingType() == bt; });
    }

    void runUntilHasSiteOrBuilding(const BuildingType bt)
    {
        advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
        for(unsigned gf = 0; gf < 15000 && !hasSiteOrBuilding(bt); gf++)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
        }
    }
};

/// The enemy is on the same land, but there is no space for military buildings on the way
struct SmallClearingFixture : SmallIslandFixture
{
    SmallClearingFixture() : SmallIslandFixture(true) {}

    noShip& createHarborWithShip()
    {
        // No place is left for another building
        if(!world.getSpecObj<noBuilding>(workshopPos))
            world.setNO(workshopPos, new noStaticObject(workshopPos, 500));
        BOOST_TEST_REQUIRE(
          BuildingFactory::createBuilding(world, BuildingType::HarborBuilding, harborPos, curPlayer, Nation::Romans));
        const HarborId harborId = world.getHarborPointID(harborPos);
        MapPoint shipPos = MapPoint::invalid();
        for(const Direction dir : helpers::enumRange<Direction>())
        {
            if(const SeaId seaId = world.getSeaId(harborId, dir))
                shipPos = world.getCoastalPoint(harborId, seaId);
        }
        BOOST_TEST_REQUIRE(shipPos.isValid());
        auto& ship = world.addFigure(shipPos, std::make_unique<noShip>(shipPos, curPlayer));
        world.getPlayer(curPlayer).registerShip(ship);
        return ship;
    }

    void checkFoundsColony()
    {
        const noShip& ship = createHarborWithShip();
        const auto* harbor = world.getSpecObj<nobHarborBuilding>(harborPos);
        BOOST_TEST_REQUIRE(harbor);
        // The place for a colony is on the other side of the same land
        const MapPoint colonyPos = world.getHarborPoint(HarborId(7));
        for(const MapPoint pt : world.getPointsInRadius(colonyPos, 8))
            world.destroyNO(pt, false);
        world.initAfterLoad();
        BOOST_TEST_REQUIRE(world.getNode(colonyPos).owner == 0u);
        addGoods(100);
        advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
        for(unsigned gf = 0; gf < 25000 && !harbor->isExpeditionActive() && !ship.isOnExpedition(); gf++)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
        }
        BOOST_TEST((harbor->isExpeditionActive() || ship.isOnExpedition()));
    }
};
} // namespace

// Without a harbor there is no way to leave the island, and without a shipyard next to it no ship
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsHarborAndShipyardOnSmallIsland, SmallIslandFixture)
{
    addGoods(100);
    runUntilHasSiteOrBuilding(BuildingType::Shipyard);
    BOOST_TEST(hasSiteOrBuilding(BuildingType::HarborBuilding));
    BOOST_TEST(hasSiteOrBuilding(BuildingType::Shipyard));
}

// The road of the shipyard could take away the only connection of the harbor
BOOST_FIXTURE_TEST_CASE(AdvancedAIConnectsHarborBeforeShipyard, SmallIslandFixture)
{
    const MapPoint flagPos = world.getNeighbour(harborPos, Direction::SouthEast);
    world.DestroyFlag(flagPos, curPlayer);
    world.SetBuildingSite(BuildingType::HarborBuilding, harborPos, curPlayer);
    BOOST_TEST_REQUIRE(hasSiteOrBuilding(BuildingType::HarborBuilding));
    for(const MapPoint pt : world.getPointsInRadius(flagPos, 1))
    {
        if(pt != harborPos)
        {
            world.destroyNO(pt, false);
            world.setNO(pt, new noStaticObject(pt, 500));
            world.recalcBQAroundPointBig(pt);
        }
    }
    // The AI wouldn't use the only place for another one
    const MapPoint sawmillPos = world.makeMapPoint(world.getPlayer(curPlayer).getHQPos() - Position(5, 0));
    for(const MapPoint pt : {sawmillPos, world.getNeighbour(sawmillPos, Direction::SouthEast)})
        world.destroyNO(pt, false);
    BuildingFactory::createBuilding(world, BuildingType::Sawmill, sawmillPos, curPlayer, Nation::Romans);
    addGoods(100);
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 3000; gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
        BOOST_TEST_REQUIRE(!hasSiteOrBuilding(BuildingType::Shipyard));
    }
}

// Ships are the only way out of a place without space for military buildings, even if the enemy is on the same land
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsHarborInSmallClearing, SmallClearingFixture)
{
    addGoods(100);
    runUntilHasSiteOrBuilding(BuildingType::HarborBuilding);
    BOOST_TEST(hasSiteOrBuilding(BuildingType::HarborBuilding));
}

// Once the harbor is finished there might be no iron left, so the bows for the scouts are made before
BOOST_FIXTURE_TEST_CASE(AdvancedAIMakesBowsBeforeHarbor, SmallIslandFixture)
{
    addGoods(5);
    ggs.setSelection(AddonId::TOOL_ORDERING, 1);
    const GamePlayer& player = world.getPlayer(curPlayer);
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 2000; gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST_REQUIRE(player.getBuildingRegister().getHarbors().empty());
    BOOST_TEST(player.getToolsOrdered(Tool::Bow) > 0u);
}

// There is no space for a military building at home, so ships are the only way to the rest of the own land
BOOST_FIXTURE_TEST_CASE(AdvancedAIFoundsColonyFromSmallClearing, SmallClearingFixture)
{
    checkFoundsColony();
}

// On the other shore of the own land the enemy can be reached on foot, so sea attacks are not needed
BOOST_FIXTURE_TEST_CASE(AdvancedAIFoundsColonyWithoutSeaAttacks, SmallClearingFixture)
{
    ggs.setSelection(AddonId::SEA_ATTACK, 2);
    BOOST_TEST_REQUIRE(!ggs.isEnabled(AddonId::SEA_ATTACK));
    checkFoundsColony();
}

// The same goes for a place where the last military building is long finished
BOOST_FIXTURE_TEST_CASE(AdvancedAIFoundsColonyFromFullClearing, SmallClearingFixture)
{
    auto* barracks = static_cast<nobMilitary*>(
      BuildingFactory::createBuilding(world, BuildingType::Barracks, workshopPos, curPlayer, Nation::Romans));
    auto soldier = std::make_unique<nofPassiveSoldier>(workshopPos, curPlayer, barracks, barracks, 0);
    world.getPlayer(curPlayer).increaseInventoryJob(soldier->getJobType(), 1);
    barracks->addPassiveSoldier(std::move(soldier));
    checkFoundsColony();
}

// The colonies need the last boards for their first woodcutters
BOOST_FIXTURE_TEST_CASE(AdvancedAISavesBoardsForColonies, SmallClearingFixture)
{
    const auto* shipyard = static_cast<const nobShipYard*>(
      BuildingFactory::createBuilding(world, BuildingType::Shipyard, workshopPos, curPlayer, Nation::Romans));
    const noShip& ship = createHarborWithShip();
    auto& ship2 = world.addFigure(ship.getPos(), std::make_unique<noShip>(ship.getPos(), curPlayer));
    world.getPlayer(curPlayer).registerShip(ship2);
    world.initAfterLoad();
    addGoods(10);
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto runUntilShipyardIs = [&](const bool disabled) {
        for(unsigned gf = 0; gf < 8000 && shipyard->isProductionDisabled() != disabled; gf++)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
        }
    };
    runUntilShipyardIs(true);
    BOOST_TEST_REQUIRE(shipyard->isProductionDisabled());
    addGoods(100);
    runUntilShipyardIs(false);
    BOOST_TEST(!shipyard->isProductionDisabled());
}

// Colonies call for all soldiers, but without some of them inside, the first attacker destroys the harbor
BOOST_FIXTURE_TEST_CASE(AdvancedAIKeepsReserveInSmallClearing, SmallClearingFixture)
{
    const MapPoint hqPos = world.getPlayer(curPlayer).getHQPos();
    createHarborWithShip();
    const MapPoint enemyHarborPos = world.getHarborPoint(HarborId(4));
    BOOST_TEST_REQUIRE(world.getNode(enemyHarborPos).owner == curPlayer + 2u);
    world.destroyNO(enemyHarborPos, false);
    BOOST_TEST_REQUIRE(BuildingFactory::createBuilding(world, BuildingType::HarborBuilding, enemyHarborPos,
                                                       curPlayer + 1, Nation::Romans));
    world.initAfterLoad();
    addGoods(100);
    GoodsAndPeopleCounts goods;
    goods[Job::Private] = 20;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    const auto hasReserve = [&](const MapPoint pos) {
        return *world.getSpecObj<nobBaseWarehouse>(pos)->getReserveAvailablePointer(0) >= 5;
    };
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 5000 && !(hasReserve(hqPos) && hasReserve(harborPos)); gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST(hasReserve(hqPos));
    BOOST_TEST(hasReserve(harborPos));
}

// With only a few boards left the emergency program delivers them to nothing but woodcutters and sawmills
BOOST_FIXTURE_TEST_CASE(AdvancedAIReplacesSiteBySawmillOnSmallIsland, SmallIslandFixture)
{
    BOOST_TEST_REQUIRE(
      BuildingFactory::createBuilding(world, BuildingType::HarborBuilding, harborPos, curPlayer, Nation::Romans));
    const MapPoint shipyardPos = world.makeMapPoint(workshopPos - Position(4, 0));
    for(const MapPoint pt : {shipyardPos, world.getNeighbour(shipyardPos, Direction::SouthEast)})
        world.destroyNO(pt, false);
    BuildingFactory::createBuilding(world, BuildingType::Shipyard, shipyardPos, curPlayer, Nation::Romans);
    blockOtherSpots(0);
    world.SetBuildingSite(BuildingType::Brewery, workshopPos, curPlayer);
    BOOST_TEST_REQUIRE(hasSiteOrBuilding(BuildingType::Brewery));
    addGoods(6);
    world.getPlayer(curPlayer).testForEmergencyProgramm();
    runUntilHasSiteOrBuilding(BuildingType::Sawmill);
    BOOST_TEST(hasSiteOrBuilding(BuildingType::Sawmill));
}

namespace {
/// The enemy lives at the outer sea, so the harbor at the inner sea is of no use against them
struct HarborAtInnerSeaFixture : SeaWorldWithGCExecution<2>
{
    void testBuildsHarborAtOuterSea(unsigned numStones);
};

void HarborAtInnerSeaFixture::testBuildsHarborAtOuterSea(const unsigned numStones)
{
    initGameRNG();
    ggs.setSelection(AddonId::SEA_ATTACK, 0);
    const MapPoint hqPos = world.getPlayer(curPlayer).getHQPos();
    // Separates the land but does not connect the seas
    const auto lava =
      world.getDescription().terrain.find([](const TerrainDesc& desc) { return desc.kind == TerrainKind::Lava; });
    BOOST_TEST_REQUIRE(!!lava);
    std::vector<MapPoint> lavaPts;
    for(const MapCoord y : {hqPos.y + 10, hqPos.y + 11, hqPos.y + 12})
    {
        for(MapPoint pt(0, y); pt.x < world.getWidth(); ++pt.x)
        {
            if(!world.isSeaPoint(pt))
                lavaPts.push_back(pt);
        }
    }
    // No other land has a harbor at the inner sea
    for(const HarborId harborId : {HarborId(4), HarborId(5), HarborId(7)})
    {
        const std::vector<MapPoint> pts = world.getPointsInRadiusWithCenter(world.getHarborPoint(harborId), 3);
        lavaPts.insert(lavaPts.end(), pts.begin(), pts.end());
    }
    for(const MapPoint pt : lavaPts)
        world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = lava;
    const MapPoint outerPos = world.getHarborPoint(HarborId(1));
    const MapPoint innerPos = world.getHarborPoint(HarborId(2));
    BOOST_TEST_REQUIRE(MapLoader::initSeasAndHarbors(world, {world.makeMapPoint(innerPos + Position(6, 0))}));
    world.initAfterLoad();
    BOOST_TEST_REQUIRE(world.getNumHarborPoints() == 6u);
    BOOST_TEST_REQUIRE(world.getBQ(outerPos, curPlayer) == BuildingQuality::Harbor);
    BOOST_TEST_REQUIRE(
      BuildingFactory::createBuilding(world, BuildingType::HarborBuilding, innerPos, curPlayer, Nation::Romans));
    for(const int x : {-16, -13, -10, 10, 13, 16})
    {
        const MapPoint pos = world.makeMapPoint(hqPos + Position(x, 0));
        auto* bld = static_cast<nobMilitary*>(
          BuildingFactory::createBuilding(world, BuildingType::Barracks, pos, curPlayer, Nation::Romans));
        auto& soldier = world.addFigure(pos, std::make_unique<nofPassiveSoldier>(pos, curPlayer, bld, bld, 0));
        world.getPlayer(curPlayer).increaseInventoryJob(soldier.getJobType(), 1);
        soldier.walkToGoal();
    }

    GoodsAndPeopleCounts goods;
    goods[GoodType::Boards] = 100;
    goods[GoodType::Stones] = numStones;
    goods[Job::Builder] = 5;
    goods[Job::Planer] = 5;
    goods[Job::Helper] = 50;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);

    const auto hasSite = [&] { return world.getSpecObj<noBaseBuilding>(outerPos) != nullptr; };
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 5000 && !hasSite(); gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST_REQUIRE(hasSite());
    BOOST_TEST(world.getSpecObj<noBaseBuilding>(outerPos)->getBuildingType() == BuildingType::HarborBuilding);
}
} // namespace

BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsHarborAtSeaOfEnemy, HarborAtInnerSeaFixture)
{
    testBuildsHarborAtOuterSea(100);
}

// Other construction sites would use up all stones otherwise
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsHarborAtSeaOfEnemyDespiteLackOfStones, HarborAtInnerSeaFixture)
{
    testBuildsHarborAtOuterSea(0);
}

namespace {
/// Some military buildings but not enough for a harbor as long as the enemy can be reached by land
struct FewMilitaryBuildingsFixture : SeaWorldWithGCExecution<2>
{
    const MapPoint hqPos;

    FewMilitaryBuildingsFixture() : hqPos(world.getPlayer(curPlayer).getHQPos())
    {
        initGameRNG();
        ggs.setSelection(AddonId::SEA_ATTACK, 0);
        for(const int x : {-16, -13, -10, 10, 13, 16})
        {
            const MapPoint pos = world.makeMapPoint(hqPos + Position(x, 0));
            auto* bld = static_cast<nobMilitary*>(
              BuildingFactory::createBuilding(world, BuildingType::Barracks, pos, curPlayer, Nation::Romans));
            auto& soldier = world.addFigure(pos, std::make_unique<nofPassiveSoldier>(pos, curPlayer, bld, bld, 0));
            world.getPlayer(curPlayer).increaseInventoryJob(soldier.getJobType(), 1);
            soldier.walkToGoal();
        }
        GoodsAndPeopleCounts goods;
        goods[GoodType::Boards] = 100;
        goods[GoodType::Stones] = 100;
        goods[Job::Builder] = 5;
        goods[Job::Planer] = 5;
        goods[Job::Helper] = 50;
        world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    }

    template<class T_Predicate>
    void runUntil(unsigned maxGFs, T_Predicate&& predicate)
    {
        advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
        for(unsigned gf = 0; gf < maxGFs && !predicate(); gf++)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
        }
    }

    bool runUntilSite(unsigned maxGFs, const BuildingType bt)
    {
        const auto& sites = world.getPlayer(curPlayer).getBuildingRegister().getBuildingSites();
        const auto hasSite = [&] {
            return helpers::containsIf(sites,
                                       [&](const noBuildingSite* site) { return site->getBuildingType() == bt; });
        };
        runUntil(maxGFs, hasSite);
        return hasSite();
    }
};
} // namespace

// Nobody can walk through the ruins and nothing removes them
BOOST_FIXTURE_TEST_CASE(AdvancedAINeedsShipsBehindRuins, FewMilitaryBuildingsFixture)
{
    for(const MapCoord y : {hqPos.y + 10, hqPos.y + 11})
    {
        for(MapPoint pt(0, y); pt.x < world.getWidth(); ++pt.x)
        {
            if(!world.isSeaPoint(pt) && !world.getNode(pt).obj)
                world.setNO(pt, new noStaticObject(pt, 500));
        }
    }
    world.initAfterLoad();
    BOOST_TEST(runUntilSite(5000, BuildingType::HarborBuilding));
}

// With enemies on the same land a harbor is only useful when there is no more room for military buildings
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsHarborWhenLandIsFull, FewMilitaryBuildingsFixture)
{
    // Only the harbor spots are left
    const auto mountain =
      world.getDescription().terrain.find([](const TerrainDesc& t) { return t.is(ETerrain::Mineable); });
    const auto isAtHarborSpot = [&](const MapPoint pt) {
        return helpers::containsIf(helpers::idRange<HarborId>(world.getNumHarborPoints()), [&](const HarborId id) {
            return world.calcDistance(pt, world.getHarborPoint(id)) <= 2;
        });
    };
    RTTR_FOREACH_PT(MapPoint, world.getSize())
    {
        if(!world.isWaterPoint(pt) && world.calcDistance(pt, hqPos) > 2 && !isAtHarborSpot(pt))
            world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = mountain;
    }
    world.initAfterLoad();
    BOOST_TEST(!runUntilSite(10000, BuildingType::HarborBuilding));
    BOOST_TEST(runUntilSite(16000, BuildingType::HarborBuilding));
}

// The army has to get past the harbor spot to the enemy on the same land
BOOST_FIXTURE_TEST_CASE(AdvancedAIAdvancesOverHarborSpot, FewMilitaryBuildingsFixture)
{
    const MapPoint harborPos = world.getHarborPoint(HarborId(1));
    const MapPoint spot = world.getHarborPoint(HarborId(2));
    BOOST_TEST_REQUIRE(
      BuildingFactory::createBuilding(world, BuildingType::HarborBuilding, harborPos, curPlayer, Nation::Romans));
    // There is no other place to build at
    const auto mountain =
      world.getDescription().terrain.find([](const TerrainDesc& t) { return t.is(ETerrain::Mineable); });
    RTTR_FOREACH_PT(MapPoint, world.getSize())
    {
        if(!world.isWaterPoint(pt) && world.calcDistance(pt, hqPos) > 2 && world.calcDistance(pt, spot) > 2)
            world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = mountain;
    }
    world.initAfterLoad();
    GoodsAndPeopleCounts goods;
    goods[Job::General] = 100;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    const auto& sites = world.getPlayer(curPlayer).getBuildingRegister().getBuildingSites();
    const auto hasSite = [&] {
        return helpers::containsIf(sites, [&](const noBuildingSite* site) {
            return BuildingProperties::isMilitary(site->getBuildingType())
                   && world.calcDistance(site->getPos(), spot) <= 2;
        });
    };
    runUntil(20000, hasSite);
    BOOST_TEST(hasSite());
}

namespace {
/// Soldiers next to a harbor at the outer sea, the enemy lives at the other end of it
struct AttackersAtHarborFixture : FewMilitaryBuildingsFixture
{
    const MapPoint outerPos, innerPos;

    AttackersAtHarborFixture()
        : outerPos(world.getHarborPoint(HarborId(1))), innerPos(world.getHarborPoint(HarborId(2)))
    {
        BOOST_TEST_REQUIRE(
          BuildingFactory::createBuilding(world, BuildingType::HarborBuilding, outerPos, curPlayer, Nation::Romans));
        for(const int x : {-6, 6})
            addTower(world.makeMapPoint(outerPos + Position(x, 1)), curPlayer, 4, 6);
    }

    nobMilitary* addTower(const MapPoint pos, const unsigned char owner, const unsigned rank, unsigned numSoldiers,
                          const BuildingType type = BuildingType::Watchtower)
    {
        auto* bld = static_cast<nobMilitary*>(BuildingFactory::createBuilding(world, type, pos, owner, Nation::Romans));
        for(; numSoldiers > 0; --numSoldiers)
        {
            auto& soldier = world.addFigure(pos, std::make_unique<nofPassiveSoldier>(pos, owner, bld, bld, rank));
            world.getPlayer(owner).increaseInventoryJob(soldier.getJobType(), 1);
            soldier.walkToGoal();
        }
        return bld;
    }

    void addTarget(const MapPoint pos, const BuildingType type = BuildingType::Watchtower)
    {
        addTower(pos, curPlayer + 1, 0, 1, type);
        world.initAfterLoad();
        world.setVisibility(pos, curPlayer, Visibility::Visible);
        BOOST_TEST_REQUIRE(!world.getSoldiersForSeaAttack(curPlayer, pos).empty());
    }

    noShip& addShip(const MapPoint pos)
    {
        BOOST_TEST_REQUIRE(world.isSeaPoint(pos));
        auto& ship = world.addFigure(pos, std::make_unique<noShip>(pos, curPlayer));
        world.getPlayer(curPlayer).registerShip(ship);
        return ship;
    }

    /// Water between both players, so that the enemy can only be reached by sea
    void separateEnemy()
    {
        const auto water = world.getNode(MapPoint(0, 0)).t1;
        for(const int dy : {-12, -11, -10, 10, 11, 12})
        {
            for(MapPoint pt(0, world.makeMapPoint(hqPos + Position(0, dy)).y); pt.x < world.getWidth(); ++pt.x)
                world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = water;
        }
    }

    bool isAttacking() const
    {
        bool result = false;
        RTTR_FOREACH_PT(MapPoint, world.getSize())
        {
            for(const noBase& figure : world.getFigures(pt))
            {
                const auto* attacker = dynamic_cast<const nofAttacker*>(&figure);
                result |= attacker && attacker->getState() == nofActiveSoldier::SoldierState::SeaattackingGoToHarbor;
            }
        }
        return result;
    }

    bool runUntilAttacking()
    {
        runUntil(1500, [this] { return isAttacking(); });
        return isAttacking();
    }
};
} // namespace

// Without a ship the attackers would wait in the harbor forever
BOOST_FIXTURE_TEST_CASE(AdvancedAIAttacksOnlyWithShipAtSea, AttackersAtHarborFixture)
{
    addShip(world.makeMapPoint(innerPos + Position(0, 5)));
    addTarget(world.makeMapPoint(world.getHarborPoint(HarborId(8)) - Position(4, 1)));
    BOOST_TEST(!runUntilAttacking());
    addShip(world.makeMapPoint(outerPos - Position(0, 4)));
    BOOST_TEST(runUntilAttacking());
}

// The flag is close enough to the coast to allow the attack but no soldier would ever leave the harbor
BOOST_FIXTURE_TEST_CASE(AdvancedAIAttacksOnlyWithLandingSpot, AttackersAtHarborFixture)
{
    const HarborId landingId(8);
    const MapPoint landing = world.getHarborPoint(landingId);
    const SeaId seaId = world.getSeaId(HarborId(1), Direction::NorthEast);
    BOOST_TEST_REQUIRE(world.isHarborAtSea(landingId, seaId));
    const MapPoint coast = world.getCoastalPoint(landingId, seaId);
    // The harbor spot can only be reached from the coast
    for(const MapPoint pt : world.getNeighbours(landing))
    {
        if(pt != coast && !world.getNode(pt).obj)
            world.setNO(pt, new noStaticObject(pt, 500));
    }
    addShip(world.makeMapPoint(outerPos - Position(0, 4)));
    auto farPos = MapPoint::invalid();
    for(const MapPoint pt : world.getPointsInRadius(landing, SEAATTACK_DISTANCE))
    {
        unsigned length = 0;
        if(!farPos.isValid() && world.getNode(pt).bq >= BuildingQuality::House
           && world.findHumanPath(world.getNeighbour(pt, Direction::SouthEast), coast, SEAATTACK_DISTANCE, false,
                                  &length)
           && length == SEAATTACK_DISTANCE)
            farPos = pt;
    }
    BOOST_TEST_REQUIRE(farPos.isValid());
    addTarget(farPos);
    BOOST_TEST_REQUIRE(world.getHarborPointsAroundMilitaryBuilding(farPos).empty());
    BOOST_TEST(!runUntilAttacking());
    addTarget(world.makeMapPoint(landing - Position(4, 1)));
    BOOST_TEST(runUntilAttacking());
}

// Strong garrisons next to the target send defenders against the attackers
BOOST_FIXTURE_TEST_CASE(AdvancedAICountsDefendersOfNeighborsOverseas, AttackersAtHarborFixture)
{
    const MapPoint landing = world.getHarborPoint(HarborId(8));
    const MapPoint targetPos = world.makeMapPoint(landing - Position(4, 1));
    std::vector<MapPoint> helperPos;
    for(const Position offset : {Position(-9, 1), Position(5, 1)})
    {
        helperPos.push_back(world.makeMapPoint(landing + offset));
        BOOST_TEST_REQUIRE(world.calcDistance(helperPos.back(), targetPos) <= 14u);
        addTower(helperPos.back(), curPlayer + 1, 4, 6);
    }
    addShip(world.makeMapPoint(outerPos - Position(0, 4)));
    addTarget(targetPos);
    for(const MapPoint pos : helperPos)
        world.setVisibility(pos, curPlayer, Visibility::Visible);
    BOOST_TEST(!runUntilAttacking());
    for(const MapPoint pos : helperPos)
        world.destroyNO(pos);
    BOOST_TEST(runUntilAttacking());
}

// Waiting for the only ship each time would take too long
BOOST_FIXTURE_TEST_CASE(AdvancedAIAttacksSeveralTargetsWithOneShip, AttackersAtHarborFixture)
{
    const MapPoint landing = world.getHarborPoint(HarborId(8));
    addShip(world.makeMapPoint(outerPos - Position(0, 4)));
    std::vector<MapPoint> targetPos;
    for(const Position offset : {Position(-4, -1), Position(5, -1)})
    {
        targetPos.push_back(world.makeMapPoint(landing + offset));
        addTower(targetPos.back(), curPlayer + 1, 0, 1, BuildingType::Barracks);
    }
    world.initAfterLoad();
    for(const MapPoint pos : targetPos)
        world.setVisibility(pos, curPlayer, Visibility::Invisible);
    std::set<const nobBaseMilitary*> targets;
    const unsigned startGF = em.getCurrentGF();
    // Otherwise the next attack starts about 400 GFs after the first one
    runUntil(1300, [&] {
        // The AI has to finish its opening first
        if(em.getCurrentGF() == startGF + 1000)
        {
            for(const MapPoint pos : targetPos)
                world.setVisibility(pos, curPlayer, Visibility::Visible);
        }
        RTTR_FOREACH_PT(MapPoint, world.getSize())
        {
            for(const noBase& figure : world.getFigures(pt))
            {
                const auto* attacker = dynamic_cast<const nofAttacker*>(&figure);
                if(attacker && attacker->getState() == nofActiveSoldier::SoldierState::SeaattackingGoToHarbor)
                    targets.insert(attacker->getAttackedGoal());
            }
        }
        return targets.size() >= 2u;
    });
    BOOST_TEST(targets.size() == 2u);
}

// All ships are on the way already, so the next one should not leave almost empty
BOOST_FIXTURE_TEST_CASE(AdvancedAIFillsRareShip, AttackersAtHarborFixture)
{
    separateEnemy();
    const MapPoint targetPos = world.makeMapPoint(world.getHarborPoint(HarborId(8)) - Position(4, 1));
    const SeaId seaId = world.getSeaId(HarborId(1), Direction::NorthEast);
    // Far away from the own harbor
    const auto nearbyPts = world.getPointsInRadius(world.getHarborPoint(HarborId(8)), 10);
    const auto itShipPos = helpers::findIf(
      nearbyPts, [&](const MapPoint pt) { return world.isSeaPoint(pt) && world.getNode(pt).seaId == seaId; });
    BOOST_TEST_REQUIRE((itShipPos != nearbyPts.end()));
    const MapPoint shipPos = *itShipPos;
    std::vector<Direction> route;
    BOOST_TEST_REQUIRE(world.findShipPathToHarbor(shipPos, HarborId(1), seaId, &route, nullptr));
    noShip& ship = addShip(shipPos);
    addTower(targetPos, curPlayer + 1, 0, 1, BuildingType::Barracks);
    world.initAfterLoad();
    world.setVisibility(targetPos, curPlayer, Visibility::Invisible);
    std::set<unsigned> attackers;
    std::size_t numAvailable = 0;
    const unsigned startGF = em.getCurrentGF();
    runUntil(1300, [&] {
        // The AI has to finish its opening first
        if(em.getCurrentGF() == startGF + 1000)
        {
            world.setVisibility(targetPos, curPlayer, Visibility::Visible);
            numAvailable = world.getSoldiersForSeaAttack(curPlayer, targetPos).size();
            ship.goToHarbor(*world.getSpecObj<nobHarborBuilding>(outerPos), route);
        }
        RTTR_FOREACH_PT(MapPoint, world.getSize())
        {
            for(const noBase& figure : world.getFigures(pt))
            {
                const auto* attacker = dynamic_cast<const nofAttacker*>(&figure);
                if(attacker && attacker->getState() == nofActiveSoldier::SoldierState::SeaattackingGoToHarbor)
                    attackers.insert(attacker->getObjId());
            }
        }
        return false;
    });
    // Only 4 would be needed for the single defender
    BOOST_TEST_REQUIRE(numAvailable > 4u);
    BOOST_TEST(attackers.size() == numAvailable);
}

// A captured building with a single soldier is lost to the next counterattack
BOOST_FIXTURE_TEST_CASE(AdvancedAIHoldsCapturedBuildingOverseas, AttackersAtHarborFixture)
{
    const MapPoint landing = world.getHarborPoint(HarborId(8));
    const MapPoint targetPos = world.makeMapPoint(landing - Position(4, 1));
    separateEnemy();
    addShip(world.makeMapPoint(outerPos - Position(0, 4)));
    addTarget(targetPos);
    // The AI has to finish its opening first
    world.setVisibility(targetPos, curPlayer, Visibility::Invisible);
    const nobMilitary* captured = nullptr;
    unsigned minTroops = 3;
    unsigned numGFs = 0;
    const unsigned startGF = em.getCurrentGF();
    runUntil(3000, [&] {
        if(em.getCurrentGF() == startGF + 1000)
            world.setVisibility(targetPos, curPlayer, Visibility::Visible);
        // The attackers leave the harbor, some others already are at the coast of the enemy
        if(!captured && isAttacking())
        {
            captured =
              addTower(world.makeMapPoint(landing + Position(5, 1)), curPlayer, 4, 3, BuildingType::Guardhouse);
            BOOST_TEST_REQUIRE(!captured->getSoldiersForAttack(targetPos).empty());
        }
        if(captured)
        {
            minTroops = std::min(minTroops, captured->getNumTroops());
            ++numGFs;
        }
        return numGFs > 400u;
    });
    BOOST_TEST_REQUIRE(captured);
    BOOST_TEST(minTroops == 3u);
}

namespace {
/// A garrison is cut off next to a free harbor spot on the land of the enemy
struct CutOffBridgeheadFixture : AttackersAtHarborFixture
{
    const MapPoint secondHarbor, garrisonPos;

    CutOffBridgeheadFixture();
    nobHarborBuilding* getSecondHarbor() const { return world.getSpecObj<nobHarborBuilding>(secondHarbor); }
};

CutOffBridgeheadFixture::CutOffBridgeheadFixture()
    : secondHarbor(world.getHarborPoint(HarborId(6))), garrisonPos(world.makeMapPoint(secondHarbor + Position(-5, 7)))
{
    separateEnemy();
    const MapPoint firstHarbor = world.getHarborPoint(HarborId(8));
    BOOST_TEST_REQUIRE(world.calcDistance(firstHarbor, secondHarbor) < 2 * BASE_ATTACKING_DISTANCE);
    BOOST_TEST_REQUIRE(
      BuildingFactory::createBuilding(world, BuildingType::HarborBuilding, firstHarbor, curPlayer, Nation::Romans));
    addTower(garrisonPos, curPlayer, 4, 1, BuildingType::Guardhouse);
    world.initAfterLoad();
    addShip(world.makeMapPoint(outerPos - Position(0, 4)));
    GoodsAndPeopleCounts goods;
    goods[GoodType::Boards] = 20;
    goods[GoodType::Stones] = 20;
    goods[Job::Builder] = 2;
    world.getSpecObj<nobBaseWarehouse>(outerPos)->addToInventory(goods, true);
    // More land at the first harbor could be connected by a road
    for(const BuildingType type : BuildingProperties::militaryBldTypes)
        world.getPlayer(curPlayer).disableBuilding(type);
}
} // namespace

// Without a road from the first harbor nobody can help the soldiers in a conquered building farther away
BOOST_FIXTURE_TEST_CASE(AdvancedAIFoundsSecondBridgeheadHarbor, CutOffBridgeheadFixture)
{
    runUntil(20000, [this] { return getSecondHarbor() != nullptr; });
    BOOST_TEST(getSecondHarbor());
}

// Soldiers from home need a ship, and a single attacker of the enemy is faster
BOOST_FIXTURE_TEST_CASE(AdvancedAIMovesGarrisonIntoNewHarborNextToEnemy, CutOffBridgeheadFixture)
{
    // Without the second garrison there would be no more attacks from here
    addTower(world.makeMapPoint(garrisonPos - Position(5, 0)), curPlayer, 4, 1, BuildingType::Guardhouse);
    runUntil(20000, [this] { return getSecondHarbor() != nullptr; });
    BOOST_TEST_REQUIRE(getSecondHarbor());
    BOOST_TEST_REQUIRE(!getSecondHarbor()->defendersAvailable());
    constexpr unsigned maxAttackGF = 600;
    runUntil(maxAttackGF, [this] { return getSecondHarbor()->defendersAvailable(); });
    BOOST_TEST(getSecondHarbor()->defendersAvailable());
    BOOST_TEST(!world.getSpecObj<nobMilitary>(garrisonPos));
}

// The garrison of a harbor is unknown, the estimate for it already covers a few defenders next to it
BOOST_FIXTURE_TEST_CASE(AdvancedAIAttacksHarborWithFewDefendersOfNeighbors, AttackersAtHarborFixture)
{
    const MapPoint landing = world.getHarborPoint(HarborId(8));
    auto* harbor = static_cast<nobBaseWarehouse*>(
      BuildingFactory::createBuilding(world, BuildingType::HarborBuilding, landing, curPlayer + 1, Nation::Romans));
    BOOST_TEST_REQUIRE(harbor);
    GoodsAndPeopleCounts goods;
    goods[Job::Private] = 3;
    harbor->addToInventory(goods, true);
    // Together these are too strong to be attacked themselves
    const MapPoint helperPos1 = world.makeMapPoint(landing + Position(-9, 1));
    const MapPoint helperPos2 = world.makeMapPoint(landing + Position(5, 1));
    addTower(helperPos1, curPlayer + 1, 4, 4);
    addTower(helperPos2, curPlayer + 1, 4, 4);
    addShip(world.makeMapPoint(outerPos - Position(0, 4)));
    world.initAfterLoad();
    for(const MapPoint pos : {landing, helperPos1, helperPos2})
        world.setVisibility(pos, curPlayer, Visibility::Visible);
    BOOST_TEST_REQUIRE(harbor->defendersAvailable());
    BOOST_TEST(runUntilAttacking());
}

// Every geologist sent out while the others are busy costs a hammer, but there are no ships without a shipwright
BOOST_FIXTURE_TEST_CASE(AdvancedAIKeepsHammersForShipwright, SeaWorldWithGCExecution<2>)
{
    const MapPoint hqPos = world.getPlayer(curPlayer).getHQPos();
    initGameRNG();
    const auto mountain = world.getDescription().terrain.find(
      [](const TerrainDesc& desc) { return desc.kind == TerrainKind::Mountain && desc.is(ETerrain::Mineable); });
    BOOST_TEST_REQUIRE(!!mountain);
    for(const MapPoint& pt : world.getPointsInRadius(world.makeMapPoint(hqPos + Position(9, 0)), 5))
    {
        world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = mountain;
        world.setResource(pt, Resource(ResourceType::Coal, 7));
    }
    world.initAfterLoad();
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Hammer] = 4;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Miner] = 8;
    goods.people[Job::Geologist] = 1;
    hq->addToInventory(goods, true);

    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 4000; gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    const Inventory& inventory = world.getPlayer(curPlayer).getInventory();
    BOOST_TEST(inventory[GoodType::Hammer] == 2u);
    BOOST_TEST(inventory[Job::Geologist] == 3u);
}

// All ships sail on the inner sea, but the enemy can be reached via the outer one, too
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsShipyardAtEachSea, FewMilitaryBuildingsFixture)
{
    const MapPoint outerPos = world.getHarborPoint(HarborId(1));
    const MapPoint innerPos = world.getHarborPoint(HarborId(2));
    for(const MapPoint pt : {outerPos, innerPos})
    {
        BOOST_TEST_REQUIRE(
          BuildingFactory::createBuilding(world, BuildingType::HarborBuilding, pt, curPlayer, Nation::Romans));
    }
    const MapPoint yardPos = world.makeMapPoint(innerPos + Position(10, -1));
    BOOST_TEST_REQUIRE(
      BuildingFactory::createBuilding(world, BuildingType::Shipyard, yardPos, curPlayer, Nation::Romans));
    const MapPoint shipPos = world.makeMapPoint(innerPos + Position(0, 5));
    BOOST_TEST_REQUIRE(world.isSeaPoint(shipPos));
    auto& ship = world.addFigure(shipPos, std::make_unique<noShip>(shipPos, curPlayer));
    world.getPlayer(curPlayer).registerShip(ship);
    world.initAfterLoad();
    BOOST_TEST_REQUIRE(world.isHarborAtSea(HarborId(2), ship.getSeaID()));
    BOOST_TEST_REQUIRE(!world.isHarborAtSea(HarborId(1), ship.getSeaID()));
    BOOST_TEST_REQUIRE(world.calcDistance(yardPos, outerPos) > 14u);
    BOOST_TEST(runUntilSite(5000, BuildingType::Shipyard));
}

namespace {
/// The only gold is on an island in the inner sea, while the enemy can be reached by land and over the outer sea
struct GoldInInnerSeaFixture : FewMilitaryBuildingsFixture
{
    const MapPoint outerPos = world.getHarborPoint(HarborId(1));
    const MapPoint innerPos = world.getHarborPoint(HarborId(2));

    GoldInInnerSeaFixture()
    {
        // No other land at the inner sea has a harbor spot
        for(const HarborId harborId : {HarborId(4), HarborId(5)})
        {
            for(const MapPoint pt : world.getPointsInRadiusWithCenter(world.getHarborPoint(harborId), 3))
                world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = getLandTerrain(world.getDescription());
        }
        const MapPoint islandPos = world.getHarborPoint(HarborId(7));
        const auto water =
          world.getDescription().terrain.find([](const TerrainDesc& t) { return t.kind == TerrainKind::Water; });
        for(const MapPoint pt : world.getPointsInRadius(islandPos, 10))
        {
            if(world.calcDistance(pt, islandPos) > 7)
                world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = water;
        }
        const auto mountain =
          world.getDescription().terrain.find([](const TerrainDesc& t) { return t.is(ETerrain::Mineable); });
        const MapPoint mountainPos = world.makeMapPoint(islandPos + Position(0, 5));
        for(const MapPoint pt : world.getPointsInRadiusWithCenter(mountainPos, 2))
        {
            world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = mountain;
            world.getNodeWriteable(pt).resources = Resource(ResourceType::Gold, 7);
        }
        BOOST_TEST_REQUIRE(MapLoader::initSeasAndHarbors(world));
        BOOST_TEST_REQUIRE(world.getNumHarborPoints() == 6u);
        BOOST_TEST_REQUIRE(world.getHarborPoint(HarborId(5)) == islandPos);
        // Enough for a harbor although the enemy can be reached by land
        for(const int x : {-16, -13, -10, 10, 13, 16})
        {
            for(const int y : {-4, 4})
            {
                const MapPoint pos = world.makeMapPoint(hqPos + Position(x, y));
                auto* bld = static_cast<nobMilitary*>(
                  BuildingFactory::createBuilding(world, BuildingType::Barracks, pos, curPlayer, Nation::Romans));
                auto& soldier = world.addFigure(pos, std::make_unique<nofPassiveSoldier>(pos, curPlayer, bld, bld, 0));
                world.getPlayer(curPlayer).increaseInventoryJob(soldier.getJobType(), 1);
                soldier.walkToGoal();
            }
        }
        addHarbor(outerPos);
        const MapPoint shipPos = world.makeMapPoint(outerPos - Position(0, 4));
        BOOST_TEST_REQUIRE(world.isSeaPoint(shipPos));
        world.getPlayer(curPlayer).registerShip(world.addFigure(shipPos, std::make_unique<noShip>(shipPos, curPlayer)));
        const MapPoint yardPos = world.makeMapPoint(outerPos + Position(-8, 2));
        BOOST_TEST_REQUIRE(
          BuildingFactory::createBuilding(world, BuildingType::Shipyard, yardPos, curPlayer, Nation::Romans));
        world.initAfterLoad();
    }

    void addHarbor(const MapPoint pos)
    {
        BOOST_TEST_REQUIRE(
          BuildingFactory::createBuilding(world, BuildingType::HarborBuilding, pos, curPlayer, Nation::Romans));
    }
};
} // namespace

// Usually one harbor is enough for the same land
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsHarborAtSeaWithGold, GoldInInnerSeaFixture)
{
    BOOST_TEST(runUntilSite(5000, BuildingType::HarborBuilding));
    BOOST_TEST(world.getSpecObj<noBuildingSite>(innerPos));
}

// The existing ship can't get there
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsShipyardAtSeaWithGold, GoldInInnerSeaFixture)
{
    addHarbor(innerPos);
    world.initAfterLoad();
    BOOST_TEST(runUntilSite(5000, BuildingType::Shipyard));
}

namespace {
/// Only the inner sea leads to free land. There is no gold anywhere, so just the land counts
struct LandInInnerSeaFixture : GoldInInnerSeaFixture
{
    LandInInnerSeaFixture()
    {
        const MapPoint islandPos = world.getHarborPoint(HarborId(5));
        for(const MapPoint pt : world.getPointsInRadiusWithCenter(islandPos, 8))
            world.setResource(pt, Resource());
    }
};
} // namespace

// No ship reaches land for another colony, so one more harbor is useful although there is one on the same land
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsHarborAtSeaWithFreeLand, LandInInnerSeaFixture)
{
    BOOST_TEST(runUntilSite(5000, BuildingType::HarborBuilding));
    BOOST_TEST(world.getSpecObj<noBuildingSite>(innerPos));
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsShipyardAtSeaWithFreeLand, LandInInnerSeaFixture)
{
    addHarbor(innerPos);
    world.initAfterLoad();
    BOOST_TEST(runUntilSite(5000, BuildingType::Shipyard));
}

// No land route leads from home to the enemy, but the colony next to them has enough soldiers
BOOST_FIXTURE_TEST_CASE(AdvancedAIAttacksFromColony, FewMilitaryBuildingsFixture)
{
    // Otherwise the enemy could be reached by sea
    ggs.setSelection(AddonId::SEA_ATTACK, 2);
    const auto water = world.getNode(MapPoint(0, 0)).t1;
    for(const MapCoord y : {hqPos.y + 10, hqPos.y + 11, hqPos.y + 12})
    {
        for(MapPoint pt(0, y); pt.x < world.getWidth(); ++pt.x)
            world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = water;
    }
    const auto addBuilding = [&](const MapPoint pos, const unsigned char player, const unsigned numSoldiers) {
        auto* bld = static_cast<nobMilitary*>(
          BuildingFactory::createBuilding(world, BuildingType::Watchtower, pos, player, Nation::Romans));
        const unsigned rank = player == curPlayer ? 4 : 0;
        for(unsigned i = 0; i < numSoldiers; i++)
        {
            auto& soldier = world.addFigure(pos, std::make_unique<nofPassiveSoldier>(pos, player, bld, bld, rank));
            world.getPlayer(player).increaseInventoryJob(soldier.getJobType(), 1);
            soldier.walkToGoal();
        }
        return bld;
    };
    const MapPoint colonyPos = world.makeMapPoint(hqPos + Position(-6, 28));
    const MapPoint enemyPos = world.makeMapPoint(hqPos + Position(6, 28));
    addBuilding(colonyPos, curPlayer, 6);
    const nobMilitary* enemyBld = addBuilding(enemyPos, curPlayer + 1, 1);
    GoodsAndPeopleCounts goods;
    goods[Job::General] = 20;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    world.initAfterLoad();
    world.setVisibility(enemyPos, curPlayer, Visibility::Visible);
    BOOST_TEST_REQUIRE(!world.findHumanPath(world.getPlayer(curPlayer).getHQPos(), colonyPos, 100));
    runUntil(5000, [&] { return enemyBld->isUnderAttack(); });
    BOOST_TEST(enemyBld->isUnderAttack());
}

// Nobody can walk to the enemy, but a catapult can reach the building
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsCatapultAgainstUnreachableEnemy, FewMilitaryBuildingsFixture)
{
    const auto water = world.getNode(MapPoint(0, 0)).t1;
    for(const MapCoord y : {hqPos.y + 10, hqPos.y + 11, hqPos.y + 12})
    {
        for(MapPoint pt(0, y); pt.x < world.getWidth(); ++pt.x)
            world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = water;
    }
    const MapPoint enemyPos = world.makeMapPoint(hqPos + Position(4, 16));
    const unsigned char enemy = curPlayer + 1;
    auto* enemyBld = static_cast<nobMilitary*>(
      BuildingFactory::createBuilding(world, BuildingType::Barracks, enemyPos, enemy, Nation::Romans));
    auto& soldier =
      world.addFigure(enemyPos, std::make_unique<nofPassiveSoldier>(enemyPos, enemy, enemyBld, enemyBld, 0));
    world.getPlayer(enemy).increaseInventoryJob(soldier.getJobType(), 1);
    soldier.walkToGoal();
    world.initAfterLoad();
    world.setVisibility(enemyPos, curPlayer, Visibility::Visible);
    GoodsAndPeopleCounts goods;
    goods[GoodType::Boards] = 1000;
    goods[GoodType::Stones] = 1000;
    goods[Job::General] = 100;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    const MapPoint hqFlagPos = world.getNeighbour(hqPos, Direction::SouthEast);
    BOOST_TEST_REQUIRE(!world.findHumanPath(hqFlagPos, enemyBld->getFlagPos(), 200));
    BOOST_TEST(runUntilSite(20000, BuildingType::Catapult));
}

using SeaWorldWide = SeaWorldWithGCExecution<2, 160, 62>;

// The harbor spot is too far away for a single military building, and there is only material for a few
BOOST_FIXTURE_TEST_CASE(AdvancedAIAdvancesToDistantHarborSpot, SeaWorldWide)
{
    initGameRNG();
    ggs.setSelection(AddonId::SEA_ATTACK, 0);
    const MapPoint oldHQPos = world.getPlayer(curPlayer).getHQPos();
    // Separate the land at the top from the rest, so only ships reach the enemy
    const auto water = world.getNode(MapPoint(0, 0)).t1;
    for(const MapCoord y : {oldHQPos.y + 10, oldHQPos.y + 11, oldHQPos.y + 12})
    {
        for(MapPoint pt(0, y); pt.x < world.getWidth(); ++pt.x)
            world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = water;
    }
    const MapPoint hqPos = world.makeMapPoint(oldHQPos + Position(-30, 0));
    BuildingFactory::createBuilding(world, BuildingType::Headquarters, hqPos, curPlayer, Nation::Romans);
    destroyBldAndFire(world, oldHQPos);
    BOOST_TEST_REQUIRE(world.getPlayer(curPlayer).getHQPos() == hqPos);
    world.initAfterLoad();
    BOOST_TEST_REQUIRE(world.getNode(world.getHarborPoint(HarborId(1))).owner == 0u);
    BOOST_TEST_REQUIRE(world.getNode(world.getHarborPoint(HarborId(2))).owner == 0u);

    GoodsAndPeopleCounts goods;
    goods[GoodType::Boards] = 30;
    goods[GoodType::Stones] = 30;
    goods[Job::Builder] = 10;
    goods[Job::Helper] = 50;
    goods[Job::Private] = 45;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);

    const auto ownsHarborSpot = [&]() {
        return world.getNode(world.getHarborPoint(HarborId(1))).owner == curPlayer + 1u
               || world.getNode(world.getHarborPoint(HarborId(2))).owner == curPlayer + 1u;
    };
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 20000 && !ownsHarborSpot(); gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST(ownsHarborSpot());
}

// There is enough space in all other directions, but only the site behind the trees leads to the harbor
namespace {
/// Trees block the only way from the HQ to the only site for a military building towards the harbor spot
struct TreesBeforeHarborSpotFixture : SeaWorldWide
{
    MapPoint harborPos, sitePos;
    std::vector<MapPoint> trees;
    unsigned forestRadius = 3;
    unsigned numWoodcutters = 4;
    unsigned numBoards = 200;
    unsigned maxGF = 10000;
    bool hasTreesOnWay = true;
    /// There is water next to the way, so new military buildings gain hardly any land
    bool isWayNarrow = false;
    /// Without space for other military buildings it has to go there
    const std::function<bool(MapPoint)> isOutsideHome = [this](const MapPoint pt) {
        const MapPoint hqPos = world.getPlayer(curPlayer).getHQPos();
        return pt.y < hqPos.y + 10 && world.calcDistance(pt, hqPos) > 4;
    };
    /// Changes the finished world before the AI starts
    std::function<void()> prepareWorld;
    /// These points are blocked until the AI chose the places for its first woodcutters
    std::vector<MapPoint> latePts;

    void runAi(unsigned hqDistance, unsigned siteDistance, const std::function<bool(MapPoint)>& isBlocked,
               const std::function<bool()>& isDone);
};

void TreesBeforeHarborSpotFixture::runAi(const unsigned hqDistance, const unsigned siteDistance,
                                         const std::function<bool(MapPoint)>& isBlocked,
                                         const std::function<bool()>& isDone)
{
    initGameRNG();
    ggs.setSelection(AddonId::SEA_ATTACK, 0);
    const MapPoint oldHQPos = world.getPlayer(curPlayer).getHQPos();
    // Separate the land at the top from the rest, so only ships reach the enemy
    const auto water = world.getNode(MapPoint(0, 0)).t1;
    for(const MapCoord y : {oldHQPos.y + 10, oldHQPos.y + 11, oldHQPos.y + 12})
    {
        for(MapPoint pt(0, y); pt.x < world.getWidth(); ++pt.x)
            world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = water;
    }
    harborPos = world.getHarborPoint(HarborId(1));
    const MapPoint otherHarborPos = world.getHarborPoint(HarborId(2));
    world.setNO(otherHarborPos, new noStaticObject(otherHarborPos, 500));
    const MapPoint hqPos = world.makeMapPoint(harborPos - Position(hqDistance, 0));
    BuildingFactory::createBuilding(world, BuildingType::Headquarters, hqPos, curPlayer, Nation::Romans);
    destroyBldAndFire(world, oldHQPos);
    BOOST_TEST_REQUIRE(world.getPlayer(curPlayer).getHQPos() == hqPos);
    sitePos = world.makeMapPoint(harborPos - Position(siteDistance, 0));
    std::vector<MapPoint> lane = {world.getNeighbour(hqPos, Direction::SouthEast)};
    while(lane.back() != world.getNeighbour(sitePos, Direction::SouthEast))
        lane.push_back(world.getNeighbour(lane.back(), Direction::East));
    BOOST_TEST_REQUIRE(lane.size() > 5u);
    trees.assign(lane.end() - 3, lane.end() - 1);
    // The harbor spot belongs to the same land
    while(world.calcDistance(lane.back(), harborPos) > 2)
        lane.push_back(world.getNeighbour(lane.back(), Direction::East));
    RTTR_FOREACH_PT(MapPoint, world.getSize())
    {
        if(isBlocked(pt) && world.calcDistance(harborPos, pt) > 2 && !world.isWaterPoint(pt)
           && !helpers::contains(lane, pt) && pt != sitePos && world.getNO(pt)->getType() == NodalObjectType::Nothing)
            world.setNO(pt, new noStaticObject(pt, 500));
    }
    if(isWayNarrow)
    {
        constexpr int narrowWidth = 3;
        for(const MapPoint wayPt : lane)
        {
            for(int y = narrowWidth; y < 10; y++)
            {
                for(const int dy : {-y, y})
                {
                    const MapPoint pt = world.makeMapPoint(Position(wayPt) + Position(0, dy));
                    if(isBlocked(pt) && world.calcDistance(harborPos, pt) > 4)
                        world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = water;
                }
            }
        }
    }
    for(const MapPoint pt : trees)
    {
        if(hasTreesOnWay)
            world.setNO(pt, new noTree(pt, 0, 3));
    }
    // Woodcutters find more trees elsewhere
    for(const MapPoint pt : world.getPointsInRadius(world.makeMapPoint(hqPos - Position(9, 0)), forestRadius))
    {
        if(world.getNO(pt)->getType() == NodalObjectType::Nothing && !world.isWaterPoint(pt))
            world.setNO(pt, new noTree(pt, 0, 3));
    }
    world.initAfterLoad();
    BOOST_TEST_REQUIRE(world.getNode(harborPos).owner == 0u);
    if(prepareWorld)
        prepareWorld();

    GoodsAndPeopleCounts goods;
    goods[GoodType::Boards] = numBoards;
    goods[GoodType::Stones] = 200;
    goods[Job::Builder] = 10;
    goods[Job::Helper] = 50;
    goods[Job::Woodcutter] = numWoodcutters;
    goods[Job::Private] = 100;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < maxGF && !isDone(); gf++)
    {
        if(gf == 1000)
        {
            for(const MapPoint pt : latePts)
            {
                if(world.getNO(pt)->getType() == NodalObjectType::Object)
                    world.destroyNO(pt);
                world.recalcBQAroundPoint(pt);
            }
        }
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
}
} // namespace

BOOST_FIXTURE_TEST_CASE(AdvancedAIFellsTreesOnWayToHarborSpot, TreesBeforeHarborSpotFixture)
{
    const auto isClaimed = [&]() noexcept { return world.getNode(harborPos).owner == curPlayer + 1u; };
    runAi(
      15, 7, [&](const MapPoint pt) { return world.calcDistance(harborPos, pt) <= 10; }, isClaimed);
    BOOST_TEST(isClaimed());
}

// Several military buildings have to lead to the harbor spot one after the other
BOOST_FIXTURE_TEST_CASE(AdvancedAIFellsTreesFarFromHarborSpot, TreesBeforeHarborSpotFixture)
{
    const auto hasWoodcutter = [&] {
        return helpers::containsIf(world.getPlayer(curPlayer).getBuildingRegister().getBuildingSites(),
                                   [&](const noBuildingSite* site) {
                                       return site->getBuildingType() == BuildingType::Woodcutter
                                              && world.calcDistance(site->getPos(), trees.front()) <= 6;
                                   });
    };
    const MapPoint gapPos = world.makeMapPoint(world.getHarborPoint(HarborId(1)) - Position(19, 0));
    latePts = world.getPointsInRadiusWithCenter(gapPos, 1);
    const auto isBlocked = [&](const MapPoint pt) {
        return pt.x > world.getPlayer(curPlayer).getHQPos().x && world.calcDistance(sitePos, pt) > 1;
    };
    forestRadius = 6;
    numWoodcutters = 6;
    // Without need they get there much later
    maxGF = 2000;
    runAi(22, 14, isBlocked, hasWoodcutter);
    BOOST_TEST(hasWoodcutter());
}

// There is no space for a building which leads much closer to the harbor spot
BOOST_FIXTURE_TEST_CASE(AdvancedAIAdvancesToHarborSpotInSmallSteps, TreesBeforeHarborSpotFixture)
{
    hasTreesOnWay = false;
    isWayNarrow = true;
    numBoards = 20;
    maxGF = 30000;
    const auto isSiteUsed = [&]() { return world.isMilitaryBuildingOnNode(sitePos, true); };
    runAi(17, 12, isOutsideHome, isSiteUsed);
    BOOST_TEST(isSiteUsed());
}

// The shortest way to the next flag leads over the site. Next to it there is no space for a flag on the road around it
BOOST_FIXTURE_TEST_CASE(AdvancedAIKeepsSiteTowardsHarborSpotWithoutSpaceForFlag, TreesBeforeHarborSpotFixture)
{
    hasTreesOnWay = false;
    const auto isBlocked = [&](const MapPoint pt) {
        return isOutsideHome(pt) && pt.y + 1 != sitePos.y && pt != world.getNeighbour(sitePos, Direction::West);
    };
    prepareWorld = [&]() {
        const MapPoint hqFlagPos = world.getNeighbour(world.getPlayer(curPlayer).getHQPos(), Direction::SouthEast);
        const MapPoint siteFlagPos = world.getNeighbour(sitePos, Direction::SouthEast);
        for(MapPoint pt = world.makeMapPoint(siteFlagPos - Position(2, 0)); isOutsideHome(pt);
            pt = world.getNeighbour(pt, Direction::West))
        {
            world.setNO(pt, new noStaticObject(pt, 500));
            world.recalcBQAroundPoint(pt);
        }
        const MapPoint flagPos = world.getNeighbour(sitePos, Direction::NorthWest);
        const MapPoint wellPos = world.getNeighbour(flagPos, Direction::NorthWest);
        world.destroyNO(wellPos, false);
        // The AI removes unused roads
        BuildingFactory::createBuilding(world, BuildingType::Well, wellPos, curPlayer, Nation::Romans);
        const std::vector<Direction> road = findRoadPath(hqFlagPos, flagPos, world);
        BOOST_TEST_REQUIRE(!road.empty());
        this->BuildRoad(hqFlagPos, false, road);
        BOOST_TEST_REQUIRE(world.getPointRoad(hqFlagPos, road.front()) != PointRoad::None);
        MapPoint pt = hqFlagPos;
        for(const Direction dir : road)
        {
            pt = world.getNeighbour(pt, dir);
            this->SetFlag(pt);
        }
    };
    const auto isConnected = [&]() {
        const auto* site = world.getSpecObj<noBaseBuilding>(sitePos);
        return site && helpers::countIf(site->getFlag()->getRoutes(), [](const RoadSegment* road) { return road; }) > 1;
    };
    runAi(21, 14, isBlocked, isConnected);
    BOOST_TEST(isConnected());
}

// A flag next to the position of the harbor flag prevents the harbor
BOOST_FIXTURE_TEST_CASE(AdvancedAIRemovesFlagNextToHarborFlag, SeaWorldWithGCExecution<2>)
{
    initGameRNG();
    ggs.setSelection(AddonId::SEA_ATTACK, 0);
    const MapPoint harborPos = world.getHarborPoint(HarborId(2));
    const MapPoint harborFlagPos = world.getNeighbour(harborPos, Direction::SouthEast);
    const MapPoint flagPos = world.getNeighbour(harborFlagPos, Direction::East);
    BOOST_TEST_REQUIRE(world.calcDistance(harborPos, flagPos) == 2u);
    BOOST_TEST_REQUIRE(world.getBQ(harborPos, curPlayer) == BuildingQuality::Harbor);
    // It belongs to the road of a building, so it is in use
    const MapPoint hqFlagPos = world.getNeighbour(world.getPlayer(curPlayer).getHQPos(), Direction::SouthEast);
    const MapPoint bldPos = world.makeMapPoint(harborPos + Position(5, -4));
    BuildingFactory::createBuilding(world, BuildingType::Woodcutter, bldPos, curPlayer, Nation::Romans);
    this->SetFlag(flagPos);
    for(const MapPoint& target : {hqFlagPos, world.getNeighbour(bldPos, Direction::SouthEast)})
    {
        const std::vector<Direction> road = findRoadPath(flagPos, target, world);
        BOOST_TEST_REQUIRE(!road.empty(), "No road to " << target);
        this->BuildRoad(flagPos, false, road);
        BOOST_TEST_REQUIRE(world.getPointRoad(flagPos, road.front()) != PointRoad::None);
    }
    BOOST_TEST_REQUIRE(world.getSpecObj<noFlag>(flagPos));
    BOOST_TEST_REQUIRE(world.getBQ(harborPos, curPlayer) != BuildingQuality::Harbor);

    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 3000 && world.getSpecObj<noFlag>(flagPos); gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST(!world.getSpecObj<noFlag>(flagPos));
    BOOST_TEST(world.getBQ(harborPos, curPlayer) == BuildingQuality::Harbor);
}

namespace {
/// There is a flag at a harbor spot next to another harbor
struct HarborNeighborsFixture : SeaWorldWithGCExecution<2>
{
    const MapPoint harborPos;
    MapPoint neighborPos;

    HarborNeighborsFixture() : harborPos(world.getHarborPoint(HarborId(2)))
    {
        initGameRNG();
        ggs.setSelection(AddonId::SEA_ATTACK, 0);
        const std::vector<MapPoint> spots = world.getMatchingPointsInRadius(harborPos, 6, [&](const MapPoint pt) {
            return pt.x < harborPos.x && world.calcDistance(pt, harborPos) >= 5
                   && world.getBQ(pt, curPlayer) == BuildingQuality::Castle
                   && helpers::containsIf(world.getPointsInRadius(pt, 2),
                                          [&](const MapPoint curPt) { return world.isSeaPoint(curPt); });
        });
        BOOST_TEST_REQUIRE(!spots.empty());
        neighborPos = spots.front();
        BOOST_TEST_REQUIRE(MapLoader::initSeasAndHarbors(world, {neighborPos}));
        BOOST_TEST_REQUIRE(world.getHarborPoint(HarborId(2)) == harborPos);
        world.recalcBQAroundPointBig(neighborPos);
        BOOST_TEST_REQUIRE(world.getBQ(neighborPos, curPlayer) == BuildingQuality::Harbor);
    }

    void checkKeepsFlag()
    {
        BOOST_TEST_REQUIRE(world.getBQ(harborPos, curPlayer) == BuildingQuality::Harbor);
        const MapPoint flagPos =
          world.getNeighbour(world.getNeighbour(harborPos, Direction::SouthEast), Direction::East);
        // It belongs to the road of a building, so it is in use
        const MapPoint hqFlagPos = world.getNeighbour(world.getPlayer(curPlayer).getHQPos(), Direction::SouthEast);
        this->SetFlag(flagPos);
        const MapPoint bldPos = world.makeMapPoint(harborPos + Position(5, -4));
        BuildingFactory::createBuilding(world, BuildingType::Woodcutter, bldPos, curPlayer, Nation::Romans);
        for(const MapPoint& target : {hqFlagPos, world.getNeighbour(bldPos, Direction::SouthEast)})
        {
            const std::vector<Direction> road = findRoadPath(flagPos, target, world);
            BOOST_TEST_REQUIRE(!road.empty(), "No road to " << target);
            this->BuildRoad(flagPos, false, road);
            BOOST_TEST_REQUIRE(world.getPointRoad(flagPos, road.front()) != PointRoad::None);
        }
        BOOST_TEST_REQUIRE(world.getSpecObj<noFlag>(flagPos));

        advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
        for(unsigned gf = 0; gf < 3000; gf++)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
            BOOST_TEST_REQUIRE(world.getSpecObj<noFlag>(flagPos));
        }
    }
};
} // namespace

// Another harbor next to a finished one would be of no use, so roads and buildings may use the land
BOOST_FIXTURE_TEST_CASE(AdvancedAIKeepsFlagAtHarborSpotNextToHarbor, HarborNeighborsFixture)
{
    BuildingFactory::createBuilding(world, BuildingType::HarborBuilding, neighborPos, curPlayer, Nation::Romans);
    world.recalcBQAroundPointBig(neighborPos);
    checkKeepsFlag();
}

// Without the land around it, the first harbor might never get a road and stay a building site
BOOST_FIXTURE_TEST_CASE(AdvancedAIKeepsFlagAtHarborSpotNextToHarborSite, HarborNeighborsFixture)
{
    world.SetBuildingSite(BuildingType::HarborBuilding, neighborPos, curPlayer);
    BOOST_TEST_REQUIRE(world.getSpecObj<noBuildingSite>(neighborPos));
    checkKeepsFlag();
}

// Leveling the ground for a building next to a harbor spot can make it useless forever
BOOST_FIXTURE_TEST_CASE(AdvancedAIKnowsWhenLevelingRuinsHarborSpot, SeaWorldWithGCExecution<2>)
{
    const MapPoint harborPos = world.getHarborPoint(HarborId(2));
    const int altitude = world.getNode(harborPos).altitude;
    const auto isHarborPossible = [&] { return world.getNode(harborPos).bq == BuildingQuality::Harbor; };
    BOOST_TEST_REQUIRE(isHarborPossible());
    unsigned numRuined = 0;
    for(const MapPoint pt : world.getPointsInRadius(harborPos, 4))
    {
        if(world.calcDistance(pt, harborPos) < 3)
            continue; // Would be blocked by the building itself
        for(const int diff : {-4, -3, -2, -1, 0, 1, 2, 3, 4})
        {
            BOOST_TEST_CONTEXT("Building at " << pt << " with height difference " << diff)
            {
                world.changeAltitude(pt, altitude + diff);
                BOOST_TEST_REQUIRE(isHarborPossible());
                const bool isRuined = advai::ruinsHarborGround(world, BuildingType::Sawmill, pt, harborPos);
                BOOST_TEST(!advai::ruinsHarborGround(world, BuildingType::Woodcutter, pt, harborPos));
                // Same as what the planer does
                for(const auto dir : helpers::enumRange<Direction>())
                {
                    if(dir != Direction::SouthEast)
                        world.changeAltitude(world.getNeighbour(pt, dir), altitude + diff);
                }
                BOOST_TEST(isRuined == !isHarborPossible());
                numRuined += isRuined;
                world.changeAltitude(pt, altitude);
                for(const MapPoint nb : world.getNeighbours(pt))
                    world.changeAltitude(nb, altitude);
                BOOST_TEST_REQUIRE(isHarborPossible());
            }
        }
    }
    BOOST_TEST(numRuined > 0u);
}

// A harbor founded from a ship may be so close to the enemy that its flag is at the border
BOOST_FIXTURE_TEST_CASE(NewHarborKeepsFlagAtBorder, SeaWorldWithGCExecution<2>)
{
    const unsigned char enemy = 1 - curPlayer;
    unsigned numBorderFlags = 0;
    for(const HarborId harborId : helpers::idRange<HarborId>(world.getNumHarborPoints()))
    {
        const MapPoint harborPos = world.getHarborPoint(harborId);
        const MapPoint flagPos = world.getNeighbour(harborPos, Direction::SouthEast);
        if(world.getNode(flagPos).owner != 0)
            continue;
        // The land of the enemy starts right next to the flag once the harbor claims its own
        const MapPoint enemyPos = world.makeMapPoint(flagPos + Position(2, 0));
        BuildingFactory::createBuilding(world, BuildingType::Headquarters, enemyPos, enemy, Nation::Romans);
        world.destroyNO(harborPos, false);
        const auto* harbor = static_cast<const nobHarborBuilding*>(
          BuildingFactory::createBuilding(world, BuildingType::HarborBuilding, harborPos, curPlayer, Nation::Romans));
        BOOST_TEST_REQUIRE(world.isBorderNode(flagPos, curPlayer + 1));
        BOOST_TEST_REQUIRE(harbor->getFlag());
        BOOST_TEST(harbor->getFlag()->getRoute(Direction::NorthWest));
        ++numBorderFlags;
    }
    BOOST_TEST(numBorderFlags > 0u);
}

// The flags of the captured buildings are walled in, only a flag between them can be connected to the harbor
BOOST_FIXTURE_TEST_CASE(AdvancedAIConnectsRoadsOfGarrisonToHarbor, SeaWorldWithGCExecution<2>)
{
    initGameRNG();
    ggs.setSelection(AddonId::SEA_ATTACK, 0);
    const MapPoint hqPos = world.getPlayer(curPlayer).getHQPos();
    // Separate the land at the top from the rest, so only ships reach the other harbor spots
    const auto water = world.getNode(MapPoint(0, 0)).t1;
    for(const MapCoord y : {hqPos.y + 10, hqPos.y + 11, hqPos.y + 12})
    {
        for(MapPoint pt(0, y); pt.x < world.getWidth(); ++pt.x)
            world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = water;
    }
    world.initAfterLoad();
    MapPoint harborPos = MapPoint::invalid();
    for(const HarborId harborId : helpers::idRange<HarborId>(world.getNumHarborPoints()))
    {
        const MapPoint pt = world.getHarborPoint(harborId);
        if(world.getNode(pt).owner == 0 && !world.findHumanPath(hqPos, pt))
            harborPos = pt;
    }
    BOOST_TEST_REQUIRE(harborPos.isValid());
    const auto* harbor = static_cast<const nobHarborBuilding*>(
      BuildingFactory::createBuilding(world, BuildingType::HarborBuilding, harborPos, curPlayer, Nation::Romans));
    world.initAfterLoad();

    // Two buildings connected via a flag between them
    const auto canBuild = [&](const MapPoint pt) {
        return world.calcDistance(pt, harborPos) >= 3 && canUseBq(world.getBQ(pt, curPlayer), BuildingQuality::Hut);
    };
    const auto occupy = [&](const MapPoint pos) {
        auto* bld = static_cast<nobMilitary*>(
          BuildingFactory::createBuilding(world, BuildingType::Barracks, pos, curPlayer, Nation::Romans));
        auto& soldier = world.addFigure(pos, std::make_unique<nofPassiveSoldier>(pos, curPlayer, bld, bld, 0));
        world.getPlayer(curPlayer).increaseInventoryJob(soldier.getJobType(), 1);
        soldier.walkToGoal();
        return bld->getFlagPos();
    };
    MapPoint middle = MapPoint::invalid();
    std::vector<MapPoint> milPositions;
    for(const MapPoint pt : world.getPointsInRadius(harborPos, 6))
    {
        if(!canBuild(pt) || findRoadPath(pt, harbor->getFlagPos(), world).empty())
            continue;
        milPositions.clear();
        for(const int x : {-4, 4})
        {
            const MapPoint milPos = world.makeMapPoint(pt + Position(x, 0));
            if(canBuild(milPos) && findRoadPath(pt, world.getNeighbour(milPos, Direction::SouthEast), world).size() < 7)
                milPositions.push_back(milPos);
        }
        if(milPositions.size() == 2u)
        {
            middle = pt;
            break;
        }
    }
    BOOST_TEST_REQUIRE(middle.isValid());
    this->SetFlag(middle);
    BOOST_TEST_REQUIRE(world.getSpecObj<noFlag>(middle));
    std::vector<MapPoint> milFlags;
    milFlags.reserve(milPositions.size());
    for(const MapPoint milPos : milPositions)
        milFlags.push_back(occupy(milPos));
    for(const MapPoint milFlagPos : milFlags)
    {
        const std::vector<Direction> road = findRoadPath(middle, milFlagPos, world);
        BOOST_TEST_REQUIRE(!road.empty());
        this->BuildRoad(middle, false, road);
        BOOST_TEST_REQUIRE(world.getPointRoad(middle, road.front()) != PointRoad::None);
        for(const MapPoint pt : world.getNeighbours(milFlagPos))
        {
            if(!world.isOnRoad(pt) && world.getNO(pt)->getBM() == BlockingManner::None)
            {
                world.destroyNO(pt, false);
                world.setNO(pt, new noStaticObject(pt, 500));
            }
        }
    }
    world.initAfterLoad();

    const auto isConnected = [&] {
        const auto* milFlag = world.getSpecObj<noFlag>(milFlags.front());
        return milFlag && harbor->getFlag()
               && world.getRoadPathFinder().pathExists(*milFlag, *harbor->getFlag(), false);
    };
    BOOST_TEST_REQUIRE(!isConnected());
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 5000 && !isConnected(); gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST(isConnected());
}

// Nothing would ever arrive in a storehouse overseas that has no road to the harbor there
BOOST_FIXTURE_TEST_CASE(AdvancedAIConnectsStorehouseToHarborOverseas, SeaWorldWithGCExecution<2>)
{
    initGameRNG();
    ggs.setSelection(AddonId::SEA_ATTACK, 0);
    const MapPoint hqPos = world.getPlayer(curPlayer).getHQPos();
    // Separate the land at the top from the rest, so only ships reach the other harbor spots
    const auto water = world.getNode(MapPoint(0, 0)).t1;
    for(const MapCoord y : {hqPos.y + 10, hqPos.y + 11, hqPos.y + 12})
    {
        for(MapPoint pt(0, y); pt.x < world.getWidth(); ++pt.x)
            world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = water;
    }
    world.initAfterLoad();
    MapPoint harborPos = MapPoint::invalid();
    for(const HarborId harborId : helpers::idRange<HarborId>(world.getNumHarborPoints()))
    {
        const MapPoint pt = world.getHarborPoint(harborId);
        if(world.getNode(pt).owner == 0 && !world.findHumanPath(hqPos, pt))
            harborPos = pt;
    }
    BOOST_TEST_REQUIRE(harborPos.isValid());
    const auto* harbor = static_cast<const nobHarborBuilding*>(
      BuildingFactory::createBuilding(world, BuildingType::HarborBuilding, harborPos, curPlayer, Nation::Romans));
    world.initAfterLoad();
    const std::vector<MapPoint> candidates = world.getPointsInRadius(harborPos, 7);
    const auto storehousePos = helpers::findIf(candidates, [&](const MapPoint pt) {
        return world.calcDistance(pt, harborPos) >= 4 && canUseBq(world.getBQ(pt, curPlayer), BuildingQuality::House)
               && !findRoadPath(world.getNeighbour(pt, Direction::SouthEast), harbor->getFlagPos(), world).empty();
    });
    BOOST_TEST_REQUIRE((storehousePos != candidates.end()));
    const auto* storehouse = static_cast<const nobBaseWarehouse*>(
      BuildingFactory::createBuilding(world, BuildingType::Storehouse, *storehousePos, curPlayer, Nation::Romans));
    world.initAfterLoad();

    const auto isConnected = [&] {
        return world.getRoadPathFinder().pathExists(*storehouse->getFlag(), *harbor->getFlag(), false);
    };
    BOOST_TEST_REQUIRE(!isConnected());
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 5000 && !isConnected(); gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST(isConnected());
}

namespace {
/// Our harbor stands next to the headquarters, the enemy is far away but reachable by land and sea
struct HomeHarborFixture : SeaWorldWide
{
    const MapPoint hqPos;
    MapPoint harborPos = MapPoint::invalid();

    explicit HomeHarborFixture(const bool isCutOff = false) : hqPos(world.getPlayer(curPlayer).getHQPos())
    {
        initGameRNG();
        ggs.setSelection(AddonId::SEA_ATTACK, 0);
        if(isCutOff)
        {
            const auto water = world.getNode(MapPoint(0, 0)).t1;
            for(const MapCoord y : {hqPos.y + 10, hqPos.y + 11, hqPos.y + 12})
            {
                for(MapPoint pt(0, y); pt.x < world.getWidth(); ++pt.x)
                    world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = water;
            }
            // Harbor buildings remember their seas, so this has to be done first
            BOOST_TEST_REQUIRE(MapLoader::initSeasAndHarbors(world));
        }
        for(const HarborId harborId : helpers::idRange<HarborId>(world.getNumHarborPoints()))
        {
            if(world.getNode(world.getHarborPoint(harborId)).owner == curPlayer + 1)
                harborPos = world.getHarborPoint(harborId);
        }
        BOOST_TEST_REQUIRE(harborPos.isValid());
        BOOST_TEST_REQUIRE(
          BuildingFactory::createBuilding(world, BuildingType::HarborBuilding, harborPos, curPlayer, Nation::Romans));
        world.initAfterLoad();
    }

    void addGoods(unsigned numGenerals)
    {
        GoodsAndPeopleCounts goods;
        goods[GoodType::Boards] = 100;
        goods[GoodType::Stones] = 100;
        goods[Job::Helper] = 50;
        goods[Job::General] = numGenerals;
        world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    }

    nobMilitary* occupy(const BuildingType type, const MapPoint pos, unsigned numSoldiers = 1)
    {
        auto* bld =
          static_cast<nobMilitary*>(BuildingFactory::createBuilding(world, type, pos, curPlayer, Nation::Romans));
        for(; numSoldiers > 0; --numSoldiers)
        {
            // Already arrived, so the building is no goal anymore
            auto& soldier = world.addFigure(pos, std::make_unique<nofPassiveSoldier>(pos, curPlayer, bld, bld, 0));
            world.getPlayer(curPlayer).increaseInventoryJob(soldier.getJobType(), 1);
            soldier.walkToGoal();
        }
        return bld;
    }

    nobMilitary* occupyOutpostAtFront()
    {
        const std::vector<MapPoint> pts = world.getPointsInRadius(hqPos, 8);
        const auto itPos = helpers::findIf(pts, [&](const MapPoint pt) {
            return world.calcDistance(pt, hqPos) >= 5 && world.getBQ(pt, curPlayer) == BuildingQuality::Castle;
        });
        BOOST_TEST_REQUIRE((itPos != pts.end()));
        nobMilitary* outpost = occupy(BuildingType::Barracks, *itPos);
        outpost->newEnemyMilitaryBuilding(FrontierDistance::Near);
        return outpost;
    }

    template<class T_Predicate>
    void runUntil(unsigned maxGFs, T_Predicate&& predicate)
    {
        advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
        for(unsigned gf = 0; gf < maxGFs && !predicate(); gf++)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
        }
    }
};

/// Only ships reach the rest of the land
struct CutOffHomeHarborFixture : HomeHarborFixture
{
    CutOffHomeHarborFixture() : HomeHarborFixture(true) {}
};
} // namespace

// Soldiers in the headquarters cannot board a ship, only those from buildings around the harbor
BOOST_FIXTURE_TEST_CASE(AdvancedAIFillsHarborGarrisonsWithIdleArmy, HomeHarborFixture)
{
    const GamePlayer& player = world.getPlayer(curPlayer);
    const auto isFilled = [&] { return player.getMilitarySetting(6) == MILITARY_SETTINGS_SCALE[6]; };
    runUntil(500, [] { return false; });
    BOOST_TEST(!isFilled());
    addGoods(60);
    runUntil(1000, isFilled);
    BOOST_TEST(isFilled());
}

// The front is too narrow for such an army
BOOST_FIXTURE_TEST_CASE(AdvancedAIFillsHarborGarrisonsBesidesFront, HomeHarborFixture)
{
    const GamePlayer& player = world.getPlayer(curPlayer);
    const auto isFilled = [&] { return player.getMilitarySetting(6) == MILITARY_SETTINGS_SCALE[6]; };
    const nobMilitary* outpost = occupyOutpostAtFront();
    addGoods(40);
    runUntil(1000, [] { return false; });
    BOOST_TEST(!isFilled());
    addGoods(40);
    runUntil(1000, isFilled);
    BOOST_TEST(isFilled());
    BOOST_TEST((outpost->getFrontierDistance() == FrontierDistance::Near));
}

// Across a strait, the enemy is near but nobody can ever be attacked from there
BOOST_FIXTURE_TEST_CASE(AdvancedAIFillsHarborGarrisonsAtQuietFront, HomeHarborFixture)
{
    const GamePlayer& player = world.getPlayer(curPlayer);
    const auto isFilled = [&] { return player.getMilitarySetting(6) == MILITARY_SETTINGS_SCALE[6]; };
    const nobMilitary* outpost = occupyOutpostAtFront();
    addGoods(40);
    runUntil(2000, [] { return false; });
    BOOST_TEST(!isFilled());
    runUntil(5000, isFilled);
    BOOST_TEST(isFilled());
    BOOST_TEST((outpost->getFrontierDistance() == FrontierDistance::Near));
}

// On an island every building is close to the coast. The last soldiers still have to move on to claim more land
BOOST_FIXTURE_TEST_CASE(AdvancedAIMovesSoldiersFromTheCoast, CutOffHomeHarborFixture)
{
    ggs.setSelection(AddonId::SEA_ATTACK, 0);
    std::vector<const nobMilitary*> garrisons;
    for(const int x : {-4, -2, 2})
        garrisons.push_back(occupy(BuildingType::Barracks, world.makeMapPoint(hqPos + Position(x, 0))));
    // Nobody is left for the building at the border
    const nobMilitary* outpost = occupy(BuildingType::Barracks, world.makeMapPoint(hqPos + Position(6, 0)), 0);
    runUntil(10000, [&] { return !outpost->isNewBuilt(); });
    BOOST_TEST(!outpost->isNewBuilt());
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIKeepsFortressAtHarbor, HomeHarborFixture)
{
    addGoods(0);
    const std::vector<MapPoint> pts = world.getPointsInRadius(harborPos, BASE_ATTACKING_DISTANCE);
    const auto itFortressPos = helpers::findIf(pts, [&](const MapPoint pt) {
        return world.calcDistanceToNearestHarbor(pt) >= SEAATTACK_DISTANCE + 2
               && world.getNode(pt).bq == BuildingQuality::Castle;
    });
    BOOST_TEST_REQUIRE((itFortressPos != pts.end()));
    const MapPoint fortressPos = *itFortressPos;
    // Other buildings around the fortress cover its territory
    occupy(BuildingType::Fortress, fortressPos);
    std::vector<MapPoint> otherPositions;
    for(const MapPoint pt : world.getPointsInRadius(fortressPos, 9))
    {
        if(world.calcDistance(pt, fortressPos) >= 4 && canUseBq(world.getBQ(pt, curPlayer), BuildingQuality::Hut)
           && helpers::countIf(otherPositions, [&](const MapPoint other) { return world.calcDistance(pt, other) < 4; })
                == 0)
        {
            otherPositions.push_back(pt);
            occupy(BuildingType::Barracks, pt);
        }
    }
    const auto getFortress = [&] { return world.getSpecObj<nobMilitary>(fortressPos); };
    BOOST_TEST_REQUIRE(getFortress()->isUseless());
    runUntil(3000, [&] { return !getFortress(); });
    BOOST_TEST(getFortress());
}

// There is no granite, so without some stones left there will never be a colony
BOOST_FIXTURE_TEST_CASE(AdvancedAISavesStonesForFirstColony, HomeHarborFixture)
{
    const auto water = world.getNode(MapPoint(0, 0)).t1;
    for(const MapCoord y : {hqPos.y + 10, hqPos.y + 11, hqPos.y + 12})
    {
        for(MapPoint pt(0, y); pt.x < world.getWidth(); ++pt.x)
            world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = water;
    }
    BuildingFactory::createBuilding(world, BuildingType::Shipyard, world.makeMapPoint(harborPos + Position(5, -3)),
                                    curPlayer, Nation::Romans);
    world.initAfterLoad();
    GoodsAndPeopleCounts goods;
    goods[GoodType::Boards] = 100;
    goods[GoodType::Stones] = 5;
    goods[Job::Builder] = 5;
    goods[Job::Planer] = 5;
    goods[Job::Helper] = 50;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    const auto& numWares = world.getPlayer(curPlayer).getInventory();
    const unsigned numStones = numWares[GoodType::Stones];
    runUntil(8000, [&] { return numWares[GoodType::Stones] < numStones; });
    BOOST_TEST(numWares[GoodType::Stones] == numStones);
}

// Without a shipyard there will never be a ship
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsShipyardFurtherAway, HomeHarborFixture)
{
    // Next to the harbor there is only space for roads and huts
    for(const MapPoint pt : world.getPointsInRadius(harborPos, 7))
    {
        if(canUseBq(world.getBQ(pt, curPlayer), BuildingQuality::House))
        {
            world.destroyNO(pt, false);
            world.setNO(pt, new noStaticObject(pt, 500));
            world.recalcBQAroundPointBig(pt);
        }
    }
    world.initAfterLoad();
    addGoods(0);
    const BuildingRegister& blds = world.getPlayer(curPlayer).getBuildingRegister();
    const auto hasShipyard = [&] {
        return !blds.getBuildings(BuildingType::Shipyard).empty()
               || helpers::containsIf(blds.getBuildingSites(), [](const noBuildingSite* site) {
                      return site->getBuildingType() == BuildingType::Shipyard;
                  });
    };
    runUntil(5000, hasShipyard);
    BOOST_TEST(hasShipyard());
}

// Next to the harbor there is often neither space for another flag nor a road without a military building at its end
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsShipyardAtShortRoadToMilitaryFlag, HomeHarborFixture)
{
    const auto flagOf = [&](const MapPoint pt) { return world.getNeighbour(pt, Direction::SouthEast); };
    const MapPoint harborFlagPos = flagOf(harborPos);
    MapPoint milPos = MapPoint::invalid(), yardPos = MapPoint::invalid();
    std::vector<MapPoint> gap;
    for(const MapPoint pt : world.getPointsInRadius(harborPos, 5))
    {
        const auto distance = world.calcDistance(flagOf(pt), harborFlagPos);
        if(distance < 2 || distance > 3 || world.getBQ(pt, curPlayer) != BuildingQuality::Castle
           || findRoadPath(flagOf(pt), harborFlagPos, world).size() != distance)
            continue;
        for(const Direction dir : helpers::enumRange<Direction>())
        {
            const MapPoint first = world.getNeighbour(flagOf(pt), dir);
            const MapPoint second = world.getNeighbour(first, dir);
            const MapPoint yardFlagPos = world.getNeighbour(second, dir);
            const MapPoint yard = world.getNeighbour(yardFlagPos, Direction::NorthWest);
            if(world.calcDistance(yardFlagPos, harborFlagPos) >= 5 && world.calcDistance(yard, flagOf(pt)) > 1
               && yard != second && world.calcDistance(yard, pt) > 2
               && world.getBQ(yard, curPlayer) == BuildingQuality::Castle)
            {
                milPos = pt;
                yardPos = yard;
                gap = {first, second};
            }
        }
    }
    BOOST_TEST_REQUIRE(yardPos.isValid());
    occupy(BuildingType::Barracks, milPos);
    world.BuildRoad(curPlayer, false, flagOf(milPos), findRoadPath(flagOf(milPos), harborFlagPos, world));

    // Nothing else has space for a road or a building
    for(const MapPoint pt : world.getPointsInRadius(harborPos, 18))
    {
        if(pt != yardPos && pt != flagOf(yardPos) && !helpers::contains(gap, pt) && world.isRoadAvailable(false, pt)
           && !world.isCoastalPointToSeaWithHarbor(pt))
        {
            world.destroyNO(pt, false);
            world.setNO(pt, new noStaticObject(pt, 500));
        }
    }
    world.initAfterLoad();
    BOOST_TEST_REQUIRE(findRoadPath(flagOf(yardPos), flagOf(milPos), world).size() == 3u);
    BOOST_TEST_REQUIRE(findRoadPath(flagOf(yardPos), harborFlagPos, world).empty());
    addGoods(0);
    const auto isConnected = [&] {
        const auto* site = world.getSpecObj<noBuildingSite>(yardPos);
        const auto* harbor = world.getSpecObj<nobHarborBuilding>(harborPos);
        return site && site->getBuildingType() == BuildingType::Shipyard
               && world.getRoadPathFinder().pathExists(*site->getFlag(), *harbor->getFlag(), false);
    };
    runUntil(5000, isConnected);
    BOOST_TEST(isConnected());
}

// The shipwright never builds a ship if the shore next to the harbor is blocked
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsShipyardInReachOfShore, HomeHarborFixture)
{
    const auto isFreeShore = [&](const MapPoint pt) {
        return world.getNO(pt)->getType() == NodalObjectType::Nothing && world.isCoastalPointToSeaWithHarbor(pt);
    };
    for(const MapPoint pt : world.getPointsInRadius(harborPos, 10))
    {
        if(isFreeShore(pt))
            world.setNO(pt, new noStaticObject(pt, 500));
    }
    world.initAfterLoad();
    addGoods(0);
    const auto& sites = world.getPlayer(curPlayer).getBuildingRegister().getBuildingSites();
    const auto findShipyard = [&] {
        return helpers::findIf(
          sites, [](const noBuildingSite* site) { return site->getBuildingType() == BuildingType::Shipyard; });
    };
    runUntil(5000, [&] { return findShipyard() != sites.end(); });
    const auto itShipyard = findShipyard();
    BOOST_TEST_REQUIRE((itShipyard != sites.end()));
    const MapPoint flagPos = (*itShipyard)->getFlagPos();
    const auto shore = world.getPointsInRadius(flagPos, 8);
    BOOST_TEST(helpers::containsIf(
      shore, [&](const MapPoint pt) { return isFreeShore(pt) && world.findHumanPath(flagPos, pt, 15); }));
}

// Without scouts no ship finds the enemy
BOOST_FIXTURE_TEST_CASE(AdvancedAIMakesBowsForScoutsOfShips, HomeHarborFixture)
{
    addGoods(5);
    const GamePlayer& player = world.getPlayer(curPlayer);
    runUntil(2000, [] { return false; });
    BOOST_TEST(player.getToolPriority(Tool::Bow) > 0u);
    GoodsAndPeopleCounts goods;
    goods[Job::Scout] = ggs.getNumScoutsExpedition();
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    runUntil(2000, [] { return false; });
    BOOST_TEST(player.getToolPriority(Tool::Bow) == 0u);
}

// A shipyard without a shipwright never builds a ship, and builders do not help there
BOOST_FIXTURE_TEST_CASE(AdvancedAIMakesHammerForFirstShipwright, HomeHarborFixture)
{
    addGoods(5);
    GoodsAndPeopleCounts goods;
    goods[Job::Builder] = 10;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    const GamePlayer& player = world.getPlayer(curPlayer);
    constexpr unsigned highestPriority = 10;
    runUntil(2000, [] { return false; });
    BOOST_TEST(player.getToolPriority(Tool::Hammer) == highestPriority);
    goods = GoodsAndPeopleCounts();
    goods[Job::Shipwright] = 1;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    runUntil(2000, [] { return false; });
    BOOST_TEST(player.getToolPriority(Tool::Hammer) < highestPriority);
}

// The soldiers would get all iron, but only the shipwright makes the harbor useful
BOOST_FIXTURE_TEST_CASE(AdvancedAIMakesHammerForShipwrightDespiteScarceSoldiers, HomeHarborFixture)
{
    ggs.setSelection(AddonId::TOOL_ORDERING, 1);
    addGoods(0);
    GoodsAndPeopleCounts goods;
    goods[GoodType::Beer] = 100;
    goods[GoodType::Fish] = 100;
    goods[Job::Builder] = 10;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    const auto findHousePos = [&] {
        const auto points = world.getPointsInRadius(hqPos, 8);
        const auto it = helpers::findIf(points, [&](const MapPoint pt) {
            return world.calcDistance(pt, hqPos) > 3 && canUseBq(world.getBQ(pt, curPlayer), BuildingQuality::House);
        });
        BOOST_TEST_REQUIRE((it != points.end()));
        return *it;
    };
    const MapPoint armoryPos = findHousePos();
    BuildingFactory::createBuilding(world, BuildingType::Armory, armoryPos, curPlayer, Nation::Romans);
    world.recalcBQAroundPointBig(armoryPos);
    occupy(BuildingType::Barracks, findHousePos());
    const GamePlayer& player = world.getPlayer(curPlayer);
    runUntil(2000, [] { return false; });
    // Other tools have to wait for the soldiers
    BOOST_TEST_REQUIRE(player.getToolsOrdered(Tool::Saw) == 0u);
    BOOST_TEST(player.getToolsOrdered(Tool::Hammer) > 0u);
}

// The colony waits for goods from home, so its sites must not prevent a new harbor there
BOOST_FIXTURE_TEST_CASE(AdvancedAIRebuildsLostHomeHarbor, CutOffHomeHarborFixture)
{
    const MapPoint hqFlagPos = world.getNeighbour(hqPos, Direction::SouthEast);
    std::vector<MapPoint> spots;
    for(const HarborId harborId : helpers::idRange<HarborId>(world.getNumHarborPoints()))
    {
        const MapPoint pt = world.getHarborPoint(harborId);
        if(world.getNode(pt).owner == 0
           && !world.findHumanPath(hqFlagPos, world.getNeighbour(pt, Direction::SouthEast), 200))
            spots.push_back(pt);
    }
    BOOST_TEST_REQUIRE(spots.size() >= 2u);
    BuildingFactory::createBuilding(world, BuildingType::HarborBuilding, spots.front(), curPlayer, Nation::Romans);
    const MapPoint sitePos = spots.back();
    for(const MapPoint pt : world.getPointsInRadiusWithCenter(sitePos, 2))
        world.setOwner(pt, curPlayer + 1);
    world.recalcBQAroundPointBig(sitePos);
    world.SetBuildingSite(BuildingType::HarborBuilding, sitePos, curPlayer);
    BOOST_TEST_REQUIRE(world.getSpecObj<noBuildingSite>(sitePos));
    destroyBldAndFire(world, harborPos);
    addGoods(0);
    world.recalcBQAroundPointBig(harborPos);

    const auto& sites = world.getPlayer(curPlayer).getBuildingRegister().getBuildingSites();
    const auto isHomeHarbor = [&](const noBuildingSite* site) {
        return site->getBuildingType() == BuildingType::HarborBuilding && site->getPos() != sitePos;
    };
    runUntil(3000, [&] { return helpers::containsIf(sites, isHomeHarbor); });
    BOOST_TEST(helpers::containsIf(sites, isHomeHarbor));
}

// Without a woodcutter the warehouses keep the last boards for one
BOOST_FIXTURE_TEST_CASE(AdvancedAIEndsEmergencyProgram, HomeHarborFixture)
{
    const auto points = world.getPointsInRadius(hqPos, 7);
    const auto itSawmill = helpers::findIf(points, [&](const MapPoint pt) {
        return world.calcDistance(pt, hqPos) >= 4 && canUseBq(world.getBQ(pt, curPlayer), BuildingQuality::House);
    });
    BOOST_TEST_REQUIRE((itSawmill != points.end()));
    BuildingFactory::createBuilding(world, BuildingType::Sawmill, *itSawmill, curPlayer, Nation::Romans);
    world.initAfterLoad();
    GoodsAndPeopleCounts goods;
    goods[GoodType::Boards] = 10;
    goods[GoodType::Stones] = 100;
    goods[GoodType::Axe] = 1;
    goods[Job::Builder] = 1;
    goods[Job::Helper] = 50;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    world.getPlayer(curPlayer).testForEmergencyProgramm();
    BOOST_TEST_REQUIRE(world.getPlayer(curPlayer).hasEmergency());

    const auto& buildings = world.getPlayer(curPlayer).getBuildingRegister();
    runUntil(10000, [&] {
        // The game does that regularly
        world.getPlayer(curPlayer).testForEmergencyProgramm();
        return !world.getPlayer(curPlayer).hasEmergency();
    });
    BOOST_TEST(!buildings.getBuildings(BuildingType::Woodcutter).empty());
    BOOST_TEST(!world.getPlayer(curPlayer).hasEmergency());
}

// The only sawmill is of little use without a woodcutter, but without a shipyard there is never a ship
BOOST_FIXTURE_TEST_CASE(AdvancedAIReplacesOnlySawmillByFirstShipyard, HomeHarborFixture)
{
    const auto points = world.getPointsInRadius(harborPos, 7);
    const auto itSawmill = helpers::findIf(points, [&](const MapPoint pt) {
        return world.calcDistance(pt, harborPos) >= 4 && canUseBq(world.getBQ(pt, curPlayer), BuildingQuality::House);
    });
    BOOST_TEST_REQUIRE((itSawmill != points.end()));
    const MapPoint sawmillPos = *itSawmill;
    BuildingFactory::createBuilding(world, BuildingType::Sawmill, sawmillPos, curPlayer, Nation::Romans);
    world.recalcBQAroundPointBig(sawmillPos);
    const auto flagOf = [&](const MapPoint pt) { return world.getNeighbour(pt, Direction::SouthEast); };
    for(const MapPoint pt : {hqPos, sawmillPos})
    {
        const auto road = findRoadPath(flagOf(pt), flagOf(harborPos), world);
        BOOST_TEST_REQUIRE(!road.empty());
        world.BuildRoad(curPlayer, false, flagOf(pt), road);
    }
    RTTR_FOREACH_PT(MapPoint, world.getSize())
    {
        if(canUseBq(world.getBQ(pt, curPlayer), BuildingQuality::Hut))
        {
            world.destroyNO(pt, false);
            world.setNO(pt, new noStaticObject(pt, 500));
            world.recalcBQAroundPointBig(pt);
        }
    }
    world.initAfterLoad();
    addGoods(0);
    const auto& sites = world.getPlayer(curPlayer).getBuildingRegister().getBuildingSites();
    const auto isShipyard = [&](const noBuildingSite* site) {
        return site->getBuildingType() == BuildingType::Shipyard && site->getPos() == sawmillPos;
    };
    runUntil(10000, [&] { return helpers::containsIf(sites, isShipyard); });
    BOOST_TEST(helpers::containsIf(sites, isShipyard));
}

// All space near the harbor is used, but one of the two sawmills can be replaced
BOOST_FIXTURE_TEST_CASE(AdvancedAIMakesRoomForFirstShipyard, HomeHarborFixture)
{
    const auto addBuilding = [&](const BuildingType type, const MapPoint center, const unsigned minDistance) {
        const auto points = world.getPointsInRadius(center, 7);
        const auto it = helpers::findIf(points, [&](const MapPoint pt) {
            return world.calcDistance(pt, center) >= minDistance
                   && canUseBq(world.getBQ(pt, curPlayer), BuildingQuality::House);
        });
        BOOST_TEST_REQUIRE((it != points.end()));
        BuildingFactory::createBuilding(world, type, *it, curPlayer, Nation::Romans);
        world.recalcBQAroundPointBig(*it);
        return *it;
    };
    const MapPoint sawmillPos = addBuilding(BuildingType::Sawmill, harborPos, 4);
    const MapPoint metalworksPos = addBuilding(BuildingType::Metalworks, harborPos, 3);
    addBuilding(BuildingType::Sawmill, hqPos, 4);
    const auto flagOf = [&](const MapPoint pt) { return world.getNeighbour(pt, Direction::SouthEast); };
    for(const MapPoint pt : {hqPos, sawmillPos})
    {
        const auto road = findRoadPath(flagOf(pt), flagOf(harborPos), world);
        BOOST_TEST_REQUIRE(!road.empty());
        world.BuildRoad(curPlayer, false, flagOf(pt), road);
    }
    for(const MapPoint pt : world.getPointsInRadius(harborPos, 16))
    {
        if(canUseBq(world.getBQ(pt, curPlayer), BuildingQuality::House))
        {
            world.destroyNO(pt, false);
            world.setNO(pt, new noStaticObject(pt, 500));
            world.recalcBQAroundPointBig(pt);
        }
    }
    world.initAfterLoad();
    addGoods(0);
    const auto& sites = world.getPlayer(curPlayer).getBuildingRegister().getBuildingSites();
    const auto findShipyard = [&] {
        return helpers::findIf(
          sites, [](const noBuildingSite* site) { return site->getBuildingType() == BuildingType::Shipyard; });
    };
    runUntil(10000, [&] { return findShipyard() != sites.end(); });
    const auto itShipyard = findShipyard();
    BOOST_TEST_REQUIRE((itShipyard != sites.end()));
    BOOST_TEST((*itShipyard)->getPos() == sawmillPos);
    // There is no other one
    BOOST_TEST(world.getSpecObj<nobUsual>(metalworksPos));
}

// Every spot for a shipyard is blocked by trees, and there is more forest elsewhere
BOOST_FIXTURE_TEST_CASE(AdvancedAIClearsForestForFirstShipyard, HomeHarborFixture)
{
    const auto flagOf = [&](const MapPoint pt) { return world.getNeighbour(pt, Direction::SouthEast); };
    const auto road = findRoadPath(flagOf(hqPos), flagOf(harborPos), world);
    BOOST_TEST_REQUIRE(!road.empty());
    world.BuildRoad(curPlayer, false, flagOf(hqPos), road);
    const auto plantTree = [&](const MapPoint pt, const unsigned type) {
        world.destroyNO(pt, false);
        world.setNO(pt, new noTree(pt, type, 3));
        world.recalcBQAroundPointBig(pt);
    };
    // Woodcutters near the headquarters do not reach the spots that can be cleared. Nobody fells pineapples
    constexpr unsigned pineapple = 5;
    for(const MapPoint pt : world.getPointsInRadius(harborPos, 16))
    {
        if(canUseBq(world.getBQ(pt, curPlayer), BuildingQuality::House))
            plantTree(pt, world.calcDistance(pt, hqPos) > 8 ? 0 : pineapple);
    }
    for(const MapPoint pt : world.getPointsInRadius(hqPos, 6))
    {
        if(pt.y < hqPos.y && pt.x % 3 == 0 && world.getNO(pt)->getType() == NodalObjectType::Nothing)
            plantTree(pt, 0);
    }
    world.initAfterLoad();
    addGoods(0);
    GoodsAndPeopleCounts goods;
    goods[Job::Woodcutter] = 2;
    goods[Job::Builder] = 5;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    const auto& sites = world.getPlayer(curPlayer).getBuildingRegister().getBuildingSites();
    const auto hasShipyardSite = [&] {
        return helpers::containsIf(
          sites, [](const noBuildingSite* site) { return site->getBuildingType() == BuildingType::Shipyard; });
    };
    runUntil(30000, hasShipyardSite);
    BOOST_TEST(hasShipyardSite());
}

// Granite on the harbor spot prevents the harbor until a quarry removes it, but there is more granite elsewhere
BOOST_FIXTURE_TEST_CASE(AdvancedAIClearsGraniteFromHarborSpot, SeaWorldWithGCExecution<2>)
{
    initGameRNG();
    const MapPoint hqPos = world.getPlayer(curPlayer).getHQPos();
    const MapPoint harborPos = world.getHarborPoint(HarborId(2));
    BOOST_TEST_REQUIRE(world.getBQ(harborPos, curPlayer) == BuildingQuality::Harbor);
    const auto addGranite = [&](const MapPoint pt) {
        world.destroyNO(pt, false);
        world.setNO(pt, new noGranite(GraniteType::One, 0));
        world.recalcBQAroundPointBig(pt);
    };
    addGranite(harborPos);
    for(const int x : {-4, 5})
    {
        for(const MapPoint pt : world.getPointsInRadius(world.makeMapPoint(hqPos + Position(x, 0)), 2))
            addGranite(pt);
    }
    world.initAfterLoad();
    BOOST_TEST_REQUIRE(world.getBQ(harborPos, curPlayer) != BuildingQuality::Harbor);
    GoodsAndPeopleCounts goods;
    goods[GoodType::Boards] = 100;
    goods[GoodType::Stones] = 100;
    goods[Job::Stonemason] = 1;
    goods[Job::Builder] = 5;
    goods[Job::Planer] = 5;
    goods[Job::Helper] = 50;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);

    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto& sites = world.getPlayer(curPlayer).getBuildingRegister().getBuildingSites();
    const auto findQuarry = [&] {
        return helpers::findIf(
          sites, [](const noBuildingSite* site) { return site->getBuildingType() == BuildingType::Quarry; });
    };
    for(unsigned gf = 0; gf < 20000 && findQuarry() == sites.end(); gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    const auto itQuarry = findQuarry();
    BOOST_TEST_REQUIRE((itQuarry != sites.end()));
    const MapPoint quarryPos = (*itQuarry)->getPos();
    const unsigned distance = world.calcDistance(quarryPos, harborPos);
    BOOST_TEST(distance <= nofFarmhand::getWorkRadius(ggs, Job::Stonemason));
    // The nearest granite is removed first
    const auto numNearer = helpers::countIf(world.getPointsInRadius(quarryPos, distance), [&](const MapPoint pt) {
        return world.getNO(pt)->getType() == NodalObjectType::Granite && world.calcDistance(quarryPos, pt) < distance;
    });
    BOOST_TEST(numNearer <= 8u);
}

// Between the trees there is only a way across the building itself, so somebody has to fell them first
BOOST_FIXTURE_TEST_CASE(AdvancedAIClearsForestAroundHarborSpot, FewMilitaryBuildingsFixture)
{
    const MapPoint harborPos = world.getHarborPoint(HarborId(2));
    // The enemy is only reachable by sea
    const auto water = world.getNode(MapPoint(0, 0)).t1;
    for(const MapCoord y : {hqPos.y + 10, hqPos.y + 11, hqPos.y + 12})
    {
        for(MapPoint pt(0, y); pt.x < world.getWidth(); ++pt.x)
            world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = water;
    }
    // The other harbor spot is blocked for good
    const MapPoint otherHarborPos = world.getHarborPoint(HarborId(1));
    world.setNO(otherHarborPos, new noStaticObject(otherHarborPos, 500));
    const MapPoint gap = world.getNeighbour(world.getNeighbour(harborPos, Direction::West), Direction::NorthWest);
    for(const MapPoint pt : world.getPointsInRadius(harborPos, 2))
    {
        if(world.calcDistance(harborPos, pt) == 2 && pt != gap)
        {
            world.destroyNO(pt, false);
            world.setNO(pt, new noTree(pt, 0, 3));
        }
    }
    world.initAfterLoad();
    // Only a lane leads there, so no woodcutter fits next to it
    std::vector<MapPoint> lane = {world.getNeighbour(hqPos, Direction::SouthEast)};
    for(const Direction dir : findRoadPath(lane.front(), gap, world))
        lane.push_back(world.getNeighbour(lane.back(), dir));
    BOOST_TEST_REQUIRE(lane.back() == gap);
    for(const MapPoint pt : world.getPointsInRadius(harborPos, 9))
    {
        if(world.calcDistance(pt, harborPos) > 2 && !helpers::contains(lane, pt)
           && canUseBq(world.getNode(pt).bq, BuildingQuality::Flag))
        {
            world.setNO(pt, new noStaticObject(pt, 500));
            world.recalcBQAroundPointBig(pt);
        }
    }
    BOOST_TEST_REQUIRE(world.getBQ(harborPos, curPlayer) == BuildingQuality::Harbor);
    GoodsAndPeopleCounts goods;
    goods[Job::Woodcutter] = 2;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    BOOST_TEST(runUntilSite(30000, BuildingType::HarborBuilding));
}

// The harbor would wait forever for the missing scout, and without a target the whole army stays at home
BOOST_FIXTURE_TEST_CASE(AdvancedAIExploresForIdleArmyWithTooFewScouts, HomeHarborFixture)
{
    BOOST_TEST_REQUIRE(ggs.getNumScoutsExpedition() == 3u);
    GoodsAndPeopleCounts goods;
    goods[Job::Scout] = 2;
    world.getSpecObj<nobHarborBuilding>(harborPos)->addToInventory(goods, true);
    goods = GoodsAndPeopleCounts();
    goods[GoodType::Bow] = 1;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    addGoods(60);
    // Exploring is only useful if there is somebody who can attack
    for(const int x : {-6, 6})
        occupy(BuildingType::Watchtower, world.makeMapPoint(harborPos + Position(x, 0)), 6);
    const HarborId harborId = world.getHarborPointID(harborPos);
    MapPoint shipPos = MapPoint::invalid();
    for(const Direction dir : helpers::enumRange<Direction>())
    {
        if(const SeaId seaId = world.getSeaId(harborId, dir))
            shipPos = world.getCoastalPoint(harborId, seaId);
    }
    BOOST_TEST_REQUIRE(shipPos.isValid());
    auto& ship = world.addFigure(shipPos, std::make_unique<noShip>(shipPos, curPlayer));
    world.getPlayer(curPlayer).registerShip(ship);

    runUntil(20000, [&] { return ship.isOnExplorationExpedition(); });
    BOOST_TEST(ship.isOnExplorationExpedition());
}

// Soldiers in the headquarters are useless as long as the enemy only attacks the colony
BOOST_FIXTURE_TEST_CASE(AdvancedAIShipsIdleSoldiersToColony, CutOffHomeHarborFixture)
{
    const HarborId homeHarborId = world.getHarborPointID(harborPos);
    SeaId seaId;
    MapPoint colonyPos = MapPoint::invalid();
    for(const HarborId harborId : helpers::idRange<HarborId>(world.getNumHarborPoints()))
    {
        const MapPoint pos = world.getHarborPoint(harborId);
        if(world.getNode(pos).owner != 0 || world.findHumanPath(harborPos, pos, 500))
            continue;
        for(const Direction dir : helpers::enumRange<Direction>())
        {
            const SeaId curSeaId = world.getSeaId(harborId, dir);
            if(curSeaId && world.isHarborAtSea(homeHarborId, curSeaId))
            {
                seaId = curSeaId;
                colonyPos = pos;
            }
        }
    }
    BOOST_TEST_REQUIRE(colonyPos.isValid());
    const auto* colony = dynamic_cast<const nobHarborBuilding*>(
      BuildingFactory::createBuilding(world, BuildingType::HarborBuilding, colonyPos, curPlayer, Nation::Romans));
    BOOST_TEST_REQUIRE(colony);
    const MapPoint shipPos = world.getCoastalPoint(homeHarborId, seaId);
    world.getPlayer(curPlayer).registerShip(world.addFigure(shipPos, std::make_unique<noShip>(shipPos, curPlayer)));
    const auto flagOf = [&](const MapPoint pt) { return world.getNeighbour(pt, Direction::SouthEast); };
    const auto road = findRoadPath(flagOf(hqPos), flagOf(harborPos), world);
    BOOST_TEST_REQUIRE(!road.empty());
    world.BuildRoad(curPlayer, false, flagOf(hqPos), road);
    world.initAfterLoad();
    addGoods(60);
    // The first ships transport the material for military buildings
    runUntil(3000, [&] { return colony->getNumSoldiers() > 0; });
    BOOST_TEST(colony->getNumSoldiers() == 0u);

    const auto points = world.getPointsInRadius(colonyPos, 8);
    const auto it = helpers::findIf(points, [&](const MapPoint pt) {
        return world.calcDistance(pt, colonyPos) >= 4 && canUseBq(world.getBQ(pt, curPlayer), BuildingQuality::Hut);
    });
    BOOST_TEST_REQUIRE((it != points.end()));
    occupy(BuildingType::Barracks, *it);
    runUntil(15000, [&] { return colony->getNumSoldiers() >= 10; });
    BOOST_TEST(colony->getNumSoldiers() >= 10u);
}

namespace {
/// An ironsmelter without coal. The only mountain is on the other side of the sea
struct CoalOverseasFixture : CutOffHomeHarborFixture
{
    const MapPoint colonyPos = world.getHarborPoint(HarborId(7));
    std::vector<MapPoint> mountainPts;
    advai::AdvancedAIPlayer ai;

    CoalOverseasFixture() : ai(curPlayer, world, AI::Level::Hard)
    {
        const MapPoint smelterPos = world.makeMapPoint(hqPos - Position(4, 0));
        BOOST_TEST_REQUIRE(
          BuildingFactory::createBuilding(world, BuildingType::Ironsmelter, smelterPos, curPlayer, Nation::Romans));
        addGoods(0);
    }

    void createMountain(const MapPoint pos)
    {
        const auto mountain =
          world.getDescription().terrain.find([](const TerrainDesc& t) { return t.is(ETerrain::Mineable); });
        BOOST_TEST_REQUIRE(!!mountain);
        mountainPts = world.getPointsInRadiusWithCenter(pos, 2);
        for(const MapPoint& pt : mountainPts)
            world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = mountain;
    }

    void addCoal()
    {
        for(const MapPoint& pt : mountainPts)
            world.setResource(pt, Resource(ResourceType::Coal, 7));
    }

    template<class T_Predicate>
    bool runAiUntil(unsigned maxGFs, T_Predicate&& predicate)
    {
        for(unsigned gf = 0; gf < maxGFs && !predicate(); gf++)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
        }
        return predicate();
    }
};
} // namespace

// Land with so little space is only worth a harbor if it has the missing coal
BOOST_FIXTURE_TEST_CASE(AdvancedAIFoundsColonyForCoal, CoalOverseasFixture)
{
    const auto water = world.getNode(MapPoint(0, 0)).t1;
    const auto isNextToHarborSpot = [&](const MapPoint pt) {
        return helpers::containsIf(helpers::idRange<HarborId>(world.getNumHarborPoints()), [&](const HarborId id) {
            return world.calcDistance(pt, world.getHarborPoint(id)) <= 2;
        });
    };
    RTTR_FOREACH_PT(MapPoint, world.getSize())
    {
        if(pt.y > hqPos.y + 12 && world.getNode(pt).owner == 0 && !isNextToHarborSpot(pt))
            world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = water;
    }
    createMountain(world.makeMapPoint(colonyPos + Position(0, 5)));
    world.initAfterLoad();
    BOOST_TEST_REQUIRE(world.getBQ(colonyPos, curPlayer) == BuildingQuality::Nothing);
    const HarborId homeId = world.getHarborPointID(harborPos);
    MapPoint shipPos = MapPoint::invalid();
    for(const Direction dir : helpers::enumRange<Direction>())
    {
        if(const SeaId seaId = world.getSeaId(homeId, dir))
            shipPos = world.getCoastalPoint(homeId, seaId);
    }
    BOOST_TEST_REQUIRE(shipPos.isValid());
    world.getPlayer(curPlayer).registerShip(world.addFigure(shipPos, std::make_unique<noShip>(shipPos, curPlayer)));

    const auto* harbor = world.getSpecObj<nobHarborBuilding>(harborPos);
    const noShip& ship = *world.getPlayer(curPlayer).getShipByID(0);
    const auto startsExpedition = [&] { return harbor->isExpeditionActive() || ship.isOnExpedition(); };
    BOOST_TEST(!runAiUntil(5000, startsExpedition));
    addCoal();
    BOOST_TEST(runAiUntil(5000, startsExpedition));
}

// Too many military buildings for the few soldiers, but the colony doesn't reach the coal yet
BOOST_FIXTURE_TEST_CASE(AdvancedAIExpandsColonyToCoal, CoalOverseasFixture)
{
    createMountain(world.makeMapPoint(colonyPos + Position(14, 7)));
    world.initAfterLoad();
    for(const int x : {-20, -18, -16, -14, -12, -10})
    {
        for(const int y : {-5, -2, 1, 4})
        {
            BuildingFactory::createBuilding(world, BuildingType::Barracks, world.makeMapPoint(hqPos + Position(x, y)),
                                            curPlayer, Nation::Romans);
        }
    }
    GoodsAndPeopleCounts soldiers;
    soldiers[Job::Private] = 28;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(soldiers, true);
    auto* colony = static_cast<nobHarborBuilding*>(
      BuildingFactory::createBuilding(world, BuildingType::HarborBuilding, colonyPos, curPlayer, Nation::Romans));
    BOOST_TEST_REQUIRE(colony);
    GoodsAndPeopleCounts goods;
    goods[GoodType::Boards] = 50;
    goods[GoodType::Stones] = 50;
    goods[Job::Builder] = 5;
    goods[Job::Helper] = 20;
    colony->addToInventory(goods, true);
    world.recalcBQAroundPointBig(colonyPos);

    const auto& sites = world.getPlayer(curPlayer).getBuildingRegister().getBuildingSites();
    const auto expandsColony = [&] {
        return helpers::containsIf(sites, [&](const noBuildingSite* site) {
            return BuildingProperties::isMilitary(site->getBuildingType())
                   && world.calcDistance(site->getPos(), colonyPos) < 15;
        });
    };
    BOOST_TEST(!runAiUntil(3000, expandsColony));
    addCoal();
    BOOST_TEST(runAiUntil(3000, expandsColony));
}

// Each military building needs a soldier, who is missing on the way to the enemy
BOOST_FIXTURE_TEST_CASE(AdvancedAILimitsGarrisonsInColonyWithoutEnemy, CoalOverseasFixture)
{
    const auto water = world.getNode(MapPoint(0, 0)).t1;
    for(const int x : {-30, -29, -28, 28, 29, 30})
    {
        for(MapPoint pt(world.makeMapPoint(colonyPos + Position(x, 0)).x, hqPos.y + 12); pt.y < world.getHeight();
            ++pt.y)
            world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = water;
    }
    world.initAfterLoad();
    GoodsAndPeopleCounts goods;
    goods[GoodType::Boards] = 50;
    goods[GoodType::Stones] = 50;
    goods[Job::Builder] = 5;
    goods[Job::Helper] = 20;
    goods[Job::Private] = 50;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    auto* colony = static_cast<nobHarborBuilding*>(
      BuildingFactory::createBuilding(world, BuildingType::HarborBuilding, colonyPos, curPlayer, Nation::Romans));
    BOOST_TEST_REQUIRE(colony);
    colony->addToInventory(goods, true);
    world.recalcBQAroundPointBig(colonyPos);
    const auto& sites = world.getPlayer(curPlayer).getBuildingRegister().getBuildingSites();
    const auto findSite = [&] {
        return helpers::findIf(sites, [&](const noBuildingSite* site) {
            return BuildingProperties::isMilitary(site->getBuildingType())
                   && world.calcDistance(site->getPos(), colonyPos) < 20;
        });
    };
    const auto expandsColony = [&] { return findSite() != sites.end(); };
    BOOST_TEST_REQUIRE(runAiUntil(3000, expandsColony));
    const auto removeSites = [&] {
        while(expandsColony())
            world.destroyNO((*findSite())->getPos());
    };
    removeSites();

    constexpr unsigned numGarrisons = 12;
    unsigned numBuilt = 0;
    for(const MapPoint pt : world.getPointsInRadius(colonyPos, 7))
    {
        if(numBuilt < numGarrisons && world.getBQ(pt, curPlayer) >= BuildingQuality::Hut
           && world.getBQ(pt, curPlayer) != BuildingQuality::Mine)
        {
            BuildingFactory::createBuilding(world, BuildingType::Barracks, pt, curPlayer, Nation::Romans);
            world.recalcBQAroundPointBig(pt);
            ++numBuilt;
        }
    }
    BOOST_TEST_REQUIRE(numBuilt == numGarrisons);
    // The AI ordered some sites before
    runAiUntil(200, [] { return false; });
    removeSites();
    BOOST_TEST(!runAiUntil(6000, expandsColony));
}

namespace {
/// Only a narrow way leads to the coal. The point next to the flag of the headquarters has no space for another flag
struct CoalBehindNarrowWayFixture : CoalOverseasFixture
{
    const MapPoint minePos = world.makeMapPoint(hqPos + Position(7, 0));
    std::vector<MapPoint> way;

    CoalBehindNarrowWayFixture()
    {
        createMountain(minePos);
        addCoal();
        const MapPoint mineFlagPos = world.getNeighbour(minePos, Direction::SouthEast);
        const MapPoint hqFlagPos = world.getNeighbour(hqPos, Direction::SouthEast);
        MapPoint curPos = mineFlagPos;
        for(const Direction dir : findRoadPath(mineFlagPos, hqFlagPos, world))
        {
            curPos = world.getNeighbour(curPos, dir);
            way.push_back(curPos);
        }
        BOOST_TEST_REQUIRE(way.size() % 2 == 1u);
        BOOST_TEST_REQUIRE(way.size() >= 5u);
        std::vector<MapPoint> openPts = way;
        openPts.insert(openPts.end(), {minePos, mineFlagPos});
        for(const MapPoint& wayPt : std::vector<MapPoint>(openPts.begin(), openPts.end()))
        {
            if(world.calcDistance(wayPt, hqFlagPos) <= 1)
                continue;
            for(const MapPoint& pt : world.getPointsInRadius(wayPt, 1))
            {
                if(!helpers::contains(openPts, pt) && world.getNO(pt)->getType() == NodalObjectType::Nothing)
                    world.setNO(pt, new noStaticObject(pt, 500));
            }
        }
        GoodsAndPeopleCounts goods;
        goods[GoodType::Boards] = 100;
        goods[Job::Miner] = 5;
        goods[Job::Woodcutter] = 5;
        goods[Job::Builder] = 5;
        world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    }

    bool isMineConnected() const
    {
        const auto* site = world.getSpecObj<noBuildingSite>(minePos);
        return site
               && site->getBuildingType() == BuildingType::CoalMine
               // One route leads to the building itself
               && helpers::countIf(site->getFlag()->getRoutes(), [](const RoadSegment* road) { return road; }) > 1;
    }
};
} // namespace

BOOST_FIXTURE_TEST_CASE(AdvancedAIConnectsCoalMineByRoadWithoutFlags, CoalBehindNarrowWayFixture)
{
    world.initAfterLoad();
    BOOST_TEST(runAiUntil(5000, [&] { return isMineConnected(); }));
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIFellsTreesOnWayToCoal, CoalBehindNarrowWayFixture)
{
    const MapPoint treePos = way[1];
    world.setNO(treePos, new noTree(treePos, 0, 3));
    world.initAfterLoad();
    BOOST_TEST(runAiUntil(15000, [&] { return isMineConnected(); }));
}

BOOST_AUTO_TEST_SUITE_END()
