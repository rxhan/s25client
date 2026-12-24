// Copyright (C) 2005 - 2026 Settlers Freaks (sf-team at siedler25.org)
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "GamePlayer.h"
#include "PointOutput.h"
#include "Ware.h"
#include "ai/advai/AdvancedAIPlayer.h"
#include "ai/advai/HarborGround.h"
#include "buildings/noBuildingSite.h"
#include "buildings/nobHarborBuilding.h"
#include "buildings/nobMilitary.h"
#include "buildings/nobShipYard.h"
#include "factories/BuildingFactory.h"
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
#include "nodeObjs/noShip.h"
#include "nodeObjs/noStaticObject.h"
#include "gameTypes/GameTypesOutput.h"
#include "gameTypes/Resource.h"
#include "gameData/BuildingProperties.h"
#include "gameData/WorldDescription.h"
#include "rttr/test/testHelpers.hpp"
#include <boost/test/unit_test.hpp>

// LCOV_EXCL_START
#define RTTR_ENUM_OUTPUT(EnumName)                                                 \
    static std::ostream& operator<<(std::ostream& out, const EnumName e)           \
    {                                                                              \
        return out << #EnumName "::" << static_cast<unsigned>(rttr::enum_cast(e)); \
    }

RTTR_ENUM_OUTPUT(nobShipYard::Mode)
// LCOV_EXCL_STOP

namespace {
std::vector<Direction> FindRoadPath(const MapPoint fromPt, const MapPoint toPt, const GameWorldBase& world)
{
    return FindPathForRoad(world, fromPt, toPt, false);
}
} // namespace

BOOST_AUTO_TEST_SUITE(SeafaringTestSuite)

BOOST_FIXTURE_TEST_CASE(HarborPlacing, SeaWorldWithGCExecution<>)
{
    const GamePlayer& player = world.GetPlayer(curPlayer);
    const BuildingRegister& buildings = player.GetBuildingRegister();
    const MapPoint hqPos = player.GetHQPos();
    const SeaId seaId(1);
    const HarborId hbId(1);
    const MapPoint hbPos = world.GetHarborPoint(hbId);
    BOOST_TEST_REQUIRE(world.CalcDistance(hqPos, hbPos) < HQ_RADIUS);

    auto* harbor = dynamic_cast<nobHarborBuilding*>(
      BuildingFactory::CreateBuilding(world, BuildingType::HarborBuilding, hbPos, curPlayer, Nation::Romans));
    BOOST_TEST_REQUIRE(harbor);
    BOOST_TEST_REQUIRE(buildings.GetHarbors().size() == 1u); //-V807
    BOOST_TEST_REQUIRE(buildings.GetHarbors().front() == harbor);
    // A harbor is also a storehouse
    BOOST_TEST_REQUIRE(buildings.GetStorehouses().size() == 2u);
    BOOST_TEST_REQUIRE(buildings.GetHarbors().back() == harbor);
    std::vector<nobHarborBuilding*> harbors;
    BOOST_TEST_REQUIRE(world.GetNode(MapPoint(0, 0)).seaId == seaId);
    BOOST_TEST_REQUIRE(world.GetSeaId(hbId, Direction::NorthEast) == seaId);
    player.AddHarborsAtSea(harbors, seaId);
    BOOST_TEST_REQUIRE(harbors.size() == 1u);
    BOOST_TEST_REQUIRE(harbors.front() == harbor);

    const std::vector<Direction> road = FindRoadPath(world.GetNeighbour(hqPos, Direction::SouthEast),
                                                     world.GetNeighbour(hbPos, Direction::SouthEast), world);
    BOOST_TEST_REQUIRE(!road.empty());
}

