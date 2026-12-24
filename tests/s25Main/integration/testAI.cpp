// Copyright (C) 2005 - 2026 Settlers Freaks (sf-team at siedler25.org)
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "EconomyModeHandler.h"
#include "FindWhConditions.h"
#include "GameCommands.h"
#include "GamePlayer.h"
#include "PointOutput.h"
#include "RoadSegment.h"
#include "RttrForeachPt.h"
#include "Ware.h"
#include "addons/const_addons.h"
#include "ai/AIInterface.h"
#include "ai/AIPlayer.h"
#include "ai/advai/AdvancedAIPlayer.h"
#include "ai/advai/ChatComments.h"
#include "ai/advai/EconomyGoals.h"
#include "ai/aijh/AIPlayerJH.h"
#include "buildings/noBuilding.h"
#include "buildings/noBuildingSite.h"
#include "buildings/nobBaseWarehouse.h"
#include "buildings/nobMilitary.h"
#include "buildings/nobUsual.h"
#include "factories/AIFactory.h"
#include "factories/BuildingFactory.h"
#include "figures/nofHunter.h"
#include "figures/nofPassiveSoldier.h"
#include "helpers/EnumRange.h"
#include "helpers/containerUtils.h"
#include "network/GameMessage_Chat.h"
#include "notifications/BuildingNote.h"
#include "notifications/NodeNote.h"
#include "worldFixtures/WorldWithGCExecution.h"
#include "nodeObjs/noFlag.h"
#include "nodeObjs/noTree.h"
#include "gameTypes/GameTypesOutput.h"
#include "gameTypes/GoodsAndPeopleArray.h"
#include "gameTypes/Inventory.h"
#include "gameTypes/SettingsTypes.h"
#include "gameTypes/VisualSettings.h"
#include "gameData/BuildingConsts.h"
#include "gameData/BuildingProperties.h"
#include "gameData/MilitaryConsts.h"
#include "gameData/SettingTypeConv.h"
#include "gameData/TerrainDesc.h"
#include "gameData/ToolConsts.h"
#include "gameData/WorldDescription.h"
#include "rttr/test/random.hpp"
#include <boost/test/unit_test.hpp>
#include <cstdlib>
#include <memory>
#include <set>

namespace {
// We need border land
using BiggerWorldWithGCExecution = WorldWithGCExecution<1, 24, 22>;
using LargeWorldWithGCExecution = WorldWithGCExecution<1, 60, 60>;
using LargeWorldWithGCExecution2P = WorldWithGCExecution<2, 120, 60>;
using EmptyWorldFixture1P = WorldFixture<CreateEmptyWorld, 1>;
using EmptyWorldFixture2P = WorldFixture<CreateEmptyWorld, 2>;

template<class T_Col>
inline bool containsBldType(const T_Col& collection, BuildingType type)
{
    return helpers::contains_if(collection,
                                [type](const noBaseBuilding* bld) { return bld->GetBuildingType() == type; });
}

inline bool playerHasBld(const GamePlayer& player, BuildingType type)
{
    const BuildingRegister& blds = player.GetBuildingRegister();
    if(containsBldType(blds.GetBuildingSites(), type))
        return true;
    if(BuildingProperties::IsMilitary(type))
        return containsBldType(blds.GetMilitaryBuildings(), type);
    if(BuildingProperties::IsWareHouse(type)) // Includes harbors
        return containsBldType(blds.GetStorehouses(), type);
    return !blds.GetBuildings(type).empty();
}

struct MockAI final : public AIPlayer
{
    MockAI(unsigned char playerId, const GameWorldBase& gwb, const AI::Level level) : AIPlayer(playerId, gwb, level) {}
    // LCOV_EXCL_START
    void RunGF(unsigned /*gf*/, bool /*gfisnwf*/) override {}
    void OnChatMessage(unsigned /*sendPlayerId*/, ChatDestination, const std::string& /*msg*/) override {}
    // LCOV_EXCL_STOP
};
} // namespace

// Note game command execution is emulated to be like the ones send via network:
// Run "Network Frame" then execute GCs from last NWF
// Also use "HARD" AI for faster execution
BOOST_AUTO_TEST_SUITE(AI)

BOOST_FIXTURE_TEST_CASE(PlayerHasBld_IsCorrect, EmptyWorldFixture1P)
{
    const GamePlayer& player = world.GetPlayer(0);
    BOOST_TEST(playerHasBld(player, BuildingType::Headquarters));
    MapPoint pos = player.GetHQPos();
    for(const auto bld : {BuildingType::Woodcutter, BuildingType::Barracks, BuildingType::Storehouse})
    {
        pos = world.MakeMapPoint(pos + Position(2, 0));
        BOOST_TEST_INFO(bld);
        BOOST_TEST(!playerHasBld(player, bld));
        BuildingFactory::CreateBuilding(world, bld, pos, player.GetPlayerId(), Nation::Romans);
        BOOST_TEST_INFO(bld);
        BOOST_TEST(playerHasBld(player, bld));
    }
}

BOOST_FIXTURE_TEST_CASE(AIChat, EmptyWorldFixture2P)
{
    MockAI ai(1, world, AI::Level::Easy);
    ai.getAIInterface().Chat("Hello players!");
    ai.getAIInterface().Chat("2nd Message!", ChatDestination::Allies);
    const auto msgs = ai.getAIInterface().FetchChatMessages();
    BOOST_TEST_REQUIRE(msgs.size() == 2u);
    BOOST_TEST(msgs[0]->player == 1u);
    BOOST_TEST(msgs[0]->destination == ChatDestination::All);
    BOOST_TEST(msgs[0]->text == "Hello players!");
    BOOST_TEST(msgs[1]->player == 1u);
    BOOST_TEST(msgs[1]->destination == ChatDestination::Allies);
    BOOST_TEST(msgs[1]->text == "2nd Message!");
    // Messages cleared by first call
    BOOST_TEST(ai.getAIInterface().FetchChatMessages().empty());
    // Can readd
    const auto dest = rttr::test::randomEnum<ChatDestination>();
    ai.getAIInterface().Chat("Hello again!", dest);
    // Iterate just like in ExecuteNWF function
    for(auto& msg : ai.getAIInterface().FetchChatMessages())
    {
        BOOST_TEST(msg->player == 1u);
        BOOST_TEST(msg->destination == dest);
        BOOST_TEST(msg->text == "Hello again!");
    }
}

BOOST_FIXTURE_TEST_CASE(AdvancedAICommentsInChat, BiggerWorldWithGCExecution)
{
    GamePlayer& player = world.GetPlayer(curPlayer);
    const auto runAI = [&](AIPlayer& ai, unsigned numGFs) {
        std::vector<std::string> messages;
        for(unsigned i = 0; i < numGFs; ++i)
        {
            em.ExecuteNextGF();
            ai.RunGF(em.GetCurrentGF(), true);
            ai.FetchGameCommands();
            for(const auto& msg : ai.getAIInterface().FetchChatMessages())
            {
                BOOST_TEST(msg->player == curPlayer);
                BOOST_TEST(msg->destination == ChatDestination::All);
                messages.push_back(msg->text);
            }
        }
        return messages;
    };
    const auto isLineOf = [](const std::string& text, advai::ChatEvent event) {
        return helpers::contains(advai::chatLines(event, false), text)
               || helpers::contains(advai::chatLines(event, true), text);
    };
    player.ps = PlayerState::AI;
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    auto messages = runAI(ai, 1000);
    BOOST_TEST_REQUIRE(messages.size() == 1u);
    BOOST_TEST(isLineOf(messages[0], advai::ChatEvent::Greeting));

    world.DestroyNO(player.GetHQPos());
    messages = runAI(ai, 1000);
    BOOST_TEST_REQUIRE(messages.size() == 1u);
    BOOST_TEST(isLineOf(messages[0], advai::ChatEvent::Defeat));

    // No greeting and no old news in a loaded game
    advai::AdvancedAIPlayer loadedAI(curPlayer, world, AI::Level::Hard);
    BOOST_TEST(runAI(loadedAI, 1000).empty());
}

using WorldWithGCExecution3P = WorldWithGCExecution<3, 48, 44>;
BOOST_FIXTURE_TEST_CASE(AdvancedAICommentsDefeatOfEnemies, WorldWithGCExecution3P)
{
    RTTR_SKIP_GFS(700); // Too late for a greeting
    world.GetPlayer(0).ps = PlayerState::AI;
    world.GetPlayer(1).name = "Alice";
    advai::AdvancedAIPlayer ai(0, world, AI::Level::Hard);
    const auto runAI = [&] {
        std::vector<std::string> messages;
        for(unsigned i = 0; i < 300; ++i)
        {
            em.ExecuteNextGF();
            ai.RunGF(em.GetCurrentGF(), true);
            for(const auto& msg : ai.getAIInterface().FetchChatMessages())
                messages.push_back(msg->text);
        }
        return messages;
    };
    BOOST_TEST(runAI().empty());
    world.GetPlayer(1).Surrender();
    auto messages = runAI();
    BOOST_TEST_REQUIRE(messages.size() == 1u);
    BOOST_TEST(messages[0].find("Alice") != std::string::npos);

    world.GetPlayer(2).Surrender();
    messages = runAI();
    BOOST_TEST_REQUIRE(messages.size() == 1u);
    BOOST_TEST((helpers::contains(advai::chatLines(advai::ChatEvent::Victory, false), messages[0])
                || helpers::contains(advai::chatLines(advai::ChatEvent::Victory, true), messages[0])));
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIDoesNotChatForHuman, BiggerWorldWithGCExecution)
{
    BOOST_TEST_REQUIRE(world.GetPlayer(curPlayer).isHuman());
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 1000; ++gf)
    {
        em.ExecuteNextGF();
        ai.RunGF(em.GetCurrentGF(), true);
    }
    BOOST_TEST(ai.getAIInterface().FetchChatMessages().empty());
}

BOOST_FIXTURE_TEST_CASE(AdvancedAISurvivesLossOfHQ, BiggerWorldWithGCExecution)
{
    GamePlayer& player = world.GetPlayer(curPlayer);
    const MapPoint hqPos = player.GetHQPos();
    const MapPoint milBldPos = world.MakeMapPoint(hqPos + Position(4, 0));
    auto* milBld = static_cast<nobMilitary*>(
      BuildingFactory::CreateBuilding(world, BuildingType::Barracks, milBldPos, curPlayer, Nation::Romans));
    BOOST_TEST_REQUIRE(milBld);
    // Occupied so it keeps its land after the HQ is gone
    auto& soldier =
      world.AddFigure(milBldPos, std::make_unique<nofPassiveSoldier>(milBldPos, curPlayer, milBld, milBld, 0));
    player.IncreaseInventoryJob(soldier.GetJobType(), 1);
    soldier.WalkToGoal();

    auto ai = AIFactory::Create(AI::Info(AI::Type::Advanced, AI::Level::Hard), curPlayer, world);
    const auto runAI = [&](unsigned numGFs) {
        for(unsigned i = 0; i < numGFs; ++i)
        {
            em.ExecuteNextGF();
            ai->RunGF(em.GetCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai->FetchGameCommands())
                gc->Execute(world, curPlayer);
        }
    };
    runAI(10);

    // Without any warehouse but with a military building the AI has to continue
    world.DestroyNO(hqPos);
    BOOST_TEST_REQUIRE(!player.GetHQPos().isValid());
    BOOST_TEST_REQUIRE(player.GetBuildingRegister().GetStorehouses().empty());
    BOOST_TEST(!ai->getAIInterface().GetHeadquarter());
    BOOST_TEST_REQUIRE(!player.IsDefeated());
    runAI(1000);
    BOOST_TEST(!player.IsDefeated());

    // Now everything is lost
    world.DestroyNO(milBldPos);
    BOOST_TEST(player.IsDefeated());
    runAI(10);
}

