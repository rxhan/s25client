// Copyright (C) 2005 - 2021 Settlers Freaks (sf-team at siedler25.org)
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "RTTR_AssertError.h"
#include "helpers/IdRange.h"
#include "worldFixtures/CreateEmptyWorld.h"
#include "worldFixtures/SeaWorldWithGCExecution.h"
#include "worldFixtures/WorldFixture.h"
#include "worldFixtures/terrainHelpers.h"
#include "world/MapLoader.h"
#include "gameTypes/GameTypesOutput.h"
#include "gameTypes/ShipDirection.h"
#include <rttr/test/LogAccessor.hpp>
#include <boost/test/unit_test.hpp>

// LCOV_EXCL_START
static std::ostream& operator<<(std::ostream& out, const ShipDirection& dir)
{
    return out << static_cast<int>(rttr::enumCast(dir));
}
// LCOV_EXCL_STOP

using EmptyWorldFixture = WorldFixture<CreateEmptyWorld, 0, 34, 30>;

BOOST_AUTO_TEST_SUITE(SeaWorldCreationSuite)

namespace {

/// Return the ship dir from a point to an other point given by their difference
ShipDirection getShipDirFromDiff(const MapBase& world, MapPoint fromPt, const Position& diff)
{
    MapPoint toPt = world.makeMapPoint(Position(fromPt) + diff);
    return world.getShipDir(fromPt, toPt);
}

/// Test getting the ship dir for the various cases coming from a single point
void testShipDir(const MapBase& world, const MapPoint fromPt)
{
    using DiffPt = Position;
    // General cases
    BOOST_TEST_REQUIRE(getShipDirFromDiff(world, fromPt, DiffPt(0, -10)) == ShipDirection::North);
    BOOST_TEST_REQUIRE(getShipDirFromDiff(world, fromPt, DiffPt(10, -1)) == ShipDirection::NorthEast);
    BOOST_TEST_REQUIRE(getShipDirFromDiff(world, fromPt, DiffPt(10, 1)) == ShipDirection::SouthEast);
    BOOST_TEST_REQUIRE(getShipDirFromDiff(world, fromPt, DiffPt(0, 10)) == ShipDirection::South);
    BOOST_TEST_REQUIRE(getShipDirFromDiff(world, fromPt, DiffPt(-10, 1)) == ShipDirection::SouthWest);
    BOOST_TEST_REQUIRE(getShipDirFromDiff(world, fromPt, DiffPt(-10, -1)) == ShipDirection::NorthWest);

    // y diff is zero -> Go south (convention)
    BOOST_TEST_REQUIRE(getShipDirFromDiff(world, fromPt, DiffPt(-10, 0)) == ShipDirection::SouthWest);
    BOOST_TEST_REQUIRE(getShipDirFromDiff(world, fromPt, DiffPt(10, 0)) == ShipDirection::SouthEast);
    BOOST_TEST_REQUIRE(getShipDirFromDiff(world, fromPt, DiffPt(1, 0)) == ShipDirection::SouthEast);
    BOOST_TEST_REQUIRE(getShipDirFromDiff(world, fromPt, DiffPt(-1, 0)) == ShipDirection::SouthWest);

    // 6 directions -> 60deg covered per direction, mainDir +- 30deg
    // Switch pt between north and south is simple: Above or below zero diff (already tested above)
    // But S to SE or SW (same for N) is harder. Dividing line as an angle of +- 60deg compared to x-axis
    // hence: |dy/dx| > tan(60deg) -> South, tan(60deg) ~= 1.732. Test here with |dy| = |dx| * 1.732 as the divider
    BOOST_TEST_REQUIRE(getShipDirFromDiff(world, fromPt, DiffPt(100, 173)) == ShipDirection::SouthEast);
    // Switch point
    BOOST_TEST_REQUIRE(getShipDirFromDiff(world, fromPt, DiffPt(100, 174)) == ShipDirection::South);
    // Same for other 3 switch points
    BOOST_TEST_REQUIRE(getShipDirFromDiff(world, fromPt, DiffPt(-100, 173)) == ShipDirection::SouthWest);
    BOOST_TEST_REQUIRE(getShipDirFromDiff(world, fromPt, DiffPt(-100, 174)) == ShipDirection::South);
    BOOST_TEST_REQUIRE(getShipDirFromDiff(world, fromPt, DiffPt(-100, -173)) == ShipDirection::NorthWest);
    BOOST_TEST_REQUIRE(getShipDirFromDiff(world, fromPt, DiffPt(-100, -174)) == ShipDirection::North);
    BOOST_TEST_REQUIRE(getShipDirFromDiff(world, fromPt, DiffPt(100, -173)) == ShipDirection::NorthEast);
    BOOST_TEST_REQUIRE(getShipDirFromDiff(world, fromPt, DiffPt(100, -174)) == ShipDirection::North);
}
} // namespace