BOOST_FIXTURE_TEST_CASE(ShipBuilding, SeaWorldWithGCExecution<>)
{
    addStartResources();
    initGameRNG();

    const GamePlayer& player = world.GetPlayer(curPlayer);
    const MapPoint hqPos = player.GetHQPos();
    const MapPoint hqFlagPos = world.GetNeighbour(hqPos, Direction::SouthEast);
    const HarborId hbId(1);
    const MapPoint hbPos = world.GetHarborPoint(hbId);
    const MapPoint shipyardPos(hqPos.x + 3, hqPos.y - 5);

    auto* harbor = dynamic_cast<nobHarborBuilding*>(
      BuildingFactory::CreateBuilding(world, BuildingType::HarborBuilding, hbPos, curPlayer, Nation::Romans));
    BOOST_TEST_REQUIRE(harbor);
    std::vector<Direction> road = FindRoadPath(hqFlagPos, world.GetNeighbour(hbPos, Direction::SouthEast), world);
    BOOST_TEST_REQUIRE(!road.empty());
    this->BuildRoad(hqFlagPos, false, road);
    MapPoint curPt = hqFlagPos;
    for(auto i : road)
    {
        curPt = world.GetNeighbour(curPt, i);
        this->SetFlag(curPt);
    }
    BOOST_TEST_REQUIRE(world.GetBQ(shipyardPos, curPlayer) == BuildingQuality::Castle);
    auto* shipYard = dynamic_cast<nobShipYard*>(
      BuildingFactory::CreateBuilding(world, BuildingType::Shipyard, shipyardPos, curPlayer, Nation::Romans));
    BOOST_TEST_REQUIRE(shipYard);
    road = FindRoadPath(hqFlagPos, world.GetNeighbour(shipyardPos, Direction::SouthEast), world);
    BOOST_TEST_REQUIRE(!road.empty());
    this->BuildRoad(hqFlagPos, false, road);
    BOOST_TEST_REQUIRE(shipYard->GetMode() == nobShipYard::Mode::Boats); //-V522
    this->SetShipYardMode(shipyardPos, false);
    BOOST_TEST_REQUIRE(shipYard->GetMode() == nobShipYard::Mode::Boats);
    this->SetShipYardMode(shipyardPos, true);
    BOOST_TEST_REQUIRE(shipYard->GetMode() == nobShipYard::Mode::Ships);
    this->SetShipYardMode(shipyardPos, true);
    BOOST_TEST_REQUIRE(shipYard->GetMode() == nobShipYard::Mode::Ships);
    this->SetShipYardMode(shipyardPos, false);
    BOOST_TEST_REQUIRE(shipYard->GetMode() == nobShipYard::Mode::Boats);
    this->SetShipYardMode(shipyardPos, true);
    BOOST_TEST_REQUIRE(shipYard->GetMode() == nobShipYard::Mode::Ships);

    world.GetPostMgr().AddPostBox(curPlayer);
    PostBox& postBox = *world.GetPostMgr().GetPostBox(curPlayer);
    postBox.Clear();
    // Ship building takes 10 steps with ~500 GFs each. +600 GF to let wares and people reach the site
    RTTR_EXEC_TILL(5600, postBox.GetNumMsgs() > 0);
    // There should be a msg telling the player about the new ship
    BOOST_TEST_REQUIRE(postBox.GetNumMsgs() == 1u);
    const auto* msg = dynamic_cast<const ShipPostMsg*>(postBox.GetMsg(0));
    BOOST_TEST_REQUIRE(msg);
    BOOST_TEST_REQUIRE(player.GetNumShips() == 1u);
    BOOST_TEST_REQUIRE(player.GetShips().size() == 1u);
    noShip* ship = player.GetShipByID(0);
    BOOST_TEST_REQUIRE(ship);
    BOOST_TEST_REQUIRE(player.GetShipID(*ship) == 0u);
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
        GamePlayer& player = world.GetPlayer(curPlayer);
        const MapPoint hqPos = player.GetHQPos();
        const MapPoint hqFlagPos = world.GetNeighbour(hqPos, Direction::SouthEast);
        const MapPoint hbPos = world.GetHarborPoint(HarborId(T_hbId));
        world.GetPostMgr().AddPostBox(curPlayer);
        postBox = world.GetPostMgr().GetPostBox(curPlayer);

        auto* harbor = dynamic_cast<nobHarborBuilding*>(
          BuildingFactory::CreateBuilding(world, BuildingType::HarborBuilding, hbPos, curPlayer, Nation::Romans));
        BOOST_TEST_REQUIRE(harbor);
        world.RecalcBQAroundPointBig(hbPos);
        std::vector<Direction> road = FindRoadPath(hqFlagPos, world.GetNeighbour(hbPos, Direction::SouthEast), world);
        BOOST_TEST_REQUIRE(!road.empty());
        this->BuildRoad(hqFlagPos, false, road);
        MapPoint curPt = hqFlagPos;
        for(auto& i : road)
        {
            curPt = world.GetNeighbour(curPt, i);
            this->SetFlag(curPt);
        }

        MapPoint shipPos(hbPos.x, hbPos.y - 3);
        if(!world.IsSeaPoint(shipPos))
            shipPos.y += 6;
        BOOST_TEST_REQUIRE(world.IsSeaPoint(shipPos));
        auto& ship = world.AddFigure(shipPos, std::make_unique<noShip>(shipPos, curPlayer));
        player.RegisterShip(ship);

        BOOST_TEST_REQUIRE(player.GetNumShips() == 1u);
        postBox->Clear();
        initGameRNG();
    }

    ShipDirection GetShipDir(const noShip& ship, HarborId targetHbId) const
    {
        for(const auto dir : helpers::enumRange<ShipDirection>())
        {
            if(world.GetNextFreeHarborPoint(ship.GetPos(), ship.GetCurrentHarbor(), dir, ship.GetPlayerId())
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
    const GamePlayer& player = world.GetPlayer(curPlayer);
    const noShip& ship = ensureNonNull(player.GetShipByID(0));
    const nobHarborBuilding& harbor = *player.GetBuildingRegister().GetHarbors().front();
    const MapPoint hbPos = harbor.GetPos();
    const HarborId hbId = world.GetHarborPointID(hbPos);
    BOOST_TEST_REQUIRE(ship.IsIdling());
    BOOST_TEST_REQUIRE(!harbor.IsExplorationExpeditionActive());
    this->StartStopExplorationExpedition(hbPos, true);
    BOOST_TEST_REQUIRE(harbor.IsExplorationExpeditionActive());
    // Expedition not ready, ship still idling
    BOOST_TEST_REQUIRE(ship.IsIdling());

    // Wait till scouts arrive
    RTTR_EXEC_TILL(380, !ship.IsIdling());
    BOOST_TEST_REQUIRE(ship.IsGoingToHarbor(harbor));
    BOOST_TEST_REQUIRE(ship.GetTargetHarbor() == hbId);
    BOOST_TEST_REQUIRE(player.GetShipsToHarbor(harbor) == 1u);

    // No available scouts
    BOOST_TEST_REQUIRE(harbor.GetNumRealFigures(Job::Scout) == 0u);
    // Stop it
    this->StartStopExplorationExpedition(hbPos, true);
    BOOST_TEST_REQUIRE(harbor.IsExplorationExpeditionActive());
    this->StartStopExplorationExpedition(hbPos, false);
    BOOST_TEST_REQUIRE(!harbor.IsExplorationExpeditionActive());
    this->StartStopExplorationExpedition(hbPos, false);
    BOOST_TEST_REQUIRE(!harbor.IsExplorationExpeditionActive());
    // Scouts available again
    BOOST_TEST_REQUIRE(harbor.GetNumRealFigures(Job::Scout) == 3u);

    // Let ship arrive
    RTTR_EXEC_TILL(180, ship.IsIdling());
    BOOST_TEST_REQUIRE(!ship.IsGoingToHarbor(harbor));
    BOOST_TEST_REQUIRE(player.GetShipsToHarbor(harbor) == 0u);
    BOOST_TEST_REQUIRE(!ship.GetTargetHarbor());
    BOOST_TEST_REQUIRE(!ship.GetHomeHarbor());

    // We want the ship to only scout unexplored harbors, so set all but one to visible
    world.GetNodeWriteable(world.GetHarborPoint(HarborId(6))).fow[curPlayer].visibility = Visibility::Visible; //-V807
    // Team visibility, so set one to own team
    world.GetPlayer(curPlayer).team = Team::Team1;
    world.GetPlayer(1).team = Team::Team1;
    world.GetPlayer(curPlayer).MakeStartPacts();
    world.GetPlayer(1).MakeStartPacts();
    world.GetNodeWriteable(world.GetHarborPoint(HarborId(3))).fow[1].visibility = Visibility::Visible;
    HarborId targetHbId(8);

    // Start again (everything is here)
    this->StartStopExplorationExpedition(hbPos, true);
    // ...so we can start right now
    BOOST_TEST_REQUIRE(ship.IsOnExplorationExpedition());
    // Load and start
    RTTR_SKIP_GFS(202);
    BOOST_TEST_REQUIRE(ship.GetHomeHarbor() == hbId);
    BOOST_TEST_REQUIRE(ship.GetTargetHarbor() == targetHbId);

    unsigned distance = world.CalcDistance(hbPos, world.GetHarborPoint(targetHbId));
    // Let the ship scout the harbor
    RTTR_EXEC_TILL(distance * 2 * 20, !ship.IsMoving());
    BOOST_TEST_REQUIRE(ship.IsOnExplorationExpedition());
    BOOST_TEST_REQUIRE(world.CalcDistance(world.GetHarborPoint(targetHbId), ship.GetPos()) <= 2u);
    // Now the ship waits and will select the next harbor. We allow another one:
    HarborId nextHbId(6);
    world.GetNodeWriteable(world.GetHarborPoint(nextHbId)).fow[curPlayer].visibility = Visibility::FogOfWar;
    RTTR_EXEC_TILL(350, ship.IsMoving());
    BOOST_TEST_REQUIRE(ship.GetHomeHarbor() == hbId);
    BOOST_TEST_REQUIRE(ship.GetTargetHarbor() == nextHbId);
    distance = world.CalcDistance(ship.GetPos(), world.GetHarborPoint(nextHbId));
    // Let the ship scout the harbor
    RTTR_EXEC_TILL(distance * 2 * 20, !ship.IsMoving());
    BOOST_TEST_REQUIRE(ship.IsOnExplorationExpedition());
    BOOST_TEST_REQUIRE(world.CalcDistance(world.GetHarborPoint(nextHbId), ship.GetPos()) <= 2u);

    // Now disallow the first harbor so ship returns home
    world.GetNodeWriteable(world.GetHarborPoint(targetHbId)).fow[curPlayer].visibility = Visibility::Visible;

    RTTR_EXEC_TILL(350, ship.IsMoving());
    BOOST_TEST_REQUIRE(ship.GetHomeHarbor() == hbId);
    BOOST_TEST_REQUIRE(ship.GetTargetHarbor() == hbId);

    distance = world.CalcDistance(ship.GetPos(), world.GetHarborPoint(hbId));
    // And at some time it should return home
    RTTR_EXEC_TILL(distance * 2 * 20 + 200, ship.IsIdling());
    const SeaId seaId(1);
    BOOST_TEST_REQUIRE(ship.GetSeaID() == seaId);
    BOOST_TEST_REQUIRE(ship.GetPos() == world.GetCoastalPoint(hbId, seaId));

    // Now try to start an expedition but all harbors are explored -> Load, Unload, Idle
    world.GetNodeWriteable(world.GetHarborPoint(nextHbId)).fow[curPlayer].visibility = Visibility::Visible;
    this->StartStopExplorationExpedition(hbPos, true);
    BOOST_TEST_REQUIRE(ship.IsOnExplorationExpedition());
    RTTR_EXEC_TILL(2 * 200 + 5, ship.IsIdling());
}

BOOST_FIXTURE_TEST_CASE(DestroyHomeOnExplExp, ShipReadyFixture<2>)
{
    addStartResources();
    curPlayer = 0;
    const GamePlayer& player = world.GetPlayer(curPlayer);
    const noShip& ship = ensureNonNull(player.GetShipByID(0));
    const nobHarborBuilding& harbor = *player.GetBuildingRegister().GetHarbors().front();
    const MapPoint hbPos = harbor.GetPos();
    const HarborId hbId = world.GetHarborPointID(hbPos);
    unsigned numScouts = player.GetInventory()[Job::Scout]; //-V807
    BOOST_TEST_REQUIRE(ship.IsIdling());

    // We want the ship to only scout unexplored harbors, so set all but one to visible
    world.GetPlayer(curPlayer).team = Team::Team1;
    world.GetPlayer(1).team = Team::Team1;
    world.GetPlayer(curPlayer).MakeStartPacts();
    world.GetPlayer(1).MakeStartPacts();

    world.GetNodeWriteable(world.GetHarborPoint(HarborId(6))).fow[1].visibility = Visibility::Visible;
    world.GetNodeWriteable(world.GetHarborPoint(HarborId(3))).fow[1].visibility = Visibility::Visible;
    HarborId targetHbId(8);
    this->StartStopExplorationExpedition(hbPos, true);

    // Start it
    RTTR_EXEC_TILL(600, ship.IsOnExplorationExpedition() && ship.IsMoving());
    // Incorporate recruitment
    BOOST_TEST_REQUIRE(player.GetInventory()[Job::Scout] >= numScouts);
    numScouts = player.GetInventory()[Job::Scout];

    BOOST_TEST_REQUIRE(ship.GetHomeHarbor() == hbId);
    BOOST_TEST_REQUIRE(ship.GetTargetHarbor() == targetHbId);

    // Run till ship is coming back
    RTTR_EXEC_TILL(1000, ship.GetTargetHarbor() == hbId);
    // Avoid that it goes back to that point
    world.GetNodeWriteable(world.GetHarborPoint(targetHbId)).fow[1].visibility = Visibility::Visible;

    // Destroy home harbor
    world.DestroyNO(hbPos);
    RTTR_EXEC_TILL(2000, ship.IsLost());
    BOOST_TEST_REQUIRE(!ship.IsMoving());

    MapPoint newHbPos = world.GetHarborPoint(HarborId(6));
    auto* newHarbor = dynamic_cast<nobHarborBuilding*>(
      BuildingFactory::CreateBuilding(world, BuildingType::HarborBuilding, newHbPos, curPlayer, Nation::Romans));

    BOOST_TEST_REQUIRE(!ship.IsLost());
    BOOST_TEST_REQUIRE(ship.IsMoving());
    RTTR_EXEC_TILL(1200, ship.IsIdling());
    BOOST_TEST(player.GetInventory()[Job::Scout] == numScouts);
    BOOST_TEST(newHarbor->GetNumRealFigures(Job::Scout) == newHarbor->GetNumVisualFigures(Job::Scout)); //-V522
    BOOST_TEST(newHarbor->GetNumRealFigures(Job::Scout)
                 + world.GetSpecObj<nobBaseWarehouse>(player.GetHQPos())->GetNumRealFigures(Job::Scout)
               == numScouts);
}

BOOST_FIXTURE_TEST_CASE(Expedition, ShipReadyFixture<>)
{
    addStartResources();
    const GamePlayer& player = world.GetPlayer(curPlayer);
    const noShip& ship = ensureNonNull(player.GetShipByID(0));
    const nobHarborBuilding& harbor = *player.GetBuildingRegister().GetHarbors().front();
    const MapPoint hbPos = harbor.GetPos();
    BOOST_TEST_REQUIRE(ship.IsIdling());
    BOOST_TEST_REQUIRE(!harbor.IsExpeditionActive());
    this->StartStopExpedition(hbPos, true);
    BOOST_TEST_REQUIRE(harbor.IsExpeditionActive());
    // Expedition not ready, ship still idling
    BOOST_TEST_REQUIRE(ship.IsIdling());

    // Wait till wares arrive
    RTTR_EXEC_TILL(3400, !ship.IsIdling());
    // Expedition ready, ship ordered
    BOOST_TEST_REQUIRE(ship.IsGoingToHarbor(harbor));
    BOOST_TEST_REQUIRE(player.GetShipsToHarbor(harbor) == 1u);

    // No available boards
    BOOST_TEST_REQUIRE(harbor.GetNumRealWares(GoodType::Boards) == 0u);
    // Stop it
    this->StartStopExpedition(hbPos, true);
    BOOST_TEST_REQUIRE(harbor.IsExpeditionActive());
    this->StartStopExpedition(hbPos, false);
    BOOST_TEST_REQUIRE(!harbor.IsExpeditionActive());
    this->StartStopExpedition(hbPos, false);
    BOOST_TEST_REQUIRE(!harbor.IsExpeditionActive());
    // Boards available again
    BOOST_TEST_REQUIRE(harbor.GetNumRealWares(GoodType::Boards) > 0u);

    // Let ship arrive
    RTTR_EXEC_TILL(180, ship.IsIdling());
    BOOST_TEST_REQUIRE(!ship.IsGoingToHarbor(harbor));
    BOOST_TEST_REQUIRE(player.GetShipsToHarbor(harbor) == 0u);

    // Start again (everything is here)
    this->StartStopExpedition(hbPos, true);
    // ...so we can start right now
    BOOST_TEST_REQUIRE(ship.IsOnExpedition());

    // Wait for ship to be "loaded"
    RTTR_EXEC_TILL(200, ship.IsWaitingForExpeditionInstructions());
    // Ship should be waiting for expedition instructions (where to go) and player should have received a message
    BOOST_TEST_REQUIRE(ship.GetCurrentHarbor() == harbor.GetHarborPosID());
    BOOST_TEST_REQUIRE(postBox->GetNumMsgs() == 1u);
    const auto* msg = dynamic_cast<const ShipPostMsg*>(postBox->GetMsg(0));
    BOOST_TEST_REQUIRE(msg);
    BOOST_TEST_REQUIRE(msg->GetPos() == ship.GetPos()); //-V522

    // Harbor pos taken by other player
    this->TravelToNextSpot(ShipDirection::SouthEast, player.GetShipID(ship));
    BOOST_TEST_REQUIRE(ship.IsWaitingForExpeditionInstructions());

    // Last free one (far south -> North is closer)
    this->TravelToNextSpot(ShipDirection::North, player.GetShipID(ship));
    BOOST_TEST_REQUIRE(!ship.IsWaitingForExpeditionInstructions());
    BOOST_TEST_REQUIRE(ship.IsMoving());

    unsigned gfsToDest;
    RTTR_EXEC_TILL_CT_GF(1000, ship.IsWaitingForExpeditionInstructions(), gfsToDest);
    HarborId hbId(8);
    BOOST_TEST_REQUIRE(ship.GetCurrentHarbor() == hbId);
    BOOST_TEST_REQUIRE(world.CalcDistance(ship.GetPos(), world.GetHarborPoint(hbId)) == 1u);

    // Cancel expedition -> Ship is going back to harbor
    this->CancelExpedition(player.GetShipID(ship));
    BOOST_TEST_REQUIRE(ship.IsMoving());
    // Let ship arrive and unload
    RTTR_EXEC_TILL(gfsToDest + 300, ship.IsIdling());

    // Start again (everything is here)
    this->StartStopExpedition(hbPos, true);
    BOOST_TEST_REQUIRE(ship.IsOnExpedition());

    // Wait for ship to be "loaded"
    RTTR_EXEC_TILL(200, ship.IsWaitingForExpeditionInstructions());
    BOOST_TEST_REQUIRE(ship.GetCurrentHarbor() == harbor.GetHarborPosID());

    // Try to found colony -> Fail
    this->FoundColony(player.GetShipID(ship));
    BOOST_TEST_REQUIRE(ship.IsWaitingForExpeditionInstructions());
    // Go back to free spot
    this->TravelToNextSpot(ShipDirection::North, player.GetShipID(ship));
    BOOST_TEST_REQUIRE(!ship.IsWaitingForExpeditionInstructions());
    for(unsigned gf = 0; gf < 2; gf++)
    {
        // Send commands that should be ignored as ship is not expecting them
        this->FoundColony(player.GetShipID(ship));
        BOOST_TEST_REQUIRE(ship.IsMoving());
        this->TravelToNextSpot(ShipDirection::South, player.GetShipID(ship));
        this->CancelExpedition(player.GetShipID(ship));
        BOOST_TEST_REQUIRE(ship.IsMoving());
        this->em.ExecuteNextGF();
    }
    // Go to destination
    postBox->Clear();
    RTTR_SKIP_GFS(gfsToDest);
    BOOST_TEST_REQUIRE(ship.IsWaitingForExpeditionInstructions());
    // This should again trigger a message
    msg = dynamic_cast<const ShipPostMsg*>(postBox->GetMsg(0));
    BOOST_TEST_REQUIRE(msg);
    BOOST_TEST_REQUIRE(msg->GetPos() == ship.GetPos());
    // And now we can found a new colony
    this->FoundColony(player.GetShipID(ship));
    // Ship is free again
    BOOST_TEST_REQUIRE(ship.IsIdling());
    const noBuildingSite* newHarbor = world.GetSpecObj<noBuildingSite>(world.GetHarborPoint(hbId));
    BOOST_TEST_REQUIRE(newHarbor);
    BOOST_TEST_REQUIRE(world.IsHarborBuildingSiteFromSea(newHarbor));
    // And it should be completed after some time
    RTTR_EXEC_TILL(5000, player.GetBuildingRegister().GetHarbors().size() > 1); //-V807
    BOOST_TEST_REQUIRE(player.GetBuildingRegister().GetHarbors().size() == 2u);
}

using ShipReadyFixtureBig = ShipReadyFixture<1, 2, 64, 800>;

BOOST_FIXTURE_TEST_CASE(LongDistanceTravel, ShipReadyFixtureBig)
{
    const GamePlayer& player = world.GetPlayer(curPlayer);
    const noShip& ship = ensureNonNull(player.GetShipByID(0));
    nobHarborBuilding& harbor = *player.GetBuildingRegister().GetHarbors().front();
    const MapPoint hbPos = harbor.GetPos();
    // Go to opposite one
    const HarborId targetHbId(7);
    // Make sure that the other harbor is far away
    BOOST_TEST_REQUIRE(world.CalcHarborDistance(HarborId(2), targetHbId) > 600u);
    // Add some scouts
    harbor.AddToInventory(PeopleCounts::make(Job::Scout, 20), true);
    // We want the ship to only scout unexplored harbors, so set all but one to visible
    for(const auto i : helpers::idRange<HarborId>(world.GetNumHarborPoints()))
        world.GetNodeWriteable(world.GetHarborPoint(i)).fow[curPlayer].visibility = Visibility::Visible;
    world.GetNodeWriteable(world.GetHarborPoint(targetHbId)).fow[curPlayer].visibility = Visibility::Invisible;
    // Start an exploration expedition
    this->StartStopExplorationExpedition(hbPos, true);
    BOOST_TEST_REQUIRE(harbor.IsExplorationExpeditionActive());
    // Wait till ship has arrived and starts loading
    RTTR_EXEC_TILL(100, ship.IsOnExplorationExpedition());
    // Wait till ship has loaded scouts
    RTTR_EXEC_TILL(200, ship.IsMoving());
    BOOST_TEST_REQUIRE(ship.GetTargetHarbor() == targetHbId);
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

    GameWorld& GetWorld() override { return world; }

    nobHarborBuilding& createHarbor(HarborId hbPosId)
    {
        MapPoint hbPos = world.GetHarborPoint(hbPosId);
        auto* harbor = static_cast<nobHarborBuilding*>(
          BuildingFactory::CreateBuilding(world, BuildingType::HarborBuilding, hbPos, curPlayer, Nation::Romans));
        BOOST_TEST_REQUIRE(harbor);
        GoodsAndPeopleCounts goods;
        goods[GoodType::Wood] = 10;
        goods[Job::Woodcutter] = 10;
        harbor->AddToInventory(goods, true);
        return *harbor;
    }

    ShipAndHarborsReadyFixture()
    {
        GamePlayer& player = world.GetPlayer(curPlayer);
        createHarbor(HarborId(1));
        createHarbor(HarborId(2));

        MapPoint hbPos = world.GetHarborPoint(HarborId(1));
        MapPoint shipPos = world.MakeMapPoint(hbPos - Position(2, 0));
        BOOST_TEST_REQUIRE(world.IsSeaPoint(shipPos));
        auto& ship = world.AddFigure(shipPos, std::make_unique<noShip>(shipPos, curPlayer));
        player.RegisterShip(ship);

        BOOST_TEST_REQUIRE(player.GetNumShips() == 1u);
    }
};

void destroyBldAndFire(GameWorldBase& world, const MapPoint& pos)
{
    world.DestroyNO(pos);
    // Remove fire
    world.DestroyNO(pos);
    // Remove burned wh if existing
    for(noBase& fig : world.GetFigures(pos))
    {
        if(fig.GetGOT() == GO_Type::Burnedwarehouse)
        {
            // Remove go-out event (not automatically done as the burned wh is never removed)
            const GameEvent* ev = static_cast<TestEventManager&>(world.GetEvMgr()).GetObjEvents(fig).front();
            world.GetEvMgr().RemoveEvent(ev);
            world.RemoveFigure(pos, fig)->Destroy();
            break;
        }
    }
}
} // namespace

BOOST_FIXTURE_TEST_CASE(HarborDestroyed, ShipAndHarborsReadyFixture<1>)
{
    const GamePlayer& player = world.GetPlayer(curPlayer);
    const noShip& ship = *player.GetShipByID(0);
    constexpr HarborId hb1Id(1);
    constexpr HarborId hb2Id(2);
    constexpr HarborId hb3Id(3);
    const MapPoint hb1Pos = world.GetHarborPoint(hb1Id);
    const MapPoint hb2Pos = world.GetHarborPoint(hb2Id);
    const MapPoint hb3Pos = world.GetHarborPoint(hb3Id);

    // Order goods
    SetInventorySetting(hb2Pos, GoodType::Wood, EInventorySetting::Collect);
    SetInventorySetting(hb2Pos, Job::Woodcutter, EInventorySetting::Collect);

    // Destroy home before load -> Abort after ship reaches harbor
    RTTR_EXEC_TILL(90, ship.IsMoving());
    destroyBldAndFire(world, hb1Pos);
    RTTR_EXEC_TILL(10, !ship.IsMoving());
    BOOST_TEST_REQUIRE(ship.IsIdling());

    // Destroy home during load -> Continue
    createHarbor(hb1Id);
    // Just wait for re-order event and instantly go to loading as ship does not need to move
    RTTR_EXEC_TILL(90, ship.IsLoading());
    destroyBldAndFire(world, hb1Pos);
    BOOST_TEST_REQUIRE(ship.IsLoading());
    BOOST_TEST_REQUIRE(!ship.GetHomeHarbor());
    RTTR_EXEC_TILL(300, ship.IsUnloading());
    constexpr SeaId seaId(1);
    BOOST_TEST_REQUIRE(ship.GetPos() == world.GetCoastalPoint(hb2Id, seaId));
    RTTR_EXEC_TILL(200, ship.IsIdling());

    // Destroy destination before load -> Abort after ship reaches harbor
    createHarbor(hb1Id);
    RTTR_EXEC_TILL(90, ship.IsMoving());
    destroyBldAndFire(world, hb2Pos);
    RTTR_EXEC_TILL(200, !ship.IsMoving());
    BOOST_TEST_REQUIRE(ship.IsIdling());

    // Destroy destination during load -> Unload again
    createHarbor(hb2Id);
    // Order goods
    SetInventorySetting(hb2Pos, GoodType::Wood, EInventorySetting::Collect);
    SetInventorySetting(hb2Pos, Job::Woodcutter, EInventorySetting::Collect);
    RTTR_EXEC_TILL(300, ship.IsLoading());
    destroyBldAndFire(world, hb2Pos);
    BOOST_TEST_REQUIRE(ship.IsUnloading());
    RTTR_EXEC_TILL(200, ship.IsIdling());

    // Destroy destination during driving -> Go back and unload
    createHarbor(hb2Id);
    // Order goods
    SetInventorySetting(hb2Pos, GoodType::Wood, EInventorySetting::Collect);
    SetInventorySetting(hb2Pos, Job::Woodcutter, EInventorySetting::Collect);
    RTTR_EXEC_TILL(300, ship.IsLoading());
    RTTR_EXEC_TILL(200, ship.IsMoving());
    BOOST_TEST_REQUIRE(ship.GetHomeHarbor() == hb1Id);
    BOOST_TEST_REQUIRE(ship.GetTargetHarbor() == hb2Id);
    destroyBldAndFire(world, hb2Pos);
    RTTR_EXEC_TILL(10, ship.GetTargetHarbor() == hb1Id);
    RTTR_EXEC_TILL(20, ship.IsUnloading());
    BOOST_TEST_REQUIRE(ship.GetPos() == world.GetCoastalPoint(hb1Id, seaId));
    RTTR_EXEC_TILL(200, ship.IsIdling());

    // Destroy destination during unloading -> Go back and unload
    createHarbor(hb2Id);
    // Order goods
    SetInventorySetting(hb2Pos, GoodType::Wood, EInventorySetting::Collect);
    SetInventorySetting(hb2Pos, Job::Woodcutter, EInventorySetting::Collect);
    RTTR_EXEC_TILL(700, ship.IsUnloading());
    BOOST_TEST_REQUIRE(ship.GetHomeHarbor() == hb1Id);
    BOOST_TEST_REQUIRE(ship.GetTargetHarbor() == hb2Id);
    destroyBldAndFire(world, hb2Pos);
    RTTR_EXEC_TILL(10, ship.GetTargetHarbor() == hb1Id);
    RTTR_EXEC_TILL(200, ship.IsUnloading());
    BOOST_TEST_REQUIRE(ship.GetPos() == world.GetCoastalPoint(hb1Id, seaId));
    RTTR_EXEC_TILL(200, ship.IsIdling());

    // Destroy both during unloading -> Go to 3rd and unload
    createHarbor(hb2Id);
    createHarbor(hb3Id);
    // Order goods
    SetInventorySetting(hb2Pos, GoodType::Wood, EInventorySetting::Collect);
    SetInventorySetting(hb2Pos, Job::Woodcutter, EInventorySetting::Collect);
    RTTR_EXEC_TILL(700, ship.IsUnloading());
    BOOST_TEST_REQUIRE(ship.GetHomeHarbor() == hb1Id);
    BOOST_TEST_REQUIRE(ship.GetTargetHarbor() == hb2Id);
    destroyBldAndFire(world, hb1Pos);
    destroyBldAndFire(world, hb2Pos);
    RTTR_EXEC_TILL(10, ship.GetTargetHarbor() == HarborId(3));
    // Destroy last ->
    destroyBldAndFire(world, hb3Pos);
    RTTR_EXEC_TILL(10, ship.IsLost());
    BOOST_TEST_REQUIRE(!ship.GetHomeHarbor());
    BOOST_TEST_REQUIRE(!ship.GetTargetHarbor());
    createHarbor(hb1Id);
    BOOST_TEST_REQUIRE(ship.IsMoving());
    BOOST_TEST_REQUIRE(ship.GetHomeHarbor() == hb1Id);
    BOOST_TEST_REQUIRE(ship.GetTargetHarbor() == hb1Id);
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
    GamePlayer& player = world.GetPlayer(curPlayer);
    const auto& harbors = player.GetBuildingRegister().GetHarbors();
    BOOST_TEST_REQUIRE(harbors.size() >= 2u);
    nobHarborBuilding& harbor1 = *harbors.front();
    nobHarborBuilding& harbor2 = **(++harbors.begin());
    auto* wh = static_cast<nobBaseWarehouse*>(BuildingFactory::CreateBuilding(
      world, BuildingType::Storehouse, harbor2.GetPos() + MapPoint(2, 0), curPlayer, Nation::Romans));
    BOOST_TEST_REQUIRE(wh);
    BuildRoadForBlds(harbor2.GetPos(), wh->GetPos());
    constexpr auto goodType = GoodType::Wood;

    // Sanity check: Move from harbor1 to wh (over harbor2)
    auto ware = std::make_unique<MockWare>(goodType, wh, &harbor1);
    auto* warePtr = ware.get();
    ware->Carry(&harbor1);
    auto numVisWaresBefore = harbor1.GetNumVisualWares(goodType);
    auto numRealWaresBefore = harbor1.GetNumRealWares(goodType);
    harbor1.AddWare(std::move(ware));
    BOOST_TEST(harbor1.GetNumVisualWares(goodType) == numVisWaresBefore + 1u);
    // Wares that will be moved out are only in visual count
    BOOST_TEST(harbor1.GetNumRealWares(goodType) == numRealWaresBefore);
    BOOST_TEST_REQUIRE(!MockWare::destroyed);
    BOOST_TEST(warePtr->GetGoal() == wh);
    BOOST_TEST(warePtr->GetNextDir() == RoadPathDirection::Ship);

    // Add ware with unreachable goal -> Added to harbor
    // First fully disconnect 2nd harbor -> Only reachable via ship
    for(const auto d : helpers::enumRange<Direction>())
    {
        if(d != Direction::NorthWest)
            DestroyRoad(harbor2.GetFlagPos(), d);
    }
    ware = std::make_unique<MockWare>(goodType, wh, &harbor1);
    ware->Carry(&harbor1);
    numVisWaresBefore = harbor1.GetNumVisualWares(goodType);
    numRealWaresBefore = harbor1.GetNumRealWares(goodType);
    harbor1.AddWare(std::move(ware));
    BOOST_TEST(harbor1.GetNumVisualWares(goodType) == numVisWaresBefore + 1u);
    BOOST_TEST(harbor1.GetNumRealWares(goodType) == numRealWaresBefore + 1u);
    BOOST_TEST(MockWare::destroyed);

    // Same but disallow harbor as goal -> Find another storehouse
    SetInventorySetting(harbor1.GetPos(), goodType, EInventorySetting::Stop);
    ware = std::make_unique<MockWare>(goodType, wh, &harbor1);
    ware->Carry(&harbor1);
    warePtr = ware.get();
    numVisWaresBefore = harbor1.GetNumVisualWares(goodType);
    numRealWaresBefore = harbor1.GetNumRealWares(goodType);
    harbor1.AddWare(std::move(ware));
    BOOST_TEST(harbor1.GetNumVisualWares(goodType) == numVisWaresBefore + 1u);
    BOOST_TEST(harbor1.GetNumRealWares(goodType) == numRealWaresBefore);
    BOOST_TEST_REQUIRE(!MockWare::destroyed);
    BOOST_TEST(warePtr->GetGoal() == &harbor2);

    // If no other storehouse is available take it anyway
    SetInventorySetting(harbor2.GetPos(), goodType, EInventorySetting::Stop);
    ware = std::make_unique<MockWare>(goodType, wh, &harbor1);
    ware->Carry(&harbor1);
    numVisWaresBefore = harbor1.GetNumVisualWares(goodType);
    numRealWaresBefore = harbor1.GetNumRealWares(goodType);
    harbor1.AddWare(std::move(ware));
    BOOST_TEST(harbor1.GetNumVisualWares(goodType) == numVisWaresBefore + 1u);
    BOOST_TEST(harbor1.GetNumRealWares(goodType) == numRealWaresBefore + 1u);
    BOOST_TEST(MockWare::destroyed);
}

BOOST_FIXTURE_TEST_CASE(GoToNeighborHarbor, ShipReadyFixture<1>)
{
    const GamePlayer& player = world.GetPlayer(curPlayer);
    const noShip& ship = ensureNonNull(player.GetShipByID(0));
    nobHarborBuilding& homeHarbor = *player.GetBuildingRegister().GetHarbors().front();
    const MapPoint homeHbPos = homeHarbor.GetPos();
    GoodsAndPeopleCounts expWares;
    expWares[Job::Builder] = 1;
    expWares[GoodType::Boards] = 20;
    expWares[GoodType::Stones] = 20;
    homeHarbor.AddToInventory(expWares, true);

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
    const MapPoint nbHbPos = world.GetNeighbour(harborPos, Direction::SouthEast); // (2)
    const MapPoint otherHbPos = world.MakeMapPoint(homeHbPos - Point(3, 0));      // Unrelated harbor
    const std::vector<MapPoint> harborPoints = {harborPos, nbHbPos, otherHbPos};
    for(const MapPoint p : harborPoints)
        world.GetNodeWriteable(p).bq = BuildingQuality::Harbor;
    // These nodes and 3 left of it get land terrain (below)
    const std::array nodes{
      world.GetNeighbour(world.GetNeighbour(harborPos, Direction::NorthEast), Direction::NorthEast),
      world.GetNeighbour(harborPos, Direction::NorthWest), harborPos, nbHbPos};
    for(auto p : nodes)
    {
        for([[maybe_unused]] auto i : helpers::range(2))
        {
            auto& node = world.GetNodeWriteable(p);
            node.t1 = node.t2 = GetLandTerrain(world.GetDescription());
            p = world.GetNeighbour(p, Direction::West);
        }
    }
    const auto coastPoint = world.GetNeighbour(harborPos, Direction::East);
    // And the coastal point
    {
        auto& node = world.GetNodeWriteable(world.GetNeighbour(coastPoint, Direction::NorthWest));
        node.t1 = GetLandTerrain(world.GetDescription());
    }
    MapLoader::InitSeasAndHarbors(world, harborPoints);

    const auto harborId = world.GetHarborPointID(harborPos);
    const auto nbHbId = world.GetHarborPointID(nbHbPos);
    BOOST_TEST_REQUIRE(harborId.isValid());
    BOOST_TEST_REQUIRE(nbHbId.isValid());
    const auto seaId = world.GetSeaId(harborId, Direction::East);
    BOOST_TEST_REQUIRE(seaId.isValid());
    BOOST_TEST_REQUIRE(world.GetCoastalPoint(harborId, seaId) == coastPoint);
    const auto nbSeaId = world.GetSeaId(nbHbId, Direction::NorthEast);
    BOOST_TEST_REQUIRE(nbSeaId == seaId);
    BOOST_TEST_REQUIRE(world.GetCoastalPoint(nbHbId, seaId) == coastPoint);

    this->StartStopExpedition(homeHbPos, true);
    BOOST_TEST_REQUIRE(homeHarbor.IsExpeditionActive());
    // Wait till ship has loaded wares and is ready
    RTTR_EXEC_TILL(500, ship.IsWaitingForExpeditionInstructions());

    this->TravelToNextSpot(this->GetShipDir(ship, harborId), player.GetShipID(ship));
    BOOST_TEST_REQUIRE(!ship.IsWaitingForExpeditionInstructions());
    BOOST_TEST_REQUIRE(ship.IsMoving());
    BOOST_TEST_REQUIRE(ship.GetTargetHarbor() == harborId);

    RTTR_EXEC_TILL(500, ship.IsWaitingForExpeditionInstructions());
    BOOST_TEST_REQUIRE(ship.GetPos() == coastPoint);

    this->TravelToNextSpot(this->GetShipDir(ship, nbHbId), player.GetShipID(ship));
    BOOST_TEST_REQUIRE(ship.GetTargetHarbor() == nbHbId);
    // Already there
    BOOST_TEST(ship.IsWaitingForExpeditionInstructions());
    BOOST_TEST(ship.GetPos() == coastPoint);

    // Can move
    const auto otherHarborId = world.GetHarborPointID(otherHbPos);
    BOOST_TEST_REQUIRE(otherHarborId.isValid());
    // Precondition that any ship dir will be found
    BOOST_TEST_REQUIRE(world.IsHarborAtSea(otherHarborId, seaId));
    this->TravelToNextSpot(this->GetShipDir(ship, otherHarborId), player.GetShipID(ship));
    BOOST_TEST_REQUIRE(ship.GetTargetHarbor() == otherHarborId);
    // Moving
    BOOST_TEST_REQUIRE(ship.IsMoving());
}

// The ship waits at the home harbor first and needs a destination from the AI
BOOST_FIXTURE_TEST_CASE(AdvancedAIFoundsColony, ShipAndHarborsReadyFixture<2>)
{
    initGameRNG();
    // Free the other island
    const MapPoint islandPos = world.GetPlayer(1).GetHQPos();
    destroyBldAndFire(world, islandPos);
    BOOST_TEST_REQUIRE(world.GetNode(islandPos).owner == 0u);

    const BuildingRegister& buildings = world.GetPlayer(curPlayer).GetBuildingRegister();
    GoodsAndPeopleCounts goods;
    goods[GoodType::Boards] = 200;
    goods[GoodType::Stones] = 200;
    goods[Job::Builder] = 5;
    for(nobHarborBuilding* harbor : buildings.GetHarbors())
    {
        harbor->AddToInventory(goods, true);
        // Creating the building directly doesn't do that
        world.RecalcBQAroundPointBig(harbor->GetPos());
    }

    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 10000 && buildings.GetHarbors().size() < 3u; gf++)
    {
        em.ExecuteNextGF();
        ai.RunGF(em.GetCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.FetchGameCommands())
            gc->Execute(world, curPlayer);
    }
    BOOST_TEST(buildings.GetHarbors().size() == 3u);
    BOOST_TEST(world.GetNode(islandPos).owner == curPlayer + 1u);
}