BOOST_FIXTURE_TEST_CASE(KeepBQUpdated, BiggerWorldWithGCExecution)
{
    addStartResources();
    // Place some trees to reduce BQ at some points
    RTTR_FOREACH_PT(MapPoint, world.GetSize())
    {
        if(pt.x % 4 == 0 && pt.y % 2 == 0 && world.GetNode(pt).bq == BuildingQuality::Castle
           && world.CalcDistance(pt, hqPos) > 6)
            world.SetNO(pt, new noTree(pt, 0, 3));
    }
    world.InitAfterLoad();

    auto ai = AIFactory::Create(AI::Info(AI::Type::Default, AI::Level::Hard), curPlayer, world);
    const AIJH::AIPlayerJH& aijh = static_cast<AIJH::AIPlayerJH&>(*ai);

    const auto assertBqEqualOnWholeMap = [this, &aijh](const unsigned lineNr) {
        BOOST_TEST_CONTEXT("Line #" << lineNr)
        RTTR_FOREACH_PT(MapPoint, world.GetSize())
        {
            BOOST_TEST_INFO(pt);
            BOOST_TEST(this->world.GetBQ(pt, curPlayer) == aijh.GetAINode(pt).bq);
        }
    };
    const auto assertBqEqualAround = [this, &aijh](const unsigned lineNr, MapPoint pt, unsigned radius) {
        BOOST_TEST_CONTEXT("Line #" << lineNr)
        world.CheckPointsInRadius(
          pt, radius,
          [&](const MapPoint curPt, unsigned) {
              BOOST_TEST_INFO(curPt);
              BOOST_TEST(this->world.GetBQ(curPt, curPlayer) == aijh.GetAINode(curPt).bq);
              return false;
          },
          true);
    };

    // 100GFs for initialization
    for(unsigned gf = 0; gf < 100; ++gf)
    {
        em.ExecuteNextGF();
        ai->RunGF(em.GetCurrentGF(), true);
    }
    assertBqEqualOnWholeMap(__LINE__);

    // Set and destroy flag everywhere possible
    std::vector<MapPoint> possibleFlagNodes;
    RTTR_FOREACH_PT(MapPoint, world.GetSize())
    {
        if(world.GetBQ(pt, curPlayer) != BuildingQuality::Nothing && !world.IsFlagAround(pt))
            possibleFlagNodes.push_back(pt);
    }
    for(const MapPoint flagPos : possibleFlagNodes)
    {
        this->SetFlag(flagPos);
        BOOST_TEST_REQUIRE(world.GetSpecObj<noFlag>(flagPos));
        em.ExecuteNextGF();
        ai->RunGF(em.GetCurrentGF(), true);
        assertBqEqualAround(__LINE__, flagPos, 3);

        this->DestroyFlag(flagPos);
        BOOST_TEST_REQUIRE(!world.GetSpecObj<noFlag>(flagPos));
        em.ExecuteNextGF();
        ai->RunGF(em.GetCurrentGF(), true);
        assertBqEqualAround(__LINE__, flagPos, 3);
    }

    // Build road
    const MapPoint flagPos = world.MakeMapPoint(world.GetNeighbour(hqPos, Direction::SouthEast) + Position(4, 0));
    this->BuildRoad(world.GetNeighbour(hqPos, Direction::SouthEast), false, std::vector<Direction>(4, Direction::East));
    BOOST_TEST_REQUIRE(world.GetSpecObj<noFlag>(flagPos)->GetRoute(Direction::West));
    em.ExecuteNextGF();
    ai->RunGF(em.GetCurrentGF(), true);
    assertBqEqualAround(__LINE__, flagPos, 6);

    // Destroy road and flag
    this->DestroyFlag(flagPos);
    em.ExecuteNextGF();
    ai->RunGF(em.GetCurrentGF(), true);
    assertBqEqualAround(__LINE__, flagPos, 6);

    // Build building
    const MapPoint bldPos = world.MakeMapPoint(hqPos + Position(5, 0));
    this->SetBuildingSite(bldPos, BuildingType::Barracks);
    BOOST_TEST_REQUIRE(world.GetSpecObj<noBuildingSite>(bldPos));
    em.ExecuteNextGF();
    ai->RunGF(em.GetCurrentGF(), true);
    assertBqEqualAround(__LINE__, bldPos, 6);

    this->BuildRoad(world.GetNeighbour(bldPos, Direction::SouthEast), false,
                    std::vector<Direction>(5, Direction::West));
    em.ExecuteNextGF();
    ai->RunGF(em.GetCurrentGF(), true);
    RTTR_EXEC_TILL(2000, world.GetSpecObj<noBuilding>(bldPos));
    em.ExecuteNextGF();
    ai->RunGF(em.GetCurrentGF(), false);
    assertBqEqualOnWholeMap(__LINE__);

    // Gain land
    const nobMilitary* bld = world.GetSpecObj<nobMilitary>(bldPos);
    for(unsigned i = 0; i < 500; i++)
    {
        em.ExecuteNextGF();
        ai->RunGF(em.GetCurrentGF(), false);
        if(bld->GetNumTroops() > 0u)
            break;
    }
    BOOST_TEST_REQUIRE(bld->GetNumTroops() > 0u);
    assertBqEqualOnWholeMap(__LINE__);

    // Move the boundary by one node
    std::set<MapPoint, MapPointLess> outerBoundaryNodes;
    std::vector<MapPoint> borderNodes;
    RTTR_FOREACH_PT(MapPoint, world.GetSize())
    {
        if(world.IsBorderNode(pt, curPlayer + 1))
        {
            borderNodes.push_back(pt);
            world.CheckPointsInRadius(
              pt, 1,
              [&outerBoundaryNodes, &world = this->world, curPlayer = this->curPlayer](const MapPoint curPt, unsigned) {
                  if(world.GetNode(curPt).owner != curPlayer + 1)
                      outerBoundaryNodes.insert(curPt);
                  return false;
              },
              false);
        }
    }
    // Once to outside
    for(const MapPoint pt : outerBoundaryNodes)
        world.SetOwner(pt, curPlayer + 1);
    world.RecalcBorderStones(Position(0, 0), Extent(world.GetSize()));
    for(const MapPoint pt : outerBoundaryNodes)
        world.GetNotifications().publish(NodeNote(NodeNote::Owner, pt));
    em.ExecuteNextGF();
    ai->RunGF(em.GetCurrentGF(), false);
    assertBqEqualOnWholeMap(__LINE__);

    // And back
    for(const MapPoint pt : outerBoundaryNodes)
        world.SetOwner(pt, 0);
    world.RecalcBorderStones(Position(0, 0), Extent(world.GetSize()));
    for(const MapPoint pt : outerBoundaryNodes)
        world.GetNotifications().publish(NodeNote(NodeNote::Owner, pt));
    em.ExecuteNextGF();
    ai->RunGF(em.GetCurrentGF(), false);
    assertBqEqualOnWholeMap(__LINE__);

    // And once to inside
    for(const MapPoint pt : borderNodes)
        world.SetOwner(pt, 0);
    world.RecalcBorderStones(Position(0, 0), Extent(world.GetSize()));
    for(const MapPoint pt : borderNodes)
        world.GetNotifications().publish(NodeNote(NodeNote::Owner, pt));
    em.ExecuteNextGF();
    ai->RunGF(em.GetCurrentGF(), false);
    assertBqEqualOnWholeMap(__LINE__);
}

BOOST_FIXTURE_TEST_CASE(BuildWoodIndustry, WorldWithGCExecution<1>)
{
    // Place a few trees
    for(const MapPoint& pt : world.GetPointsInRadius(hqPos + MapPoint(4, 0), 2))
    {
        if(!world.GetNode(pt).obj)
            world.SetNO(pt, new noTree(pt, 0, 3));
    }
    world.InitAfterLoad();

    const GamePlayer& player = world.GetPlayer(curPlayer);
    auto ai = AIFactory::Create(AI::Info(AI::Type::Default, AI::Level::Hard), curPlayer, world);
    // Build a woodcutter, sawmill and forester at some point
    for(unsigned gf = 0; gf < 2000;)
    {
        std::vector<gc::GameCommandPtr> aiGcs = ai->FetchGameCommands();
        for(unsigned i = 0; i < 5; i++, gf++)
        {
            em.ExecuteNextGF();
            ai->RunGF(em.GetCurrentGF(), i == 0);
        }
        for(gc::GameCommandPtr& gc : aiGcs)
        {
            gc->Execute(world, curPlayer);
        }
        if(playerHasBld(player, BuildingType::Sawmill) && playerHasBld(player, BuildingType::Woodcutter)
           && playerHasBld(player, BuildingType::Forester))
            break;
    }
    BOOST_TEST(playerHasBld(player, BuildingType::Sawmill));
    BOOST_TEST(playerHasBld(player, BuildingType::Woodcutter));
    BOOST_TEST(playerHasBld(player, BuildingType::Forester));
}

// Armories are paused if tools are more important, but must continue afterwards
BOOST_FIXTURE_TEST_CASE(AdvancedAIReenablesArmory, BiggerWorldWithGCExecution)
{
    const MapPoint armoryPos = world.MakeMapPoint(hqPos + Position(4, 0));
    auto* armory = dynamic_cast<nobUsual*>(
      BuildingFactory::CreateBuilding(world, BuildingType::Armory, armoryPos, curPlayer, Nation::Romans));
    BOOST_TEST_REQUIRE(armory);
    this->SetProductionEnabled(armoryPos, false);
    BOOST_TEST_REQUIRE(armory->IsProductionDisabled());

    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 2000 && armory->IsProductionDisabled(); gf++)
    {
        em.ExecuteNextGF();
        ai.RunGF(em.GetCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.FetchGameCommands())
            gc->Execute(world, curPlayer);
        BOOST_TEST_REQUIRE(world.GetSpecObj<nobUsual>(armoryPos) == armory);
    }
    BOOST_TEST(!armory->IsProductionDisabled());
}

// Tools are ordered once and not again and again until the metalworks is busy for hours
namespace {
/// A manned hunter without any animal around
struct HunterFixture : LargeWorldWithGCExecution
{
    const MapPoint hunterPos;
    unsigned numFailedHunts = 0;

    HunterFixture() : hunterPos(world.MakeMapPoint(hqPos + Position(4, 0)))
    {
        auto* hunter = static_cast<nobUsual*>(
          BuildingFactory::CreateBuilding(world, BuildingType::Hunter, hunterPos, curPlayer, Nation::Romans));
        world.AddFigure(hunterPos, std::make_unique<nofHunter>(hunterPos, curPlayer, hunter)).WalkToGoal();
        world.GetPlayer(curPlayer).IncreaseInventoryJob(Job::Hunter, 1);
    }

    void plantTrees(unsigned char type)
    {
        for(int i = 0; i < 30; ++i)
        {
            const MapPoint pt = world.MakeMapPoint(hunterPos + Position(-7 + i % 10, 8 + i / 10));
            BOOST_TEST_REQUIRE(!world.GetNode(pt).obj);
            world.SetNO(pt, new noTree(pt, type, 3));
        }
        world.InitAfterLoad();
    }

    /// GF at which the AI gave up the hunter or 0 if it is still there
    unsigned runUntilGivenUp(unsigned maxGFs)
    {
        const auto sub = world.GetNotifications().subscribe<BuildingNote>([this](const BuildingNote& note) noexcept {
            if(note.type == BuildingNote::NoRessources && note.pos == hunterPos)
                ++numFailedHunts;
        });
        advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
        for(unsigned gf = 1; gf <= maxGFs; ++gf)
        {
            em.ExecuteNextGF();
            ai.RunGF(em.GetCurrentGF(), true);
            // Execute only the demolition of the hunter to keep its surroundings as they are
            for(gc::GameCommandPtr& gc : ai.FetchGameCommands())
            {
                if(dynamic_cast<gc::DestroyBuilding*>(gc.get()))
                    gc->Execute(world, curPlayer);
            }
            if(!world.GetSpecObj<nobUsual>(hunterPos))
                return gf;
        }
        return 0;
    }
};
} // namespace

// New animals appear in the forest again and again
BOOST_FIXTURE_TEST_CASE(AdvancedAIKeepsIdleHunterNearForest, HunterFixture)
{
    plantTrees(0);
    BOOST_TEST(runUntilGivenUp(30000) == 0u);
    BOOST_TEST(numFailedHunts > 10u);
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIGivesUpHunterWithoutForest, HunterFixture)
{
    plantTrees(3); // No animals live near palms
    const unsigned gf = runUntilGivenUp(30000);
    BOOST_TEST(gf > 12000u);
    BOOST_TEST(gf < 14000u);
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIDoesNotRepeatToolOrders, BiggerWorldWithGCExecution)
{
    ggs.setSelection(AddonId::TOOL_ORDERING, 1);
    const MapPoint metalworksPos = world.MakeMapPoint(hqPos + Position(4, 0));
    BOOST_TEST_REQUIRE(
      BuildingFactory::CreateBuilding(world, BuildingType::Metalworks, metalworksPos, curPlayer, Nation::Romans));

    const GamePlayer& player = world.GetPlayer(curPlayer);
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    unsigned maxOrders = 0;
    // Without iron no tool is produced, so all orders stay open
    for(unsigned gf = 0; gf < 6000; gf++)
    {
        em.ExecuteNextGF();
        ai.RunGF(em.GetCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.FetchGameCommands())
            gc->Execute(world, curPlayer);
        unsigned orders = 0;
        for(const Tool tool : helpers::enumRange<Tool>())
            orders += player.GetToolsOrdered(tool);
        maxOrders = std::max(maxOrders, orders);
    }
    BOOST_TEST(maxOrders > 0u);
    BOOST_TEST(maxOrders <= 6u);
}

// Hunters feed the miners without any other building, bread takes much longer
BOOST_FIXTURE_TEST_CASE(AdvancedAIOrdersBowsBeforeScythes, BiggerWorldWithGCExecution)
{
    ggs.setSelection(AddonId::TOOL_ORDERING, 1);
    GoodsAndPeopleCounts goods;
    for(const Tool tool :
        {Tool::Saw, Tool::Axe, Tool::PickAxe, Tool::Crucible, Tool::Tongs, Tool::Hammer, Tool::Shovel})
        goods.goods[TOOL_TO_GOOD[tool]] = 50;
    goods.people[Job::Helper] = 100;
    world.GetSpecObj<nobBaseWarehouse>(hqPos)->AddToInventory(goods, true);
    BOOST_TEST_REQUIRE(BuildingFactory::CreateBuilding(
      world, BuildingType::Metalworks, world.MakeMapPoint(hqPos + Position(4, 0)), curPlayer, Nation::Romans));
    // The baker needs a rolling pin
    BOOST_TEST_REQUIRE(BuildingFactory::CreateBuilding(
      world, BuildingType::Bakery, world.MakeMapPoint(hqPos + Position(-4, 0)), curPlayer, Nation::Romans));

    const GamePlayer& player = world.GetPlayer(curPlayer);
    const auto isOrdered = [&](Tool tool) { return player.GetToolsOrdered(tool) > 0; };
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 6000 && !isOrdered(Tool::Bow) && !isOrdered(Tool::Scythe); gf++)
    {
        em.ExecuteNextGF();
        ai.RunGF(em.GetCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.FetchGameCommands())
            gc->Execute(world, curPlayer);
    }
    BOOST_TEST(player.GetToolsOrdered(Tool::Bow) >= 1u);
}