BOOST_AUTO_TEST_CASE(GetShipDir)
{
    // Width must be > 100*2 and Height > 174 * 2 to avoid wrapping errors (see testShipDir)
    MapBase world;
    world.resize(MapExtent(202, 350));
    // Basic case
    testShipDir(world, MapPoint(world.getWidth() / 2, world.getHeight() / 2));
    // Left/Right border
    testShipDir(world, MapPoint(0, world.getHeight() / 2));
    testShipDir(world, MapPoint(world.getWidth() - 1, world.getHeight() / 2));
    // Top/Bottom border
    testShipDir(world, MapPoint(world.getWidth() / 2, 0));
    testShipDir(world, MapPoint(world.getWidth() / 2, world.getHeight() - 1));
    // Diagonal ends
    testShipDir(world, MapPoint(0, 0));
    testShipDir(world, MapPoint(world.getWidth() - 1, world.getHeight() - 1));
}

BOOST_FIXTURE_TEST_CASE(HarborSpotCreation, SeaWorldWithGCExecution<>)
{
    rttr::test::LogAccessor logAcc;
    // Point 0,0 is definitely inside the sea
    BOOST_TEST_REQUIRE(world.isWaterPoint(MapPoint(0, 0)));
    BOOST_TEST_REQUIRE(world.isSeaPoint(MapPoint(0, 0)));
    // 2 harbors for each of the 4 player spots
    BOOST_TEST_REQUIRE(world.getNumHarborPoints() == 8u);
    // 2 seas: 1 outside, 1 inside
    BOOST_TEST_REQUIRE(world.getNumSeas() == 2u);
// Harbor ID 0 is means invalid harbor
#if RTTR_ENABLE_ASSERTS
    RTTR_REQUIRE_ASSERT(world.getHarborPoint(HarborId::invalidValue()));
#endif
    for(const auto curHarborId : helpers::idRange<HarborId>(world.getNumHarborPoints()))
    {
        const MapPoint curHarborPt = world.getHarborPoint(curHarborId);
        BOOST_TEST_REQUIRE(curHarborPt.isValid());
        // Reverse mapping must match
        BOOST_TEST_REQUIRE(world.getHarborPointID(curHarborPt) == curHarborId);
        // We must be at one of the 2 seas
        SeaId seaId(1);
        if(!world.isHarborAtSea(curHarborId, seaId))
        {
            seaId = SeaId(2);
            BOOST_TEST_REQUIRE(world.isHarborAtSea(curHarborId, seaId));
        }
        // We must have a coast point at that sea
        const MapPoint coastPt = world.getCoastalPoint(curHarborId, seaId);
        BOOST_TEST_REQUIRE(coastPt.isValid());
        BOOST_TEST_REQUIRE(world.getSeaFromCoastalPoint(coastPt).isValid());
        // Sea in the direction of the coast must match
        bool coastPtFound = false;
        for(const auto dir : helpers::EnumRange<Direction>{})
        {
            if(world.getNeighbour(curHarborPt, dir) == coastPt)
            {
                BOOST_TEST_REQUIRE(world.getSeaId(curHarborId, dir) == seaId);
                coastPtFound = true;
                break;
            }
        }
        BOOST_TEST_REQUIRE(coastPtFound);
        BOOST_TEST_REQUIRE(world.getNode(curHarborPt).bq == BuildingQuality::Harbor);
    }
}