// Conquered buildings on the enemy's island are cut off, only a harbor there can bring reinforcements
BOOST_FIXTURE_TEST_CASE(AdvancedAISuppliesBridgehead, ShipAndHarborsReadyFixture<2>)
{
    initGameRNG();
    const MapPoint islandPos = world.GetPlayer(1).GetHQPos();
    // Split the island: West is conquered, East belongs to the enemy
    const auto occupy = [this](const MapPoint pos, const BuildingType type, const unsigned char player) {
        auto* bld =
          static_cast<nobMilitary*>(BuildingFactory::CreateBuilding(world, type, pos, player, Nation::Romans));
        auto& soldier = world.AddFigure(pos, std::make_unique<nofPassiveSoldier>(pos, player, bld, bld, 0));
        world.GetPlayer(player).IncreaseInventoryJob(soldier.GetJobType(), 1);
        bld->AddPassiveSoldier(world.RemoveFigure(pos, soldier));
        return bld;
    };
    occupy(world.MakeMapPoint(islandPos + Position(5, 0)), BuildingType::Barracks, 1);
    destroyBldAndFire(world, islandPos);
    const nobMilitary* bridgehead =
      occupy(world.MakeMapPoint(islandPos - Position(4, 0)), BuildingType::Watchtower, curPlayer);
    BOOST_TEST_REQUIRE(bridgehead->GetNumTroops() == 1u);
    BOOST_TEST_REQUIRE(!world.GetPlayer(1).IsDefeated());

    const GamePlayer& player = world.GetPlayer(curPlayer);
    const BuildingRegister& buildings = player.GetBuildingRegister();
    GoodsAndPeopleCounts goods;
    goods[GoodType::Boards] = 200;
    goods[GoodType::Stones] = 200;
    goods[Job::Builder] = 5;
    goods[Job::Helper] = 50;
    goods[Job::Private] = 50;
    for(nobHarborBuilding* harbor : buildings.GetHarbors())
    {
        harbor->AddToInventory(goods, true);
        world.RecalcBQAroundPointBig(harbor->GetPos());
    }

    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 30000 && bridgehead->GetNumTroops() < 3u; gf++)
    {
        em.ExecuteNextGF();
        ai.RunGF(em.GetCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.FetchGameCommands())
            gc->Execute(world, curPlayer);
    }
    BOOST_TEST(helpers::contains_if(buildings.GetHarbors(), [&](const nobHarborBuilding* harbor) {
        return world.CalcDistance(harbor->GetPos(), islandPos) <= 8u;
    }));
    BOOST_TEST(bridgehead->GetNumTroops() >= 3u);
}