// The iron is kept for weapons if no tool is missing
BOOST_FIXTURE_TEST_CASE(AdvancedAIStopsMetalworksWithoutToolDemand, BiggerWorldWithGCExecution)
{
    ggs.setSelection(AddonId::TOOL_ORDERING, 1);
    auto* hq = world.GetSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    const MapPoint metalworksPos = world.MakeMapPoint(hqPos + Position(4, 0));
    auto* metalworks = dynamic_cast<nobUsual*>(
      BuildingFactory::CreateBuilding(world, BuildingType::Metalworks, metalworksPos, curPlayer, Nation::Romans));
    BOOST_TEST_REQUIRE(metalworks);

    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto runUntilDisabledIs = [&](const bool disabled) {
        for(unsigned gf = 0; gf < 3000 && metalworks->IsProductionDisabled() != disabled; gf++)
        {
            em.ExecuteNextGF();
            ai.RunGF(em.GetCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.FetchGameCommands())
                gc->Execute(world, curPlayer);
        }
        return metalworks->IsProductionDisabled() == disabled;
    };

    // Tools are missing at the start
    this->SetProductionEnabled(metalworksPos, false);
    BOOST_TEST(runUntilDisabledIs(false));

    GoodsAndPeopleCounts goods;
    for(const Tool tool : helpers::enumRange<Tool>())
        goods.goods[TOOL_TO_GOOD[tool]] = 50;
    hq->AddToInventory(goods, true);
    BOOST_TEST(runUntilDisabledIs(true));
}

// Without miners there is neither iron nor gold, so the first iron is used for pickaxes
BOOST_FIXTURE_TEST_CASE(AdvancedAIPausesArmoryForFirstMiners, BiggerWorldWithGCExecution)
{
    ggs.startWares = StartWares::VLow; // Otherwise the armory also waits for other tools
    auto* hq = world.GetSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    const MapPoint armoryPos = world.MakeMapPoint(hqPos + Position(4, 0));
    const auto* armory = dynamic_cast<nobUsual*>(
      BuildingFactory::CreateBuilding(world, BuildingType::Armory, armoryPos, curPlayer, Nation::Romans));
    BOOST_TEST_REQUIRE(armory);
    const MapPoint metalworksPos = world.MakeMapPoint(hqPos - Position(4, 0));
    BOOST_TEST_REQUIRE(
      BuildingFactory::CreateBuilding(world, BuildingType::Metalworks, metalworksPos, curPlayer, Nation::Romans));
    // Only pickaxes are missing
    GoodsAndPeopleCounts goods;
    for(const Tool tool : helpers::enumRange<Tool>())
        goods.goods[TOOL_TO_GOOD[tool]] = tool == Tool::PickAxe ? 0 : 50;
    hq->AddToInventory(goods, true);

    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto runUntilDisabledIs = [&](const bool disabled) {
        for(unsigned gf = 0; gf < 3000 && armory->IsProductionDisabled() != disabled; gf++)
        {
            em.ExecuteNextGF();
            ai.RunGF(em.GetCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.FetchGameCommands())
                gc->Execute(world, curPlayer);
        }
        return armory->IsProductionDisabled() == disabled;
    };
    BOOST_TEST(runUntilDisabledIs(true));

    // When there is only little ore, all of it would be used for tools
    const MapPoint minePos = world.MakeMapPoint(hqPos + Position(0, 4));
    BOOST_TEST_REQUIRE(
      BuildingFactory::CreateBuilding(world, BuildingType::IronMine, minePos, curPlayer, Nation::Romans));
    world.GetNodeWriteable(minePos).resources = Resource(ResourceType::Iron, 5);
    BOOST_TEST(runUntilDisabledIs(false));
    for(const MapPoint pt : world.GetPointsInRadiusWithCenter(minePos, 3))
        world.GetNodeWriteable(pt).resources = Resource(ResourceType::Iron, 15);
    BOOST_TEST(runUntilDisabledIs(true));

    GoodsAndPeopleCounts miners;
    miners.people[Job::Miner] = 10;
    hq->AddToInventory(miners, true);
    BOOST_TEST(runUntilDisabledIs(false));
}

// More workplaces first yield more weapons later, unless soldiers are needed for the first land
BOOST_FIXTURE_TEST_CASE(AdvancedAIGrowsEconomyBeforeWeapons, BiggerWorldWithGCExecution)
{
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    for(const Tool tool : helpers::enumRange<Tool>())
        goods.goods[TOOL_TO_GOOD[tool]] = 20;
    goods.people[Job::Helper] = 100;
    world.GetSpecObj<nobBaseWarehouse>(hqPos)->AddToInventory(goods, true);
    BOOST_TEST_REQUIRE(BuildingFactory::CreateBuilding(
      world, BuildingType::Ironsmelter, world.MakeMapPoint(hqPos + Position(4, 0)), curPlayer, Nation::Romans));

    const BuildingRegister& blds = world.GetPlayer(curPlayer).GetBuildingRegister();
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto buildsArmory = [&]() {
        for(unsigned gf = 0; gf < 3000; gf++)
        {
            em.ExecuteNextGF();
            ai.RunGF(em.GetCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.FetchGameCommands())
                gc->Execute(world, curPlayer);
            if(containsBldType(blds.GetBuildingSites(), BuildingType::Armory))
                return true;
        }
        return false;
    };
    ggs.startWares = StartWares::Low;
    BOOST_TEST(!buildsArmory());
    BOOST_TEST(!blds.GetBuildingSites().empty());
    ggs.startWares = StartWares::VLow;
    BOOST_TEST(buildsArmory());
}

// Swords only become soldiers with beer
BOOST_FIXTURE_TEST_CASE(AdvancedAIPlansBreweriesForUnusedSwords, BiggerWorldWithGCExecution)
{
    ggs.startWares = StartWares::VLow; // Otherwise the economy goes first
    auto* hq = world.GetSpecObj<nobBaseWarehouse>(hqPos);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.goods[GoodType::Sword] = 30;
    for(const Tool tool : helpers::enumRange<Tool>())
        goods.goods[TOOL_TO_GOOD[tool]] = 20;
    goods.people[Job::Helper] = 100;
    hq->AddToInventory(goods, true);
    int x = -6;
    for(const BuildingType bt : {BuildingType::Armory, BuildingType::Farm, BuildingType::Well, BuildingType::Brewery,
                                 BuildingType::Ironsmelter})
    {
        x += 3;
        if(x == 0)
            x += 3;
        BOOST_TEST_REQUIRE(BuildingFactory::CreateBuilding(world, bt, world.MakeMapPoint(hqPos + Position(x, 4)),
                                                           curPlayer, Nation::Romans));
    }

    const BuildingRegister& blds = world.GetPlayer(curPlayer).GetBuildingRegister();
    const auto countWells = [&]() {
        return blds.GetBuildings(BuildingType::Well).size()
               + helpers::count_if(blds.GetBuildingSites(), [](const noBuildingSite* site) {
                     return site->GetBuildingType() == BuildingType::Well;
                 });
    };
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 6000 && countWells() < 4u; gf++)
    {
        em.ExecuteNextGF();
        ai.RunGF(em.GetCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.FetchGameCommands())
            gc->Execute(world, curPlayer);
    }
    // One brewery is enough for a single armory, the others need water too
    BOOST_TEST(countWells() >= 4u);
}

// Wares nobody needs only block the roads to the warehouse
BOOST_FIXTURE_TEST_CASE(AdvancedAIPausesProducersOfSurplus, BiggerWorldWithGCExecution)
{
    auto* hq = world.GetSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    const MapPoint millPos = world.MakeMapPoint(hqPos + Position(4, 0));
    const auto* mill = dynamic_cast<nobUsual*>(
      BuildingFactory::CreateBuilding(world, BuildingType::Mill, millPos, curPlayer, Nation::Romans));
    BOOST_TEST_REQUIRE(mill);

    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto runUntilDisabledIs = [&](const bool disabled) {
        for(unsigned gf = 0; gf < 3000 && mill->IsProductionDisabled() != disabled; gf++)
        {
            em.ExecuteNextGF();
            ai.RunGF(em.GetCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.FetchGameCommands())
                gc->Execute(world, curPlayer);
        }
        return mill->IsProductionDisabled() == disabled;
    };
    this->SetProductionEnabled(millPos, false);
    BOOST_TEST(runUntilDisabledIs(false));

    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Flour] = 300;
    hq->AddToInventory(goods, true);
    BOOST_TEST(runUntilDisabledIs(true));
    BOOST_TEST(world.GetSpecObj<nobUsual>(millPos) == mill);
}

// A second road pays off if the wares have to wait at the flags of the first one, although it is not shorter
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsRoadAroundTrafficJam, BiggerWorldWithGCExecution)
{
    auto* hq = world.GetSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    BOOST_TEST_REQUIRE(BuildingFactory::CreateBuilding(
      world, BuildingType::Mill, world.MakeMapPoint(hqPos + Position(6, 0)), curPlayer, Nation::Romans));
    const MapPoint hqFlagPos = world.GetNeighbour(hqPos, Direction::SouthEast);
    std::vector<MapPoint> flagPositions;
    MapPoint flagPos = hqFlagPos;
    for(unsigned i = 0; i < 3; i++)
    {
        this->BuildRoad(flagPos, false, std::vector<Direction>(2, Direction::East));
        flagPos = world.MakeMapPoint(flagPos + Position(2, 0));
        flagPositions.push_back(flagPos);
        BOOST_TEST_REQUIRE(world.GetSpecObj<noFlag>(flagPos));
    }
    const auto countRoads = [&]() {
        return helpers::count_if(world.GetSpecObj<noFlag>(hqFlagPos)->getRoutes(),
                                 [](const RoadSegment* road) { return road != nullptr; });
    };
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto runAI = [&](const bool isJammed) {
        for(unsigned gf = 0; gf < 1500; gf++)
        {
            for(const MapPoint pt : flagPositions)
            {
                auto* flag = world.GetSpecObj<noFlag>(pt);
                BOOST_TEST_REQUIRE(flag);
                while(isJammed && flag->HasSpaceForWare())
                {
                    auto ware = std::make_unique<Ware>(GoodType::Stones, hq, flag);
                    ware->WaitAtFlag(flag);
                    ware->RecalcRoute();
                    flag->AddWare(std::move(ware));
                    world.GetPlayer(curPlayer).IncreaseInventoryWare(GoodType::Stones, 1);
                }
            }
            em.ExecuteNextGF();
            ai.RunGF(em.GetCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.FetchGameCommands())
                gc->Execute(world, curPlayer);
        }
    };
    runAI(false);
    BOOST_TEST(countRoads() == 2u); // To the HQ and to the mill
    runAI(true);
    BOOST_TEST(countRoads() > 2u);
}

// Iron ore is useless without coal, so the food goes to the coal mines if ore is piling up
BOOST_FIXTURE_TEST_CASE(AdvancedAIFeedsCoalMinesIfOreIsLeft, BiggerWorldWithGCExecution)
{
    auto* hq = world.GetSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    const GamePlayer& player = world.GetPlayer(curPlayer);
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto getFoodShare = [&](const BuildingType mine) {
        for(unsigned gf = 0; gf < 2000; gf++)
        {
            em.ExecuteNextGF();
            ai.RunGF(em.GetCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.FetchGameCommands())
                gc->Execute(world, curPlayer);
        }
        VisualSettings settings;
        player.FillVisualSettings(settings);
        for(unsigned i = 0; i < distributionMap.size(); i++)
        {
            if(std::get<0>(distributionMap[i]) == GoodType::Fish && std::get<1>(distributionMap[i]) == mine)
                return static_cast<unsigned>(settings.distribution[i]);
        }
        return 0u;
    };
    BuildingFactory::CreateBuilding(world, BuildingType::CoalMine, world.MakeMapPoint(hqPos + Position(4, 0)),
                                    curPlayer, Nation::Romans);
    BuildingFactory::CreateBuilding(world, BuildingType::IronMine, world.MakeMapPoint(hqPos - Position(4, 0)),
                                    curPlayer, Nation::Romans);
    BOOST_TEST(getFoodShare(BuildingType::IronMine) == 10u);

    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::IronOre] = 20;
    hq->AddToInventory(goods, true);
    BOOST_TEST(getFoodShare(BuildingType::IronMine) == 1u);
    BOOST_TEST(getFoodShare(BuildingType::CoalMine) == 10u);
}

// Military buildings without soldiers don't gain any land
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsOnlyMilitaryItCanOccupy, LargeWorldWithGCExecution)
{
    constexpr unsigned numSoldiers = 3;
    GamePlayer& player = world.GetPlayer(curPlayer);
    auto* hq = world.GetSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.goods[GoodType::Hammer] = 10;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    goods.people[Job::Planer] = 10;
    goods.people[Job::Private] = numSoldiers;
    hq->AddToInventory(goods, true);

    const BuildingRegister& blds = player.GetBuildingRegister();
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    unsigned maxMilitary = 0;
    for(unsigned gf = 0; gf < 15000; gf++)
    {
        em.ExecuteNextGF();
        ai.RunGF(em.GetCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.FetchGameCommands())
            gc->Execute(world, curPlayer);
        const auto numSites = helpers::count_if(blds.GetBuildingSites(), [](const noBuildingSite* site) {
            return BuildingProperties::IsMilitary(site->GetBuildingType());
        });
        maxMilitary = std::max<unsigned>(maxMilitary, blds.GetMilitaryBuildings().size() + numSites);
    }
    BOOST_TEST(maxMilitary >= numSoldiers);
    BOOST_TEST(maxMilitary <= numSoldiers + 2u);
}