BOOST_FIXTURE_TEST_CASE(HarborNeighbors, SeaWorldWithGCExecution<>)
{
    // Now just test some assumptions: 2 harbor spots per possible HQ.
    // Square land, 1 HQ on each side, harbors top and bottom or left and right of it
    // 1) Compare those around each HQ
    BOOST_TEST_REQUIRE(world.getHarborPoint(HarborId(1)).y < world.getHarborPoint(HarborId(2)).y); //-V807
    BOOST_TEST_REQUIRE(world.getHarborPoint(HarborId(7)).y < world.getHarborPoint(HarborId(8)).y);
    BOOST_TEST_REQUIRE(world.getHarborPoint(HarborId(3)).x < world.getHarborPoint(HarborId(4)).x);
    BOOST_TEST_REQUIRE(world.getHarborPoint(HarborId(5)).x < world.getHarborPoint(HarborId(6)).x); //-V807
    // 2) Compare between them
    BOOST_TEST_REQUIRE(world.getHarborPoint(HarborId(2)).y < world.getHarborPoint(HarborId(7)).y);
    BOOST_TEST_REQUIRE(world.getHarborPoint(HarborId(4)).x < world.getHarborPoint(HarborId(5)).x);
    BOOST_TEST_REQUIRE(world.getHarborPoint(HarborId(3)).x < world.getHarborPoint(HarborId(1)).x);
    BOOST_TEST_REQUIRE(world.getHarborPoint(HarborId(1)).x < world.getHarborPoint(HarborId(5)).x);

    // Test neighbors
    std::vector<HarborPos::Neighbor> nb;
    // Hb 1 (outside)
    HarborId hbId(1);
    nb = world.getHarborNeighbors(hbId, ShipDirection::SouthWest);
    BOOST_TEST_REQUIRE(nb.size() == 1u);
    BOOST_TEST(nb[0].id == HarborId(3));
    nb = world.getHarborNeighbors(hbId, ShipDirection::SouthEast);
    BOOST_TEST_REQUIRE(nb.size() == 1u);
    BOOST_TEST(nb[0].id == HarborId(6));
    nb = world.getHarborNeighbors(hbId, ShipDirection::North);
    BOOST_TEST_REQUIRE(nb.size() == 1u);
    BOOST_TEST(nb[0].id == HarborId(8));
    BOOST_TEST_REQUIRE(world.getHarborNeighbors(hbId, ShipDirection::South).size() == 0u);
    BOOST_TEST_REQUIRE(world.getHarborNeighbors(hbId, ShipDirection::NorthEast).size() == 0u);
    BOOST_TEST_REQUIRE(world.getHarborNeighbors(hbId, ShipDirection::NorthWest).size() == 0u);

    // Hb 7 (inside)
    hbId = HarborId(7);
    nb = world.getHarborNeighbors(hbId, ShipDirection::NorthWest);
    BOOST_TEST_REQUIRE(nb.size() == 1u);
    BOOST_TEST(nb[0].id == HarborId(4));
    nb = world.getHarborNeighbors(hbId, ShipDirection::NorthEast);
    BOOST_TEST_REQUIRE(nb.size() == 1u);
    BOOST_TEST(nb[0].id == HarborId(5));
    nb = world.getHarborNeighbors(hbId, ShipDirection::North);
    BOOST_TEST_REQUIRE(nb.size() == 1u);
    BOOST_TEST(nb[0].id == HarborId(2));
    BOOST_TEST_REQUIRE(world.getHarborNeighbors(hbId, ShipDirection::South).size() == 0u);
    BOOST_TEST_REQUIRE(world.getHarborNeighbors(hbId, ShipDirection::SouthEast).size() == 0u);
    BOOST_TEST_REQUIRE(world.getHarborNeighbors(hbId, ShipDirection::SouthWest).size() == 0u);
}

// Harbors on a narrow strip of land between two seas can be reached from each other on both of them
BOOST_FIXTURE_TEST_CASE(HarborsConnectedByTwoSeas, EmptyWorldFixture)
{
    const std::vector<MapPoint> harborPts{MapPoint(16, 8), MapPoint(16, 20)};
    const DescIdx<TerrainDesc> water = getWaterTerrain(world.getDescription());
    for(MapPoint pt(0, 4); pt.y < 25; ++pt.y)
    {
        for(pt.x = 4; pt.x < 29; ++pt.x)
        {
            if(pt.x < 15 || pt.x > 16)
                world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = water;
        }
    }
    BOOST_TEST_REQUIRE(MapLoader::initSeasAndHarbors(world, harborPts));
    BOOST_TEST_REQUIRE(world.getNumHarborPoints() == 2u);
    BOOST_TEST_REQUIRE(world.getNumSeas() == 2u);
    for(const auto seaId : helpers::idRange<SeaId>(world.getNumSeas()))
    {
        for(const auto& [start, dest] :
            {std::make_pair(HarborId(1), HarborId(2)), std::make_pair(HarborId(2), HarborId(1))})
        {
            const MapPoint startPt = world.getCoastalPoint(start, seaId);
            const MapPoint destPt = world.getCoastalPoint(dest, seaId);
            BOOST_TEST_REQUIRE(startPt.isValid());
            BOOST_TEST_REQUIRE(destPt.isValid());
            std::vector<Direction> route;
            unsigned length = 0;
            BOOST_TEST_REQUIRE(world.findShipPathToHarbor(startPt, dest, seaId, &route, &length));
            BOOST_TEST(length == route.size());
            BOOST_TEST(length >= 12u);
            MapPoint pt = startPt;
            for(const Direction dir : route)
                pt = world.getNeighbour(pt, dir);
            BOOST_TEST((pt == destPt));
        }
    }
}

BOOST_AUTO_TEST_SUITE_END()