using ShipReadyFixtureLongWay = ShipReadyFixture<2, 1, 100, 102>;

// Too far away for a road, although it is on the same land
BOOST_FIXTURE_TEST_CASE(AdvancedAISuppliesDistantGarrisonsOnItsLand, ShipReadyFixtureLongWay)
{
    const GamePlayer& player = world.GetPlayer(curPlayer);
    const BuildingRegister& buildings = player.GetBuildingRegister();
    const MapPoint spot = world.GetHarborPoint(HarborId(3));
    const auto occupy = [this](const MapPoint pos, const BuildingType type, const unsigned char owner) {
        auto* bld = static_cast<nobMilitary*>(BuildingFactory::CreateBuilding(world, type, pos, owner, Nation::Romans));
        auto& soldier = world.AddFigure(pos, std::make_unique<nofPassiveSoldier>(pos, owner, bld, bld, 0));
        world.GetPlayer(owner).IncreaseInventoryJob(soldier.GetJobType(), 1);
        bld->AddPassiveSoldier(world.RemoveFigure(pos, soldier));
        return bld;
    };
    // The enemy keeps a building nearby
    occupy(world.MakeMapPoint(spot + Position(4, 14)), BuildingType::Barracks, 1);
    const MapPoint enemyHQPos = world.GetPlayer(1).GetHQPos();
    destroyBldAndFire(world, enemyHQPos);
    const nobMilitary* garrison =
      occupy(world.MakeMapPoint(spot + Position(4, 4)), BuildingType::Watchtower, curPlayer);
    BOOST_TEST_REQUIRE(garrison->GetNumTroops() == 1u);
    BOOST_TEST_REQUIRE(!world.GetPlayer(1).IsDefeated());

    GoodsAndPeopleCounts goods;
    goods[GoodType::Boards] = 200;
    goods[GoodType::Stones] = 200;
    goods[Job::Builder] = 5;
    goods[Job::Helper] = 50;
    goods[Job::Private] = 50;
    buildings.GetHarbors().front()->AddToInventory(goods, true);

    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 30000 && garrison->GetNumTroops() < 3u; gf++)
    {
        em.ExecuteNextGF();
        ai.RunGF(em.GetCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.FetchGameCommands())
            gc->Execute(world, curPlayer);
    }
    BOOST_TEST(helpers::contains_if(buildings.GetHarbors(),
                                    [&](const nobHarborBuilding* harbor) { return harbor->GetPos() == spot; }));
    BOOST_TEST(garrison->GetNumTroops() >= 3u);
}