// Without ore there are no new soldiers, so the existing ones have to move on to claim more land
BOOST_FIXTURE_TEST_CASE(AdvancedAIMovesSoldiersToTheBorder, LargeWorldWithGCExecution)
{
    constexpr unsigned numSoldiers = 8;
    auto* hq = world.GetSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 400;
    goods.goods[GoodType::Stones] = 400;
    goods.goods[GoodType::Hammer] = 10;
    goods.people[Job::Helper] = 100;
    goods.people[Job::Builder] = 15;
    goods.people[Job::Planer] = 15;
    goods.people[Job::Private] = numSoldiers;
    hq->AddToInventory(goods, true);

    const BuildingRegister& blds = world.GetPlayer(curPlayer).GetBuildingRegister();
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    std::set<unsigned> occupied;
    for(unsigned gf = 0; gf < 40000; gf++)
    {
        em.ExecuteNextGF();
        ai.RunGF(em.GetCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.FetchGameCommands())
            gc->Execute(world, curPlayer);
        for(const nobMilitary* bld : blds.GetMilitaryBuildings())
        {
            if(!bld->IsNewBuilt())
                occupied.insert(world.GetIdx(bld->GetPos()));
        }
    }
    BOOST_TEST(occupied.size() > numSoldiers);
    // Every remaining building must still be connected to the HQ
    for(const BuildingType type : helpers::enumRange<BuildingType>())
    {
        if(BuildingProperties::IsMilitary(type) || BuildingProperties::IsWareHouse(type))
            continue;
        for(const nobUsual* bld : blds.GetBuildings(type))
            BOOST_TEST(world.GetPlayer(curPlayer).FindWarehouse(*bld, FW::NoCondition(), false, false) != nullptr);
    }
}

// A second warehouse is no replacement for the connection to the goods in the first one
BOOST_FIXTURE_TEST_CASE(AdvancedAIKeepsWarehousesConnected, LargeWorldWithGCExecution)
{
    const auto mountain = world.GetDescription().terrain.find(
      [](const TerrainDesc& desc) { return desc.kind == TerrainKind::Mountain && desc.Is(ETerrain::Mineable); });
    BOOST_TEST_REQUIRE(!!mountain);
    for(const MapPoint& pt : world.GetPointsInRadiusWithCenter(world.MakeMapPoint(hqPos + Position(17, 0)), 4))
    {
        world.GetNodeWriteable(pt).t1 = world.GetNodeWriteable(pt).t2 = mountain;
        world.SetResource(pt, Resource(ResourceType::Coal, 7));
    }
    world.InitAfterLoad();
    auto* hq = world.GetSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    GoodsAndPeopleCounts goods;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Private] = 1; // One is kept as reserve
    hq->AddToInventory(goods, true);

    const auto addBuilding = [&](BuildingType type, MapPoint pos) {
        BuildingFactory::CreateBuilding(world, type, pos, curPlayer, Nation::Romans);
    };
    const auto addMannedBarracks = [&](MapPoint pos) {
        addBuilding(BuildingType::Barracks, pos);
        auto* bld = world.GetSpecObj<nobMilitary>(pos);
        world.GetPlayer(curPlayer).IncreaseInventoryJob(Job::Private, 1);
        world.AddFigure(pos, std::make_unique<nofPassiveSoldier>(pos, curPlayer, bld, bld, 0)).WalkToGoal();
    };
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto isManned = [&](MapPoint pos) {
        const auto* bld = world.GetSpecObj<nobMilitary>(pos);
        return bld && !bld->IsNewBuilt();
    };
    const auto runUntilManned = [&](MapPoint pos, unsigned maxGFs) {
        for(unsigned gf = 0; gf < maxGFs && !isManned(pos); gf++)
        {
            em.ExecuteNextGF();
            ai.RunGF(em.GetCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.FetchGameCommands())
                gc->Execute(world, curPlayer);
        }
    };
    // Only the barracks in the middle holds the land between both warehouses
    const MapPoint middlePos = world.MakeMapPoint(hqPos - Position(8, 0));
    const MapPoint outerPos = world.MakeMapPoint(hqPos - Position(19, 0));
    const MapPoint storehousePos = world.MakeMapPoint(hqPos - Position(15, 0));
    addMannedBarracks(middlePos);
    this->BuildRoad(hq->GetFlagPos(), false, std::vector<Direction>(8, Direction::West));
    addBuilding(BuildingType::Storehouse, storehousePos);
    this->BuildRoad(world.GetNeighbour(middlePos, Direction::SouthEast), false,
                    std::vector<Direction>(7, Direction::West));
    addMannedBarracks(outerPos);

    const MapPoint orePos = world.MakeMapPoint(hqPos + Position(8, 0));
    addBuilding(BuildingType::Barracks, orePos);
    this->BuildRoad(hq->GetFlagPos(), false, std::vector<Direction>(8, Direction::East));
    runUntilManned(orePos, 10000);
    BOOST_TEST(isManned(middlePos));
    const auto* storehouse = world.GetSpecObj<nobBaseWarehouse>(storehousePos);
    BOOST_TEST_REQUIRE(storehouse);
    BOOST_TEST((world.FindHumanPathOnRoads(*storehouse, *hq) != RoadPathDirection::None));
}

// Capturing land can destroy the only road to a building site
BOOST_FIXTURE_TEST_CASE(AdvancedAIReconnectsBuildingSites, LargeWorldWithGCExecution)
{
    auto* hq = world.GetSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    GoodsAndPeopleCounts goods;
    goods.people[Job::Helper] = 50;
    hq->AddToInventory(goods, true);
    const MapPoint sitePos = world.MakeMapPoint(hqPos + Position(6, 0));
    this->SetBuildingSite(sitePos, BuildingType::Armory);
    const auto* site = world.GetSpecObj<noBuildingSite>(sitePos);
    BOOST_TEST_REQUIRE(site);
    BOOST_TEST_REQUIRE(!world.GetPlayer(curPlayer).FindWarehouse(*site, FW::NoCondition(), false, false));

    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 5000; gf++)
    {
        em.ExecuteNextGF();
        ai.RunGF(em.GetCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.FetchGameCommands())
            gc->Execute(world, curPlayer);
    }
    BOOST_TEST_REQUIRE(world.GetSpecObj<noBuildingSite>(sitePos));
    BOOST_TEST(world.GetPlayer(curPlayer).FindWarehouse(*world.GetSpecObj<noBuildingSite>(sitePos), FW::NoCondition(),
                                                        false, false)
               == hq);
}

// Losing a workplace is better than never getting any ore and hence no soldiers
BOOST_FIXTURE_TEST_CASE(AdvancedAIMovesLastSoldierTowardsOre, LargeWorldWithGCExecution)
{
    const auto mountain = world.GetDescription().terrain.find(
      [](const TerrainDesc& desc) { return desc.kind == TerrainKind::Mountain && desc.Is(ETerrain::Mineable); });
    BOOST_TEST_REQUIRE(!!mountain);
    for(const MapPoint& pt : world.GetPointsInRadiusWithCenter(world.MakeMapPoint(hqPos + Position(17, 0)), 4))
    {
        world.GetNodeWriteable(pt).t1 = world.GetNodeWriteable(pt).t2 = mountain;
        world.SetResource(pt, Resource(ResourceType::Coal, 7));
    }
    world.InitAfterLoad();
    auto* hq = world.GetSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    GoodsAndPeopleCounts goods;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Private] = 2; // One is kept as reserve
    hq->AddToInventory(goods, true);

    const auto addBuilding = [&](BuildingType type, MapPoint pos) {
        BuildingFactory::CreateBuilding(world, type, pos, curPlayer, Nation::Romans);
    };
    const MapPoint hqFlagPos = hq->GetFlagPos();
    const MapPoint inlandPos = world.MakeMapPoint(hqPos - Position(8, 0));
    const MapPoint orePos = world.MakeMapPoint(hqPos + Position(8, 0));
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto isManned = [&](MapPoint pos) {
        const auto* bld = world.GetSpecObj<nobMilitary>(pos);
        return bld && !bld->IsNewBuilt();
    };
    const auto runUntilManned = [&](MapPoint pos, unsigned maxGFs) {
        for(unsigned gf = 0; gf < maxGFs && !isManned(pos); gf++)
        {
            em.ExecuteNextGF();
            ai.RunGF(em.GetCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.FetchGameCommands())
                gc->Execute(world, curPlayer);
        }
    };
    addBuilding(BuildingType::Barracks, inlandPos);
    this->BuildRoad(hqFlagPos, false, std::vector<Direction>(8, Direction::West));
    runUntilManned(inlandPos, 3000);
    BOOST_TEST_REQUIRE(isManned(inlandPos));
    // This stands on land only the barracks holds
    addBuilding(BuildingType::Woodcutter, world.MakeMapPoint(hqPos - Position(13, 0)));

    addBuilding(BuildingType::Barracks, orePos);
    this->BuildRoad(hqFlagPos, false, std::vector<Direction>(8, Direction::East));
    runUntilManned(orePos, 10000);
    BOOST_TEST(isManned(orePos));
    BOOST_TEST(!world.GetSpecObj<nobMilitary>(inlandPos));
}

// Without spare miners unused coal is worthless if the iron ore is missing
BOOST_FIXTURE_TEST_CASE(AdvancedAIGivesUpCoalMineForIron, LargeWorldWithGCExecution)
{
    constexpr unsigned numCoalMines = 3;
    // Mountain with iron ore next to the HQ
    const auto mountain = world.GetDescription().terrain.find(
      [](const TerrainDesc& desc) { return desc.kind == TerrainKind::Mountain && desc.Is(ETerrain::Mineable); });
    BOOST_TEST_REQUIRE(!!mountain);
    for(const MapPoint& pt : world.GetPointsInRadiusWithCenter(world.MakeMapPoint(hqPos - Position(6, 0)), 3))
    {
        world.GetNodeWriteable(pt).t1 = world.GetNodeWriteable(pt).t2 = mountain;
        world.SetResource(pt, Resource(ResourceType::Iron, 7));
    }
    world.InitAfterLoad();
    for(unsigned i = 0; i < numCoalMines; i++)
    {
        const MapPoint pos = world.MakeMapPoint(hqPos + Position(4, -4 + 4 * static_cast<int>(i)));
        BuildingFactory::CreateBuilding(world, BuildingType::CoalMine, pos, curPlayer, Nation::Romans);
    }
    auto* hq = world.GetSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.goods[GoodType::Coal] = 10;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    goods.people[Job::Planer] = 10;
    goods.people[Job::Miner] = numCoalMines;
    hq->AddToInventory(goods, true);

    const BuildingRegister& blds = world.GetPlayer(curPlayer).GetBuildingRegister();
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto run = [&](unsigned numGFs) {
        for(unsigned gf = 0; gf < numGFs; gf++)
        {
            em.ExecuteNextGF();
            ai.RunGF(em.GetCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.FetchGameCommands())
                gc->Execute(world, curPlayer);
        }
    };
    run(2000);
    BOOST_TEST(blds.GetBuildings(BuildingType::CoalMine).size() == numCoalMines);

    // Coal stuck on the roads can't be used
    world.GetPlayer(curPlayer).IncreaseInventoryWare(GoodType::Coal, 50);
    run(1000);
    BOOST_TEST(blds.GetBuildings(BuildingType::CoalMine).size() == numCoalMines);

    GoodsAndPeopleCounts coal;
    coal.goods[GoodType::Coal] = 50;
    hq->AddToInventory(coal, true);
    run(1000);
    BOOST_TEST(blds.GetBuildings(BuildingType::CoalMine).size() == numCoalMines - 1u);
}

// Unused coal is worth less than the first coins: Without them soldiers never get promoted
BOOST_FIXTURE_TEST_CASE(AdvancedAIGivesUpCoalMineForGold, LargeWorldWithGCExecution)
{
    constexpr unsigned numCoalMines = 4;
    const auto mountain = world.GetDescription().terrain.find(
      [](const TerrainDesc& desc) { return desc.kind == TerrainKind::Mountain && desc.Is(ETerrain::Mineable); });
    BOOST_TEST_REQUIRE(!!mountain);
    for(const MapPoint& pt : world.GetPointsInRadiusWithCenter(world.MakeMapPoint(hqPos - Position(6, 0)), 3))
    {
        world.GetNodeWriteable(pt).t1 = world.GetNodeWriteable(pt).t2 = mountain;
        world.SetResource(pt, Resource(ResourceType::Gold, 7));
    }
    world.InitAfterLoad();
    const auto addMine = [&](BuildingType type, Position offset) {
        BuildingFactory::CreateBuilding(world, type, world.MakeMapPoint(hqPos + offset), curPlayer, Nation::Romans);
    };
    for(unsigned i = 0; i < numCoalMines; i++)
        addMine(BuildingType::CoalMine, Position(4, -6 + 4 * static_cast<int>(i)));
    addMine(BuildingType::IronMine, Position(0, 6));
    auto* hq = world.GetSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.goods[GoodType::Coal] = 60;
    goods.goods[GoodType::IronOre] = 20;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    goods.people[Job::Planer] = 10;
    goods.people[Job::Miner] = numCoalMines + 1;
    hq->AddToInventory(goods, true);

    const BuildingRegister& blds = world.GetPlayer(curPlayer).GetBuildingRegister();
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 15000 && blds.GetBuildings(BuildingType::GoldMine).empty(); gf++)
    {
        em.ExecuteNextGF();
        ai.RunGF(em.GetCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.FetchGameCommands())
            gc->Execute(world, curPlayer);
    }
    BOOST_TEST(blds.GetBuildings(BuildingType::GoldMine).size() == 1u);
    BOOST_TEST(blds.GetBuildings(BuildingType::CoalMine).size() == numCoalMines - 1u);
    BOOST_TEST(blds.GetBuildings(BuildingType::IronMine).size() == 1u);
}