// The harbor would order the missing scout from itself and wait forever
BOOST_FIXTURE_TEST_CASE(AdvancedAIExploresWithTooFewScoutsInHarbor, ShipReadyFixture<2>)
{
    ggs.setSelection(AddonId::SEA_ATTACK, 0);
    const GamePlayer& player = world.GetPlayer(curPlayer);
    // Separate the land at the top with our HQ from the rest, so only ships reach the enemy
    const auto water = world.GetNode(MapPoint(0, 0)).t1;
    for(const MapCoord y : {player.GetHQPos().y + 10, player.GetHQPos().y + 11, player.GetHQPos().y + 12})
    {
        for(MapPoint pt(0, y); pt.x < world.GetWidth(); ++pt.x)
            world.GetNodeWriteable(pt).t1 = world.GetNodeWriteable(pt).t2 = water;
    }
    world.InitAfterLoad();
    auto* harbor = player.GetBuildingRegister().GetHarbors().front();
    BOOST_TEST_REQUIRE(ggs.GetNumScoutsExpedition() == 3u);
    GoodsAndPeopleCounts goods;
    goods[Job::Scout] = 2;
    harbor->AddToInventory(goods, true);
    goods = GoodsAndPeopleCounts();
    goods[GoodType::Bow] = 1;
    goods[Job::Helper] = 50;
    world.GetSpecObj<nobBaseWarehouse>(player.GetHQPos())->AddToInventory(goods, true);
    // Exploring is only useful if there is somebody who can attack
    for(const int x : {-6, 6})
    {
        const MapPoint milPos = world.MakeMapPoint(harbor->GetPos() + Position(x, 0));
        auto* bld = static_cast<nobMilitary*>(
          BuildingFactory::CreateBuilding(world, BuildingType::Watchtower, milPos, curPlayer, Nation::Romans));
        for(unsigned i = 0; i < 6; i++)
        {
            auto& soldier =
              world.AddFigure(milPos, std::make_unique<nofPassiveSoldier>(milPos, curPlayer, bld, bld, 0));
            world.GetPlayer(curPlayer).IncreaseInventoryJob(soldier.GetJobType(), 1);
            bld->AddPassiveSoldier(world.RemoveFigure(milPos, soldier));
        }
    }

    const noShip& ship = *player.GetShipByID(0);
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 20000 && !ship.IsOnExplorationExpedition(); gf++)
    {
        em.ExecuteNextGF();
        ai.RunGF(em.GetCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.FetchGameCommands())
            gc->Execute(world, curPlayer);
    }
    BOOST_TEST(ship.IsOnExplorationExpedition());
}