// Without gold on the own land the closest gold is claimed first, even right next to another military building
BOOST_FIXTURE_TEST_CASE(AdvancedAIClaimsClosestGoldFirst, LargeWorldWithGCExecution)
{
    const auto mountain = world.GetDescription().terrain.find(
      [](const TerrainDesc& desc) { return desc.kind == TerrainKind::Mountain && desc.Is(ETerrain::Mineable); });
    BOOST_TEST_REQUIRE(!!mountain);
    const std::vector<MapPoint> goldFields =
      world.GetPointsInRadiusWithCenter(world.MakeMapPoint(hqPos - Position(18, 0)), 2);
    for(const MapPoint& pt : goldFields)
    {
        world.GetNodeWriteable(pt).t1 = world.GetNodeWriteable(pt).t2 = mountain;
        world.SetResource(pt, Resource(ResourceType::Gold, 7));
    }
    world.InitAfterLoad();
    auto* hq = world.GetSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    goods.people[Job::Planer] = 10;
    goods.people[Job::Private] = 30;
    hq->AddToInventory(goods, true);
    auto* barracks = static_cast<nobMilitary*>(BuildingFactory::CreateBuilding(
      world, BuildingType::Barracks, world.MakeMapPoint(hqPos - Position(7, 0)), curPlayer, Nation::Romans));
    world.GetPlayer(curPlayer).IncreaseInventoryJob(Job::Private, 1);
    auto& soldier = world.AddFigure(
      barracks->GetPos(), std::make_unique<nofPassiveSoldier>(barracks->GetPos(), curPlayer, barracks, barracks, 0));
    soldier.WalkToGoal();
    world.RecalcBQAroundPointBig(barracks->GetPos());

    // Coins are only useful once weapons can be made
    for(const auto& mine : {std::make_pair(BuildingType::CoalMine, -6), std::make_pair(BuildingType::IronMine, 6)})
        BuildingFactory::CreateBuilding(world, mine.first, world.MakeMapPoint(hqPos + Position(0, mine.second)),
                                        curPlayer, Nation::Romans);

    const auto ownsGold = [&] {
        return helpers::contains_if(goldFields,
                                    [&](const MapPoint& pt) { return world.GetNode(pt).owner == curPlayer + 1; });
    };
    BOOST_TEST_REQUIRE(!ownsGold());
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 5500 && !ownsGold(); gf++)
    {
        em.ExecuteNextGF();
        ai.RunGF(em.GetCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.FetchGameCommands())
            gc->Execute(world, curPlayer);
    }
    BOOST_TEST(ownsGold());
}

// With only two miners a granite mine must not take the one needed for the first weapons
BOOST_FIXTURE_TEST_CASE(AdvancedAIGivesUpGraniteMineForIron, LargeWorldWithGCExecution)
{
    const auto mountain = world.GetDescription().terrain.find(
      [](const TerrainDesc& desc) { return desc.kind == TerrainKind::Mountain && desc.Is(ETerrain::Mineable); });
    BOOST_TEST_REQUIRE(!!mountain);
    for(const MapPoint& pt : world.GetPointsInRadiusWithCenter(world.MakeMapPoint(hqPos - Position(6, 0)), 3))
    {
        world.GetNodeWriteable(pt).t1 = world.GetNodeWriteable(pt).t2 = mountain;
        world.SetResource(pt, Resource(ResourceType::Iron, 7));
    }
    world.InitAfterLoad();
    BuildingFactory::CreateBuilding(world, BuildingType::CoalMine, world.MakeMapPoint(hqPos + Position(4, -4)),
                                    curPlayer, Nation::Romans);
    BuildingFactory::CreateBuilding(world, BuildingType::GraniteMine, world.MakeMapPoint(hqPos + Position(4, 4)),
                                    curPlayer, Nation::Romans);
    auto* hq = world.GetSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    goods.people[Job::Planer] = 10;
    goods.people[Job::Miner] = 2;
    hq->AddToInventory(goods, true);

    const BuildingRegister& blds = world.GetPlayer(curPlayer).GetBuildingRegister();
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 15000 && blds.GetBuildings(BuildingType::IronMine).empty(); gf++)
    {
        em.ExecuteNextGF();
        ai.RunGF(em.GetCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.FetchGameCommands())
            gc->Execute(world, curPlayer);
    }
    BOOST_TEST(blds.GetBuildings(BuildingType::IronMine).size() == 1u);
    BOOST_TEST(blds.GetBuildings(BuildingType::CoalMine).size() == 1u);
    BOOST_TEST(blds.GetBuildings(BuildingType::GraniteMine).empty());
}

// Military buildings nobody can occupy must not keep the AI from building one next to the ore it needs for weapons
BOOST_FIXTURE_TEST_CASE(AdvancedAIReplacesUnmannedMilitaryBuildings, LargeWorldWithGCExecution)
{
    const MapPoint orePos = world.MakeMapPoint(hqPos + Position(13, 0));
    for(const MapPoint& pt : world.GetPointsInRadiusWithCenter(orePos, 3))
        world.SetResource(pt, Resource(ResourceType::Iron, 7));
    std::vector<MapPoint> unmanned;
    for(const Position offset : {Position(-6, -3), Position(-6, 3)})
    {
        unmanned.push_back(world.MakeMapPoint(hqPos + offset));
        BuildingFactory::CreateBuilding(world, BuildingType::Barracks, unmanned.back(), curPlayer, Nation::Romans);
    }
    auto* hq = world.GetSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    hq->AddToInventory(goods, true);

    const BuildingRegister& blds = world.GetPlayer(curPlayer).GetBuildingRegister();
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto isOreInReach = [&]() {
        const auto& militaryBlds = blds.GetMilitaryBuildings();
        return std::any_of(militaryBlds.begin(), militaryBlds.end(), [&](const nobMilitary* bld) {
            return world.CalcDistance(bld->GetPos(), orePos) <= bld->GetMilitaryRadius();
        });
    };
    for(unsigned gf = 0; gf < 15000 && !isOreInReach(); gf++)
    {
        em.ExecuteNextGF();
        ai.RunGF(em.GetCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.FetchGameCommands())
            gc->Execute(world, curPlayer);
    }
    BOOST_TEST(isOreInReach());
    BOOST_TEST(blds.GetMilitaryBuildings().size() == unmanned.size());
}

// With very few boards the AI must finish its first sawmill instead of spreading the boards over many sites
BOOST_FIXTURE_TEST_CASE(AdvancedAIPromotesSoldiersInOneBuilding, LargeWorldWithGCExecution)
{
    GamePlayer& player = world.GetPlayer(curPlayer);
    const MapPoint hqPos = player.GetHQPos();
    const MapPoint hqFlagPos = world.GetNeighbour(hqPos, Direction::SouthEast);
    auto* hq = world.GetSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Coins] = 12;
    goods.people[Job::Helper] = 40;
    goods.people[Job::Private] = 40;
    hq->AddToInventory(goods, true);

    std::vector<nobMilitary*> towers;
    for(const auto& [offset, dir] : {std::make_pair(-6, Direction::West), std::make_pair(6, Direction::East)})
    {
        const MapPoint pos = world.MakeMapPoint(hqPos + Position(offset, 0));
        towers.push_back(static_cast<nobMilitary*>(
          BuildingFactory::CreateBuilding(world, BuildingType::Watchtower, pos, curPlayer, Nation::Romans)));
        BOOST_TEST_REQUIRE(towers.back());
        this->BuildRoad(hqFlagPos, false, std::vector<Direction>(6, dir));
    }

    auto ai = AIFactory::Create(AI::Info(AI::Type::Advanced, AI::Level::Hard), curPlayer, world);
    const auto runUntil = [&](unsigned maxGF, auto&& condition) {
        for(unsigned i = 0; i < maxGF && !condition(); ++i)
        {
            em.ExecuteNextGF();
            ai->RunGF(em.GetCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai->FetchGameCommands())
                gc->Execute(world, curPlayer);
        }
        return condition();
    };
    const auto isHub = [](const nobMilitary& bld) {
        return !bld.IsGoldDisabled() && bld.GetTroopLimit(0) == bld.GetMaxTroopsCt() && bld.GetTroopLimit(1) == 1u
               && bld.GetTroopLimit(MAX_MILITARY_RANK) == 0u;
    };
    // One building gets all coins and passes on its generals, the other one only keeps a single soldier
    const auto hasOneHub = [&]() {
        const nobMilitary& hub = isHub(*towers[0]) ? *towers[0] : *towers[1];
        const nobMilitary& other = isHub(*towers[0]) ? *towers[1] : *towers[0];
        return isHub(hub) && hub.GetNumTroops() > 1u && other.IsGoldDisabled() && other.GetNumTroops() == 1u;
    };
    BOOST_TEST_REQUIRE(runUntil(20000, hasOneHub));
    // Each coin promotes up to 4 soldiers: The first general needs 4 coins, afterwards each coin yields another one
    BOOST_TEST_REQUIRE(runUntil(15000, [&]() { return player.GetInventory()[Job::General] >= 5u; }));

    // Without privates to promote all restrictions are lifted
    player.DecreaseInventoryJob(Job::Private, player.GetInventory()[Job::Private]);
    BOOST_TEST_REQUIRE(runUntil(1000, [&]() {
        return !helpers::contains_if(towers, [](const nobMilitary* bld) {
            return bld->IsGoldDisabled() || bld->GetTroopLimit(MAX_MILITARY_RANK) != bld->GetMaxTroopsCt();
        });
    }));
}

// 24 military buildings waiting for soldiers which are far away from any enemy
struct ManyMilitaryBuildingsFixture : LargeWorldWithGCExecution
{
    static constexpr unsigned numBuildings = 24;
    std::unique_ptr<AIPlayer> ai;

    ManyMilitaryBuildingsFixture()
    {
        GoodsAndPeopleCounts goods;
        goods.goods[GoodType::Boards] = 200;
        goods.goods[GoodType::Stones] = 200;
        goods.people[Job::Helper] = 50;
        world.GetSpecObj<nobBaseWarehouse>(hqPos)->AddToInventory(goods, true);
        for(unsigned i = 0; i < numBuildings; i++)
        {
            const MapPoint pos = world.MakeMapPoint(hqPos + Position(24 + (i % 4) * 4, (i / 4) * 4 - 10));
            BOOST_TEST_REQUIRE(
              BuildingFactory::CreateBuilding(world, BuildingType::Barracks, pos, curPlayer, Nation::Romans));
        }
        ai = AIFactory::Create(AI::Info(AI::Type::Advanced, AI::Level::Hard), curPlayer, world);
    }
    void addSoldiers(Job job, unsigned count)
    {
        GoodsAndPeopleCounts soldiers;
        soldiers.people[job] = count;
        world.GetSpecObj<nobBaseWarehouse>(hqPos)->AddToInventory(soldiers, true);
    }
    bool addsMilitary(unsigned numGFs)
    {
        const BuildingRegister& blds = world.GetPlayer(curPlayer).GetBuildingRegister();
        for(unsigned gf = 0; gf < numGFs; ++gf)
        {
            em.ExecuteNextGF();
            ai->RunGF(em.GetCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai->FetchGameCommands())
                gc->Execute(world, curPlayer);
            if(helpers::contains_if(blds.GetBuildingSites(), [](const noBuildingSite* site) {
                   return BuildingProperties::IsMilitary(site->GetBuildingType());
               }))
                return true;
        }
        return false;
    }
};

// Many buildings with a single soldier each leave nobody who could be promoted or defend them
BOOST_FIXTURE_TEST_CASE(AdvancedAIStopsSpreadingItsSoldiers, ManyMilitaryBuildingsFixture)
{
    // There would be a soldier for each new building but no second one for any of them
    addSoldiers(Job::Private, numBuildings + 4);
    BOOST_TEST(!addsMilitary(8000));
    addSoldiers(Job::Private, 20);
    BOOST_TEST(addsMilitary(3000));
}

// If no enemy is in range even the strongest army needs new buildings first
BOOST_FIXTURE_TEST_CASE(AdvancedAIAdvancesWithIdleArmy, ManyMilitaryBuildingsFixture)
{
    addSoldiers(Job::Private, 2);
    addSoldiers(Job::General, numBuildings);
    BOOST_TEST(!addsMilitary(5000));
    BOOST_TEST(addsMilitary(3000));
}

// New soldiers always go to the front first, so nobody would be left to be promoted
BOOST_FIXTURE_TEST_CASE(AdvancedAISendsPrivatesFromTheFrontToPromotion, LargeWorldWithGCExecution2P)
{
    GamePlayer& player = world.GetPlayer(curPlayer);
    const MapPoint hqPos = player.GetHQPos();
    const MapPoint hqFlagPos = world.GetNeighbour(hqPos, Direction::SouthEast);
    auto* hq = world.GetSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Coins] = 9; // Too few to give any to the front
    goods.people[Job::Helper] = 40;
    hq->AddToInventory(goods, true);

    player.ChangeMilitarySettings(MILITARY_SETTINGS_SCALE); // Occupy all buildings fully
    const auto addMilitary = [&](BuildingType type, int offset, Direction dir) {
        const MapPoint pos = world.MakeMapPoint(hqPos + Position(offset, 0));
        auto* bld =
          static_cast<nobMilitary*>(BuildingFactory::CreateBuilding(world, type, pos, curPlayer, Nation::Romans));
        BOOST_TEST_REQUIRE(bld);
        for(unsigned i = 0; i < bld->GetMaxTroopsCt(); i++)
        {
            auto& soldier = world.AddFigure(pos, std::make_unique<nofPassiveSoldier>(pos, curPlayer, bld, bld, 0));
            player.IncreaseInventoryJob(Job::Private, 1);
            soldier.WalkToGoal();
        }
        // The road needs the land gained by the soldiers
        this->BuildRoad(hqFlagPos, false, std::vector<Direction>(std::abs(offset), dir));
        BOOST_TEST_REQUIRE(bld->GetFlag()->GetRoute(dir == Direction::West ? Direction::East : Direction::West));
        return bld;
    };
    nobMilitary* inland = addMilitary(BuildingType::Watchtower, -14, Direction::West);
    nobMilitary* front = addMilitary(BuildingType::Fortress, 6, Direction::East);
    // A nearby enemy makes one of them the front
    const MapPoint enemyPos = world.MakeMapPoint(front->GetPos() + Position(14, 0));
    auto* enemy = static_cast<nobMilitary*>(
      BuildingFactory::CreateBuilding(world, BuildingType::Barracks, enemyPos, curPlayer + 1, Nation::Romans));
    BOOST_TEST_REQUIRE(enemy);
    world.AddFigure(enemyPos, std::make_unique<nofPassiveSoldier>(enemyPos, curPlayer + 1, enemy, enemy, 0))
      .WalkToGoal();
    front->LookForEnemyBuildings();
    BOOST_TEST_REQUIRE((front->GetFrontierDistance() != FrontierDistance::Far));
    BOOST_TEST_REQUIRE((inland->GetFrontierDistance() == FrontierDistance::Far));

    auto ai = AIFactory::Create(AI::Info(AI::Type::Advanced, AI::Level::Hard), curPlayer, world);
    bool sendsPrivates = false;
    for(unsigned gf = 0; gf < 20000 && !sendsPrivates; ++gf)
    {
        em.ExecuteNextGF();
        ai->RunGF(em.GetCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai->FetchGameCommands())
            gc->Execute(world, curPlayer);
        sendsPrivates = front->GetTroopLimit(0) < front->GetMaxTroopsCt();
    }
    BOOST_TEST(sendsPrivates);
    // Soldiers of higher ranks are still welcome
    BOOST_TEST(front->GetTroopLimit(MAX_MILITARY_RANK) == front->GetMaxTroopsCt());
    // Only privates are missing in the other building
    BOOST_TEST(inland->GetTotalSoldiersByRank()[0] < 3u);
    BOOST_TEST(inland->GetNumCoins() + player.GetInventory()[GoodType::Coins] > 0u);
}

// Generals waiting in the HQ win nothing: They have to get to buildings from which they can attack, even if those were
// conquered and hence aren't connected to any road
BOOST_FIXTURE_TEST_CASE(AdvancedAISendsIdleArmyToTheFront, LargeWorldWithGCExecution2P)
{
    GamePlayer& player = world.GetPlayer(curPlayer);
    const MapPoint hqPos = player.GetHQPos();
    auto* hq = world.GetSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.people[Job::Helper] = 50;
    goods.people[Job::General] = 40;
    hq->AddToInventory(goods, true);

    const auto addMilitary = [&](BuildingType type, MapPoint pos, unsigned owner) {
        auto* bld = static_cast<nobMilitary*>(BuildingFactory::CreateBuilding(world, type, pos, owner, Nation::Romans));
        BOOST_TEST_REQUIRE(bld);
        world.AddFigure(pos, std::make_unique<nofPassiveSoldier>(pos, owner, bld, bld, 0)).WalkToGoal();
        world.GetPlayer(owner).IncreaseInventoryJob(Job::Private, 1);
        return bld;
    };
    const MapPoint frontPos = world.MakeMapPoint(hqPos + Position(12, 0));
    nobMilitary* front = addMilitary(BuildingType::Fortress, frontPos, curPlayer);
    // In attack range but not at the border
    const MapPoint enemyPos = world.MakeMapPoint(frontPos + Position(23, 0));
    addMilitary(BuildingType::Barracks, enemyPos, curPlayer + 1);
    front->LookForEnemyBuildings();
    BOOST_TEST_REQUIRE((front->GetFrontierDistance() == FrontierDistance::Mid));
    BOOST_TEST_REQUIRE(front->GetNumTroops() == 1u);

    auto ai = AIFactory::Create(AI::Info(AI::Type::Advanced, AI::Level::Hard), curPlayer, world);
    const unsigned maxTroops = front->GetMaxTroopsCt();
    for(unsigned gf = 0; gf < 20000 && front->GetNumTroops() < maxTroops; ++gf)
    {
        em.ExecuteNextGF();
        if(gf % 750 == 0)
        {
            for(unsigned i = 0; i < world.GetNumPlayers(); i++)
                world.GetPlayer(i).StatisticStep();
        }
        ai->RunGF(em.GetCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai->FetchGameCommands())
            gc->Execute(world, curPlayer);
        BOOST_TEST_REQUIRE(world.GetSpecObj<nobMilitary>(frontPos) == front);
    }
    BOOST_TEST(front->GetNumTroops() == maxTroops);
}

namespace {
struct FrontFixture : LargeWorldWithGCExecution2P
{
    const MapPoint hqPos;
    std::unique_ptr<AIPlayer> ai;

    FrontFixture() : hqPos(world.GetPlayer(curPlayer).GetHQPos())
    {
        GoodsAndPeopleCounts goods;
        goods.goods[GoodType::Boards] = 200;
        goods.goods[GoodType::Stones] = 200;
        goods.people[Job::Helper] = 50;
        goods.people[Job::Builder] = 10;
        // Stays there as the reserve
        goods.people[Job::Private] = 1;
        world.GetSpecObj<nobBaseWarehouse>(hqPos)->AddToInventory(goods, true);
        ai = AIFactory::Create(AI::Info(AI::Type::Advanced, AI::Level::Hard), curPlayer, world);
    }
    MapPoint addMilitary(BuildingType type, MapPoint pos, unsigned owner, unsigned numSoldiers, unsigned rank)
    {
        auto* bld = static_cast<nobMilitary*>(BuildingFactory::CreateBuilding(world, type, pos, owner, Nation::Romans));
        BOOST_TEST_REQUIRE(bld);
        for(unsigned i = 0; i < numSoldiers; i++)
        {
            world.AddFigure(pos, std::make_unique<nofPassiveSoldier>(pos, owner, bld, bld, rank)).WalkToGoal();
            world.GetPlayer(owner).IncreaseInventoryJob(SOLDIER_JOBS[rank], 1);
        }
        bld->LookForEnemyBuildings();
        // The AI must not build on top of it
        world.RecalcBQAroundPointBig(pos);
        return pos;
    }
    void connectEastwards(MapPoint pos, unsigned length)
    {
        world.BuildRoad(curPlayer, false, world.GetNeighbour(pos, Direction::SouthEast),
                        std::vector<Direction>(length, Direction::East));
    }
    template<class T_Condition>
    bool runUntil(unsigned maxGFs, T_Condition&& condition)
    {
        for(unsigned gf = 0; gf < maxGFs; ++gf)
        {
            em.ExecuteNextGF();
            if(gf % 750 == 0)
            {
                for(unsigned i = 0; i < world.GetNumPlayers(); i++)
                    world.GetPlayer(i).StatisticStep();
            }
            ai->RunGF(em.GetCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai->FetchGameCommands())
                gc->Execute(world, curPlayer);
            if(condition())
                return true;
        }
        return false;
    }
};
} // namespace

// Attacks need a visible target. If all of them are hidden, a lookout tower helps even if only one soldier can attack
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsLookoutTowerForHiddenTarget, FrontFixture)
{
    const MapPoint frontPos = world.MakeMapPoint(hqPos + Position(12, 0));
    const MapPoint enemyPos = world.MakeMapPoint(frontPos + Position(14, 0));
    addMilitary(BuildingType::Barracks, enemyPos, curPlayer + 1, 1, 0);
    addMilitary(BuildingType::Barracks, frontPos, curPlayer, 2, 4);
    BOOST_TEST_REQUIRE(world.CalcVisiblityWithAllies(enemyPos, curPlayer) != Visibility::Visible);
    const BuildingRegister& blds = world.GetPlayer(curPlayer).GetBuildingRegister();
    MapPoint towerPos = MapPoint::Invalid();
    BOOST_TEST_REQUIRE(runUntil(30000, [&] {
        for(const noBuildingSite* site : blds.GetBuildingSites())
            if(site->GetBuildingType() == BuildingType::LookoutTower)
                towerPos = site->GetPos();
        return towerPos.isValid();
    }));
    BOOST_TEST(world.CalcDistance(towerPos, enemyPos) < VISUALRANGE_LOOKOUTTOWER);
}

// On crowded roads tools must not wait behind bulk goods
BOOST_FIXTURE_TEST_CASE(AdvancedAICarriesToolsFirst, FrontFixture)
{
    BOOST_TEST_REQUIRE(runUntil(3000, [&] {
        const GamePlayer& player = world.GetPlayer(curPlayer);
        return player.GetTransportPriority(GoodType::PickAxe) < player.GetTransportPriority(GoodType::Boards);
    }));
    const GamePlayer& player = world.GetPlayer(curPlayer);
    BOOST_TEST(player.GetTransportPriority(GoodType::Coins) < player.GetTransportPriority(GoodType::PickAxe));
    BOOST_TEST(player.GetTransportPriority(GoodType::Sword) < player.GetTransportPriority(GoodType::PickAxe));
}

// Without new land there is no ore either, even when all free spots are far from the existing roads
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsLongRoadsForNewLand, FrontFixture)
{
    GoodsAndPeopleCounts goods;
    goods.people[Job::Private] = 5;
    world.GetSpecObj<nobBaseWarehouse>(hqPos)->AddToInventory(goods, true);
    // Too strong to advance towards
    goods.people[Job::General] = 30;
    const unsigned enemy = curPlayer + 1;
    world.GetSpecObj<nobBaseWarehouse>(world.GetPlayer(enemy).GetHQPos())->AddToInventory(goods, true);
    addMilitary(BuildingType::Fortress, world.MakeMapPoint(hqPos + Position(14, -4)), curPlayer, 1, 0);
    // Only a narrow lane leads through the forest to the open land in the east
    const int laneY = world.GetNeighbour(hqPos, Direction::SouthEast).y - hqPos.y;
    for(int y = -20; y <= 20; ++y)
    {
        for(int x = -20; x <= 30; ++x)
        {
            const MapPoint pt = world.MakeMapPoint(hqPos + Position(x, y));
            const bool isOpen = x >= 19 || (y == laneY && x >= 0);
            if(!isOpen && !world.GetNode(pt).obj)
                world.SetNO(pt, new noTree(pt, 0, 3));
        }
    }
    world.InitAfterLoad();
    const AIInterface& aii = ai->getAIInterface();
    BOOST_TEST(runUntil(20000, [&]() {
        return helpers::contains_if(aii.GetBuildingSites(), [](const noBuildingSite* site) {
            return BuildingProperties::IsMilitary(site->GetBuildingType());
        });
    }));
}

// The last soldier of a building never attacks: Buildings whose land is also held by others only tie down soldiers
BOOST_FIXTURE_TEST_CASE(AdvancedAIGivesUpNeedlessBuildingsInTheHinterland, FrontFixture)
{
    const MapPoint frontPos = world.MakeMapPoint(hqPos + Position(12, 0));
    addMilitary(BuildingType::Barracks, world.MakeMapPoint(frontPos + Position(16, 0)), curPlayer + 1, 1, 0);
    addMilitary(BuildingType::Fortress, frontPos, curPlayer, 1, 4);
    const MapPoint rearPos = world.MakeMapPoint(hqPos - Position(7, 0));
    addMilitary(BuildingType::Guardhouse, rearPos, curPlayer, 1, 4);
    const MapPoint needlessPos = world.MakeMapPoint(hqPos - Position(3, 0));
    addMilitary(BuildingType::Barracks, needlessPos, curPlayer, 1, 4);
    connectEastwards(rearPos, 4);
    // Weapons can be made, so no soldier is moved to claim more land
    for(const auto& mine : {std::make_pair(BuildingType::CoalMine, -6), std::make_pair(BuildingType::IronMine, 6)})
        BuildingFactory::CreateBuilding(world, mine.first, world.MakeMapPoint(hqPos + Position(0, mine.second)),
                                        curPlayer, Nation::Romans);
    connectEastwards(needlessPos, 3);
    BOOST_TEST(runUntil(30000, [&] { return world.GetSpecObj<nobMilitary>(needlessPos) == nullptr; }));
}

namespace {
/// The enemy has a warehouse behind a weakly manned building
struct EconomyModeFrontFixture : FrontFixture
{
    MapPoint enemyPos;

    void startGame(unsigned numMinutes, unsigned numCounterAttackers)
    {
        ggs.objective = GameObjective::EconomyMode;
        world.setEconHandler(std::make_unique<EconomyModeHandler>(em.GetCurrentGF() + numMinutes * 1200));
        const MapPoint frontPos = world.MakeMapPoint(hqPos + Position(12, 0));
        enemyPos = world.MakeMapPoint(frontPos + Position(16, 0));
        addMilitary(BuildingType::Barracks, enemyPos, curPlayer + 1, 1, 0);
        BuildingFactory::CreateBuilding(world, BuildingType::Storehouse, world.MakeMapPoint(enemyPos + Position(4, 0)),
                                        curPlayer + 1, Nation::Romans);
        if(numCounterAttackers > 0)
            addMilitary(BuildingType::Fortress, world.MakeMapPoint(enemyPos + Position(0, 8)), curPlayer + 1,
                        numCounterAttackers, 4);
        addMilitary(BuildingType::Fortress, frontPos, curPlayer, 8, 4);
        // The border is close enough to see the target
        world.MakeVisibleAroundPoint(enemyPos, 10, curPlayer);
        for(const MapPoint pt : world.GetPointsInRadius(enemyPos, 10))
            world.GetNodeWriteable(pt).fow[curPlayer].visibility = Visibility::Visible;
    }
    bool isAttacked()
    {
        const auto* target = world.GetSpecObj<nobMilitary>(enemyPos);
        return !target || target->GetPlayer() == curPlayer || target->IsUnderAttack();
    }
};
} // namespace