// One ship passes only a few harbors before it returns
BOOST_FIXTURE_TEST_CASE(AdvancedAIExploresWithSeveralShips, ShipReadyFixture<2>)
{
    ggs.setSelection(AddonId::SEA_ATTACK, 0);
    const GamePlayer& player = world.GetPlayer(curPlayer);
    // Separate the land at the top with our HQ from the rest, so only ships reach the enemy
    const auto water = world.GetNode(MapPoint(0, 0)).t1;
    for(const MapCoord y : {player.GetHQPos().y + 10, player.GetHQPos().y + 11, player.GetHQPos().y + 12})
    {
        for(MapPoint pt(0, y); pt.x < world.GetWidth(); ++pt.x)
            world.GetNodeWriteable(pt).t1 = world.GetNodeWriteable(pt).t2 = water;
    }
    world.InitAfterLoad();
    auto* harbor = player.GetBuildingRegister().GetHarbors().front();
    BOOST_TEST_REQUIRE(ggs.GetNumScoutsExpedition() == 3u);
    GoodsAndPeopleCounts goods;
    goods[Job::Scout] = 6;
    harbor->AddToInventory(goods, true);
    // Exploring is only useful if there is somebody who can attack
    for(const int x : {-6, 6})
    {
        const MapPoint milPos = world.MakeMapPoint(harbor->GetPos() + Position(x, 0));
        auto* bld = static_cast<nobMilitary*>(
          BuildingFactory::CreateBuilding(world, BuildingType::Watchtower, milPos, curPlayer, Nation::Romans));
        for(unsigned i = 0; i < 6; i++)
        {
            auto& soldier =
              world.AddFigure(milPos, std::make_unique<nofPassiveSoldier>(milPos, curPlayer, bld, bld, 0));
            world.GetPlayer(curPlayer).IncreaseInventoryJob(soldier.GetJobType(), 1);
            bld->AddPassiveSoldier(world.RemoveFigure(milPos, soldier));
        }
    }

    const MapPoint shipPos = player.GetShipByID(0)->GetPos();
    while(player.GetNumShips() < 8u)
    {
        auto& ship = world.AddFigure(shipPos, std::make_unique<noShip>(shipPos, curPlayer));
        world.GetPlayer(curPlayer).RegisterShip(ship);
    }

    const auto numExploring = [&]() {
        return std::count_if(player.GetShips().begin(), player.GetShips().end(),
                             [](const noShip* ship) { return ship->IsOnExplorationExpedition(); });
    };
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 20000 && numExploring() < 2; gf++)
    {
        em.ExecuteNextGF();
        ai.RunGF(em.GetCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.FetchGameCommands())
            gc->Execute(world, curPlayer);
    }
    BOOST_TEST(numExploring() == 2);
}