BOOST_FIXTURE_TEST_CASE(AdvancedAIAttacksWarehouseInEconomyMode, EconomyModeFrontFixture)
{
    startGame(60, 0);
    BOOST_TEST(runUntil(3000, [&] { return isAttacked(); }));
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIDoesNotAttackShortlyBeforeTheEndOfEconomyMode, EconomyModeFrontFixture)
{
    startGame(2, 0);
    BOOST_TEST(!runUntil(3000, [&] { return isAttacked(); }));
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIAvoidsCounterAttackInEconomyMode, EconomyModeFrontFixture)
{
    startGame(60, 9);
    BOOST_TEST(!runUntil(3000, [&] { return isAttacked(); }));
}

// At the end only the goods to collect count, so they are not used up for anything else
BOOST_FIXTURE_TEST_CASE(AdvancedAIStopsUsingCollectedGoodsAtTheEnd, BiggerWorldWithGCExecution)
{
    constexpr unsigned numMinutes = 10;
    ggs.objective = GameObjective::EconomyMode;
    world.setEconHandler(std::make_unique<EconomyModeHandler>(em.GetCurrentGF() + numMinutes * 1200));
    const auto goals = advai::planEconomyGoals(world.getEconHandler()->GetGoodTypesToCollect(), 3u, 7u, 0u);
    // The goods are chosen randomly, use any workplace that wastes them
    boost::optional<BuildingType> type;
    for(const BuildingType bt : {BuildingType::Sawmill, BuildingType::Mill, BuildingType::Bakery, BuildingType::Mint,
                                 BuildingType::Brewery, BuildingType::Ironsmelter})
    {
        if(goals.paused[bt])
            type = bt;
    }
    BOOST_TEST_REQUIRE(type.has_value());
    const MapPoint pos = world.MakeMapPoint(hqPos + Position(4, 0));
    const auto* workplace =
      dynamic_cast<nobUsual*>(BuildingFactory::CreateBuilding(world, *type, pos, curPlayer, Nation::Romans));
    BOOST_TEST_REQUIRE(workplace);

    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto runMinutes = [&](unsigned minutes) {
        for(unsigned gf = 0; gf < minutes * 1200; gf++)
        {
            em.ExecuteNextGF();
            ai.RunGF(em.GetCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.FetchGameCommands())
                gc->Execute(world, curPlayer);
        }
    };
    runMinutes(2);
    BOOST_TEST(!workplace->IsProductionDisabled());
    runMinutes(5);
    BOOST_TEST(workplace->IsProductionDisabled());
    // The game may go on afterwards
    runMinutes(5);
    BOOST_TEST(!workplace->IsProductionDisabled());
}

namespace {
/// Land where military buildings fit only at a single spot close to the border in the east
struct SingleMilitarySiteFixture : FrontFixture
{
    const MapPoint sitePos;

    explicit SingleMilitarySiteFixture(int distance = 7, unsigned siteRadius = 2)
        : sitePos(world.MakeMapPoint(hqPos + Position(distance, 0)))
    {
        GoodsAndPeopleCounts goods;
        goods.goods[GoodType::Axe] = 10;
        goods.goods[GoodType::PickAxe] = 10;
        goods.people[Job::Private] = 20;
        world.GetSpecObj<nobBaseWarehouse>(hqPos)->AddToInventory(goods, true);
        // Too strong to advance towards
        goods.people[Job::General] = 30;
        world.GetSpecObj<nobBaseWarehouse>(world.GetPlayer(curPlayer + 1).GetHQPos())->AddToInventory(goods, true);
        const auto mountain =
          world.GetDescription().terrain.find([](const TerrainDesc& t) { return t.Is(ETerrain::Mineable); });
        // The other buildings fit around the HQ and west of the spot
        RTTR_FOREACH_PT(MapPoint, world.GetSize())
        {
            if(world.CalcDistance(pt, hqPos) < 5 || world.CalcDistance(pt, hqPos) > static_cast<unsigned>(distance) + 5
               || world.CalcDistance(pt, sitePos) <= siteRadius
               || world.CalcDistance(pt, world.MakeMapPoint(sitePos - Position(6, 0))) <= 3)
                continue;
            MapNode& node = world.GetNodeWriteable(pt);
            node.t1 = node.t2 = mountain;
        }
        world.InitAfterLoad();
    }
    bool runUntilExpanded(unsigned maxGFs)
    {
        const BuildingRegister& blds = world.GetPlayer(curPlayer).GetBuildingRegister();
        const std::size_t numBuildings = blds.GetMilitaryBuildings().size();
        return runUntil(maxGFs, [&] { return blds.GetMilitaryBuildings().size() > numBuildings; });
    }
};
/// The same far away from the HQ
struct DistantMilitarySiteFixture : SingleMilitarySiteFixture
{
    DistantMilitarySiteFixture() : SingleMilitarySiteFixture(22, 3)
    {
        const MapPoint fortressPos = world.MakeMapPoint(hqPos + Position(16, 0));
        addMilitary(BuildingType::Fortress, fortressPos, curPlayer, 1, 0);
        connectEastwards(hqPos, 16);
    }
};
} // namespace

BOOST_FIXTURE_TEST_CASE(AdvancedAIGivesUpBuildingForMilitary, SingleMilitarySiteFixture)
{
    // The only spot is taken, but there is another sawmill
    for(const MapPoint pt : {sitePos, world.MakeMapPoint(hqPos - Position(4, 0))})
        BOOST_TEST_REQUIRE(
          BuildingFactory::CreateBuilding(world, BuildingType::Sawmill, pt, curPlayer, Nation::Romans));
    world.BuildRoad(curPlayer, false, world.GetNeighbour(sitePos, Direction::SouthEast),
                    std::vector<Direction>(7, Direction::West));
    BOOST_TEST(runUntilExpanded(30000));
}

// There are already enough woodcutters but none of them is close
BOOST_FIXTURE_TEST_CASE(AdvancedAIClearsTreesForMilitary, DistantMilitarySiteFixture)
{
    for(const Position& offset :
        {Position(-4, 0), Position(-2, -3), Position(1, -4), Position(-2, 3), Position(1, 4), Position(3, -2)})
        BOOST_TEST_REQUIRE(BuildingFactory::CreateBuilding(
          world, BuildingType::Woodcutter, world.MakeMapPoint(hqPos + offset), curPlayer, Nation::Romans));
    // They stay as long as there are trees
    for(const MapPoint pt : world.GetPointsInRadius(hqPos, 7))
        if(pt.x < hqPos.x && world.CalcDistance(pt, hqPos) >= 5 && !world.GetNode(pt).obj)
            world.SetNO(pt, new noTree(pt, 0, 3));
    for(const MapPoint pt : world.GetPointsInRadiusWithCenter(sitePos, 3))
        if(!world.GetNode(pt).obj)
            world.SetNO(pt, new noTree(pt, 0, 3));
    world.InitAfterLoad();
    BOOST_TEST(runUntilExpanded(32000));
}

namespace {
/// A conquered building whose land is separated from the land around the HQ by a neutral strip
struct CutOffLandFixture : LargeWorldWithGCExecution2P
{
    const MapPoint hqPos;
    const nobMilitary* cutOff = nullptr;

    CutOffLandFixture() : hqPos(world.GetPlayer(curPlayer).GetHQPos())
    {
        auto* hq = world.GetSpecObj<nobBaseWarehouse>(hqPos);
        GoodsAndPeopleCounts goods;
        goods.goods[GoodType::Boards] = 200;
        goods.goods[GoodType::Stones] = 200;
        goods.goods[GoodType::Axe] = 10;
        goods.people[Job::Helper] = 100;
        goods.people[Job::Builder] = 10;
        goods.people[Job::General] = 60;
        hq->AddToInventory(goods, true);

        const MapPoint pos = world.MakeMapPoint(hqPos + Position(24, 0));
        auto* bld = static_cast<nobMilitary*>(
          BuildingFactory::CreateBuilding(world, BuildingType::Barracks, pos, curPlayer, Nation::Romans));
        world.AddFigure(pos, std::make_unique<nofPassiveSoldier>(pos, curPlayer, bld, bld, 0)).WalkToGoal();
        world.GetPlayer(curPlayer).IncreaseInventoryJob(Job::Private, 1);
        cutOff = bld;
    }

    /// Across the whole height of the land
    void plantForest(int fromX, int toX)
    {
        for(int y = -20; y <= 20; ++y)
        {
            for(int x = fromX; x <= toX; ++x)
            {
                const MapPoint pt = world.MakeMapPoint(hqPos + Position(x, y));
                if(!world.GetNode(pt).obj)
                    world.SetNO(pt, new noTree(pt, 0, 3));
            }
        }
        world.InitAfterLoad();
    }

    bool runUntilConnected(unsigned maxGFs)
    {
        const auto ai = AIFactory::Create(AI::Info(AI::Type::Advanced, AI::Level::Hard), curPlayer, world);
        const noFlag& hqFlag = *world.GetSpecObj<nobBaseWarehouse>(hqPos)->GetFlag();
        for(unsigned gf = 0; gf < maxGFs; ++gf)
        {
            em.ExecuteNextGF();
            if(gf % 750 == 0)
            {
                for(unsigned i = 0; i < world.GetNumPlayers(); i++)
                    world.GetPlayer(i).StatisticStep();
            }
            const bool isNWF = gf % 5 == 0;
            ai->RunGF(em.GetCurrentGF(), isNWF);
            if(isNWF)
            {
                for(gc::GameCommandPtr& gc : ai->FetchGameCommands())
                    gc->Execute(world, curPlayer);
            }
            if(ai->getAIInterface().FindPathOnRoads(*cutOff->GetFlag(), hqFlag))
                return true;
        }
        return false;
    }
};
} // namespace

// No soldiers get to conquered buildings as long as there is foreign land in between
BOOST_FIXTURE_TEST_CASE(AdvancedAIJoinsCutOffLand, CutOffLandFixture)
{
    BOOST_TEST(runUntilConnected(8000));
}

// Neither roads nor military buildings can be built in a dense forest
BOOST_FIXTURE_TEST_CASE(AdvancedAIClearsForestTowardsCutOffLand, CutOffLandFixture)
{
    plantForest(7, 20);
    BOOST_TEST(runUntilConnected(45000));
}

// The same applies if the own land isn't interrupted
BOOST_FIXTURE_TEST_CASE(AdvancedAIClearsForestOnOwnLand, CutOffLandFixture)
{
    const MapPoint pos = world.MakeMapPoint(hqPos + Position(19, 4));
    auto* bld = static_cast<nobMilitary*>(
      BuildingFactory::CreateBuilding(world, BuildingType::Fortress, pos, curPlayer, Nation::Romans));
    world.AddFigure(pos, std::make_unique<nofPassiveSoldier>(pos, curPlayer, bld, bld, 0)).WalkToGoal();
    world.GetPlayer(curPlayer).IncreaseInventoryJob(Job::Private, 1);
    for(int x = 0; x <= 24; ++x)
        BOOST_TEST_REQUIRE(world.GetNode(world.MakeMapPoint(hqPos + Position(x, 0))).owner == curPlayer + 1);
    plantForest(6, 16);
    BOOST_TEST(runUntilConnected(45000));
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIGivesUpForesterWhereItClearsForest, CutOffLandFixture)
{
    const MapPoint pos = world.MakeMapPoint(hqPos + Position(19, 4));
    auto* bld = static_cast<nobMilitary*>(
      BuildingFactory::CreateBuilding(world, BuildingType::Fortress, pos, curPlayer, Nation::Romans));
    world.AddFigure(pos, std::make_unique<nofPassiveSoldier>(pos, curPlayer, bld, bld, 0)).WalkToGoal();
    world.GetPlayer(curPlayer).IncreaseInventoryJob(Job::Private, 1);
    // It would replant the forest as fast as it gets cleared
    const MapPoint foresterPos = world.MakeMapPoint(hqPos + Position(11, 2));
    BOOST_TEST_REQUIRE(
      BuildingFactory::CreateBuilding(world, BuildingType::Forester, foresterPos, curPlayer, Nation::Romans));
    plantForest(6, 16);
    runUntilConnected(25000);
    const auto* forester = world.GetSpecObj<noBuilding>(foresterPos);
    BOOST_TEST((!forester || forester->GetBuildingType() != BuildingType::Forester));
}

// Soldiers in a warehouse without a connection to the others would never get to the front
BOOST_FIXTURE_TEST_CASE(AdvancedAIConnectsItsWarehouses, LargeWorldWithGCExecution)
{
    GamePlayer& player = world.GetPlayer(curPlayer);
    const MapPoint storehousePos = world.MakeMapPoint(hqPos + Position(6, 0));
    const auto* storehouse = static_cast<nobBaseWarehouse*>(
      BuildingFactory::CreateBuilding(world, BuildingType::Storehouse, storehousePos, curPlayer, Nation::Romans));
    BOOST_TEST_REQUIRE(storehouse);
    const auto* hqFlag = world.GetSpecObj<nobBaseWarehouse>(hqPos)->GetFlag();

    auto ai = AIFactory::Create(AI::Info(AI::Type::Advanced, AI::Level::Hard), curPlayer, world);
    const auto isConnected = [&]() { return ai->getAIInterface().FindPathOnRoads(*storehouse->GetFlag(), *hqFlag); };
    BOOST_TEST_REQUIRE(player.GetBuildingRegister().GetStorehouses().size() == 2u);
    BOOST_TEST_REQUIRE(!isConnected());
    for(unsigned gf = 0; gf < 2000 && !isConnected(); ++gf)
    {
        em.ExecuteNextGF();
        ai->RunGF(em.GetCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai->FetchGameCommands())
            gc->Execute(world, curPlayer);
    }
    BOOST_TEST(isConnected());
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIFinishesSawmillWithVeryLowWares, BiggerWorldWithGCExecution)
{
    ggs.startWares = StartWares::VLow;
    addStartResources();
    for(const MapPoint& pt : world.GetPointsInRadius(hqPos + MapPoint(5, 0), 2))
    {
        if(!world.GetNode(pt).obj)
            world.SetNO(pt, new noTree(pt, 0, 3));
    }
    world.InitAfterLoad();

    const GamePlayer& player = world.GetPlayer(curPlayer);
    const BuildingRegister& blds = player.GetBuildingRegister();
    const unsigned startBoards = player.GetInventory()[GoodType::Boards];
    BOOST_TEST_REQUIRE(startBoards > 0u);

    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 10000 && blds.GetBuildings(BuildingType::Sawmill).empty(); gf++)
    {
        em.ExecuteNextGF();
        const bool isNWF = gf % 5 == 0;
        if(isNWF)
        {
            for(gc::GameCommandPtr& gc : ai.FetchGameCommands())
                gc->Execute(world, curPlayer);
        }
        ai.RunGF(em.GetCurrentGF(), isNWF);

        // Until boards are produced only the start boards can be used
        unsigned boardsNeeded = 0;
        for(const noBuildingSite* site : blds.GetBuildingSites())
            boardsNeeded += BUILDING_COSTS[site->GetBuildingType()].boards;
        BOOST_TEST_REQUIRE(boardsNeeded <= startBoards);
    }
    BOOST_TEST(!blds.GetBuildings(BuildingType::Sawmill).empty());
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIChangesTacticWithSettingsAndPacts, WorldWithGCExecution2P)
{
    ggs.setSelection(AddonId::PEACEFULMODE, 1);
    {
        advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
        ai.RunGF(em.GetCurrentGF(), true);
        BOOST_TEST_REQUIRE(ai.getTactic().has_value());
        BOOST_TEST((*ai.getTactic() == advai::Tactic::SafeBuildup));
    }
    ggs.setSelection(AddonId::PEACEFULMODE, 0);

    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    ai.RunGF(em.GetCurrentGF(), true);
    BOOST_TEST_REQUIRE(ai.getTactic().has_value());
    BOOST_TEST((*ai.getTactic() != advai::Tactic::SafeBuildup));

    // Without attackable enemies the AI only builds up
    for(unsigned i = 0; i < world.GetNumPlayers(); i++)
        world.GetPlayer(i).team = Team::Team1;
    for(unsigned i = 0; i < world.GetNumPlayers(); i++)
        world.GetPlayer(i).MakeStartPacts();
    for(unsigned i = 0; i < 1200; i++)
    {
        em.ExecuteNextGF();
        ai.RunGF(em.GetCurrentGF(), false);
    }
    BOOST_TEST((*ai.getTactic() == advai::Tactic::SafeBuildup));
}

namespace {
/// Player 0 is the ally of the AI (player 1), player 2 the enemy
struct TeamFixture : WorldWithGCExecution<3, 90, 60>
{
    std::unique_ptr<AIPlayer> ai;
    std::vector<std::string> teamMessages;

    TeamFixture()
    {
        curPlayer = 1;
        ggs.setSelection(AddonId::TRADE, 1);
        world.CreateTradeGraphs();
        for(unsigned i = 0; i < world.GetNumPlayers(); i++)
        {
            world.GetPlayer(i).team = i < 2 ? Team::Team1 : Team::Team2;
            world.GetPlayer(i).name = "Player " + std::to_string(i);
        }
        for(unsigned i = 0; i < world.GetNumPlayers(); i++)
            world.GetPlayer(i).MakeStartPacts();
        ai = AIFactory::Create(AI::Info(AI::Type::Advanced, AI::Level::Hard), curPlayer, world);
    }
    nobBaseWarehouse& hq(unsigned playerId)
    {
        return *world.GetSpecObj<nobBaseWarehouse>(world.GetPlayer(playerId).GetHQPos());
    }
    void run(unsigned numGFs)
    {
        for(unsigned i = 0; i < numGFs; ++i)
        {
            em.ExecuteNextGF();
            ai->RunGF(em.GetCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai->FetchGameCommands())
                gc->Execute(world, curPlayer);
            for(const auto& msg : ai->getAIInterface().FetchChatMessages())
            {
                if(msg->destination == ChatDestination::Allies)
                    teamMessages.push_back(msg->text);
            }
        }
    }
    bool hasMessage(const std::string& part) const
    {
        return helpers::contains_if(teamMessages,
                                    [&](const std::string& msg) { return msg.find(part) != std::string::npos; });
    }
};
} // namespace

BOOST_FIXTURE_TEST_CASE(AdvancedAISendsRequestedGoodsToAllies, TeamFixture)
{
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Coal] = 50;
    goods.people[Job::Helper] = 20;
    goods.people[Job::PackDonkey] = 20;
    hq(curPlayer).AddToInventory(goods, true);
    const auto numCoalOfAlly = [&] { return world.GetPlayer(0).GetInventory()[GoodType::Coal]; };
    const unsigned oldCoal = numCoalOfAlly();
    run(10);

    // Not for enemies and not from the public chat
    ai->OnChatMessage(2, ChatDestination::Allies, "I need coal (7)");
    ai->OnChatMessage(0, ChatDestination::All, "I need coal (7)");
    run(500);
    BOOST_TEST(!hasMessage("On the way"));

    ai->OnChatMessage(0, ChatDestination::Allies, "I need coal (7)");
    run(500);
    BOOST_TEST(hasMessage("On the way to Player 0: coal (7)."));
    run(20 * (world.CalcDistance(hq(0).GetPos(), hq(1).GetPos()) + 60));
    BOOST_TEST(numCoalOfAlly() == oldCoal + 7u);

    // The ally is human, so tell why nothing is sent
    ai->OnChatMessage(0, ChatDestination::Allies, "I need gold");
    run(500);
    BOOST_TEST(hasMessage("I can't spare any gold right now."));
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIAsksForMissingBoards, TeamFixture)
{
    auto& wh = hq(curPlayer);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 1;
    goods.people[Job::Helper] = 20;
    goods.people[Job::Builder] = 5;
    wh.AddToInventory(goods, true);
    const MapPoint sitePos = world.MakeMapPoint(wh.GetPos() + Position(5, 0));
    world.SetBuildingSite(BuildingType::Storehouse, sitePos, curPlayer);
    BOOST_TEST_REQUIRE(world.GetSpecObj<noBuildingSite>(sitePos));
    run(7000);
    BOOST_TEST(hasMessage("I need boards"));
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIAttacksTogetherWithAlly, TeamFixture)
{
    const auto addMilitary = [&](BuildingType type, MapPoint pos, unsigned owner, unsigned numSoldiers) {
        auto* bld = static_cast<nobMilitary*>(BuildingFactory::CreateBuilding(world, type, pos, owner, Nation::Romans));
        BOOST_TEST_REQUIRE(bld);
        for(unsigned i = 0; i < numSoldiers; i++)
        {
            world.AddFigure(pos, std::make_unique<nofPassiveSoldier>(pos, owner, bld, bld, 0)).WalkToGoal();
            world.GetPlayer(owner).IncreaseInventoryJob(Job::Private, 1);
        }
        return bld;
    };
    const MapPoint ownPos = world.MakeMapPoint(world.GetPlayer(curPlayer).GetHQPos() + Position(0, 14));
    const MapPoint enemyPos = world.MakeMapPoint(ownPos + Position(12, 0));
    GoodsAndPeopleCounts goods;
    goods.people[Job::Private] = 30;
    hq(curPlayer).AddToInventory(goods, true);
    // Not enough to win alone
    auto* own = addMilitary(BuildingType::Fortress, ownPos, curPlayer, 9);
    auto* enemy = addMilitary(BuildingType::Fortress, enemyPos, 2, 9);
    own->LookForEnemyBuildings();
    enemy->LookForEnemyBuildings();
    run(10);
    const std::string pos = "(" + std::to_string(enemyPos.x) + ", " + std::to_string(enemyPos.y) + ")";

    // Still too weak together
    ai->OnChatMessage(0, ChatDestination::Allies, "Who will attack at " + pos + " with me? I only have 10 %");
    run(10);
    BOOST_TEST(!hasMessage("Count me in"));
    BOOST_TEST(own->GetNumTroops() == 9u);

    ai->OnChatMessage(0, ChatDestination::Allies, "Who will attack at " + pos + " with me? I only have 90 %");
    run(100);
    BOOST_TEST(hasMessage("Count me in, my soldiers are marching to " + pos + "!"));
    BOOST_TEST(own->GetNumTroops() < 9u);
}

namespace {
void forceExpansion(const GamePlayer& player, GameWorld& world)
{
    // No space for saw mill due to altitude diff of 3 in range 2 -> Huts only
    for(unsigned y = 0; y < world.GetHeight(); y += 2)
    {
        for(unsigned x = 0; x < world.GetWidth(); x += 2)
            world.ChangeAltitude(MapPoint(x, y), 13);
    }
    RTTR_FOREACH_PT(MapPoint, world.GetSize())
    {
        BOOST_TEST_REQUIRE(world.GetBQ(pt, player.GetPlayerId()) <= BuildingQuality::Hut);
    }
}

void runUntilMilitaryBuildingSiteFound(TestEventManager& em, unsigned curPlayer, GameWorld& world,
                                       const std::list<noBuildingSite*>& bldSites)
{
    auto ai = AIFactory::Create(AI::Info(AI::Type::Default, AI::Level::Hard), curPlayer, world);
    for(unsigned gf = 0; gf < 2000;)
    {
        std::vector<gc::GameCommandPtr> aiGcs = ai->FetchGameCommands();
        for(unsigned i = 0; i < 5; i++, gf++)
        {
            em.ExecuteNextGF();
            ai->RunGF(em.GetCurrentGF(), i == 0);
        }
        for(gc::GameCommandPtr& gc : aiGcs)
        {
            gc->Execute(world, curPlayer);
        }
        if(containsBldType(bldSites, BuildingType::Barracks) || containsBldType(bldSites, BuildingType::Guardhouse))
            break;
    }
}
} // namespace

BOOST_FIXTURE_TEST_CASE(ExpandWhenNoSpace, BiggerWorldWithGCExecution)
{
    const auto& player = world.GetPlayer(curPlayer);
    const auto& bldSites = player.GetBuildingRegister().GetBuildingSites();

    forceExpansion(player, world);
    runUntilMilitaryBuildingSiteFound(em, curPlayer, world, bldSites);

    BOOST_TEST_REQUIRE(
      (containsBldType(bldSites, BuildingType::Barracks) || containsBldType(bldSites, BuildingType::Guardhouse)));
}

BOOST_FIXTURE_TEST_CASE(DoNotBuildMilitaryBuildingsWithinComputerBarrier, BiggerWorldWithGCExecution)
{
    const auto& player = world.GetPlayer(curPlayer);
    const auto& bldSites = player.GetBuildingRegister().GetBuildingSites();

    const auto& barrierPt = player.GetHQPos();
    constexpr auto radius = HQ_RADIUS;

    world.SetComputerBarrier(barrierPt, radius);
    forceExpansion(player, world);
    runUntilMilitaryBuildingSiteFound(em, curPlayer, world, bldSites);

    BOOST_TEST_REQUIRE(
      !(containsBldType(bldSites, BuildingType::Barracks) || containsBldType(bldSites, BuildingType::Guardhouse)));
}

BOOST_FIXTURE_TEST_CASE(DoBuildMilitaryBuildingsOutsideComputerBarrier, BiggerWorldWithGCExecution)
{
    const auto& player = world.GetPlayer(curPlayer);
    const auto& bldSites = player.GetBuildingRegister().GetBuildingSites();

    auto barrierPt = player.GetHQPos();
    // move barrier 2 tiles west of HQ, now military buildings should be buildable to the east
    barrierPt.x -= 2;
    constexpr auto radius = HQ_RADIUS;

    world.SetComputerBarrier(barrierPt, radius);
    forceExpansion(player, world);
    runUntilMilitaryBuildingSiteFound(em, curPlayer, world, bldSites);

    BOOST_TEST_REQUIRE(
      (containsBldType(bldSites, BuildingType::Barracks) || containsBldType(bldSites, BuildingType::Guardhouse)));

    for(noBuildingSite* bldSite : bldSites)
        BOOST_TEST_REQUIRE(!world.CheckPointsInRadius(
          barrierPt, radius,
          [bldSite](const MapPoint& pt, unsigned) {
              const auto type = bldSite->GetBuildingType();
              return (type == BuildingType::Barracks || type == BuildingType::Guardhouse) && pt == bldSite->GetPos();
          },
          true));
}

BOOST_AUTO_TEST_SUITE_END()