// On an island without enemies new land with coal is worth more than soldiers guarding the old one
BOOST_FIXTURE_TEST_CASE(AdvancedAIExpandsToCoalOnItsIsland, SeaWorldWithGCExecution<2>)
{
    initGameRNG();
    ggs.setSelection(AddonId::SEA_ATTACK, 0);
    const MapPoint hqPos = world.GetPlayer(curPlayer).GetHQPos();
    // Separate the land at the top with our HQ from the rest
    const auto water = world.GetNode(MapPoint(0, 0)).t1;
    for(const MapCoord y : {hqPos.y + 10, hqPos.y + 11, hqPos.y + 12})
    {
        for(MapPoint pt(0, y); pt.x < world.GetWidth(); ++pt.x)
            world.GetNodeWriteable(pt).t1 = world.GetNodeWriteable(pt).t2 = water;
    }
    const auto mountain = world.GetDescription().terrain.find(
      [](const TerrainDesc& desc) { return desc.kind == TerrainKind::Mountain && desc.Is(ETerrain::Mineable); });
    BOOST_TEST_REQUIRE(!!mountain);
    const std::vector<MapPoint> mountainPts =
      world.GetPointsInRadiusWithCenter(world.MakeMapPoint(hqPos + Position(14, 0)), 3);
    for(const MapPoint& pt : mountainPts)
        world.GetNodeWriteable(pt).t1 = world.GetNodeWriteable(pt).t2 = mountain;
    world.InitAfterLoad();

    GoodsAndPeopleCounts goods;
    goods[GoodType::Boards] = 200;
    goods[GoodType::Stones] = 200;
    goods[Job::Helper] = 50;
    goods[Job::Private] = 28;
    world.GetSpecObj<nobBaseWarehouse>(hqPos)->AddToInventory(goods, true);
    // Too many military buildings for the few soldiers
    for(const int x : {-20, -18, -16, -14, -12, -10})
    {
        for(const int y : {-5, -2, 1, 4})
        {
            BuildingFactory::CreateBuilding(world, BuildingType::Barracks, world.MakeMapPoint(hqPos + Position(x, y)),
                                            curPlayer, Nation::Romans);
        }
    }
    BuildingFactory::CreateBuilding(world, BuildingType::Ironsmelter, world.MakeMapPoint(hqPos + Position(-4, 0)),
                                    curPlayer, Nation::Romans);

    const BuildingRegister& buildings = world.GetPlayer(curPlayer).GetBuildingRegister();
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto addsMilitary = [&]() {
        for(unsigned gf = 0; gf < 3000; gf++)
        {
            em.ExecuteNextGF();
            ai.RunGF(em.GetCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.FetchGameCommands())
                gc->Execute(world, curPlayer);
            if(helpers::contains_if(buildings.GetBuildingSites(), [](const noBuildingSite* site) {
                   return BuildingProperties::IsMilitary(site->GetBuildingType());
               }))
                return true;
        }
        return false;
    };
    BOOST_TEST(!addsMilitary());
    for(const MapPoint& pt : mountainPts)
        world.SetResource(pt, Resource(ResourceType::Coal, 7));
    BOOST_TEST(addsMilitary());
}

// The only way from the harbor to the road network ends at the flag of a military building
BOOST_FIXTURE_TEST_CASE(AdvancedAIConnectsHarborToMilitaryFlag, SeaWorldWithGCExecution<2>)
{
    initGameRNG();
    ggs.setSelection(AddonId::SEA_ATTACK, 0);
    const MapPoint hqPos = world.GetPlayer(curPlayer).GetHQPos();
    const MapPoint hqFlagPos = world.GetNeighbour(hqPos, Direction::SouthEast);
    const MapPoint harborPos = world.GetHarborPoint(HarborId(2));
    BOOST_TEST_REQUIRE(harborPos.y > hqFlagPos.y + 3);

    // A short road without space for further flags leads to the military building
    const std::vector<Direction> road{Direction::SouthEast, Direction::SouthEast, Direction::SouthWest};
    const MapPoint gap = world.GetNeighbour(hqFlagPos, road[0]);
    MapPoint milFlagPos = hqFlagPos;
    for(const Direction dir : road)
        milFlagPos = world.GetNeighbour(milFlagPos, dir);
    const MapPoint milPos = world.GetNeighbour(milFlagPos, Direction::NorthWest);
    const auto occupy = [this](const MapPoint pos) {
        auto* bld = static_cast<nobMilitary*>(
          BuildingFactory::CreateBuilding(world, BuildingType::Barracks, pos, curPlayer, Nation::Romans));
        auto& soldier = world.AddFigure(pos, std::make_unique<nofPassiveSoldier>(pos, curPlayer, bld, bld, 0));
        world.GetPlayer(curPlayer).IncreaseInventoryJob(soldier.GetJobType(), 1);
        bld->AddPassiveSoldier(world.RemoveFigure(pos, soldier));
    };
    occupy(milPos);
    // Harbors are only built after some land is claimed
    for(const int x : {-16, -13, -10, 10, 13, 16})
        occupy(world.MakeMapPoint(hqPos + Position(x, 0)));
    this->BuildRoad(hqFlagPos, false, road);
    BOOST_TEST_REQUIRE(world.GetPointRoad(hqFlagPos, road[0]) != PointRoad::None);
    // Neither the enemy nor the other harbor spot are reachable by land
    const auto water = world.GetNode(MapPoint(0, 0)).t1;
    for(const MapCoord y : {hqPos.y + 10, hqPos.y + 11, hqPos.y + 12})
    {
        for(MapPoint pt(0, y); pt.x < world.GetWidth(); ++pt.x)
            world.GetNodeWriteable(pt).t1 = world.GetNodeWriteable(pt).t2 = water;
    }
    const MapPoint otherHarborPos = world.GetHarborPoint(HarborId(1));
    world.SetNO(otherHarborPos, new noStaticObject(otherHarborPos, 500));
    // Everything else at the height of the first road point is blocked
    for(MapPoint pt(0, gap.y); pt.x < world.GetWidth(); ++pt.x)
    {
        if(pt != gap && !world.IsSeaPoint(pt))
        {
            world.DestroyNO(pt, false);
            world.SetNO(pt, new noStaticObject(pt, 500));
        }
    }
    world.InitAfterLoad();

    GoodsAndPeopleCounts goods;
    goods[GoodType::Boards] = 100;
    goods[GoodType::Stones] = 100;
    goods[Job::Builder] = 5;
    goods[Job::Helper] = 50;
    world.GetSpecObj<nobBaseWarehouse>(hqPos)->AddToInventory(goods, true);
    BOOST_TEST_REQUIRE(world.GetBQ(harborPos, curPlayer) == BuildingQuality::Harbor);

    const BuildingRegister& buildings = world.GetPlayer(curPlayer).GetBuildingRegister();
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 15000 && buildings.GetHarbors().empty(); gf++)
    {
        em.ExecuteNextGF();
        ai.RunGF(em.GetCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.FetchGameCommands())
            gc->Execute(world, curPlayer);
    }
    BOOST_TEST(buildings.GetHarbors().size() == 1u);
}

using SeaWorldWide = SeaWorldWithGCExecution<2, 160, 62>;

// The harbor spot is too far away for a single military building, and there is only material for a few
BOOST_FIXTURE_TEST_CASE(AdvancedAIAdvancesToDistantHarborSpot, SeaWorldWide)
{
    initGameRNG();
    ggs.setSelection(AddonId::SEA_ATTACK, 0);
    const MapPoint oldHQPos = world.GetPlayer(curPlayer).GetHQPos();
    // Separate the land at the top from the rest, so only ships reach the enemy
    const auto water = world.GetNode(MapPoint(0, 0)).t1;
    for(const MapCoord y : {oldHQPos.y + 10, oldHQPos.y + 11, oldHQPos.y + 12})
    {
        for(MapPoint pt(0, y); pt.x < world.GetWidth(); ++pt.x)
            world.GetNodeWriteable(pt).t1 = world.GetNodeWriteable(pt).t2 = water;
    }
    const MapPoint hqPos = world.MakeMapPoint(oldHQPos + Position(-30, 0));
    BuildingFactory::CreateBuilding(world, BuildingType::Headquarters, hqPos, curPlayer, Nation::Romans);
    destroyBldAndFire(world, oldHQPos);
    BOOST_TEST_REQUIRE(world.GetPlayer(curPlayer).GetHQPos() == hqPos);
    world.InitAfterLoad();
    BOOST_TEST_REQUIRE(world.GetNode(world.GetHarborPoint(HarborId(1))).owner == 0u);
    BOOST_TEST_REQUIRE(world.GetNode(world.GetHarborPoint(HarborId(2))).owner == 0u);

    GoodsAndPeopleCounts goods;
    goods[GoodType::Boards] = 30;
    goods[GoodType::Stones] = 30;
    goods[Job::Builder] = 10;
    goods[Job::Helper] = 50;
    goods[Job::Private] = 45;
    world.GetSpecObj<nobBaseWarehouse>(hqPos)->AddToInventory(goods, true);

    const auto ownsHarborSpot = [&]() {
        return world.GetNode(world.GetHarborPoint(HarborId(1))).owner == curPlayer + 1u
               || world.GetNode(world.GetHarborPoint(HarborId(2))).owner == curPlayer + 1u;
    };
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 20000 && !ownsHarborSpot(); gf++)
    {
        em.ExecuteNextGF();
        ai.RunGF(em.GetCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.FetchGameCommands())
            gc->Execute(world, curPlayer);
    }
    BOOST_TEST(ownsHarborSpot());
}

// A flag next to the position of the harbor flag prevents the harbor
BOOST_FIXTURE_TEST_CASE(AdvancedAIRemovesFlagNextToHarborFlag, SeaWorldWithGCExecution<2>)
{
    initGameRNG();
    ggs.setSelection(AddonId::SEA_ATTACK, 0);
    const MapPoint harborPos = world.GetHarborPoint(HarborId(2));
    const MapPoint harborFlagPos = world.GetNeighbour(harborPos, Direction::SouthEast);
    const MapPoint flagPos = world.GetNeighbour(harborFlagPos, Direction::East);
    BOOST_TEST_REQUIRE(world.CalcDistance(harborPos, flagPos) == 2u);
    BOOST_TEST_REQUIRE(world.GetBQ(harborPos, curPlayer) == BuildingQuality::Harbor);
    // It belongs to the road of a building, so it is in use
    const MapPoint hqFlagPos = world.GetNeighbour(world.GetPlayer(curPlayer).GetHQPos(), Direction::SouthEast);
    const MapPoint bldPos = world.MakeMapPoint(harborPos + Position(5, -4));
    BuildingFactory::CreateBuilding(world, BuildingType::Woodcutter, bldPos, curPlayer, Nation::Romans);
    this->SetFlag(flagPos);
    for(const MapPoint& target : {hqFlagPos, world.GetNeighbour(bldPos, Direction::SouthEast)})
    {
        const std::vector<Direction> road = FindRoadPath(flagPos, target, world);
        BOOST_TEST_REQUIRE(!road.empty(), "No road to " << target);
        this->BuildRoad(flagPos, false, road);
        BOOST_TEST_REQUIRE(world.GetPointRoad(flagPos, road.front()) != PointRoad::None);
    }
    BOOST_TEST_REQUIRE(world.GetSpecObj<noFlag>(flagPos));
    BOOST_TEST_REQUIRE(world.GetBQ(harborPos, curPlayer) != BuildingQuality::Harbor);

    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 3000 && world.GetSpecObj<noFlag>(flagPos); gf++)
    {
        em.ExecuteNextGF();
        ai.RunGF(em.GetCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.FetchGameCommands())
            gc->Execute(world, curPlayer);
    }
    BOOST_TEST(!world.GetSpecObj<noFlag>(flagPos));
    BOOST_TEST(world.GetBQ(harborPos, curPlayer) == BuildingQuality::Harbor);
}

// Leveling the ground for a building next to a harbor spot can make it useless forever
BOOST_FIXTURE_TEST_CASE(AdvancedAIKnowsWhenLevelingRuinsHarborSpot, SeaWorldWithGCExecution<2>)
{
    const MapPoint harborPos = world.GetHarborPoint(HarborId(2));
    const int altitude = world.GetNode(harborPos).altitude;
    const auto isHarborPossible = [&] { return world.GetNode(harborPos).bq == BuildingQuality::Harbor; };
    BOOST_TEST_REQUIRE(isHarborPossible());
    unsigned numRuined = 0;
    for(const MapPoint pt : world.GetPointsInRadius(harborPos, 4))
    {
        if(world.CalcDistance(pt, harborPos) < 3)
            continue; // Would be blocked by the building itself
        for(const int diff : {-4, -3, -2, -1, 0, 1, 2, 3, 4})
        {
            BOOST_TEST_CONTEXT("Building at " << pt << " with height difference " << diff)
            {
                world.ChangeAltitude(pt, altitude + diff);
                BOOST_TEST_REQUIRE(isHarborPossible());
                const bool isRuined = advai::ruinsHarborGround(world, BuildingType::Sawmill, pt, harborPos);
                BOOST_TEST(!advai::ruinsHarborGround(world, BuildingType::Woodcutter, pt, harborPos));
                // Same as what the planer does
                for(const auto dir : helpers::enumRange<Direction>())
                {
                    if(dir != Direction::SouthEast)
                        world.ChangeAltitude(world.GetNeighbour(pt, dir), altitude + diff);
                }
                BOOST_TEST(isRuined == !isHarborPossible());
                numRuined += isRuined;
                world.ChangeAltitude(pt, altitude);
                for(const MapPoint nb : world.GetNeighbours(pt))
                    world.ChangeAltitude(nb, altitude);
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
    for(const HarborId harborId : helpers::idRange<HarborId>(world.GetNumHarborPoints()))
    {
        const MapPoint harborPos = world.GetHarborPoint(harborId);
        const MapPoint flagPos = world.GetNeighbour(harborPos, Direction::SouthEast);
        if(world.GetNode(flagPos).owner != 0)
            continue;
        // The land of the enemy starts right next to the flag once the harbor claims its own
        const MapPoint enemyPos = world.MakeMapPoint(flagPos + Position(2, 0));
        BuildingFactory::CreateBuilding(world, BuildingType::Headquarters, enemyPos, enemy, Nation::Romans);
        world.DestroyNO(harborPos, false);
        const auto* harbor = static_cast<const nobHarborBuilding*>(
          BuildingFactory::CreateBuilding(world, BuildingType::HarborBuilding, harborPos, curPlayer, Nation::Romans));
        BOOST_TEST_REQUIRE(world.IsBorderNode(flagPos, curPlayer + 1));
        BOOST_TEST_REQUIRE(harbor->GetFlag());
        BOOST_TEST(harbor->GetFlag()->GetRoute(Direction::NorthWest));
        ++numBorderFlags;
    }
    BOOST_TEST(numBorderFlags > 0u);
}

// The flags of the captured buildings are walled in, only a flag between them can be connected to the harbor
BOOST_FIXTURE_TEST_CASE(AdvancedAIConnectsRoadsOfGarrisonToHarbor, SeaWorldWithGCExecution<2>)
{
    initGameRNG();
    ggs.setSelection(AddonId::SEA_ATTACK, 0);
    const MapPoint hqPos = world.GetPlayer(curPlayer).GetHQPos();
    // Separate the land at the top from the rest, so only ships reach the other harbor spots
    const auto water = world.GetNode(MapPoint(0, 0)).t1;
    for(const MapCoord y : {hqPos.y + 10, hqPos.y + 11, hqPos.y + 12})
    {
        for(MapPoint pt(0, y); pt.x < world.GetWidth(); ++pt.x)
            world.GetNodeWriteable(pt).t1 = world.GetNodeWriteable(pt).t2 = water;
    }
    world.InitAfterLoad();
    MapPoint harborPos = MapPoint::Invalid();
    for(const HarborId harborId : helpers::idRange<HarborId>(world.GetNumHarborPoints()))
    {
        const MapPoint pt = world.GetHarborPoint(harborId);
        if(world.GetNode(pt).owner == 0 && !world.FindHumanPath(hqPos, pt))
            harborPos = pt;
    }
    BOOST_TEST_REQUIRE(harborPos.isValid());
    const auto* harbor = static_cast<const nobHarborBuilding*>(
      BuildingFactory::CreateBuilding(world, BuildingType::HarborBuilding, harborPos, curPlayer, Nation::Romans));
    world.InitAfterLoad();

    // Two buildings connected via a flag between them
    const auto canBuild = [&](const MapPoint pt) {
        return world.CalcDistance(pt, harborPos) >= 3 && canUseBq(world.GetBQ(pt, curPlayer), BuildingQuality::Hut);
    };
    const auto occupy = [&](const MapPoint pos) {
        auto* bld = static_cast<nobMilitary*>(
          BuildingFactory::CreateBuilding(world, BuildingType::Barracks, pos, curPlayer, Nation::Romans));
        auto& soldier = world.AddFigure(pos, std::make_unique<nofPassiveSoldier>(pos, curPlayer, bld, bld, 0));
        world.GetPlayer(curPlayer).IncreaseInventoryJob(soldier.GetJobType(), 1);
        bld->AddPassiveSoldier(world.RemoveFigure(pos, soldier));
        return bld->GetFlagPos();
    };
    MapPoint middle = MapPoint::Invalid();
    std::vector<MapPoint> milPositions;
    for(const MapPoint pt : world.GetPointsInRadius(harborPos, 6))
    {
        if(!canBuild(pt) || FindRoadPath(pt, harbor->GetFlagPos(), world).empty())
            continue;
        milPositions.clear();
        for(const int x : {-4, 4})
        {
            const MapPoint milPos = world.MakeMapPoint(pt + Position(x, 0));
            if(canBuild(milPos) && FindRoadPath(pt, world.GetNeighbour(milPos, Direction::SouthEast), world).size() < 7)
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
    BOOST_TEST_REQUIRE(world.GetSpecObj<noFlag>(middle));
    std::vector<MapPoint> milFlags;
    for(const MapPoint milPos : milPositions)
        milFlags.push_back(occupy(milPos));
    for(const MapPoint milFlagPos : milFlags)
    {
        const std::vector<Direction> road = FindRoadPath(middle, milFlagPos, world);
        BOOST_TEST_REQUIRE(!road.empty());
        this->BuildRoad(middle, false, road);
        BOOST_TEST_REQUIRE(world.GetPointRoad(middle, road.front()) != PointRoad::None);
        for(const MapPoint pt : world.GetNeighbours(milFlagPos))
        {
            if(!world.IsOnRoad(pt) && world.GetNO(pt)->GetBM() == BlockingManner::None)
            {
                world.DestroyNO(pt, false);
                world.SetNO(pt, new noStaticObject(pt, 500));
            }
        }
    }
    world.InitAfterLoad();

    const auto isConnected = [&] {
        const auto* milFlag = world.GetSpecObj<noFlag>(milFlags.front());
        return milFlag && harbor->GetFlag() && world.GetRoadPathFinder().FindPath(*milFlag, *harbor->GetFlag(), false);
    };
    BOOST_TEST_REQUIRE(!isConnected());
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 5000 && !isConnected(); gf++)
    {
        em.ExecuteNextGF();
        ai.RunGF(em.GetCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.FetchGameCommands())
            gc->Execute(world, curPlayer);
    }
    BOOST_TEST(isConnected());
}

BOOST_AUTO_TEST_SUITE_END()
