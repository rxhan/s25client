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
#include "buildings/nobTemple.h"
#include "buildings/nobUsual.h"
#include "factories/AIFactory.h"
#include "factories/BuildingFactory.h"
#include "figures/nofHunter.h"
#include "figures/nofPassiveSoldier.h"
#include "helpers/EnumRange.h"
#include "helpers/containerUtils.h"
#include "helpers/serializeEnums.h"
#include "helpers/serializePoint.h"
#include "network/GameMessage_Chat.h"
#include "notifications/BuildingNote.h"
#include "notifications/NodeNote.h"
#include "worldFixtures/WorldWithGCExecution.h"
#include "worldFixtures/terrainHelpers.h"
#include "world/MapLoader.h"
#include "nodeObjs/noFlag.h"
#include "nodeObjs/noGranite.h"
#include "nodeObjs/noStaticObject.h"
#include "nodeObjs/noTree.h"
#include "gameTypes/GameTypesOutput.h"
#include "gameTypes/GoodsAndPeopleArray.h"
#include "gameTypes/Inventory.h"
#include "gameTypes/MineResourceBehavior.h"
#include "gameTypes/Resource.h"
#include "gameTypes/SettingsTypes.h"
#include "gameTypes/VisualSettings.h"
#include "gameData/BuildingConsts.h"
#include "gameData/BuildingProperties.h"
#include "gameData/JobConsts.h"
#include "gameData/MilitaryConsts.h"
#include "gameData/SettingTypeConv.h"
#include "gameData/TerrainDesc.h"
#include "gameData/ToolConsts.h"
#include "gameData/WorldDescription.h"
#include "rttr/test/random.hpp"
#include "s25util/Serializer.h"
#include <boost/test/data/monomorphic.hpp>
#include <boost/test/data/test_case.hpp>
#include <boost/test/unit_test.hpp>
#include <cstdlib>
#include <memory>

namespace {
// We need border land
using BiggerWorldWithGCExecution = WorldWithGCExecution<1, 24, 22>;
using LargeWorldWithGCExecution = WorldWithGCExecution<1, 60, 60>;
using LargeWorldWithGCExecution2P = WorldWithGCExecution<2, 120, 60>;
using EmptyWorldFixture1P = WorldFixture<CreateEmptyWorld, 1>;
using EmptyWorldFixture2P = WorldFixture<CreateEmptyWorld, 2>;

/// From then on the AI makes weapons even if its economy could still grow
constexpr unsigned economyFirstGFs = 72000;

template<class T_Col>
inline bool containsBldType(const T_Col& collection, BuildingType type)
{
    return helpers::containsIf(collection,
                               [type](const noBaseBuilding* bld) { return bld->getBuildingType() == type; });
}

inline bool playerHasBld(const GamePlayer& player, BuildingType type)
{
    const BuildingRegister& blds = player.getBuildingRegister();
    if(containsBldType(blds.getBuildingSites(), type))
        return true;
    if(BuildingProperties::isMilitary(type))
        return containsBldType(blds.getMilitaryBuildings(), type);
    if(BuildingProperties::isWareHouse(type)) // Includes harbors
        return containsBldType(blds.getStorehouses(), type);
    return !blds.getBuildings(type).empty();
}

DescIdx<TerrainDesc> getMineableTerrain(const WorldDescription& desc)
{
    const auto terrain = desc.terrain.find([](const TerrainDesc& t) { return t.is(ETerrain::Mineable); });
    BOOST_TEST_REQUIRE(terrain);
    return terrain;
}

void makeWorldMineable(GameWorld& world)
{
    const DescIdx<TerrainDesc> mineableTerrain = getMineableTerrain(world.getDescription());
    RTTR_FOREACH_PT(MapPoint, world.getSize())
    {
        MapNode& node = world.getNodeWriteable(pt);
        node.t1 = node.t2 = mineableTerrain;
        node.resources = Resource();
    }
    world.initAfterLoad();
}

// Mark every node as a usable, owned, reachable build spot so the AI's position search only depends on the
// mine resource behavior under test and not on unrelated terrain/ownership state.
void initAIJhNodes(AIJH::AIPlayerJH& aijh, const GameWorld& world, const unsigned player)
{
    RTTR_FOREACH_PT(MapPoint, world.getSize())
    {
        AIJH::Node& node = aijh.getAINode(pt);
        node.bq = world.getBQ(pt, player);
        node.owned = true;
        node.reachable = true;
        node.farmed = false;
    }
}

struct MockAI final : public AIPlayer
{
    MockAI(unsigned char playerId, const GameWorldBase& gwb, const AI::Level level) : AIPlayer(playerId, gwb, level) {}
    // LCOV_EXCL_START
    void runGF(unsigned /*gf*/, bool /*gfisnwf*/) override {}
    void onChatMessage(unsigned /*sendPlayerId*/, ChatDestination, const std::string& /*msg*/) override {}
    // LCOV_EXCL_STOP
};
} // namespace

// Note game command execution is emulated to be like the ones send via network:
// Run "Network Frame" then execute GCs from last NWF
// Also use "HARD" AI for faster execution
BOOST_AUTO_TEST_SUITE(AI)

BOOST_FIXTURE_TEST_CASE(PlayerHasBld_IsCorrect, EmptyWorldFixture1P)
{
    const GamePlayer& player = world.getPlayer(0);
    BOOST_TEST(playerHasBld(player, BuildingType::Headquarters));
    MapPoint pos = player.getHQPos();
    for(const auto bld : {BuildingType::Woodcutter, BuildingType::Barracks, BuildingType::Storehouse})
    {
        pos = world.makeMapPoint(pos + Position(2, 0));
        BOOST_TEST_INFO(bld);
        BOOST_TEST(!playerHasBld(player, bld));
        BuildingFactory::createBuilding(world, bld, pos, player.getPlayerId(), Nation::Romans);
        BOOST_TEST_INFO(bld);
        BOOST_TEST(playerHasBld(player, bld));
    }
}

BOOST_FIXTURE_TEST_CASE(AIChat, EmptyWorldFixture2P)
{
    MockAI ai(1, world, AI::Level::Easy);
    ai.getAIInterface().chat("Hello players!");
    ai.getAIInterface().chat("2nd Message!", ChatDestination::Allies);
    const auto msgs = ai.getAIInterface().fetchChatMessages();
    BOOST_TEST_REQUIRE(msgs.size() == 2u);
    BOOST_TEST(msgs[0]->player == 1u);
    BOOST_TEST(msgs[0]->destination == ChatDestination::All);
    BOOST_TEST(msgs[0]->text == "Hello players!");
    BOOST_TEST(msgs[1]->player == 1u);
    BOOST_TEST(msgs[1]->destination == ChatDestination::Allies);
    BOOST_TEST(msgs[1]->text == "2nd Message!");
    // Messages cleared by first call
    BOOST_TEST(ai.getAIInterface().fetchChatMessages().empty());
    // Can readd
    const auto dest = rttr::test::randomEnum<ChatDestination>();
    ai.getAIInterface().chat("Hello again!", dest);
    // Iterate just like in executeNWF function
    for(auto& msg : ai.getAIInterface().fetchChatMessages())
    {
        BOOST_TEST(msg->player == 1u);
        BOOST_TEST(msg->destination == dest);
        BOOST_TEST(msg->text == "Hello again!");
    }
}

BOOST_FIXTURE_TEST_CASE(AdvancedAICommentsInChat, BiggerWorldWithGCExecution)
{
    GamePlayer& player = world.getPlayer(curPlayer);
    const auto runAI = [&](AIPlayer& ai, unsigned numGFs) {
        std::vector<std::string> messages;
        for(unsigned i = 0; i < numGFs; ++i)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            ai.fetchGameCommands();
            for(const auto& msg : ai.getAIInterface().fetchChatMessages())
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

    world.destroyNO(player.getHQPos());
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
    world.getPlayer(0).ps = PlayerState::AI;
    world.getPlayer(1).name = "Alice";
    advai::AdvancedAIPlayer ai(0, world, AI::Level::Hard);
    const auto runAI = [&] {
        std::vector<std::string> messages;
        for(unsigned i = 0; i < 300; ++i)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(const auto& msg : ai.getAIInterface().fetchChatMessages())
                messages.push_back(msg->text);
        }
        return messages;
    };
    BOOST_TEST(runAI().empty());
    world.getPlayer(1).Surrender();
    auto messages = runAI();
    BOOST_TEST_REQUIRE(messages.size() == 1u);
    BOOST_TEST(messages[0].find("Alice") != std::string::npos);

    world.getPlayer(2).Surrender();
    messages = runAI();
    BOOST_TEST_REQUIRE(messages.size() == 1u);
    BOOST_TEST((helpers::contains(advai::chatLines(advai::ChatEvent::Victory, false), messages[0])
                || helpers::contains(advai::chatLines(advai::ChatEvent::Victory, true), messages[0])));
}

using WorldWithGCExecution8P = WorldWithGCExecution<8, 96, 96>;
BOOST_FIXTURE_TEST_CASE(AdvancedAIsShareComments, WorldWithGCExecution8P)
{
    // A human, 2 AIs of the other type and 5 advanced AIs
    std::vector<std::unique_ptr<AIPlayer>> ais;
    for(unsigned i = 1; i < world.getNumPlayers(); i++)
    {
        GamePlayer& player = world.getPlayer(i);
        player.ps = PlayerState::AI;
        player.aiInfo = AI::Info(i < 3 ? AI::Type::Default : AI::Type::Advanced, AI::Level::Hard);
        if(i >= 3)
            ais.push_back(AIFactory::create(player.aiInfo, i, world));
    }
    // Messages of a whole network frame arrive at once
    const auto runAIs = [&] {
        std::vector<std::string> messages;
        for(unsigned frame = 0; frame < 20; ++frame)
        {
            for(unsigned i = 0; i < 60; ++i)
            {
                em.executeNextGF();
                for(auto& ai : ais)
                    ai->runGF(em.getCurrentGF(), false);
            }
            std::vector<std::pair<unsigned, std::string>> newMessages;
            for(auto& ai : ais)
            {
                for(const auto& msg : ai->getAIInterface().fetchChatMessages())
                    newMessages.emplace_back(msg->player, msg->text);
            }
            for(const auto& msg : newMessages)
            {
                messages.push_back(msg.second);
                for(auto& ai : ais)
                    ai->onChatMessage(msg.first, ChatDestination::All, msg.second);
            }
        }
        return messages;
    };
    // Greetings of the others don't count
    for(auto& ai : ais)
    {
        ai->onChatMessage(1, ChatDestination::All, "Hi!");
        ai->onChatMessage(2, ChatDestination::All, "Hi!");
    }
    const auto greetings = runAIs();
    BOOST_TEST(greetings.size() == 3u);
    BOOST_TEST(std::set<std::string>(greetings.begin(), greetings.end()).size() == greetings.size());

    for(const unsigned defeated : {0u, 1u})
    {
        world.getPlayer(defeated).Surrender();
        BOOST_TEST(runAIs().size() == 1u);
    }
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIDoesNotChatForHuman, BiggerWorldWithGCExecution)
{
    BOOST_TEST_REQUIRE(world.getPlayer(curPlayer).isHuman());
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 1000; ++gf)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
    }
    BOOST_TEST(ai.getAIInterface().fetchChatMessages().empty());
}

BOOST_FIXTURE_TEST_CASE(AdvancedAISurvivesLossOfHQ, BiggerWorldWithGCExecution)
{
    GamePlayer& player = world.getPlayer(curPlayer);
    const MapPoint hqPos = player.getHQPos();
    const MapPoint milBldPos = world.makeMapPoint(hqPos + Position(4, 0));
    auto* milBld = static_cast<nobMilitary*>(
      BuildingFactory::createBuilding(world, BuildingType::Barracks, milBldPos, curPlayer, Nation::Romans));
    BOOST_TEST_REQUIRE(milBld);
    // Occupied so it keeps its land after the HQ is gone
    auto& soldier =
      world.addFigure(milBldPos, std::make_unique<nofPassiveSoldier>(milBldPos, curPlayer, milBld, milBld, 0));
    player.increaseInventoryJob(soldier.getJobType(), 1);
    soldier.walkToGoal();

    auto ai = AIFactory::create(AI::Info(AI::Type::Advanced, AI::Level::Hard), curPlayer, world);
    const auto runAI = [&](unsigned numGFs) {
        for(unsigned i = 0; i < numGFs; ++i)
        {
            em.executeNextGF();
            ai->runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai->fetchGameCommands())
                gc->execute(world, curPlayer);
        }
    };
    runAI(10);

    // Without any warehouse but with a military building the AI has to continue
    world.destroyNO(hqPos);
    BOOST_TEST_REQUIRE(!player.getHQPos().isValid());
    BOOST_TEST_REQUIRE(player.getBuildingRegister().getStorehouses().empty());
    BOOST_TEST(!ai->getAIInterface().getHeadquarter());
    BOOST_TEST_REQUIRE(!player.isDefeated());
    runAI(1000);
    BOOST_TEST(!player.isDefeated());

    // Now everything is lost
    world.destroyNO(milBldPos);
    BOOST_TEST(player.isDefeated());
    runAI(10);
}

BOOST_FIXTURE_TEST_CASE(MineResourceRatingAccountsForS4LikeExhaustion, EmptyWorldFixture1P)
{
    const MapPoint resourcePos = world.makeMapPoint(world.getPlayer(0).getHQPos() + Position(2, 0));
    world.getNodeWriteable(resourcePos).resources = Resource(ResourceType::Coal, 1);

    MockAI ai(0, world, AI::Level::Easy);
    const auto ratingWith = [&](const MineResourceBehavior behavior) {
        ggs.setSelection(AddonId::COALMINE_RESOURCE_BEHAVIOR, static_cast<unsigned>(behavior));
        return ai.getAIInterface().getResourceRating(resourcePos, AIResource::Coal);
    };

    // A spot with a coal deposit gets the full radius rating for all behaviors that mine the deposit as-is...
    const int defaultRating = ratingWith(MineResourceBehavior::Default);
    BOOST_TEST(defaultRating == static_cast<int>(RES_RADIUS[AIResource::Coal]));
    BOOST_TEST(ratingWith(MineResourceBehavior::Inexhaustible) == defaultRating);
    BOOST_TEST(ratingWith(MineResourceBehavior::WorkEverywhere) == defaultRating);

    // ...only S4-like exhaustion lowers the rating because a nearly depleted deposit produces less over its lifetime.
    const int s4LikeRating = ratingWith(MineResourceBehavior::S4LikeExhaustion);
    BOOST_TEST(s4LikeRating > 0);
    BOOST_TEST(s4LikeRating < defaultRating);
}

BOOST_FIXTURE_TEST_CASE(MineWorkEverywhereAffectsMatchingResourceOnly, EmptyWorldFixture1P)
{
    // Whole world is mineable terrain but has no mineral deposits at all.
    makeWorldMineable(world);
    ggs.setSelection(AddonId::COALMINE_RESOURCE_BEHAVIOR, static_cast<unsigned>(MineResourceBehavior::WorkEverywhere));

    AIJH::AIPlayerJH ai(0, world, AI::Level::Hard);
    initAIJhNodes(ai, world, 0);

    // The HQ is the only guaranteed reachable/owned starting spot, so searches are centered on it.
    const MapPoint searchCenter = world.getPlayer(0).getHQPos();
    // The only iron deposit sits well outside the search radius below, so default iron mining has no reachable spot.
    const MapPoint ironPos = world.makeMapPoint(searchCenter + Position(8, 0));
    world.getNodeWriteable(ironPos).resources = Resource(ResourceType::Iron, 4);

    // WorkEverywhere coal treats any mineable node as a coal spot, even one that actually holds an iron deposit.
    BOOST_TEST(ai.getAIInterface().getResourceRating(ironPos, AIResource::Coal)
               == static_cast<int>(RES_RADIUS[AIResource::Coal]));
    // So coal finds a spot right around the HQ, while default iron finds none because its only deposit is out of range.
    BOOST_TEST(ai.findBestPosition(searchCenter, AIResource::Coal, BuildingQuality::Mine, 5).isValid());
    BOOST_TEST(!ai.findBestPosition(searchCenter, AIResource::Ironore, BuildingQuality::Mine, 5).isValid());
}

BOOST_FIXTURE_TEST_CASE(GraniteMineResourceBehaviorAffectsAIMineSearch, EmptyWorldFixture1P)
{
    // Mineable terrain everywhere but no deposits, so only the granite behavior decides what the AI can place.
    makeWorldMineable(world);
    const MapPoint searchCenter = world.getPlayer(0).getHQPos();
    // The AI rates all nodes once during setup, so each behavior needs an AI of its own.
    const auto findsMineSpotFor = [&](const MineResourceBehavior behavior, const AIResource res) {
        ggs.setSelection(AddonId::GRANITEMINE_RESOURCE_BEHAVIOR, static_cast<unsigned>(behavior));
        AIJH::AIPlayerJH ai(0, world, AI::Level::Hard);
        initAIJhNodes(ai, world, 0);
        return ai.findBestPosition(searchCenter, res, BuildingQuality::Mine, 5).isValid();
    };

    // Default: No resources, no spot.
    BOOST_TEST(!findsMineSpotFor(MineResourceBehavior::Default, AIResource::Granite));
    BOOST_TEST(!findsMineSpotFor(MineResourceBehavior::Default, AIResource::Coal));
    // Same for S4-like exhaustion
    BOOST_TEST(!findsMineSpotFor(MineResourceBehavior::S4LikeExhaustion, AIResource::Granite));
    BOOST_TEST(!findsMineSpotFor(MineResourceBehavior::S4LikeExhaustion, AIResource::Coal));
    // WorkEverywhere lets the AI place a granite mine on any mineable node, but only for granite, not coal.
    BOOST_TEST(findsMineSpotFor(MineResourceBehavior::WorkEverywhere, AIResource::Granite));
    BOOST_TEST(!findsMineSpotFor(MineResourceBehavior::WorkEverywhere, AIResource::Coal));
    // Inexhaustible does not imply "work everywhere": without an actual deposit there is still no spot.
    BOOST_TEST(!findsMineSpotFor(MineResourceBehavior::Inexhaustible, AIResource::Granite));
    BOOST_TEST(!findsMineSpotFor(MineResourceBehavior::Inexhaustible, AIResource::Coal));
    // But if we place a granite deposit, the AI can find it
    world.getNodeWriteable(searchCenter).resources = Resource(ResourceType::Granite, 1);
    for(const auto behavior : helpers::EnumRange<MineResourceBehavior>{})
        BOOST_TEST_CONTEXT("Behavior: " << rttr::enumCast(behavior))
        {
            BOOST_TEST(findsMineSpotFor(behavior, AIResource::Granite));
            BOOST_TEST(!findsMineSpotFor(behavior, AIResource::Coal));
        }
}

BOOST_FIXTURE_TEST_CASE(KeepBQUpdated, BiggerWorldWithGCExecution)
{
    addStartResources();
    // Place some trees to reduce BQ at some points
    RTTR_FOREACH_PT(MapPoint, world.getSize())
    {
        if(pt.x % 4 == 0 && pt.y % 2 == 0 && world.getNode(pt).bq == BuildingQuality::Castle
           && world.calcDistance(pt, hqPos) > 6)
            world.setNO(pt, new noTree(pt, 0, 3));
    }
    world.initAfterLoad();

    auto ai = AIFactory::create(AI::Info(AI::Type::Default, AI::Level::Hard), curPlayer, world);
    const AIJH::AIPlayerJH& aijh = static_cast<AIJH::AIPlayerJH&>(*ai);

    const auto assertBqEqualOnWholeMap = [this, &aijh](const unsigned lineNr) {
        BOOST_TEST_CONTEXT("Line #" << lineNr)
        RTTR_FOREACH_PT(MapPoint, world.getSize())
        {
            BOOST_TEST_INFO(pt);
            BOOST_TEST(this->world.getBQ(pt, curPlayer) == aijh.getAINode(pt).bq);
        }
    };
    const auto assertBqEqualAround = [this, &aijh](const unsigned lineNr, MapPoint pt, unsigned radius) {
        BOOST_TEST_CONTEXT("Line #" << lineNr)
        world.checkPointsInRadius(
          pt, radius,
          [&](const MapPoint curPt, unsigned) {
              BOOST_TEST_INFO(curPt);
              BOOST_TEST(this->world.getBQ(curPt, curPlayer) == aijh.getAINode(curPt).bq);
              return false;
          },
          true);
    };

    // 100GFs for initialization
    for(unsigned gf = 0; gf < 100; ++gf)
    {
        em.executeNextGF();
        ai->runGF(em.getCurrentGF(), true);
    }
    assertBqEqualOnWholeMap(__LINE__);

    // Set and destroy flag everywhere possible
    std::vector<MapPoint> possibleFlagNodes;
    RTTR_FOREACH_PT(MapPoint, world.getSize())
    {
        if(world.getBQ(pt, curPlayer) != BuildingQuality::Nothing && !world.isFlagAround(pt))
            possibleFlagNodes.push_back(pt);
    }
    for(const MapPoint flagPos : possibleFlagNodes)
    {
        this->SetFlag(flagPos);
        BOOST_TEST_REQUIRE(world.getSpecObj<noFlag>(flagPos));
        em.executeNextGF();
        ai->runGF(em.getCurrentGF(), true);
        assertBqEqualAround(__LINE__, flagPos, 3);

        this->DestroyFlag(flagPos);
        BOOST_TEST_REQUIRE(!world.getSpecObj<noFlag>(flagPos));
        em.executeNextGF();
        ai->runGF(em.getCurrentGF(), true);
        assertBqEqualAround(__LINE__, flagPos, 3);
    }

    // Build road
    const MapPoint flagPos = world.makeMapPoint(world.getNeighbour(hqPos, Direction::SouthEast) + Position(4, 0));
    this->BuildRoad(world.getNeighbour(hqPos, Direction::SouthEast), false, std::vector<Direction>(4, Direction::East));
    BOOST_TEST_REQUIRE(world.getSpecObj<noFlag>(flagPos)->getRoute(Direction::West));
    em.executeNextGF();
    ai->runGF(em.getCurrentGF(), true);
    assertBqEqualAround(__LINE__, flagPos, 6);

    // Destroy road and flag
    this->DestroyFlag(flagPos);
    em.executeNextGF();
    ai->runGF(em.getCurrentGF(), true);
    assertBqEqualAround(__LINE__, flagPos, 6);

    // Build building
    const MapPoint bldPos = world.makeMapPoint(hqPos + Position(5, 0));
    this->SetBuildingSite(bldPos, BuildingType::Barracks);
    BOOST_TEST_REQUIRE(world.getSpecObj<noBuildingSite>(bldPos));
    em.executeNextGF();
    ai->runGF(em.getCurrentGF(), true);
    assertBqEqualAround(__LINE__, bldPos, 6);

    this->BuildRoad(world.getNeighbour(bldPos, Direction::SouthEast), false,
                    std::vector<Direction>(5, Direction::West));
    em.executeNextGF();
    ai->runGF(em.getCurrentGF(), true);
    RTTR_EXEC_TILL(2000, world.getSpecObj<noBuilding>(bldPos));
    em.executeNextGF();
    ai->runGF(em.getCurrentGF(), false);
    assertBqEqualOnWholeMap(__LINE__);

    // Gain land
    const nobMilitary* bld = world.getSpecObj<nobMilitary>(bldPos);
    for(unsigned i = 0; i < 500; i++)
    {
        em.executeNextGF();
        ai->runGF(em.getCurrentGF(), false);
        if(bld->getNumTroops() > 0u)
            break;
    }
    BOOST_TEST_REQUIRE(bld->getNumTroops() > 0u);
    assertBqEqualOnWholeMap(__LINE__);

    // Move the boundary by one node
    std::set<MapPoint, MapPointLess> outerBoundaryNodes;
    std::vector<MapPoint> borderNodes;
    RTTR_FOREACH_PT(MapPoint, world.getSize())
    {
        if(world.isBorderNode(pt, curPlayer + 1))
        {
            borderNodes.push_back(pt);
            world.checkPointsInRadius(
              pt, 1,
              [&outerBoundaryNodes, &world = this->world, curPlayer = this->curPlayer](const MapPoint curPt, unsigned) {
                  if(world.getNode(curPt).owner != curPlayer + 1)
                      outerBoundaryNodes.insert(curPt);
                  return false;
              },
              false);
        }
    }
    // Once to outside
    for(const MapPoint pt : outerBoundaryNodes)
        world.setOwner(pt, curPlayer + 1);
    world.recalcBorderStones(Position(0, 0), Extent(world.getSize()));
    for(const MapPoint pt : outerBoundaryNodes)
        world.getNotifications().publish(NodeNote(NodeNote::Owner, pt));
    em.executeNextGF();
    ai->runGF(em.getCurrentGF(), false);
    assertBqEqualOnWholeMap(__LINE__);

    // And back
    for(const MapPoint pt : outerBoundaryNodes)
        world.setOwner(pt, 0);
    world.recalcBorderStones(Position(0, 0), Extent(world.getSize()));
    for(const MapPoint pt : outerBoundaryNodes)
        world.getNotifications().publish(NodeNote(NodeNote::Owner, pt));
    em.executeNextGF();
    ai->runGF(em.getCurrentGF(), false);
    assertBqEqualOnWholeMap(__LINE__);

    // And once to inside
    for(const MapPoint pt : borderNodes)
        world.setOwner(pt, 0);
    world.recalcBorderStones(Position(0, 0), Extent(world.getSize()));
    for(const MapPoint pt : borderNodes)
        world.getNotifications().publish(NodeNote(NodeNote::Owner, pt));
    em.executeNextGF();
    ai->runGF(em.getCurrentGF(), false);
    assertBqEqualOnWholeMap(__LINE__);
}

BOOST_FIXTURE_TEST_CASE(BuildWoodIndustry, WorldWithGCExecution<1>)
{
    // Place a few trees
    for(const MapPoint& pt : world.getPointsInRadius(hqPos + MapPoint(4, 0), 2))
    {
        if(!world.getNode(pt).obj)
            world.setNO(pt, new noTree(pt, 0, 3));
    }
    world.initAfterLoad();

    const GamePlayer& player = world.getPlayer(curPlayer);
    auto ai = AIFactory::create(AI::Info(AI::Type::Default, AI::Level::Hard), curPlayer, world);
    // Build a woodcutter, sawmill and forester at some point
    for(unsigned gf = 0; gf < 2000;)
    {
        std::vector<gc::GameCommandPtr> aiGcs = ai->fetchGameCommands();
        for(unsigned i = 0; i < 5; i++, gf++)
        {
            em.executeNextGF();
            ai->runGF(em.getCurrentGF(), i == 0);
        }
        for(gc::GameCommandPtr& gc : aiGcs)
        {
            gc->execute(world, curPlayer);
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
    const MapPoint armoryPos = world.makeMapPoint(hqPos + Position(4, 0));
    auto* armory = dynamic_cast<nobUsual*>(
      BuildingFactory::createBuilding(world, BuildingType::Armory, armoryPos, curPlayer, Nation::Romans));
    BOOST_TEST_REQUIRE(armory);
    this->SetProductionEnabled(armoryPos, false);
    BOOST_TEST_REQUIRE(armory->isProductionDisabled());

    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 2000 && armory->isProductionDisabled(); gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
        BOOST_TEST_REQUIRE(world.getSpecObj<nobUsual>(armoryPos) == armory);
    }
    BOOST_TEST(!armory->isProductionDisabled());
}

// Tools are ordered once and not again and again until the metalworks is busy for hours
namespace {
/// A manned hunter without any animal around
struct HunterFixture : LargeWorldWithGCExecution
{
    const MapPoint hunterPos;
    unsigned numFailedHunts = 0;

    HunterFixture() : hunterPos(world.makeMapPoint(hqPos + Position(4, 0)))
    {
        auto* hunter = static_cast<nobUsual*>(
          BuildingFactory::createBuilding(world, BuildingType::Hunter, hunterPos, curPlayer, Nation::Romans));
        world.addFigure(hunterPos, std::make_unique<nofHunter>(hunterPos, curPlayer, hunter)).walkToGoal();
        world.getPlayer(curPlayer).increaseInventoryJob(Job::Hunter, 1);
    }

    void plantTrees(unsigned char type)
    {
        for(int i = 0; i < 30; ++i)
        {
            const MapPoint pt = world.makeMapPoint(hunterPos + Position(-7 + i % 10, 8 + i / 10));
            BOOST_TEST_REQUIRE(!world.getNode(pt).obj);
            world.setNO(pt, new noTree(pt, type, 3));
        }
        world.initAfterLoad();
    }

    /// GF at which the AI gave up the hunter or 0 if it is still there
    unsigned runUntilGivenUp(unsigned maxGFs)
    {
        const auto sub = world.getNotifications().subscribe<BuildingNote>([this](const BuildingNote& note) noexcept {
            if(note.type == BuildingNote::NoRessources && note.pos == hunterPos)
                ++numFailedHunts;
        });
        advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
        for(unsigned gf = 1; gf <= maxGFs; ++gf)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            // execute only the demolition of the hunter to keep its surroundings as they are
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            {
                if(dynamic_cast<gc::DestroyBuilding*>(gc.get()))
                    gc->execute(world, curPlayer);
            }
            if(!world.getSpecObj<nobUsual>(hunterPos))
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
    const MapPoint metalworksPos = world.makeMapPoint(hqPos + Position(4, 0));
    BOOST_TEST_REQUIRE(
      BuildingFactory::createBuilding(world, BuildingType::Metalworks, metalworksPos, curPlayer, Nation::Romans));

    const GamePlayer& player = world.getPlayer(curPlayer);
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    unsigned maxOrders = 0;
    // Without iron no tool is produced, so all orders stay open
    for(unsigned gf = 0; gf < 6000; gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
        unsigned orders = 0;
        for(const Tool tool : helpers::enumRange<Tool>())
            orders += player.getToolsOrdered(tool);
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
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    BOOST_TEST_REQUIRE(BuildingFactory::createBuilding(
      world, BuildingType::Metalworks, world.makeMapPoint(hqPos + Position(4, 0)), curPlayer, Nation::Romans));
    // The baker needs a rolling pin
    BOOST_TEST_REQUIRE(BuildingFactory::createBuilding(
      world, BuildingType::Bakery, world.makeMapPoint(hqPos + Position(-4, 0)), curPlayer, Nation::Romans));

    const GamePlayer& player = world.getPlayer(curPlayer);
    const auto isOrdered = [&](Tool tool) { return player.getToolsOrdered(tool) > 0; };
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 6000 && !isOrdered(Tool::Bow) && !isOrdered(Tool::Scythe); gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST(player.getToolsOrdered(Tool::Bow) >= 1u);
}

// Without foresters the woodcutters run out of trees, but the shovel used to be ordered nearly last
BOOST_FIXTURE_TEST_CASE(AdvancedAIOrdersShovelForMissingForester, BiggerWorldWithGCExecution)
{
    ggs.setSelection(AddonId::TOOL_ORDERING, 1);
    ggs.startWares = StartWares::Low;
    // Many other tools are missing too
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Saw] = 10;
    goods.goods[GoodType::Axe] = 10;
    goods.people[Job::Helper] = 100;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    for(const auto& [type, offset] :
        std::initializer_list<std::pair<BuildingType, Position>>{{BuildingType::Metalworks, {4, 0}},
                                                                 {BuildingType::Sawmill, {-4, 0}},
                                                                 {BuildingType::Woodcutter, {-3, 4}},
                                                                 {BuildingType::Woodcutter, {3, 4}}})
    {
        BOOST_TEST_REQUIRE(
          BuildingFactory::createBuilding(world, type, world.makeMapPoint(hqPos + offset), curPlayer, Nation::Romans));
    }
    const GamePlayer& player = world.getPlayer(curPlayer);
    const auto isAnyOrdered = [&]() {
        return helpers::containsIf(helpers::enumRange<Tool>(),
                                   [&](const Tool tool) { return player.getToolsOrdered(tool) > 0; });
    };
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 3000 && !isAnyOrdered(); gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST(player.getToolsOrdered(Tool::Shovel) > 0u);
}

// An idle carpenter can't tan, although both need a saw
BOOST_FIXTURE_TEST_CASE(AdvancedAIOrdersSawForEmptyTannery, BiggerWorldWithGCExecution)
{
    ggs.setSelection(AddonId::TOOL_ORDERING, 1);
    ggs.setSelection(AddonId::LEATHER, 1);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.people[Job::Helper] = 100;
    goods.people[Job::Carpenter] = 5;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    for(const auto& [type, offset] : std::initializer_list<std::pair<BuildingType, Position>>{
          {BuildingType::Metalworks, {4, 0}}, {BuildingType::Tannery, {-4, 0}}})
    {
        BOOST_TEST_REQUIRE(
          BuildingFactory::createBuilding(world, type, world.makeMapPoint(hqPos + offset), curPlayer, Nation::Romans));
    }
    const GamePlayer& player = world.getPlayer(curPlayer);
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 3000 && player.getToolsOrdered(Tool::Saw) == 0u; gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST(player.getToolsOrdered(Tool::Saw) > 0u);
}

// The metalworks picks orders at random, so the crucible for the next smelter may come very late while ore piles up
BOOST_FIXTURE_TEST_CASE(AdvancedAIPrefersCrucibleIfOreIsLeft, BiggerWorldWithGCExecution)
{
    ggs.setSelection(AddonId::TOOL_ORDERING, 1);
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    const GamePlayer& player = world.getPlayer(curPlayer);
    for(const int y : {-3, 3})
    {
        BuildingFactory::createBuilding(world, BuildingType::CoalMine, world.makeMapPoint(hqPos + Position(4, y)),
                                        curPlayer, Nation::Romans);
        BuildingFactory::createBuilding(world, BuildingType::IronMine, world.makeMapPoint(hqPos + Position(-4, y)),
                                        curPlayer, Nation::Romans);
    }
    // One smelter can be staffed, but two are wanted
    GoodsAndPeopleCounts goods;
    goods.people[Job::IronFounder] = 1;
    hq->addToInventory(goods, true);
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto getCruciblePriority = [&]() {
        for(unsigned gf = 0; gf < 2000; gf++)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
        }
        return static_cast<unsigned>(player.getToolPriority(Tool::Crucible));
    };
    BOOST_TEST(getCruciblePriority() == 0u);
    goods = GoodsAndPeopleCounts();
    goods.goods[GoodType::IronOre] = 20;
    goods.goods[GoodType::Coal] = 40;
    hq->addToInventory(goods, true);
    BOOST_TEST(getCruciblePriority() == 10u);
    goods = GoodsAndPeopleCounts();
    goods.people[Job::IronFounder] = 3;
    hq->addToInventory(goods, true);
    BOOST_TEST(getCruciblePriority() == 0u);
}

// The iron is kept for weapons if no tool is missing
BOOST_FIXTURE_TEST_CASE(AdvancedAIStopsMetalworksWithoutToolDemand, BiggerWorldWithGCExecution)
{
    ggs.setSelection(AddonId::TOOL_ORDERING, 1);
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    const MapPoint metalworksPos = world.makeMapPoint(hqPos + Position(4, 0));
    auto* metalworks = dynamic_cast<nobUsual*>(
      BuildingFactory::createBuilding(world, BuildingType::Metalworks, metalworksPos, curPlayer, Nation::Romans));
    BOOST_TEST_REQUIRE(metalworks);

    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto runUntilDisabledIs = [&](const bool disabled) {
        for(unsigned gf = 0; gf < 3000 && metalworks->isProductionDisabled() != disabled; gf++)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
        }
        return metalworks->isProductionDisabled() == disabled;
    };

    // Tools are missing at the start
    this->SetProductionEnabled(metalworksPos, false);
    BOOST_TEST(runUntilDisabledIs(false));

    GoodsAndPeopleCounts goods;
    for(const Tool tool : helpers::enumRange<Tool>())
        goods.goods[TOOL_TO_GOOD[tool]] = 50;
    hq->addToInventory(goods, true);
    BOOST_TEST(runUntilDisabledIs(true));
}

// Without miners there is neither iron nor gold, so the first iron is used for pickaxes
BOOST_FIXTURE_TEST_CASE(AdvancedAIPausesArmoryForFirstMiners, BiggerWorldWithGCExecution)
{
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    const MapPoint armoryPos = world.makeMapPoint(hqPos + Position(4, 0));
    const auto* armory = dynamic_cast<nobUsual*>(
      BuildingFactory::createBuilding(world, BuildingType::Armory, armoryPos, curPlayer, Nation::Romans));
    BOOST_TEST_REQUIRE(armory);
    const MapPoint metalworksPos = world.makeMapPoint(hqPos - Position(4, 0));
    BOOST_TEST_REQUIRE(
      BuildingFactory::createBuilding(world, BuildingType::Metalworks, metalworksPos, curPlayer, Nation::Romans));
    // Only pickaxes are missing
    GoodsAndPeopleCounts goods;
    for(const Tool tool : helpers::enumRange<Tool>())
        goods.goods[TOOL_TO_GOOD[tool]] = tool == Tool::PickAxe ? 0 : 50;
    hq->addToInventory(goods, true);

    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto runUntilDisabledIs = [&](const bool disabled) {
        for(unsigned gf = 0; gf < 3000 && armory->isProductionDisabled() != disabled; gf++)
        {
            em.executeNextGF();
            // Before that the armory also waits for other tools
            ai.runGF(em.getCurrentGF() + economyFirstGFs, true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
        }
        return armory->isProductionDisabled() == disabled;
    };
    BOOST_TEST(runUntilDisabledIs(true));

    // When there is only little ore, all of it would be used for tools
    const MapPoint minePos = world.makeMapPoint(hqPos + Position(0, 4));
    BOOST_TEST_REQUIRE(
      BuildingFactory::createBuilding(world, BuildingType::IronMine, minePos, curPlayer, Nation::Romans));
    world.getNodeWriteable(minePos).resources = Resource(ResourceType::Iron, 5);
    BOOST_TEST(runUntilDisabledIs(false));
    for(const MapPoint pt : world.getPointsInRadiusWithCenter(minePos, 3))
        world.getNodeWriteable(pt).resources = Resource(ResourceType::Iron, 15);
    BOOST_TEST(runUntilDisabledIs(true));

    GoodsAndPeopleCounts miners;
    miners.people[Job::Miner] = 10;
    hq->addToInventory(miners, true);
    BOOST_TEST(runUntilDisabledIs(false));
}

// More workplaces first yield more weapons later, but in the end the weapons are needed anyway
BOOST_FIXTURE_TEST_CASE(AdvancedAIGrowsEconomyBeforeWeapons, BiggerWorldWithGCExecution)
{
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    for(const Tool tool : helpers::enumRange<Tool>())
        goods.goods[TOOL_TO_GOOD[tool]] = 20;
    goods.people[Job::Helper] = 100;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    BOOST_TEST_REQUIRE(BuildingFactory::createBuilding(
      world, BuildingType::Ironsmelter, world.makeMapPoint(hqPos + Position(4, 0)), curPlayer, Nation::Romans));

    const BuildingRegister& blds = world.getPlayer(curPlayer).getBuildingRegister();
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    unsigned elapsedGFs = 0;
    const auto buildsArmory = [&]() {
        for(unsigned gf = 0; gf < 3000; gf++)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF() + elapsedGFs, true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
            if(containsBldType(blds.getBuildingSites(), BuildingType::Armory))
                return true;
        }
        return false;
    };
    for(const StartWares wares : {StartWares::Low, StartWares::VLow})
    {
        ggs.startWares = wares;
        BOOST_TEST(!buildsArmory());
        BOOST_TEST(!blds.getBuildingSites().empty());
    }
    elapsedGFs = economyFirstGFs;
    BOOST_TEST(buildsArmory());
}

namespace {
/// A player with material whose bakery is far away from the HQ
struct DistantBakeryFixture : BiggerWorldWithGCExecution
{
    const MapPoint bakeryPos;
    std::unique_ptr<AIPlayer> ai;

    DistantBakeryFixture() : bakeryPos(world.makeMapPoint(hqPos + Position(-8, 0)))
    {
        GoodsAndPeopleCounts goods;
        goods.goods[GoodType::Boards] = 200;
        goods.goods[GoodType::Stones] = 200;
        goods.people[Job::Helper] = 50;
        goods.people[Job::Builder] = 10;
        world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
        ai = AIFactory::create(AI::Info(AI::Type::Advanced, AI::Level::Hard), curPlayer, world);
    }
    std::vector<MapPoint> getWellSites() const
    {
        std::vector<MapPoint> result;
        const BuildingRegister& blds = world.getPlayer(curPlayer).getBuildingRegister();
        for(const noBuildingSite* site : blds.getBuildingSites())
            if(site->getBuildingType() == BuildingType::Well)
                result.push_back(site->getPos());
        return result;
    }
    template<class T_Condition>
    bool runUntil(unsigned maxGFs, T_Condition&& condition)
    {
        for(unsigned gf = 0; gf < maxGFs; ++gf)
        {
            em.executeNextGF();
            ai->runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai->fetchGameCommands())
                gc->execute(world, curPlayer);
            if(condition())
                return true;
        }
        return false; // LCOV_EXCL_LINE
    }
};
} // namespace

// Water has to be carried to all of its consumers
const std::array<BuildingType, 5> waterConsumers = {BuildingType::Bakery, BuildingType::Brewery, BuildingType::PigFarm,
                                                    BuildingType::DonkeyBreeder, BuildingType::Vineyard};
BOOST_DATA_TEST_CASE_F(DistantBakeryFixture, AdvancedAIBuildsWellNextToConsumer,
                       boost::unit_test::data::make(waterConsumers), consumer)
{
    BOOST_TEST_REQUIRE(BuildingFactory::createBuilding(world, consumer, bakeryPos, curPlayer, Nation::Romans));
    // The AI must not build on top of it
    world.recalcBQAroundPointBig(bakeryPos);
    BOOST_TEST_REQUIRE(runUntil(6000, [&] { return !getWellSites().empty(); }));
    const unsigned distance = world.calcDistance(getWellSites().front(), bakeryPos);
    BOOST_TEST(distance > 0u);
    BOOST_TEST(distance <= 4u);
}

// The bakery would have to wait for the first well, and it is going to be built near the farm
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsFirstWellBeforeConsumer, DistantBakeryFixture)
{
    const MapPoint farmPos = bakeryPos;
    BOOST_TEST_REQUIRE(BuildingFactory::createBuilding(world, BuildingType::Farm, farmPos, curPlayer, Nation::Romans));
    world.recalcBQAroundPointBig(farmPos);
    BOOST_TEST_REQUIRE(runUntil(6000, [&] { return !getWellSites().empty(); }));
    BOOST_TEST(world.calcDistance(getWellSites().front(), farmPos) <= 5u);
    const BuildingRegister& blds = world.getPlayer(curPlayer).getBuildingRegister();
    BOOST_TEST(!helpers::containsIf(blds.getBuildingSites(), [](const noBuildingSite* site) {
        return site->getBuildingType() == BuildingType::Bakery;
    }));
}

// Without any use for more water the wells only take away space
BOOST_FIXTURE_TEST_CASE(AdvancedAIGivesUpNeedlessWell, DistantBakeryFixture)
{
    const MapPoint nearPos = world.makeMapPoint(hqPos + Position(-8, 3));
    const MapPoint farPos = world.makeMapPoint(hqPos + Position(5, 0));
    BOOST_TEST_REQUIRE(
      BuildingFactory::createBuilding(world, BuildingType::Bakery, bakeryPos, curPlayer, Nation::Romans));
    for(const MapPoint pt : {nearPos, farPos})
        BOOST_TEST_REQUIRE(BuildingFactory::createBuilding(world, BuildingType::Well, pt, curPlayer, Nation::Romans));
    // Dry wells are always given up
    RTTR_FOREACH_PT(MapPoint, world.getSize())
        world.getNodeWriteable(pt).resources = Resource(ResourceType::Water, 7);
    for(const MapPoint pt : {bakeryPos, nearPos, farPos})
        world.recalcBQAroundPointBig(pt);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Water] = 100;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    BOOST_TEST(runUntil(6000, [&] { return !world.getSpecObj<nobUsual>(farPos); }));
    BOOST_TEST(world.getSpecObj<nobUsual>(nearPos));
}

// Wares nobody needs only block the roads to the warehouse
BOOST_FIXTURE_TEST_CASE(AdvancedAIPausesProducersOfSurplus, BiggerWorldWithGCExecution)
{
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    const MapPoint millPos = world.makeMapPoint(hqPos + Position(4, 0));
    const auto* mill = dynamic_cast<nobUsual*>(
      BuildingFactory::createBuilding(world, BuildingType::Mill, millPos, curPlayer, Nation::Romans));
    BOOST_TEST_REQUIRE(mill);

    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto runUntilDisabledIs = [&](const bool disabled) {
        for(unsigned gf = 0; gf < 3000 && mill->isProductionDisabled() != disabled; gf++)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
        }
        return mill->isProductionDisabled() == disabled;
    };
    this->SetProductionEnabled(millPos, false);
    BOOST_TEST(runUntilDisabledIs(false));

    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Flour] = 300;
    hq->addToInventory(goods, true);
    BOOST_TEST(runUntilDisabledIs(true));
    BOOST_TEST(world.getSpecObj<nobUsual>(millPos) == mill);
}

// One coin turns one private into a general. More coins only cost coal which is needed for weapons
BOOST_FIXTURE_TEST_CASE(AdvancedAIPausesMintWithMoreCoinsThanPrivates, BiggerWorldWithGCExecution)
{
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    const MapPoint mintPos = world.makeMapPoint(hqPos + Position(4, 0));
    const auto* mint = dynamic_cast<nobUsual*>(
      BuildingFactory::createBuilding(world, BuildingType::Mint, mintPos, curPlayer, Nation::Romans));
    BOOST_TEST_REQUIRE(mint);

    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto runUntilDisabledIs = [&](const bool disabled) {
        for(unsigned gf = 0; gf < 3000 && mint->isProductionDisabled() != disabled; gf++)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
        }
        return mint->isProductionDisabled() == disabled;
    };
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Coins] = 30;
    goods.people[Job::Private] = 40;
    hq->addToInventory(goods, true);
    this->SetProductionEnabled(mintPos, false);
    BOOST_TEST(runUntilDisabledIs(false));

    GoodsAndPeopleCounts coins;
    coins.goods[GoodType::Coins] = 100;
    hq->addToInventory(coins, true);
    BOOST_TEST(runUntilDisabledIs(true));
}

// A second road pays off if the wares have to wait at the flags of the first one, although it is not shorter
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsRoadAroundTrafficJam, BiggerWorldWithGCExecution)
{
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    BOOST_TEST_REQUIRE(BuildingFactory::createBuilding(
      world, BuildingType::Mill, world.makeMapPoint(hqPos + Position(6, 0)), curPlayer, Nation::Romans));
    const MapPoint hqFlagPos = world.getNeighbour(hqPos, Direction::SouthEast);
    std::vector<MapPoint> flagPositions;
    MapPoint flagPos = hqFlagPos;
    for(unsigned i = 0; i < 3; i++)
    {
        this->BuildRoad(flagPos, false, std::vector<Direction>(2, Direction::East));
        flagPos = world.makeMapPoint(flagPos + Position(2, 0));
        flagPositions.push_back(flagPos);
        BOOST_TEST_REQUIRE(world.getSpecObj<noFlag>(flagPos));
    }
    const auto countRoads = [&]() {
        return helpers::countIf(world.getSpecObj<noFlag>(hqFlagPos)->getRoutes(),
                                [](const RoadSegment* road) { return road != nullptr; });
    };
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto runAI = [&](const bool isJammed) {
        for(unsigned gf = 0; gf < 1500; gf++)
        {
            for(const MapPoint pt : flagPositions)
            {
                auto* flag = world.getSpecObj<noFlag>(pt);
                BOOST_TEST_REQUIRE(flag);
                while(isJammed && flag->hasSpaceForWare())
                {
                    auto ware = std::make_unique<Ware>(GoodType::Stones, hq, flag);
                    ware->waitAtFlag(*flag);
                    ware->recalcRoute();
                    flag->addWare(std::move(ware));
                    world.getPlayer(curPlayer).increaseInventoryWare(GoodType::Stones, 1);
                }
            }
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
        }
    };
    runAI(false);
    BOOST_TEST(countRoads() == 2u); // To the HQ and to the mill
    runAI(true);
    BOOST_TEST(countRoads() > 2u);
}

// The road to most of the workplaces gets the only donkey long before it is overloaded
BOOST_DATA_TEST_CASE_F(BiggerWorldWithGCExecution, AdvancedAIUpgradesMainRoadEarly,
                       boost::unit_test::data::make({true, false}), hasAddon)
{
    ggs.setSelection(AddonId::MANUAL_ROAD_ENLARGEMENT, hasAddon);
    PeopleCounts people{};
    people[Job::Helper] = 20;
    people[Job::PackDonkey] = 1;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(people, true);
    const auto addWorkplace = [&](const Position& offset) {
        BOOST_TEST_REQUIRE(BuildingFactory::createBuilding(
          world, BuildingType::Woodcutter, world.makeMapPoint(hqPos + offset), curPlayer, Nation::Romans));
    };
    // A single workplace in the west and 10 of them in the east
    const MapPoint hqFlagPos = world.getNeighbour(hqPos, Direction::SouthEast);
    addWorkplace(Position(-4, 0));
    this->BuildRoad(hqFlagPos, false, std::vector<Direction>(4, Direction::West));
    for(const int x : {2, 4, 6, 8})
    {
        addWorkplace(Position(x, 0));
        this->BuildRoad(world.makeMapPoint(hqFlagPos + Position(x - 2, 0)), false,
                        std::vector<Direction>(2, Direction::East));
    }
    for(const int x : {2, 4, 6})
    {
        for(const int y : {2, 4})
        {
            addWorkplace(Position(x, y));
            this->BuildRoad(world.makeMapPoint(hqFlagPos + Position(x, y - 2)), false,
                            {Direction::SouthEast, Direction::SouthWest});
        }
    }

    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 1500; gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST((world.getPointRoad(hqFlagPos, Direction::East) == PointRoad::Donkey) == hasAddon);
    BOOST_TEST((world.getPointRoad(hqFlagPos, Direction::West) == PointRoad::Normal));
}

// Iron ore is useless without coal, so the food goes to the coal mines if ore is piling up and vice versa
BOOST_FIXTURE_TEST_CASE(AdvancedAIFeedsCoalMinesIfOreIsLeft, BiggerWorldWithGCExecution)
{
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    const GamePlayer& player = world.getPlayer(curPlayer);
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto getFoodShare = [&](const BuildingType mine) {
        for(unsigned gf = 0; gf < 2000; gf++)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
        }
        VisualSettings settings;
        player.fillVisualSettings(settings);
        for(unsigned i = 0; i < distributionMap.size(); i++)
        {
            if(std::get<0>(distributionMap[i]) == GoodType::Fish && std::get<1>(distributionMap[i]) == mine)
                return static_cast<unsigned>(settings.distribution[i]);
        }
        return 0u; // LCOV_EXCL_LINE
    };
    BuildingFactory::createBuilding(world, BuildingType::CoalMine, world.makeMapPoint(hqPos + Position(4, 0)),
                                    curPlayer, Nation::Romans);
    BuildingFactory::createBuilding(world, BuildingType::IronMine, world.makeMapPoint(hqPos - Position(4, 0)),
                                    curPlayer, Nation::Romans);
    BOOST_TEST(getFoodShare(BuildingType::IronMine) == 10u);

    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::IronOre] = 20;
    hq->addToInventory(goods, true);
    BOOST_TEST(getFoodShare(BuildingType::IronMine) == 1u);
    BOOST_TEST(getFoodShare(BuildingType::CoalMine) == 10u);

    // The other way round for far more coal than needed for smelting the ore
    goods.goods[GoodType::IronOre] = 0;
    goods.goods[GoodType::Coal] = 200;
    hq->addToInventory(goods, true);
    BOOST_TEST(getFoodShare(BuildingType::IronMine) == 10u);
    BOOST_TEST(getFoodShare(BuildingType::CoalMine) == 1u);
}

// The first coins decide early fights, so a single gold mine must not get less food than each of several coal mines
BOOST_FIXTURE_TEST_CASE(AdvancedAIFeedsFirstGoldMine, BiggerWorldWithGCExecution)
{
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    const GamePlayer& player = world.getPlayer(curPlayer);
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto getFoodShare = [&](const BuildingType mine) {
        for(unsigned gf = 0; gf < 2000; gf++)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
        }
        VisualSettings settings;
        player.fillVisualSettings(settings);
        for(unsigned i = 0; i < distributionMap.size(); i++)
        {
            if(std::get<0>(distributionMap[i]) == GoodType::Fish && std::get<1>(distributionMap[i]) == mine)
                return static_cast<unsigned>(settings.distribution[i]);
        }
        return 0u; // LCOV_EXCL_LINE
    };
    for(const int y : {-3, 0, 3})
        BuildingFactory::createBuilding(world, BuildingType::CoalMine, world.makeMapPoint(hqPos + Position(4, y)),
                                        curPlayer, Nation::Romans);
    BuildingFactory::createBuilding(world, BuildingType::GoldMine, world.makeMapPoint(hqPos - Position(4, 0)),
                                    curPlayer, Nation::Romans);
    BOOST_TEST(getFoodShare(BuildingType::GoldMine) == 10u);
    BOOST_TEST(getFoodShare(BuildingType::CoalMine) == 10u);

    // There is no use for more gold if the coal for minting it is missing
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Gold] = 20;
    hq->addToInventory(goods, true);
    BOOST_TEST(getFoodShare(BuildingType::GoldMine) == 1u);
}

// Swords without beer never become soldiers, so the brewery gets the grain before the mills
BOOST_FIXTURE_TEST_CASE(AdvancedAIPrefersBreweryIfSwordsAreLeft, BiggerWorldWithGCExecution)
{
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    const GamePlayer& player = world.getPlayer(curPlayer);
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto getGrainShare = [&](const BuildingType consumer) {
        for(unsigned gf = 0; gf < 2000; gf++)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
        }
        VisualSettings settings;
        player.fillVisualSettings(settings);
        for(unsigned i = 0; i < distributionMap.size(); i++)
        {
            if(std::get<0>(distributionMap[i]) == GoodType::Grain && std::get<1>(distributionMap[i]) == consumer)
                return static_cast<unsigned>(settings.distribution[i]);
        }
        return 0u; // LCOV_EXCL_LINE
    };
    BOOST_TEST(getGrainShare(BuildingType::Brewery) < getGrainShare(BuildingType::Mill));

    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Sword] = 5;
    hq->addToInventory(goods, true);
    BOOST_TEST(getGrainShare(BuildingType::Brewery) > getGrainShare(BuildingType::Mill));
}

// Unused ore needs coal to become weapons, and coins only promote soldiers who already have weapons
BOOST_FIXTURE_TEST_CASE(AdvancedAIPrefersSmelterIfOreIsLeft, BiggerWorldWithGCExecution)
{
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    const GamePlayer& player = world.getPlayer(curPlayer);
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto getCoalShare = [&](const BuildingType consumer) {
        for(unsigned gf = 0; gf < 2000; gf++)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
        }
        VisualSettings settings;
        player.fillVisualSettings(settings);
        for(unsigned i = 0; i < distributionMap.size(); i++)
        {
            if(std::get<0>(distributionMap[i]) == GoodType::Coal && std::get<1>(distributionMap[i]) == consumer)
                return static_cast<unsigned>(settings.distribution[i]);
        }
        return 0u; // LCOV_EXCL_LINE
    };
    BOOST_TEST(getCoalShare(BuildingType::Ironsmelter) < getCoalShare(BuildingType::Mint));

    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::IronOre] = 40;
    hq->addToInventory(goods, true);
    // But early coins are valuable
    BOOST_TEST(getCoalShare(BuildingType::Ironsmelter) < getCoalShare(BuildingType::Mint));

    goods = GoodsAndPeopleCounts();
    goods.goods[GoodType::Coins] = 10;
    hq->addToInventory(goods, true);
    BOOST_TEST(getCoalShare(BuildingType::Ironsmelter) > getCoalShare(BuildingType::Mint));

    // With even more gold the coins are as important as the weapons
    goods = GoodsAndPeopleCounts();
    goods.goods[GoodType::Gold] = 80;
    hq->addToInventory(goods, true);
    BOOST_TEST(getCoalShare(BuildingType::Ironsmelter) < getCoalShare(BuildingType::Mint));
}

// Military buildings without soldiers don't gain any land
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsOnlyMilitaryItCanOccupy, LargeWorldWithGCExecution)
{
    constexpr unsigned numSoldiers = 3;
    GamePlayer& player = world.getPlayer(curPlayer);
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.goods[GoodType::Hammer] = 10;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    goods.people[Job::Planer] = 10;
    goods.people[Job::Private] = numSoldiers;
    hq->addToInventory(goods, true);

    const BuildingRegister& blds = player.getBuildingRegister();
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    unsigned maxMilitary = 0;
    for(unsigned gf = 0; gf < 15000; gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
        const auto numSites = helpers::countIf(blds.getBuildingSites(), [](const noBuildingSite* site) {
            return BuildingProperties::isMilitary(site->getBuildingType());
        });
        maxMilitary = std::max<unsigned>(maxMilitary, blds.getMilitaryBuildings().size() + numSites);
    }
    BOOST_TEST(maxMilitary >= numSoldiers);
    BOOST_TEST(maxMilitary <= numSoldiers + 2u);
}

// Without ore there are no new soldiers, so the existing ones have to move on to claim more land
BOOST_FIXTURE_TEST_CASE(AdvancedAIMovesSoldiersToTheBorder, LargeWorldWithGCExecution)
{
    constexpr unsigned numSoldiers = 8;
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 400;
    goods.goods[GoodType::Stones] = 400;
    goods.goods[GoodType::Hammer] = 10;
    goods.people[Job::Helper] = 100;
    goods.people[Job::Builder] = 15;
    goods.people[Job::Planer] = 15;
    goods.people[Job::Private] = numSoldiers;
    hq->addToInventory(goods, true);

    const BuildingRegister& blds = world.getPlayer(curPlayer).getBuildingRegister();
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    std::set<unsigned> occupied;
    for(unsigned gf = 0; gf < 40000; gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
        for(const nobMilitary* bld : blds.getMilitaryBuildings())
        {
            if(!bld->isNewBuilt())
                occupied.insert(world.getIdx(bld->getPos()));
        }
    }
    BOOST_TEST(occupied.size() > numSoldiers);
    // Every remaining building must still be connected to the HQ
    std::vector<const noBaseBuilding*> remaining(blds.getMilitaryBuildings().begin(),
                                                 blds.getMilitaryBuildings().end());
    for(const BuildingType type : helpers::enumRange<BuildingType>())
    {
        if(BuildingProperties::isUsual(type))
            remaining.insert(remaining.end(), blds.getBuildings(type).begin(), blds.getBuildings(type).end());
    }
    BOOST_TEST_REQUIRE(!remaining.empty());
    for(const noBaseBuilding* bld : remaining)
        BOOST_TEST(world.getPlayer(curPlayer).findWarehouse(*bld, FW::NoCondition(), false, false) != nullptr);
}

// The game ignores orders for military buildings next to others, even if those are only planned yet
BOOST_FIXTURE_TEST_CASE(AdvancedAIOrdersOnlyAllowedMilitaryBuildings, LargeWorldWithGCExecution)
{
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    goods.people[Job::Private] = 50;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);

    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    unsigned numOrders = 0, numRefused = 0;
    for(unsigned gf = 0; gf < 10000; gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
        {
            if(dynamic_cast<const gc::SetBuildingSite*>(gc.get()))
            {
                Serializer ser;
                gc->serialize(ser);
                helpers::popEnum<gc::GCType>(ser);
                const auto pt = helpers::popPoint<MapPoint>(ser);
                if(BuildingProperties::isMilitary(helpers::popEnum<BuildingType>(ser)))
                {
                    ++numOrders;
                    numRefused += world.isMilitaryBuildingNearNode(pt, curPlayer) ? 1u : 0u;
                }
            }
            gc->execute(world, curPlayer);
        }
    }
    BOOST_TEST(numOrders > 5u);
    BOOST_TEST(numRefused == 0u);
}

// The best place is often next to a site which is still under construction. Waiting for it costs a lot of land
BOOST_FIXTURE_TEST_CASE(AdvancedAIExpandsInOtherDirectionsWhileBuilding, LargeWorldWithGCExecution)
{
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Stones] = 200;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    goods.people[Job::Planer] = 10;
    goods.people[Job::Private] = 50;
    hq->addToInventory(goods, true);

    const BuildingRegister& buildings = world.getPlayer(curPlayer).getBuildingRegister();
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 5000; gf++)
    {
        // Always some boards, but not many
        const unsigned boards = hq->getNumRealWares(GoodType::Boards);
        if(gf % 100 == 0 && boards < 30)
        {
            GoodsAndPeopleCounts newBoards;
            newBoards.goods[GoodType::Boards] = 30 - boards;
            hq->addToInventory(newBoards, true);
        }
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST(buildings.getMilitaryBuildings().size() > 5u);
}

// Often there is no space left at the border, but buildings behind it can reach new land too
BOOST_FIXTURE_TEST_CASE(AdvancedAIExpandsFromBehindTheBorder, LargeWorldWithGCExecution)
{
    // Leave only the places next to the HQ
    for(const MapPoint& pt : world.getPointsInRadius(hqPos, HQ_RADIUS))
    {
        if(world.calcDistance(pt, hqPos) > 6)
            world.setNO(pt, new noGranite(GraniteType::One, 5));
    }
    world.initAfterLoad();
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    goods.people[Job::Private] = 50;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);

    const BuildingRegister& buildings = world.getPlayer(curPlayer).getBuildingRegister();
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 10000 && buildings.getMilitaryBuildings().empty(); gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST(!buildings.getMilitaryBuildings().empty());
}

// A second warehouse is no replacement for the connection to the goods in the first one
BOOST_FIXTURE_TEST_CASE(AdvancedAIKeepsWarehousesConnected, LargeWorldWithGCExecution)
{
    const auto mountain = world.getDescription().terrain.find(
      [](const TerrainDesc& desc) { return desc.kind == TerrainKind::Mountain && desc.is(ETerrain::Mineable); });
    BOOST_TEST_REQUIRE(!!mountain);
    for(const MapPoint& pt : world.getPointsInRadiusWithCenter(world.makeMapPoint(hqPos + Position(17, 0)), 4))
    {
        world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = mountain;
        world.setResource(pt, Resource(ResourceType::Coal, 7));
    }
    world.initAfterLoad();
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    GoodsAndPeopleCounts goods;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Private] = 1; // One is kept as reserve
    hq->addToInventory(goods, true);

    const auto addBuilding = [&](BuildingType type, MapPoint pos) {
        BuildingFactory::createBuilding(world, type, pos, curPlayer, Nation::Romans);
    };
    const auto addMannedBarracks = [&](MapPoint pos) {
        addBuilding(BuildingType::Barracks, pos);
        auto* bld = world.getSpecObj<nobMilitary>(pos);
        world.getPlayer(curPlayer).increaseInventoryJob(Job::Private, 1);
        world.addFigure(pos, std::make_unique<nofPassiveSoldier>(pos, curPlayer, bld, bld, 0)).walkToGoal();
    };
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto isManned = [&](MapPoint pos) {
        const auto* bld = world.getSpecObj<nobMilitary>(pos);
        return bld && !bld->isNewBuilt();
    };
    const auto runUntilManned = [&](MapPoint pos, unsigned maxGFs) {
        for(unsigned gf = 0; gf < maxGFs && !isManned(pos); gf++)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
        }
    };
    // Only the barracks in the middle holds the land between both warehouses
    const MapPoint middlePos = world.makeMapPoint(hqPos - Position(8, 0));
    const MapPoint outerPos = world.makeMapPoint(hqPos - Position(19, 0));
    const MapPoint storehousePos = world.makeMapPoint(hqPos - Position(15, 0));
    addMannedBarracks(middlePos);
    this->BuildRoad(hq->getFlagPos(), false, std::vector<Direction>(8, Direction::West));
    addBuilding(BuildingType::Storehouse, storehousePos);
    this->BuildRoad(world.getNeighbour(middlePos, Direction::SouthEast), false,
                    std::vector<Direction>(7, Direction::West));
    addMannedBarracks(outerPos);

    const MapPoint orePos = world.makeMapPoint(hqPos + Position(8, 0));
    addBuilding(BuildingType::Barracks, orePos);
    this->BuildRoad(hq->getFlagPos(), false, std::vector<Direction>(8, Direction::East));
    runUntilManned(orePos, 10000);
    BOOST_TEST(isManned(middlePos));
    const auto* storehouse = world.getSpecObj<nobBaseWarehouse>(storehousePos);
    BOOST_TEST_REQUIRE(storehouse);
    BOOST_TEST((world.findHumanPathOnRoads(*storehouse, *hq) != RoadPathDirection::None));
}

// Capturing land can destroy the only road to a building site
BOOST_FIXTURE_TEST_CASE(AdvancedAIReconnectsBuildingSites, LargeWorldWithGCExecution)
{
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    GoodsAndPeopleCounts goods;
    goods.people[Job::Helper] = 50;
    hq->addToInventory(goods, true);
    const MapPoint sitePos = world.makeMapPoint(hqPos + Position(6, 0));
    this->SetBuildingSite(sitePos, BuildingType::Armory);
    const auto* site = world.getSpecObj<noBuildingSite>(sitePos);
    BOOST_TEST_REQUIRE(site);
    BOOST_TEST_REQUIRE(!world.getPlayer(curPlayer).findWarehouse(*site, FW::NoCondition(), false, false));

    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 5000; gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST_REQUIRE(world.getSpecObj<noBuildingSite>(sitePos));
    BOOST_TEST(world.getPlayer(curPlayer).findWarehouse(*world.getSpecObj<noBuildingSite>(sitePos), FW::NoCondition(),
                                                        false, false)
               == hq);
}

// Losing a workplace is better than never getting any ore and hence no soldiers
BOOST_FIXTURE_TEST_CASE(AdvancedAIMovesLastSoldierTowardsOre, LargeWorldWithGCExecution)
{
    const auto mountain = world.getDescription().terrain.find(
      [](const TerrainDesc& desc) { return desc.kind == TerrainKind::Mountain && desc.is(ETerrain::Mineable); });
    BOOST_TEST_REQUIRE(!!mountain);
    for(const MapPoint& pt : world.getPointsInRadiusWithCenter(world.makeMapPoint(hqPos + Position(17, 0)), 4))
    {
        world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = mountain;
        world.setResource(pt, Resource(ResourceType::Coal, 7));
    }
    world.initAfterLoad();
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    GoodsAndPeopleCounts goods;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Private] = 2; // One is kept as reserve
    hq->addToInventory(goods, true);

    const auto addBuilding = [&](BuildingType type, MapPoint pos) {
        BuildingFactory::createBuilding(world, type, pos, curPlayer, Nation::Romans);
    };
    const MapPoint hqFlagPos = hq->getFlagPos();
    const MapPoint inlandPos = world.makeMapPoint(hqPos - Position(8, 0));
    const MapPoint orePos = world.makeMapPoint(hqPos + Position(8, 0));
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto isManned = [&](MapPoint pos) {
        const auto* bld = world.getSpecObj<nobMilitary>(pos);
        return bld && !bld->isNewBuilt();
    };
    const auto runUntilManned = [&](MapPoint pos, unsigned maxGFs) {
        for(unsigned gf = 0; gf < maxGFs && !isManned(pos); gf++)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
        }
    };
    addBuilding(BuildingType::Barracks, inlandPos);
    this->BuildRoad(hqFlagPos, false, std::vector<Direction>(8, Direction::West));
    runUntilManned(inlandPos, 3000);
    BOOST_TEST_REQUIRE(isManned(inlandPos));
    // This stands on land only the barracks holds
    addBuilding(BuildingType::Woodcutter, world.makeMapPoint(hqPos - Position(13, 0)));

    addBuilding(BuildingType::Barracks, orePos);
    this->BuildRoad(hqFlagPos, false, std::vector<Direction>(8, Direction::East));
    runUntilManned(orePos, 10000);
    BOOST_TEST(isManned(orePos));
    BOOST_TEST(!world.getSpecObj<nobMilitary>(inlandPos));
}

namespace {
// Coal is only in reach of an unmanned barracks east of the HQ
struct UnmannedBarracksAtOreFixture : LargeWorldWithGCExecution2P
{
    const MapPoint inlandPos = world.makeMapPoint(hqPos - Position(8, 0));
    const MapPoint orePos = world.makeMapPoint(hqPos + Position(8, 0));

    UnmannedBarracksAtOreFixture()
    {
        addCoal(world.makeMapPoint(hqPos + Position(17, 0)), 4, 7);
        GoodsAndPeopleCounts goods;
        goods.people[Job::Helper] = 50;
        goods.people[Job::Private] = 1; // Kept as reserve
        world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    }

    void addCoal(MapPoint center, unsigned radius, uint8_t amount)
    {
        const auto mountain = world.getDescription().terrain.find(
          [](const TerrainDesc& desc) { return desc.kind == TerrainKind::Mountain && desc.is(ETerrain::Mineable); });
        BOOST_TEST_REQUIRE(!!mountain);
        for(const MapPoint& pt : world.getPointsInRadiusWithCenter(center, radius))
            world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = mountain;
        // The outer nodes are next to other terrain
        for(const MapPoint& pt : world.getPointsInRadiusWithCenter(center, amount < 7 ? 0 : radius))
            world.setResource(pt, Resource(ResourceType::Coal, amount));
        world.initAfterLoad();
    }

    void addMannedBarracks(MapPoint pos, unsigned char owner, unsigned numSoldiers)
    {
        BuildingFactory::createBuilding(world, BuildingType::Barracks, pos, owner, Nation::Romans);
        auto* bld = world.getSpecObj<nobMilitary>(pos);
        for(unsigned i = 0; i < numSoldiers; i++)
        {
            world.getPlayer(owner).increaseInventoryJob(Job::Private, 1);
            world.addFigure(pos, std::make_unique<nofPassiveSoldier>(pos, owner, bld, bld, 0)).walkToGoal();
        }
    }

    bool isManned(MapPoint pos) const
    {
        const auto* bld = world.getSpecObj<nobMilitary>(pos);
        return bld && !bld->isNewBuilt();
    }

    void buildBarracksAtOre()
    {
        BuildingFactory::createBuilding(world, BuildingType::Barracks, orePos, curPlayer, Nation::Romans);
        this->BuildRoad(world.getSpecObj<nobBaseWarehouse>(hqPos)->getFlagPos(), false,
                        std::vector<Direction>(8, Direction::East));
        advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
        for(unsigned gf = 0; gf < 10000 && !isManned(orePos); gf++)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
        }
    }
};
} // namespace

// Too little ore for a mine must not keep the AI from claiming a better deposit
BOOST_FIXTURE_TEST_CASE(AdvancedAIIgnoresPoorOre, UnmannedBarracksAtOreFixture)
{
    addCoal(world.makeMapPoint(hqPos + Position(0, 5)), 2, 2);
    addMannedBarracks(inlandPos, curPlayer, 1);
    this->BuildRoad(world.getSpecObj<nobBaseWarehouse>(hqPos)->getFlagPos(), false,
                    std::vector<Direction>(8, Direction::West));
    // Demolishing the barracks is only worth it for ore as this stands on its land
    BuildingFactory::createBuilding(world, BuildingType::Woodcutter, world.makeMapPoint(hqPos - Position(13, 0)),
                                    curPlayer, Nation::Romans);
    buildBarracksAtOre();
    BOOST_TEST(isManned(orePos));
}

// Soldiers at the border can't leave without a road to a warehouse
BOOST_FIXTURE_TEST_CASE(AdvancedAISendsSpareSoldiersToOre, UnmannedBarracksAtOreFixture)
{
    addMannedBarracks(inlandPos, curPlayer, 2);
    addMannedBarracks(world.makeMapPoint(hqPos - Position(24, 0)), curPlayer + 1, 1);
    BOOST_TEST_REQUIRE((world.getSpecObj<nobMilitary>(inlandPos)->getFrontierDistance() == FrontierDistance::Near));
    buildBarracksAtOre();
    BOOST_TEST(isManned(orePos));
    BOOST_TEST_REQUIRE(isManned(inlandPos));
    BOOST_TEST(world.getSpecObj<nobMilitary>(inlandPos)->getNumTroops() == 1u);
}

// Without spare miners unused coal is worthless if the iron ore is missing
BOOST_FIXTURE_TEST_CASE(AdvancedAIGivesUpCoalMineForIron, LargeWorldWithGCExecution)
{
    constexpr unsigned numCoalMines = 3;
    // Mountain with iron ore next to the HQ
    const auto mountain = world.getDescription().terrain.find(
      [](const TerrainDesc& desc) { return desc.kind == TerrainKind::Mountain && desc.is(ETerrain::Mineable); });
    BOOST_TEST_REQUIRE(!!mountain);
    for(const MapPoint& pt : world.getPointsInRadiusWithCenter(world.makeMapPoint(hqPos - Position(6, 0)), 3))
    {
        world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = mountain;
        world.setResource(pt, Resource(ResourceType::Iron, 7));
    }
    world.initAfterLoad();
    for(unsigned i = 0; i < numCoalMines; i++)
    {
        const MapPoint pos = world.makeMapPoint(hqPos + Position(4, -4 + 4 * static_cast<int>(i)));
        BuildingFactory::createBuilding(world, BuildingType::CoalMine, pos, curPlayer, Nation::Romans);
    }
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.goods[GoodType::Coal] = 10;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    goods.people[Job::Planer] = 10;
    goods.people[Job::Miner] = numCoalMines;
    hq->addToInventory(goods, true);

    const BuildingRegister& blds = world.getPlayer(curPlayer).getBuildingRegister();
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto run = [&](unsigned numGFs) {
        for(unsigned gf = 0; gf < numGFs; gf++)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
        }
    };
    run(2000);
    BOOST_TEST(blds.getBuildings(BuildingType::CoalMine).size() == numCoalMines);

    // Coal stuck on the roads can't be used
    world.getPlayer(curPlayer).increaseInventoryWare(GoodType::Coal, 50);
    run(1000);
    BOOST_TEST(blds.getBuildings(BuildingType::CoalMine).size() == numCoalMines);

    GoodsAndPeopleCounts coal;
    coal.goods[GoodType::Coal] = 50;
    hq->addToInventory(coal, true);
    run(1000);
    BOOST_TEST(blds.getBuildings(BuildingType::CoalMine).size() == numCoalMines - 1u);
}

// Without a miner for the iron there will never be a pickaxe for another miner
BOOST_FIXTURE_TEST_CASE(AdvancedAIGivesUpGoldMineForUnstaffedIronMine, LargeWorldWithGCExecution)
{
    const auto addMine = [&](BuildingType type, Position offset) {
        return static_cast<nobUsual*>(
          BuildingFactory::createBuilding(world, type, world.makeMapPoint(hqPos + offset), curPlayer, Nation::Romans));
    };
    std::vector<const nobUsual*> otherMines;
    for(const int y : {-6, -2})
        otherMines.push_back(addMine(BuildingType::CoalMine, Position(4, y)));
    for(const int y : {2, 6})
        otherMines.push_back(addMine(BuildingType::GoldMine, Position(4, y)));
    world.initAfterLoad();
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    goods.people[Job::Planer] = 10;
    goods.people[Job::Miner] = 4;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);

    const BuildingRegister& blds = world.getPlayer(curPlayer).getBuildingRegister();
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto runUntil = [&](unsigned maxGFs, const auto& condition) {
        for(unsigned gf = 0; gf < maxGFs && !condition(); gf++)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
        }
        return condition();
    };
    BOOST_TEST_REQUIRE(runUntil(3000, [&] {
        return std::all_of(otherMines.begin(), otherMines.end(),
                           [](const nobUsual* mine) { return mine->hasWorker(); });
    }));
    const nobUsual* ironMine = addMine(BuildingType::IronMine, Position(-5, 0));
    BOOST_TEST(runUntil(10000, [&] { return ironMine->hasWorker(); }));
    BOOST_TEST(blds.getBuildings(BuildingType::GoldMine).size() == 1u);
    BOOST_TEST(blds.getBuildings(BuildingType::CoalMine).size() == 2u);
}

namespace {
struct IronForSoldiersFixture : LargeWorldWithGCExecution
{
    /// Are tools made although there are too few soldiers?
    bool makesTools(const unsigned numBoards, const unsigned numUnusedIron = 0)
    {
        const auto addBuilding = [&](BuildingType type, Position offset) {
            const MapPoint pos = world.makeMapPoint(hqPos + offset);
            auto* bld = BuildingFactory::createBuilding(world, type, pos, curPlayer, Nation::Romans);
            world.recalcBQAroundPointBig(pos);
            return bld;
        };
        addBuilding(BuildingType::Barracks, Position(-8, 0));
        addBuilding(BuildingType::Armory, Position(4, -4));
        const auto* metalworks = static_cast<nobUsual*>(addBuilding(BuildingType::Metalworks, Position(4, 4)));
        world.initAfterLoad();
        GoodsAndPeopleCounts goods;
        goods.goods[GoodType::Boards] = numBoards;
        goods.goods[GoodType::Stones] = 100;
        goods.goods[GoodType::Fish] = 100;
        goods.goods[GoodType::Beer] = 20;
        goods.people[Job::Helper] = 50;
        goods.people[Job::Miner] = 10;
        goods.people[Job::IronFounder] = goods.people[Job::Minter] = 5;
        goods.people[Job::Stonemason] = 5;
        goods.goods[GoodType::Tongs] = 5;
        goods.goods[GoodType::Iron] = goods.goods[GoodType::Coal] = numUnusedIron;
        world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
        advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
        for(unsigned gf = 0; gf < 1000; gf++)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
        }
        return !metalworks->isProductionDisabled();
    }
};
} // namespace

// More axes and scythes are useless if there is nobody to occupy new land
BOOST_FIXTURE_TEST_CASE(AdvancedAIKeepsIronForSoldiers, IronForSoldiersFixture)
{
    BOOST_TEST(!makesTools(500));
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIMakesToolsIfBoardsAreScarce, IronForSoldiersFixture)
{
    BOOST_TEST(makesTools(5));
}

// The iron is not needed for weapons right now, but new armories need a hammer
BOOST_FIXTURE_TEST_CASE(AdvancedAIMakesToolsIfIronIsUnused, IronForSoldiersFixture)
{
    BOOST_TEST(makesTools(500, 60));
}

// Unused coal is worth less than the first coins: Without them soldiers never get promoted
BOOST_FIXTURE_TEST_CASE(AdvancedAIGivesUpCoalMineForGold, LargeWorldWithGCExecution)
{
    constexpr unsigned numCoalMines = 4;
    const auto mountain = world.getDescription().terrain.find(
      [](const TerrainDesc& desc) { return desc.kind == TerrainKind::Mountain && desc.is(ETerrain::Mineable); });
    BOOST_TEST_REQUIRE(!!mountain);
    for(const MapPoint& pt : world.getPointsInRadiusWithCenter(world.makeMapPoint(hqPos - Position(6, 0)), 3))
    {
        world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = mountain;
        world.setResource(pt, Resource(ResourceType::Gold, 7));
    }
    world.initAfterLoad();
    const auto addMine = [&](BuildingType type, Position offset) {
        BuildingFactory::createBuilding(world, type, world.makeMapPoint(hqPos + offset), curPlayer, Nation::Romans);
    };
    for(unsigned i = 0; i < numCoalMines; i++)
        addMine(BuildingType::CoalMine, Position(4, -6 + 4 * static_cast<int>(i)));
    addMine(BuildingType::IronMine, Position(0, 6));
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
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
    hq->addToInventory(goods, true);

    const BuildingRegister& blds = world.getPlayer(curPlayer).getBuildingRegister();
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 15000 && blds.getBuildings(BuildingType::GoldMine).empty(); gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST(blds.getBuildings(BuildingType::GoldMine).size() == 1u);
    BOOST_TEST(blds.getBuildings(BuildingType::CoalMine).size() == numCoalMines - 1u);
    BOOST_TEST(blds.getBuildings(BuildingType::IronMine).size() == 1u);
}

// If the mints take all crucibles, no iron smelter can ever work, so there will never be iron for new ones
BOOST_FIXTURE_TEST_CASE(AdvancedAIKeepsCruciblesForIron, LargeWorldWithGCExecution)
{
    constexpr unsigned numCrucibles = 4;
    for(unsigned i = 0; i < numCrucibles; i++)
    {
        BuildingFactory::createBuilding(world, BuildingType::GoldMine,
                                        world.makeMapPoint(hqPos + Position(4, -6 + 4 * static_cast<int>(i))),
                                        curPlayer, Nation::Romans);
    }
    world.initAfterLoad();
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.goods[GoodType::Gold] = 60;
    goods.goods[GoodType::Coal] = 60;
    goods.goods[GoodType::Crucible] = numCrucibles;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    goods.people[Job::Planer] = 10;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);

    const GamePlayer& player = world.getPlayer(curPlayer);
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 20000; gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST(player.getBuildingRegister().getBuildings(BuildingType::Mint).size() == 2u);
    BOOST_TEST(player.getInventory()[GoodType::Crucible] == numCrucibles - 2u);
}

// Even a large stock of gold is used up at some point, then only the mines count
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsNoMoreMintsThanGoldMines, LargeWorldWithGCExecution)
{
    BuildingFactory::createBuilding(world, BuildingType::GoldMine, world.makeMapPoint(hqPos + Position(4, 0)),
                                    curPlayer, Nation::Romans);
    world.initAfterLoad();
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.goods[GoodType::Gold] = 60;
    goods.goods[GoodType::Coal] = 60;
    goods.goods[GoodType::Crucible] = 6;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    goods.people[Job::Planer] = 10;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);

    const auto& mints = world.getPlayer(curPlayer).getBuildingRegister().getBuildings(BuildingType::Mint);
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 20000 && mints.size() < 2u; gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST(mints.size() == 1u);
}

// Mints without coal don't get faster by building more of them, even with a lot of gold
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsNoMoreMintsIfTheyAreIdle, LargeWorldWithGCExecution)
{
    for(const int y : {0, 4})
    {
        BuildingFactory::createBuilding(world, BuildingType::GoldMine, world.makeMapPoint(hqPos + Position(4, y)),
                                        curPlayer, Nation::Romans);
        BuildingFactory::createBuilding(world, BuildingType::Mint, world.makeMapPoint(hqPos + Position(-4, y)),
                                        curPlayer, Nation::Romans);
    }
    world.initAfterLoad();
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.goods[GoodType::Gold] = 60;
    goods.goods[GoodType::Crucible] = 6;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    goods.people[Job::Planer] = 10;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);

    const BuildingRegister& blds = world.getPlayer(curPlayer).getBuildingRegister();
    BOOST_TEST_REQUIRE(blds.getBuildings(BuildingType::Mint).size() == 2u);
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    bool plansMint = false;
    for(unsigned gf = 0; gf < 10000 && !plansMint; gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
        plansMint = helpers::containsIf(blds.getBuildingSites(), [](const noBuildingSite* site) {
            return site->getBuildingType() == BuildingType::Mint;
        });
    }
    BOOST_TEST(!plansMint);
}

// A well supplied gold mine keeps one mint busy, so a second one must not wait for unused gold
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsOneMintPerGoldMine, LargeWorldWithGCExecution)
{
    for(const int y : {0, 4})
        BuildingFactory::createBuilding(world, BuildingType::GoldMine, world.makeMapPoint(hqPos + Position(4, y)),
                                        curPlayer, Nation::Romans);
    world.initAfterLoad();
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.goods[GoodType::Coal] = 60;
    goods.goods[GoodType::Crucible] = 2;
    goods.people[Job::IronFounder] = 1;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    goods.people[Job::Planer] = 10;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);

    const auto& mints = world.getPlayer(curPlayer).getBuildingRegister().getBuildings(BuildingType::Mint);
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 20000 && mints.size() < 2u; gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST(mints.size() == 2u);
}

namespace {
struct FirstGoldMineFixture : LargeWorldWithGCExecution
{
    const MapPoint spot = world.makeMapPoint(hqPos - Position(5, 0));

    /// A mountain around the spot with rocks on all points in the radius around it except for the given ones
    void addMountain(unsigned rockRadius, const std::vector<MapPoint>& freePoints);
    /// Does the AI build a gold mine soon if it has everything it needs?
    bool buildsGoldMine();
};

void FirstGoldMineFixture::addMountain(const unsigned rockRadius, const std::vector<MapPoint>& freePoints)
{
    const auto mountain = world.getDescription().terrain.find(
      [](const TerrainDesc& desc) { return desc.kind == TerrainKind::Mountain && desc.is(ETerrain::Mineable); });
    BOOST_TEST_REQUIRE(!!mountain);
    for(const MapPoint& pt : world.getPointsInRadiusWithCenter(spot, 3))
        world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = mountain;
    for(const MapPoint& pt : world.getPointsInRadiusWithCenter(spot, rockRadius))
    {
        if(!helpers::contains(freePoints, pt))
            world.setNO(pt, new noStaticObject(pt, 500));
    }
    world.initAfterLoad();
}

bool FirstGoldMineFixture::buildsGoldMine()
{
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.goods[GoodType::Coal] = 60;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    goods.people[Job::Planer] = 10;
    goods.people[Job::Miner] = 8;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);

    const auto& goldMines = world.getPlayer(curPlayer).getBuildingRegister().getBuildings(BuildingType::GoldMine);
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 10000 && goldMines.empty(); gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    return !goldMines.empty();
}
} // namespace

// Miners dig around the mine too, so it doesn't have to stand on the gold
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsGoldMineBesideGold, FirstGoldMineFixture)
{
    addMountain(1, {});
    for(const MapPoint& pt : world.getPointsInRadiusWithCenter(spot, 1))
    {
        world.setResource(pt, Resource(ResourceType::Gold, 7));
        BOOST_TEST_REQUIRE(world.getBQ(pt, curPlayer) != BuildingQuality::Mine);
    }
    BOOST_TEST(buildsGoldMine());
}

// The flag of the mine is already there, and there is no room for another road from it
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsGoldMineAtFlagOfRoad, FirstGoldMineFixture)
{
    const MapPoint flag = world.getNeighbour(spot, Direction::SouthEast);
    std::vector<MapPoint> freePoints = {spot};
    for(int x = -3; x <= 3; x++)
        freePoints.push_back(world.makeMapPoint(flag + Position(x, 0)));
    addMountain(2, freePoints);
    // The road leads on to another building, so it is still needed
    BuildingFactory::createBuilding(world, BuildingType::Woodcutter, world.makeMapPoint(spot - Position(3, 0)),
                                    curPlayer, Nation::Romans);
    world.SetFlag(flag, curPlayer);
    world.BuildRoad(curPlayer, false, flag, std::vector<Direction>(5, Direction::East));
    world.BuildRoad(curPlayer, false, flag, std::vector<Direction>(3, Direction::West));
    for(const Direction dir : {Direction::East, Direction::West})
        BOOST_TEST_REQUIRE(world.getPointRoad(flag, dir) != PointRoad::None);
    world.setResource(spot, Resource(ResourceType::Gold, 15));
    BOOST_TEST_REQUIRE(world.getBQ(spot, curPlayer) == BuildingQuality::Mine);
    BOOST_TEST(buildsGoldMine());
}

namespace {
struct NextGoldMineFixture : LargeWorldWithGCExecution
{
    /// There is one gold mine, space for more and everything needed to build them
    std::size_t countGoldMines(bool withMint);
};

std::size_t NextGoldMineFixture::countGoldMines(const bool withMint)
{
    const auto mountain = world.getDescription().terrain.find(
      [](const TerrainDesc& desc) { return desc.kind == TerrainKind::Mountain && desc.is(ETerrain::Mineable); });
    BOOST_TEST_REQUIRE(!!mountain);
    const auto addOre = [&](Position offset, ResourceType ore) {
        for(const MapPoint& pt : world.getPointsInRadiusWithCenter(world.makeMapPoint(hqPos + offset), 2))
        {
            world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = mountain;
            world.setResource(pt, Resource(ore, 7));
        }
    };
    addOre(Position(-6, 0), ResourceType::Gold);
    addOre(Position(0, -7), ResourceType::Coal);
    addOre(Position(0, 7), ResourceType::Iron);
    world.initAfterLoad();
    const auto addBuilding = [&](BuildingType type, Position offset) {
        const MapPoint pos = world.makeMapPoint(hqPos + offset);
        BuildingFactory::createBuilding(world, type, pos, curPlayer, Nation::Romans);
        world.recalcBQAroundPointBig(pos);
    };
    for(const int y : {-6, -4, -2, 0, 2})
        addBuilding(BuildingType::CoalMine, Position(7, y));
    addBuilding(BuildingType::IronMine, Position(7, 4));
    addBuilding(BuildingType::GoldMine, Position(7, 6));
    if(withMint)
        addBuilding(BuildingType::Mint, Position(-4, -4));
    // So many military buildings make further mines of each kind worthwhile
    for(const int x : {-12, -9, 10})
    {
        for(const int y : {-8, -4, 0, 4, 8})
            addBuilding(BuildingType::Barracks, Position(x, y));
    }
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.goods[GoodType::Coal] = 20;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    goods.people[Job::Planer] = 10;
    goods.people[Job::Miner] = 8;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);

    const auto& goldMines = world.getPlayer(curPlayer).getBuildingRegister().getBuildings(BuildingType::GoldMine);
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 15000 && goldMines.size() < 2u; gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    return goldMines.size();
}
} // namespace

// Coal and iron mines are planned first and would take every new miner, so there would never be a second gold mine
BOOST_FIXTURE_TEST_CASE(AdvancedAIKeepsMinerForNextGoldMine, NextGoldMineFixture)
{
    BOOST_TEST(countGoldMines(true) == 2u);
}

// Without a mint the gold is useless and the boards are missing for military buildings
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsMintBeforeNextGoldMine, NextGoldMineFixture)
{
    BOOST_TEST(countGoldMines(false) == 1u);
}

// With only two crucibles one has to be enough for the iron, otherwise the gold would wait far too long for a mint
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsFirstMintWithFewCrucibles, LargeWorldWithGCExecution)
{
    BuildingFactory::createBuilding(world, BuildingType::GoldMine, world.makeMapPoint(hqPos + Position(4, 0)),
                                    curPlayer, Nation::Romans);
    BuildingFactory::createBuilding(world, BuildingType::GoldMine, world.makeMapPoint(hqPos + Position(4, 4)),
                                    curPlayer, Nation::Romans);
    world.initAfterLoad();
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.goods[GoodType::Gold] = 60;
    goods.goods[GoodType::Coal] = 60;
    goods.goods[GoodType::Crucible] = 2;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    goods.people[Job::Planer] = 10;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);

    const GamePlayer& player = world.getPlayer(curPlayer);
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 20000; gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST(player.getBuildingRegister().getBuildings(BuildingType::Mint).size() == 1u);
    BOOST_TEST(player.getInventory()[GoodType::Crucible] == 1u);
}

// The only spot from which a military building reaches the iron is blocked by trees, but there is much space elsewhere
BOOST_FIXTURE_TEST_CASE(AdvancedAIClearsSiteAtFirstIron, LargeWorldWithGCExecution)
{
    const auto mountain = world.getDescription().terrain.find(
      [](const TerrainDesc& desc) { return desc.kind == TerrainKind::Mountain && desc.is(ETerrain::Mineable); });
    BOOST_TEST_REQUIRE(!!mountain);
    const MapPoint sitePos = world.makeMapPoint(hqPos - Position(7, 0));
    const MapPoint ironPos = world.makeMapPoint(hqPos - Position(14, 0));
    for(const MapPoint& pt : world.getPointsInRadiusWithCenter(ironPos, 13))
    {
        if(world.calcDistance(pt, sitePos) > 2 && world.calcDistance(pt, hqPos) > 4)
            world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = mountain;
    }
    const std::vector<MapPoint> ironFields = world.getPointsInRadiusWithCenter(ironPos, 2);
    for(const MapPoint& pt : ironFields)
        world.setResource(pt, Resource(ResourceType::Iron, 7));
    for(const MapPoint& pt : world.getPointsInRadiusWithCenter(sitePos, 3))
        world.setNO(pt, new noTree(pt, 0, 3));
    world.initAfterLoad();
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    goods.people[Job::Planer] = 10;
    goods.people[Job::Private] = 30;
    goods.people[Job::Woodcutter] = 4;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);

    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto hasIron = [&] {
        return helpers::countIf(ironFields, [&](const MapPoint pt) { return world.getNode(pt).owner == curPlayer + 1; })
               >= 6;
    };
    constexpr unsigned maxGFs = 14000;
    for(unsigned gf = 0; gf < maxGFs && !hasIron(); gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST(hasIron());
}

// Without iron there are neither tools nor weapons, so the first iron mine gets scarce boards before anything else
struct IronDepositFixture : LargeWorldWithGCExecution
{
    BuildingType buildFirstSite(const unsigned ironRadius, const uint8_t ironPerPoint)
    {
        const auto mountain = world.getDescription().terrain.find(
          [](const TerrainDesc& desc) { return desc.kind == TerrainKind::Mountain && desc.is(ETerrain::Mineable); });
        BOOST_TEST_REQUIRE(!!mountain);
        const MapPoint deposit = world.makeMapPoint(hqPos - Position(6, 0));
        for(const MapPoint& pt : world.getPointsInRadiusWithCenter(deposit, 3))
            world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = mountain;
        for(const MapPoint& pt : world.getPointsInRadiusWithCenter(deposit, ironRadius))
            world.setResource(pt, Resource(ResourceType::Iron, ironPerPoint));
        world.initAfterLoad();
        auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
        BOOST_TEST_REQUIRE(hq);
        GoodsAndPeopleCounts goods;
        goods.goods[GoodType::Stones] = 100;
        goods.people[Job::Helper] = 50;
        goods.people[Job::Builder] = 10;
        goods.people[Job::Planer] = 10;
        goods.people[Job::Miner] = 2;
        hq->addToInventory(goods, true);

        const auto& sites = world.getPlayer(curPlayer).getBuildingRegister().getBuildingSites();
        advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
        for(unsigned gf = 0; gf < 1000 && sites.empty(); gf++)
        {
            // Boards arrive one by one, so a cheaper building could always be started before there are enough for a
            // mine
            if(gf % 50 == 0)
            {
                GoodsAndPeopleCounts board;
                board.goods[GoodType::Boards] = 1;
                hq->addToInventory(board, true);
            }
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
        }
        BOOST_TEST_REQUIRE(!sites.empty());
        return sites.front()->getBuildingType();
    }
};

BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsFirstIronMineEarly, IronDepositFixture)
{
    BOOST_TEST(buildFirstSite(3, 7) == BuildingType::IronMine);
}

// Without any mine the smithies stand still, so even a rest is worth one
BOOST_FIXTURE_TEST_CASE(AdvancedAIMinesRestOfIronWithoutOtherMine, IronDepositFixture)
{
    BOOST_TEST(buildFirstSite(1, 1) == BuildingType::IronMine);
}

struct GoldLandFixture : LargeWorldWithGCExecution
{
    std::vector<MapPoint> goldFields;

    /// Create a small gold mountain in this distance to the left (or right if negative) of the HQ
    void addGold(int distance)
    {
        const auto mountain = world.getDescription().terrain.find(
          [](const TerrainDesc& desc) { return desc.kind == TerrainKind::Mountain && desc.is(ETerrain::Mineable); });
        BOOST_TEST_REQUIRE(!!mountain);
        goldFields = world.getPointsInRadiusWithCenter(world.makeMapPoint(hqPos - Position(distance, 0)), 2);
        for(const MapPoint& pt : goldFields)
        {
            world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = mountain;
            world.setResource(pt, Resource(ResourceType::Gold, 7));
        }
        world.initAfterLoad();
        auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
        BOOST_TEST_REQUIRE(hq);
        GoodsAndPeopleCounts goods;
        goods.goods[GoodType::Boards] = 200;
        goods.goods[GoodType::Stones] = 200;
        goods.people[Job::Helper] = 50;
        goods.people[Job::Builder] = 10;
        goods.people[Job::Planer] = 10;
        goods.people[Job::Private] = 30;
        hq->addToInventory(goods, true);
        // Coins are only useful once weapons can be made
        for(const auto& mine : {std::make_pair(BuildingType::CoalMine, -6), std::make_pair(BuildingType::IronMine, 6)})
        {
            const MapPoint pos = world.makeMapPoint(hqPos + Position(0, mine.second));
            BuildingFactory::createBuilding(world, mine.first, pos, curPlayer, Nation::Romans);
            world.recalcBQAroundPointBig(pos);
        }
    }
    /// Let the AI play until the condition is met
    template<typename Condition>
    void playUntil(unsigned maxGF, Condition isDone)
    {
        advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
        for(unsigned gf = 0; gf < maxGF && !isDone(); gf++)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
        }
    }
};

// Without gold on the own land the closest gold is claimed first, even right next to another military building
BOOST_FIXTURE_TEST_CASE(AdvancedAIClaimsClosestGoldFirst, GoldLandFixture)
{
    addGold(18);
    auto* barracks = static_cast<nobMilitary*>(BuildingFactory::createBuilding(
      world, BuildingType::Barracks, world.makeMapPoint(hqPos - Position(7, 0)), curPlayer, Nation::Romans));
    world.getPlayer(curPlayer).increaseInventoryJob(Job::Private, 1);
    auto& soldier = world.addFigure(
      barracks->getPos(), std::make_unique<nofPassiveSoldier>(barracks->getPos(), curPlayer, barracks, barracks, 0));
    soldier.walkToGoal();
    world.recalcBQAroundPointBig(barracks->getPos());

    const auto ownsGold = [&] {
        return helpers::containsIf(goldFields,
                                   [&](const MapPoint& pt) { return world.getNode(pt).owner == curPlayer + 1; });
    };
    BOOST_TEST_REQUIRE(!ownsGold());
    playUntil(5500, ownsGold);
    BOOST_TEST(ownsGold());
}

// If no single military building can reach the gold, the first one after the opening still leads towards it
BOOST_FIXTURE_TEST_CASE(AdvancedAIApproachesDistantGold, GoldLandFixture)
{
    addGold(-24);
    const auto& sites = world.getPlayer(curPlayer).getBuildingRegister().getBuildingSites();
    std::vector<MapPoint> militarySites;
    playUntil(1000, [&] {
        militarySites.clear();
        for(const noBuildingSite* site : sites)
        {
            if(BuildingProperties::isMilitary(site->getBuildingType()))
                militarySites.push_back(site->getPos());
        }
        return militarySites.size() >= 2;
    });
    BOOST_TEST_REQUIRE(militarySites.size() >= 2u);
    // The very first one is part of the opening
    BOOST_TEST(world.calcDistance(militarySites[1], goldFields.front()) + 5
               <= world.calcDistance(hqPos, goldFields.front()));
}

struct FarmlandFixture : LargeWorldWithGCExecution
{
    unsigned countRoadPoints(MapPoint farmPos) const
    {
        const auto points = world.getPointsInRadius(farmPos, 2);
        return static_cast<unsigned>(
          std::count_if(points.begin(), points.end(), [&](MapPoint pt) { return world.isOnRoad(pt); }));
    }
    void play(unsigned numGF)
    {
        advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
        for(unsigned gf = 0; gf < numGF; gf++)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
        }
    }
};

// Roads across the fields of a farm reduce its harvest
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsRoadsAroundFarmland, FarmlandFixture)
{
    // The straight road between the woodcutter and the HQ would cross the fields
    const MapPoint farmPos = world.makeMapPoint(hqPos + Position(7, 0));
    const MapPoint woodcutterPos = world.makeMapPoint(hqPos + Position(11, 0));
    BuildingFactory::createBuilding(world, BuildingType::Farm, farmPos, curPlayer, Nation::Romans);
    BuildingFactory::createBuilding(world, BuildingType::Woodcutter, woodcutterPos, curPlayer, Nation::Romans);
    world.recalcBQAroundPointBig(farmPos);
    world.recalcBQAroundPointBig(woodcutterPos);
    play(1000);
    BOOST_TEST(world.isOnRoad(world.getNeighbour(woodcutterPos, Direction::SouthEast)));
    BOOST_TEST(world.isOnRoad(world.getNeighbour(farmPos, Direction::SouthEast)));
    // The farm itself needs a flag and one more point to leave its fields
    BOOST_TEST(countRoadPoints(farmPos) <= 2u);
}

// Coal without iron ore is useless, so more coal mines would only take miners and food
BOOST_FIXTURE_TEST_CASE(AdvancedAIPlansCoalForReachableIron, LargeWorldWithGCExecution)
{
    const auto mountain = world.getDescription().terrain.find(
      [](const TerrainDesc& desc) { return desc.kind == TerrainKind::Mountain && desc.is(ETerrain::Mineable); });
    BOOST_TEST_REQUIRE(!!mountain);
    for(const MapPoint& pt : world.getPointsInRadiusWithCenter(world.makeMapPoint(hqPos - Position(6, 0)), 4))
    {
        world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = mountain;
        world.setResource(pt, Resource(ResourceType::Coal, 7));
    }
    world.initAfterLoad();
    // The more military buildings the more iron mines are wanted
    for(int i = 0; i < 6; i++)
    {
        const MapPoint pos = world.makeMapPoint(hqPos + Position(4 * (i / 2), i % 2 == 0 ? -6 : 6));
        BuildingFactory::createBuilding(world, BuildingType::Barracks, pos, curPlayer, Nation::Romans);
        world.recalcBQAroundPointBig(pos);
    }
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    goods.people[Job::Planer] = 10;
    goods.people[Job::Miner] = 10;
    hq->addToInventory(goods, true);

    const BuildingRegister& blds = world.getPlayer(curPlayer).getBuildingRegister();
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    unsigned numCoalMines = 0;
    for(unsigned gf = 0; gf < 5000 && numCoalMines <= 2; gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
        const auto& sites = blds.getBuildingSites();
        numCoalMines = blds.getBuildings(BuildingType::CoalMine).size()
                       + std::count_if(sites.begin(), sites.end(), [](const noBuildingSite* site) {
                             return site->getBuildingType() == BuildingType::CoalMine;
                         });
    }
    BOOST_TEST(numCoalMines == 2u);
}

// Next to mountains there are only a few places for military buildings, so workshops must not take the last one
BOOST_FIXTURE_TEST_CASE(AdvancedAIKeepsSpotsForMilitary, LargeWorldWithGCExecution)
{
    const auto mountain = world.getDescription().terrain.find(
      [](const TerrainDesc& desc) { return desc.kind == TerrainKind::Mountain && desc.is(ETerrain::Mineable); });
    BOOST_TEST_REQUIRE(!!mountain);
    // Leave some space around the HQ and at two places close to the border
    const std::array<MapPoint, 2> borderSpots{world.makeMapPoint(hqPos - Position(7, 0)),
                                              world.makeMapPoint(hqPos + Position(7, 0))};
    for(const MapPoint& pt : world.getPointsInRadiusWithCenter(hqPos, 9))
    {
        const bool atBorder =
          helpers::containsIf(borderSpots, [&](const MapPoint spot) { return world.calcDistance(pt, spot) <= 2; });
        if(world.calcDistance(pt, hqPos) > 2 && !atBorder)
            world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = mountain;
    }
    world.initAfterLoad();
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    GoodsAndPeopleCounts goods;
    // Not enough for everything at once, so the second military building has to wait
    goods.goods[GoodType::Boards] = 12;
    goods.goods[GoodType::Stones] = 200;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    goods.people[Job::Planer] = 10;
    goods.people[Job::Private] = 20;
    goods.people[Job::Carpenter] = 2;
    goods.people[Job::Woodcutter] = 4;
    goods.people[Job::Forester] = 2;
    goods.people[Job::Stonemason] = 2;
    hq->addToInventory(goods, true);

    const BuildingRegister& blds = world.getPlayer(curPlayer).getBuildingRegister();
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto isMilitaryAt = [&](const MapPoint spot) {
        const auto& sites = blds.getBuildingSites();
        const auto& military = blds.getMilitaryBuildings();
        return helpers::containsIf(sites,
                                   [&](const noBuildingSite* site) {
                                       return BuildingProperties::isMilitary(site->getBuildingType())
                                              && world.calcDistance(site->getPos(), spot) <= 2;
                                   })
               || helpers::containsIf(
                 military, [&](const nobMilitary* bld) { return world.calcDistance(bld->getPos(), spot) <= 2; });
    };
    const auto numMilitarySpots = [&]() { return std::count_if(borderSpots.begin(), borderSpots.end(), isMilitaryAt); };
    for(unsigned gf = 0; gf < 6000 && numMilitarySpots() < 2; gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST(numMilitarySpots() == 2);
}

// Without a place for a smelter or a mint nobody needs coal and iron ore, so the boards are better spent on expansion
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsMinesOnlyWithSpaceForTheirUsers, LargeWorldWithGCExecution)
{
    const auto mountain = world.getDescription().terrain.find(
      [](const TerrainDesc& desc) { return desc.kind == TerrainKind::Mountain && desc.is(ETerrain::Mineable); });
    BOOST_TEST_REQUIRE(!!mountain);
    // Mountains everywhere except for a few places next to the HQ
    RTTR_FOREACH_PT(MapPoint, world.getSize())
    {
        const auto distance = world.calcDistance(pt, hqPos);
        if(distance > 2)
            world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = mountain;
        if(distance > 3 && distance < 9)
            world.setResource(pt, Resource(pt.x % 2 ? ResourceType::Coal : ResourceType::Iron, 7));
    }
    world.initAfterLoad();
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    goods.people[Job::Planer] = 10;
    goods.people[Job::Miner] = 10;
    goods.people[Job::Carpenter] = 2;
    goods.people[Job::Woodcutter] = 4;
    hq->addToInventory(goods, true);
    BOOST_TEST_REQUIRE(BuildingFactory::createBuilding(
      world, BuildingType::Well, world.makeMapPoint(hqPos + Position(2, 0)), curPlayer, Nation::Romans));

    const BuildingRegister& blds = world.getPlayer(curPlayer).getBuildingRegister();
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto countAll = [&](const BuildingType bt) {
        const auto& sites = blds.getBuildingSites();
        return blds.getBuildings(bt).size()
               + std::count_if(sites.begin(), sites.end(),
                               [bt](const noBuildingSite* site) { return site->getBuildingType() == bt; });
    };
    for(unsigned gf = 0; gf < 3000; gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST_REQUIRE(countAll(BuildingType::Ironsmelter) == 0u);
    // The first ones are placed at the very beginning when there is still some space
    BOOST_TEST(countAll(BuildingType::CoalMine) <= 1u);
    BOOST_TEST(countAll(BuildingType::IronMine) <= 1u);
}

// Coins are worth more than a bit more land, so with enough gold the first mint may take a place kept for the military
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsFirstMintOnSpotForMilitary, LargeWorldWithGCExecution)
{
    const auto mountain = world.getDescription().terrain.find(
      [](const TerrainDesc& desc) { return desc.kind == TerrainKind::Mountain && desc.is(ETerrain::Mineable); });
    BOOST_TEST_REQUIRE(!!mountain);
    // Mountains around the HQ except for a single place close to the border, which is too small for two buildings
    const MapPoint freeSpot = world.makeMapPoint(hqPos + Position(7, 0));
    for(const MapPoint& pt : world.getPointsInRadiusWithCenter(hqPos, 10))
    {
        if(world.calcDistance(pt, hqPos) > 1 && world.calcDistance(pt, freeSpot) > 1)
            world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = mountain;
    }
    world.initAfterLoad();
    for(const Position offset : {Position(-6, -4), Position(-7, 0), Position(-6, 4), Position(-2, -6), Position(-2, 6)})
    {
        BuildingFactory::createBuilding(world, BuildingType::Barracks, world.makeMapPoint(hqPos + offset), curPlayer,
                                        Nation::Romans);
    }
    BuildingFactory::createBuilding(world, BuildingType::GoldMine, world.makeMapPoint(hqPos - Position(4, 0)),
                                    curPlayer, Nation::Romans);
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.goods[GoodType::Coal] = 20;
    goods.goods[GoodType::Gold] = 20;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    goods.people[Job::Planer] = 10;
    goods.people[Job::Private] = 20;
    goods.people[Job::IronFounder] = 2; // Otherwise the crucibles are kept for them
    goods.people[Job::Minter] = 1;
    hq->addToInventory(goods, true);

    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto isMintAtSpot = [&]() {
        const auto& sites = world.getPlayer(curPlayer).getBuildingRegister().getBuildingSites();
        return helpers::containsIf(sites, [&](const noBuildingSite* site) {
            return site->getBuildingType() == BuildingType::Mint && world.calcDistance(site->getPos(), freeSpot) <= 1;
        });
    };
    for(unsigned gf = 0; gf < 6000 && !isMintAtSpot(); gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST(isMintAtSpot());
}

// Swords without beer never become soldiers, so one of the armories has to give way to the first brewery
BOOST_FIXTURE_TEST_CASE(AdvancedAIGivesUpArmoryForBrewery, LargeWorldWithGCExecution)
{
    const std::array<MapPoint, 2> armorySpots{world.makeMapPoint(hqPos + Position(4, 0)),
                                              world.makeMapPoint(hqPos - Position(4, 0))};
    for(const MapPoint spot : armorySpots)
        BuildingFactory::createBuilding(world, BuildingType::Armory, spot, curPlayer, Nation::Romans);
    for(const Position offset : {Position(-6, -6), Position(0, -6), Position(6, -6)})
    {
        BuildingFactory::createBuilding(world, BuildingType::Farm, world.makeMapPoint(hqPos + offset), curPlayer,
                                        Nation::Romans);
    }
    BuildingFactory::createBuilding(world, BuildingType::Ironsmelter, world.makeMapPoint(hqPos + Position(-3, 5)),
                                    curPlayer, Nation::Romans);
    BuildingFactory::createBuilding(world, BuildingType::Well, world.makeMapPoint(hqPos + Position(3, 5)), curPlayer,
                                    Nation::Romans);
    const auto mountain = world.getDescription().terrain.find(
      [](const TerrainDesc& desc) { return desc.kind == TerrainKind::Mountain && desc.is(ETerrain::Mineable); });
    BOOST_TEST_REQUIRE(!!mountain);
    // Apart from the HQ and the armories there is no place for another building
    RTTR_FOREACH_PT(MapPoint, world.getSize())
    {
        const bool atArmory =
          helpers::containsIf(armorySpots, [&](const MapPoint spot) { return world.calcDistance(pt, spot) <= 1; });
        if(world.calcDistance(pt, hqPos) > 1 && !atArmory)
            world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = mountain;
    }
    world.initAfterLoad();
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.goods[GoodType::Sword] = 20;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    goods.people[Job::Planer] = 10;
    goods.people[Job::Brewer] = 1;
    hq->addToInventory(goods, true);

    const BuildingRegister& blds = world.getPlayer(curPlayer).getBuildingRegister();
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto& armories = blds.getBuildings(BuildingType::Armory);
    for(unsigned gf = 0; gf < 6000 && armories.size() == 2u; gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF() + economyFirstGFs, true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST(armories.size() == 1u);
}

namespace {
/// Two sawmills and no place for another workplace
struct NoWorkplaceFixture : LargeWorldWithGCExecution
{
    const std::array<MapPoint, 2> sawmillSpots{world.makeMapPoint(hqPos + Position(4, 0)),
                                               world.makeMapPoint(hqPos - Position(4, 0))};

    /// Return true if one of the sawmills gives way to a building of this type
    bool givesUpSawmillFor(BuildingType bt, BuildingType supplier, const GoodsAndPeopleCounts& goods);
};

bool NoWorkplaceFixture::givesUpSawmillFor(const BuildingType bt, const BuildingType supplier,
                                           const GoodsAndPeopleCounts& goods)
{
    for(const MapPoint spot : sawmillSpots)
        BuildingFactory::createBuilding(world, BuildingType::Sawmill, spot, curPlayer, Nation::Romans);
    BuildingFactory::createBuilding(world, supplier, world.makeMapPoint(hqPos + Position(-3, 5)), curPlayer,
                                    Nation::Romans);
    const auto mountain = world.getDescription().terrain.find(
      [](const TerrainDesc& desc) { return desc.kind == TerrainKind::Mountain && desc.is(ETerrain::Mineable); });
    BOOST_TEST_REQUIRE(!!mountain);
    RTTR_FOREACH_PT(MapPoint, world.getSize())
    {
        const bool atSawmill =
          helpers::containsIf(sawmillSpots, [&](const MapPoint spot) { return world.calcDistance(pt, spot) <= 1; });
        if(world.calcDistance(pt, hqPos) > 1 && !atSawmill)
            world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = mountain;
    }
    world.initAfterLoad();
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);

    const BuildingRegister& blds = world.getPlayer(curPlayer).getBuildingRegister();
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto isStarted = [&] {
        return helpers::containsIf(blds.getBuildingSites(),
                                   [bt](const noBuildingSite* site) { return site->getBuildingType() == bt; });
    };
    for(unsigned gf = 0; gf < 12000 && !isStarted(); gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF() + economyFirstGFs, true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    return isStarted() && blds.getBuildings(BuildingType::Sawmill).size() == 1u;
}
} // namespace

// If there is no place for the first sawmill, wood is useless and more trees only block the places left
BOOST_FIXTURE_TEST_CASE(AdvancedAIPausesForestersWithoutSawmill, LargeWorldWithGCExecution)
{
    for(const Position offset : {Position(-4, 0), Position(4, 0), Position(0, 5)})
        BOOST_TEST_REQUIRE(BuildingFactory::createBuilding(
          world, BuildingType::Woodcutter, world.makeMapPoint(hqPos + offset), curPlayer, Nation::Romans));
    const auto* forester = static_cast<nobUsual*>(BuildingFactory::createBuilding(
      world, BuildingType::Forester, world.makeMapPoint(hqPos + Position(-3, 5)), curPlayer, Nation::Romans));
    BOOST_TEST_REQUIRE(forester);
    // Only huts fit
    RTTR_FOREACH_PT(MapPoint, world.getSize())
    {
        if(world.calcDistance(pt, hqPos) > 2)
            world.getNodeWriteable(pt).altitude = 10 + (pt.x % 2) * 3;
    }
    world.initAfterLoad();
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.goods[GoodType::Wood] = 10;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    hq->addToInventory(goods, true);

    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto run = [&](const unsigned numGFs) {
        for(unsigned gf = 0; gf < numGFs; gf++)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
        }
    };
    run(6000);
    BOOST_TEST(!forester->isProductionDisabled());
    GoodsAndPeopleCounts wood;
    wood.goods[GoodType::Wood] = 100;
    hq->addToInventory(wood, true);
    run(2000);
    BOOST_TEST(forester->isProductionDisabled());
}

// Coins and weapons are worth more than a second sawmill
BOOST_FIXTURE_TEST_CASE(AdvancedAIGivesUpSawmillForMint, NoWorkplaceFixture)
{
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.goods[GoodType::Coal] = 20;
    goods.goods[GoodType::Gold] = 20;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    goods.people[Job::Planer] = 10;
    goods.people[Job::IronFounder] = 2; // Otherwise the crucibles are kept for them
    goods.people[Job::Minter] = 1;
    BOOST_TEST(givesUpSawmillFor(BuildingType::Mint, BuildingType::GoldMine, goods));
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIGivesUpSawmillForArmory, NoWorkplaceFixture)
{
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.goods[GoodType::Coal] = 20;
    goods.goods[GoodType::Iron] = 20;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    goods.people[Job::Planer] = 10;
    goods.people[Job::Armorer] = 1;
    BOOST_TEST(givesUpSawmillFor(BuildingType::Armory, BuildingType::Ironsmelter, goods));
}

struct FirstBreweryFixture : LargeWorldWithGCExecution
{
    /// Returns how many other workplaces the AI starts before its first brewery
    unsigned countWorkplacesBeforeBrewery(unsigned numSmelters);
};

unsigned FirstBreweryFixture::countWorkplacesBeforeBrewery(const unsigned numSmelters)
{
    const auto addBuilding = [&](const BuildingType type, const Position offset) {
        BuildingFactory::createBuilding(world, type, world.makeMapPoint(hqPos + offset), curPlayer, Nation::Romans);
    };
    addBuilding(BuildingType::Armory, Position(4, 0));
    addBuilding(BuildingType::Farm, Position(-6, -6));
    addBuilding(BuildingType::Farm, Position(0, -6));
    addBuilding(BuildingType::Well, Position(3, 5));
    for(unsigned i = 0; i < numSmelters; i++)
        addBuilding(BuildingType::Ironsmelter, Position(-3 - 4 * static_cast<int>(i), 5));
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.goods[GoodType::Hammer] = 10;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    goods.people[Job::Planer] = 10;
    goods.people[Job::Brewer] = 1;
    hq->addToInventory(goods, true);

    const BuildingRegister& blds = world.getPlayer(curPlayer).getBuildingRegister();
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    std::set<unsigned> others;
    for(unsigned gf = 0; gf < 12000; gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF() + economyFirstGFs, true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
        for(const noBuildingSite* site : blds.getBuildingSites())
        {
            if(site->getBuildingType() == BuildingType::Brewery)
                return others.size();
            if(BuildingProperties::isUsual(site->getBuildingType()))
                others.insert(world.getIdx(site->getPos()));
        }
    }
    return UINT_MAX; // LCOV_EXCL_LINE
}

// The first iron needs the boards more than the brewery does
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsOtherWorkplacesBeforeBreweryWithOneSmelter, FirstBreweryFixture)
{
    BOOST_TEST(countWorkplacesBeforeBrewery(1) > 0u);
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsBreweryFirstWithTwoSmelters, FirstBreweryFixture)
{
    BOOST_TEST(countWorkplacesBeforeBrewery(2) == 0u);
}

struct TwoMinersFixture : LargeWorldWithGCExecution
{
    /// The miners work in a coal mine and the given one, so the first iron mine lacks one
    void checkGivesUpForIron(BuildingType otherMine);
};

void TwoMinersFixture::checkGivesUpForIron(const BuildingType otherMine)
{
    const auto mountain = world.getDescription().terrain.find(
      [](const TerrainDesc& desc) { return desc.kind == TerrainKind::Mountain && desc.is(ETerrain::Mineable); });
    BOOST_TEST_REQUIRE(!!mountain);
    for(const MapPoint& pt : world.getPointsInRadiusWithCenter(world.makeMapPoint(hqPos - Position(6, 0)), 3))
    {
        world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = mountain;
        world.setResource(pt, Resource(ResourceType::Iron, 7));
    }
    world.initAfterLoad();
    BuildingFactory::createBuilding(world, BuildingType::CoalMine, world.makeMapPoint(hqPos + Position(4, -4)),
                                    curPlayer, Nation::Romans);
    BuildingFactory::createBuilding(world, otherMine, world.makeMapPoint(hqPos + Position(4, 4)), curPlayer,
                                    Nation::Romans);
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    goods.people[Job::Planer] = 10;
    goods.people[Job::Miner] = 2;
    hq->addToInventory(goods, true);

    const BuildingRegister& blds = world.getPlayer(curPlayer).getBuildingRegister();
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 15000 && blds.getBuildings(BuildingType::IronMine).empty(); gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST(blds.getBuildings(BuildingType::IronMine).size() == 1u);
    BOOST_TEST(blds.getBuildings(BuildingType::CoalMine).size() == 1u);
    BOOST_TEST(blds.getBuildings(otherMine).empty());
}

// With only two miners a granite mine must not take the one needed for the first weapons
BOOST_FIXTURE_TEST_CASE(AdvancedAIGivesUpGraniteMineForIron, TwoMinersFixture)
{
    checkGivesUpForIron(BuildingType::GraniteMine);
}

// Same for a gold mine: Without tools for more miners it would block coal or iron until it is exhausted
BOOST_FIXTURE_TEST_CASE(AdvancedAIGivesUpGoldMineForIron, TwoMinersFixture)
{
    checkGivesUpForIron(BuildingType::GoldMine);
}

// The iron is often claimed much later than the coal. If both miners work in coal mines by then, no tools can be made
BOOST_FIXTURE_TEST_CASE(AdvancedAIKeepsMinerForIron, LargeWorldWithGCExecution)
{
    const auto mountain = world.getDescription().terrain.find(
      [](const TerrainDesc& desc) { return desc.kind == TerrainKind::Mountain && desc.is(ETerrain::Mineable); });
    BOOST_TEST_REQUIRE(!!mountain);
    const auto addMountain = [&](const Position& offset, ResourceType resource) {
        for(const MapPoint& pt : world.getPointsInRadiusWithCenter(world.makeMapPoint(hqPos + offset), 3))
        {
            world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = mountain;
            world.setResource(pt, Resource(resource, 7));
        }
    };
    addMountain(Position(-6, 0), ResourceType::Coal);
    // Too far away to be claimed soon
    addMountain(Position(28, 0), ResourceType::Iron);
    world.initAfterLoad();
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    goods.people[Job::Planer] = 10;
    goods.people[Job::Miner] = 2;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);

    const BuildingRegister& blds = world.getPlayer(curPlayer).getBuildingRegister();
    const auto countCoalMines = [&] {
        const auto& sites = blds.getBuildingSites();
        return blds.getBuildings(BuildingType::CoalMine).size()
               + std::count_if(sites.begin(), sites.end(), [](const noBuildingSite* site) {
                     return site->getBuildingType() == BuildingType::CoalMine;
                 });
    };
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    std::size_t maxCoalMines = 0;
    for(unsigned gf = 0; gf < 12000; gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
        maxCoalMines = std::max<std::size_t>(maxCoalMines, countCoalMines());
    }
    BOOST_TEST(maxCoalMines == 1u);
}

// Military buildings nobody can occupy must not keep the AI from building one next to the ore it needs for weapons
BOOST_FIXTURE_TEST_CASE(AdvancedAIReplacesUnmannedMilitaryBuildings, LargeWorldWithGCExecution)
{
    const MapPoint orePos = world.makeMapPoint(hqPos + Position(13, 0));
    for(const MapPoint& pt : world.getPointsInRadiusWithCenter(orePos, 3))
        world.setResource(pt, Resource(ResourceType::Iron, 7));
    std::vector<MapPoint> unmanned;
    for(const Position offset : {Position(-6, -3), Position(-6, 3)})
    {
        unmanned.push_back(world.makeMapPoint(hqPos + offset));
        BuildingFactory::createBuilding(world, BuildingType::Barracks, unmanned.back(), curPlayer, Nation::Romans);
    }
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    hq->addToInventory(goods, true);

    const BuildingRegister& blds = world.getPlayer(curPlayer).getBuildingRegister();
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto isOreInReach = [&]() {
        const auto& militaryBlds = blds.getMilitaryBuildings();
        return std::any_of(militaryBlds.begin(), militaryBlds.end(), [&](const nobMilitary* bld) {
            return world.calcDistance(bld->getPos(), orePos) <= bld->getMilitaryRadius();
        });
    };
    for(unsigned gf = 0; gf < 15000 && !isOreInReach(); gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST(isOreInReach());
    BOOST_TEST(blds.getMilitaryBuildings().size() == unmanned.size());
}

// With very few boards the AI must finish its first sawmill instead of spreading the boards over many sites
BOOST_FIXTURE_TEST_CASE(AdvancedAIPromotesSoldiersInOneBuilding, LargeWorldWithGCExecution)
{
    GamePlayer& player = world.getPlayer(curPlayer);
    const MapPoint hqPos = player.getHQPos();
    const MapPoint hqFlagPos = world.getNeighbour(hqPos, Direction::SouthEast);
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Coins] = 12;
    goods.people[Job::Helper] = 40;
    goods.people[Job::Private] = 40;
    hq->addToInventory(goods, true);

    std::vector<nobMilitary*> towers;
    for(const auto& [offset, dir] : {std::make_pair(-6, Direction::West), std::make_pair(6, Direction::East)})
    {
        const MapPoint pos = world.makeMapPoint(hqPos + Position(offset, 0));
        towers.push_back(static_cast<nobMilitary*>(
          BuildingFactory::createBuilding(world, BuildingType::Watchtower, pos, curPlayer, Nation::Romans)));
        BOOST_TEST_REQUIRE(towers.back());
        this->BuildRoad(hqFlagPos, false, std::vector<Direction>(6, dir));
    }

    auto ai = AIFactory::create(AI::Info(AI::Type::Advanced, AI::Level::Hard), curPlayer, world);
    const auto runUntil = [&](unsigned maxGF, auto&& condition) {
        for(unsigned i = 0; i < maxGF && !condition(); ++i)
        {
            em.executeNextGF();
            ai->runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai->fetchGameCommands())
                gc->execute(world, curPlayer);
        }
        return condition();
    };
    const auto isHub = [](const nobMilitary& bld) {
        return !bld.isGoldDisabled() && bld.getTroopLimit(0) > 1u && bld.getTroopLimit(1) == 1u
               && bld.getTroopLimit(MAX_MILITARY_RANK) == 0u;
    };
    // One building gets all coins and passes on its generals, the other one only keeps a single soldier
    const auto hasOneHub = [&]() {
        const nobMilitary& hub = isHub(*towers[0]) ? *towers[0] : *towers[1];
        const nobMilitary& other = isHub(*towers[0]) ? *towers[1] : *towers[0];
        return isHub(hub) && hub.getNumTroops() > 1u && other.isGoldDisabled() && other.getNumTroops() == 1u;
    };
    BOOST_TEST_REQUIRE(runUntil(20000, hasOneHub));
    // Each coin promotes up to 4 soldiers: The first general needs 4 coins, afterwards each coin yields another one
    BOOST_TEST_REQUIRE(runUntil(15000, [&]() { return player.getInventory()[Job::General] >= 5u; }));

    // It stays with only a few privates, otherwise the half trained soldiers would leave it
    constexpr unsigned kFewPrivates = 3;
    BOOST_TEST_REQUIRE(player.getInventory()[Job::Private] > kFewPrivates);
    player.decreaseInventoryJob(Job::Private, player.getInventory()[Job::Private] - kFewPrivates);
    BOOST_TEST_REQUIRE(!runUntil(1000, [&]() { return !hasOneHub(); }));

    // Without anybody to promote all restrictions are lifted
    for(unsigned rank = 0; rank < MAX_MILITARY_RANK; ++rank)
        player.decreaseInventoryJob(SOLDIER_JOBS[rank], player.getInventory()[SOLDIER_JOBS[rank]]);
    BOOST_TEST_REQUIRE(runUntil(1000, [&]() {
        return !helpers::containsIf(towers, [](const nobMilitary* bld) {
            return bld->getTroopLimit(MAX_MILITARY_RANK) != bld->getMaxTroopsCt();
        });
    }));
}

// A single building can't keep up with many coins and privates, so further ones help until the queue is short again
BOOST_FIXTURE_TEST_CASE(AdvancedAIPromotesInMoreBuildingsIfSoldiersQueue, LargeWorldWithGCExecution)
{
    GamePlayer& player = world.getPlayer(curPlayer);
    const MapPoint hqPos = player.getHQPos();
    const MapPoint hqFlagPos = world.getNeighbour(hqPos, Direction::SouthEast);
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Coins] = 60;
    goods.people[Job::Helper] = 40;
    goods.people[Job::Private] = 60;
    hq->addToInventory(goods, true);

    std::vector<const nobMilitary*> towers;
    for(const auto& [offset, dir] : {std::make_pair(-6, Direction::West), std::make_pair(6, Direction::East)})
    {
        const MapPoint pos = world.makeMapPoint(hqPos + Position(offset, 0));
        towers.push_back(static_cast<const nobMilitary*>(
          BuildingFactory::createBuilding(world, BuildingType::Watchtower, pos, curPlayer, Nation::Romans)));
        BOOST_TEST_REQUIRE(towers.back());
        this->BuildRoad(hqFlagPos, false, std::vector<Direction>(6, dir));
    }

    auto ai = AIFactory::create(AI::Info(AI::Type::Advanced, AI::Level::Hard), curPlayer, world);
    const auto runUntil = [&](unsigned maxGF, auto&& condition) {
        for(unsigned i = 0; i < maxGF && !condition(); ++i)
        {
            em.executeNextGF();
            ai->runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai->fetchGameCommands())
                gc->execute(world, curPlayer);
        }
        return condition();
    };
    const auto countHubs = [&]() {
        return helpers::countIf(towers, [](const nobMilitary* bld) {
            return bld->getTroopLimit(0) > 1u && bld->getTroopLimit(1) == 1u
                   && bld->getTroopLimit(MAX_MILITARY_RANK) == 0u;
        });
    };
    BOOST_TEST_REQUIRE(runUntil(
      20000, [&]() { return countHubs() == 2 && towers[0]->getNumTroops() > 1u && towers[1]->getNumTroops() > 1u; }));

    constexpr unsigned kFewPrivates = 5;
    BOOST_TEST_REQUIRE(player.getInventory()[Job::Private] > kFewPrivates);
    player.decreaseInventoryJob(Job::Private, player.getInventory()[Job::Private] - kFewPrivates);
    BOOST_TEST(runUntil(1000, [&]() { return countHubs() == 1; }));
}

// Each coin yields one general as long as privates arrive. Without them it must not be wasted on the half trained ones
BOOST_FIXTURE_TEST_CASE(AdvancedAIStopsCoinsWithoutPrivates, LargeWorldWithGCExecution)
{
    GamePlayer& player = world.getPlayer(curPlayer);
    const MapPoint hqPos = player.getHQPos();
    const MapPoint hqFlagPos = world.getNeighbour(hqPos, Direction::SouthEast);
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    // Remove the reserve and all soldiers the HQ starts with
    for(unsigned rank = 0; rank < NUM_SOLDIER_RANKS; ++rank)
        hq->setRealReserve(rank, 0);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Coins] = 9; // Too few to use them for higher ranks
    goods.people[Job::Helper] = 40;
    goods.people[Job::Private] = 8;
    hq->addToInventory(goods, true);

    const MapPoint pos = world.makeMapPoint(hqPos + Position(-6, 0));
    const auto* tower = static_cast<nobMilitary*>(
      BuildingFactory::createBuilding(world, BuildingType::Watchtower, pos, curPlayer, Nation::Romans));
    BOOST_TEST_REQUIRE(tower);
    this->BuildRoad(hqFlagPos, false, std::vector<Direction>(6, Direction::West));

    auto ai = AIFactory::create(AI::Info(AI::Type::Advanced, AI::Level::Hard), curPlayer, world);
    const unsigned numPrivates = player.getInventory()[Job::Private];
    BOOST_TEST_REQUIRE(numPrivates == 8u);
    const auto runUntil = [&](unsigned maxGF, auto&& condition) {
        for(unsigned i = 0; i < maxGF && !condition(); ++i)
        {
            em.executeNextGF();
            ai->runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai->fetchGameCommands())
            {
                // Only the tower matters here, no soldier shall leave for new buildings
                if(!dynamic_cast<gc::SetBuildingSite*>(gc.get()))
                    gc->execute(world, curPlayer);
            }
        }
        return condition();
    };
    BOOST_TEST_REQUIRE(runUntil(40000, [&]() { return player.getInventory()[Job::Private] == 0u; }));
    runUntil(5000, []() { return false; });
    // One of each other rank waits for the next private
    BOOST_TEST(tower->isGoldDisabled());
    BOOST_TEST(player.getInventory()[Job::PrivateFirstClass] == 1u);
    BOOST_TEST(player.getInventory()[Job::Sergeant] == 1u);
    BOOST_TEST(player.getInventory()[Job::Officer] == 1u);
    BOOST_TEST(player.getInventory()[Job::General] == numPrivates - 3u);
    BOOST_TEST(tower->getNumCoins() + player.getInventory()[GoodType::Coins] > 0u);

    GoodsAndPeopleCounts newPrivates;
    newPrivates.people[Job::Private] = 2;
    hq->addToInventory(newPrivates, true);
    BOOST_TEST_REQUIRE(runUntil(10000, [&]() { return !tower->isGoldDisabled(); }));
}

// A general who waits in the HQ can hold a building in the hinterland, so its private can be promoted
BOOST_FIXTURE_TEST_CASE(AdvancedAIReplacesPrivatesInHinterlandByIdleGenerals, LargeWorldWithGCExecution)
{
    GamePlayer& player = world.getPlayer(curPlayer);
    const MapPoint hqPos = player.getHQPos();
    const MapPoint hqFlagPos = world.getNeighbour(hqPos, Direction::SouthEast);
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    for(unsigned rank = 0; rank < NUM_SOLDIER_RANKS; ++rank)
        hq->setRealReserve(rank, 0);
    GoodsAndPeopleCounts goods;
    goods.people[Job::Helper] = 40;
    goods.people[Job::Private] = 1;
    hq->addToInventory(goods, true);

    const auto addMilitary = [&](BuildingType type, int offset, Direction dir) {
        const MapPoint pos = world.makeMapPoint(hqPos + Position(offset, 0));
        const auto* bld =
          static_cast<nobMilitary*>(BuildingFactory::createBuilding(world, type, pos, curPlayer, Nation::Romans));
        BOOST_TEST_REQUIRE(bld);
        this->BuildRoad(hqFlagPos, false, std::vector<Direction>(std::abs(offset), dir));
        return bld;
    };
    const nobMilitary* barracks = addMilitary(BuildingType::Barracks, 6, Direction::East);
    RTTR_EXEC_TILL(2000, !barracks->isNewBuilt());
    BOOST_TEST_REQUIRE(barracks->getTotalSoldiersByRank()[0] == 1u);
    addMilitary(BuildingType::Watchtower, -6, Direction::West);
    GoodsAndPeopleCounts supplies;
    supplies.goods[GoodType::Coins] = 9;
    supplies.people[Job::Private] = 5;
    hq->addToInventory(supplies, true);

    auto ai = AIFactory::create(AI::Info(AI::Type::Advanced, AI::Level::Hard), curPlayer, world);
    bool isReplaced = false;
    for(unsigned gf = 0; gf < 40000 && !isReplaced; ++gf)
    {
        em.executeNextGF();
        ai->runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai->fetchGameCommands())
        {
            // No soldier shall leave for new buildings
            if(!dynamic_cast<gc::SetBuildingSite*>(gc.get()))
                gc->execute(world, curPlayer);
        }
        const auto soldiers = barracks->getTotalSoldiersByRank();
        isReplaced = soldiers[0] == 0u && soldiers[MAX_MILITARY_RANK] == 1u && barracks->getNumTroops() == 1u;
    }
    BOOST_TEST(isReplaced);
}

// Armor is put on where soldiers are promoted instead of being hoarded in the hinterland
BOOST_FIXTURE_TEST_CASE(AdvancedAIArmorsSoldiersDuringPromotion, LargeWorldWithGCExecution)
{
    ggs.setSelection(AddonId::LEATHER, 1);
    const GamePlayer& player = world.getPlayer(curPlayer);
    const MapPoint hqFlagPos = world.getNeighbour(hqPos, Direction::SouthEast);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Coins] = 20;
    goods.goods[GoodType::Armor] = 20;
    goods.people[Job::Helper] = 40;
    goods.people[Job::Private] = 40;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);

    std::vector<const nobMilitary*> towers;
    for(const auto& [offset, dir] : {std::make_pair(-6, Direction::West), std::make_pair(6, Direction::East)})
    {
        const MapPoint pos = world.makeMapPoint(hqPos + Position(offset, 0));
        towers.push_back(static_cast<const nobMilitary*>(
          BuildingFactory::createBuilding(world, BuildingType::Watchtower, pos, curPlayer, Nation::Romans)));
        BOOST_TEST_REQUIRE(towers.back());
        this->BuildRoad(hqFlagPos, false, std::vector<Direction>(6, dir));
    }

    auto ai = AIFactory::create(AI::Info(AI::Type::Advanced, AI::Level::Hard), curPlayer, world);
    const auto runUntil = [&](unsigned maxGF, auto&& condition) {
        for(unsigned i = 0; i < maxGF && !condition(); ++i)
        {
            em.executeNextGF();
            ai->runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai->fetchGameCommands())
                gc->execute(world, curPlayer);
        }
        return condition();
    };
    const auto isOnlyInHub = [&]() {
        return towers[0]->isGoldDisabled() != towers[1]->isGoldDisabled()
               && helpers::countIf(towers, [](const nobMilitary* bld) {
                      return bld->isArmorAllowed() == bld->isGoldDisabled();
                  }) == 0;
    };
    BOOST_TEST_REQUIRE(runUntil(20000, isOnlyInHub));
    BOOST_TEST_REQUIRE(runUntil(25000, [&]() { return player.getInventory()[ArmoredSoldier::General] >= 3u; }));
}

struct AddonBuildingsFixture : LargeWorldWithGCExecution
{
    void addBuildings(BuildingType type, unsigned count)
    {
        for(unsigned i = 0; i < count; ++i, ++numAdded)
        {
            const MapPoint pos = world.makeMapPoint(hqPos + Position(20 + (numAdded % 8) * 3, (numAdded / 8) * 3 - 10));
            BOOST_TEST_REQUIRE(BuildingFactory::createBuilding(world, type, pos, curPlayer, Nation::Romans));
        }
    }
    void addWares()
    {
        GoodsAndPeopleCounts goods;
        goods.goods[GoodType::Boards] = 300;
        goods.goods[GoodType::Stones] = 300;
        for(const GoodType good : {GoodType::Fish, GoodType::Meat, GoodType::Bread})
            goods.goods[good] = 100;
        for(const Tool tool : helpers::enumRange<Tool>())
            goods.goods[TOOL_TO_GOOD[tool]] = 20;
        goods.people[Job::Helper] = 100;
        world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    }
    /// Run the AI until it wants to build this or the time is over
    unsigned elapsedGFs = 0; ///< Added to the GF seen by the AI

    bool builds(BuildingType type, unsigned maxGF)
    {
        const BuildingRegister& blds = world.getPlayer(curPlayer).getBuildingRegister();
        advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
        for(unsigned gf = 0; gf < maxGF; ++gf)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF() + elapsedGFs, true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
            if(containsBldType(blds.getBuildingSites(), type))
                return true;
        }
        return false;
    }

private:
    unsigned numAdded = 0;
};

BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsLeatherWorksOnlyWithAddon, AddonBuildingsFixture)
{
    addWares();
    addBuildings(BuildingType::Armory, 1);
    addBuildings(BuildingType::Farm, 2);
    // Without a forest the hunter would be given up
    for(const MapPoint pt : world.getPointsInRadius(world.makeMapPoint(hqPos + Position(-15, 0)), 3))
    {
        if(!world.getNode(pt).obj)
            world.setNO(pt, new noTree(pt, 0, 3));
    }
    // The skinner is built close to the hunter
    const MapPoint hunterPos = world.makeMapPoint(hqPos + Position(-6, 0));
    BOOST_TEST_REQUIRE(
      BuildingFactory::createBuilding(world, BuildingType::Hunter, hunterPos, curPlayer, Nation::Romans));
    addBuildings(BuildingType::Well, 50);
    BOOST_TEST(!builds(BuildingType::Skinner, 8000));
    ggs.setSelection(AddonId::LEATHER, 1);
    BOOST_TEST(builds(BuildingType::Skinner, 8000));
    BOOST_TEST(builds(BuildingType::LeatherWorks, 8000));
}

// A single armory needs too long for that much iron, although a single smelter would not need a second one
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsArmoryIfIronIsUnused, AddonBuildingsFixture)
{
    elapsedGFs = economyFirstGFs;
    addWares();
    addBuildings(BuildingType::Armory, 1);
    // New armories are built close to a smelter
    const MapPoint smelterPos = world.makeMapPoint(hqPos + Position(4, 0));
    BOOST_TEST_REQUIRE(
      BuildingFactory::createBuilding(world, BuildingType::Ironsmelter, smelterPos, curPlayer, Nation::Romans));
    world.recalcBQAroundPointBig(smelterPos);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Iron] = goods.goods[GoodType::Coal] = 60;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    BOOST_TEST(builds(BuildingType::Armory, 8000));
}

// If the miners starve, more of them do not help
BOOST_FIXTURE_TEST_CASE(AdvancedAIMakesNoPickaxesIfMinersStarve, AddonBuildingsFixture)
{
    constexpr unsigned numMiners = 5;
    ggs.setSelection(AddonId::TOOL_ORDERING, 1);
    for(unsigned i = 0; i <= numMiners; i++)
    {
        const MapPoint pos = world.makeMapPoint(hqPos + Position(i % 2 ? 4 : -4, -4 + 4 * static_cast<int>(i / 2)));
        BuildingFactory::createBuilding(world, BuildingType::CoalMine, pos, curPlayer, Nation::Romans);
        world.recalcBQAroundPointBig(pos);
    }
    addBuildings(BuildingType::Metalworks, 1);
    GoodsAndPeopleCounts goods;
    goods.people[Job::Miner] = numMiners;
    goods.people[Job::Carpenter] = goods.people[Job::Woodcutter] = 5;
    goods.people[Job::Helper] = 50;
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    hq->addToInventory(goods, true);
    const GamePlayer& player = world.getPlayer(curPlayer);
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto ordersPickaxe = [&]() {
        for(unsigned gf = 0; gf < 3000; gf++)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
        }
        return player.getToolsOrdered(Tool::PickAxe) > 0;
    };
    BOOST_TEST(!ordersPickaxe());
    GoodsAndPeopleCounts food;
    food.goods[GoodType::Fish] = 100;
    hq->addToInventory(food, true);
    BOOST_TEST(ordersPickaxe());
}

// Without game only pigs yield skins
BOOST_FIXTURE_TEST_CASE(AdvancedAIBreedsPigsForLeatherWithoutGame, AddonBuildingsFixture)
{
    ggs.setSelection(AddonId::LEATHER, 1);
    addWares();
    addBuildings(BuildingType::Armory, 1);
    addBuildings(BuildingType::Well, 50);
    // Pig farms are built close to farms
    for(const int xOffset : {-6, 6})
    {
        const MapPoint pos = world.makeMapPoint(hqPos + Position(xOffset, 0));
        BOOST_TEST_REQUIRE(BuildingFactory::createBuilding(world, BuildingType::Farm, pos, curPlayer, Nation::Romans));
    }
    BOOST_TEST(builds(BuildingType::PigFarm, 20000));
    BOOST_TEST(builds(BuildingType::Skinner, 8000));
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsCharburnerOnlyWithoutCoal, AddonBuildingsFixture)
{
    ggs.setSelection(AddonId::CHARBURNER, 1);
    addWares();
    addBuildings(BuildingType::Farm, 2);
    addBuildings(BuildingType::Well, 50);
    // Otherwise coal isn't needed
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::IronOre] = 50;
    goods.goods[GoodType::Coal] = 50;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    BOOST_TEST(!builds(BuildingType::Charburner, 20000));

    GamePlayer& player = world.getPlayer(curPlayer);
    player.decreaseInventoryWare(GoodType::Coal, player.getInventory()[GoodType::Coal]);
    BOOST_TEST(builds(BuildingType::Charburner, 20000));
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIUsesTempleForMissingOre, AddonBuildingsFixture)
{
    ggs.setSelection(AddonId::WINE, 1);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::IronOre] = 50;
    goods.goods[GoodType::Stones] = 50;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    const MapPoint templePos = world.makeMapPoint(hqPos + Position(-6, 0));
    const auto* temple = static_cast<const nobTemple*>(
      BuildingFactory::createBuilding(world, BuildingType::Temple, templePos, curPlayer, Nation::Romans));
    BOOST_TEST_REQUIRE(temple);
    // There is neither coal nor iron, but only coal is needed
    BOOST_TEST(!builds(BuildingType::CoalMine, 1000));
    BOOST_TEST((temple->getProductionMode() == ProductionMode::Coal));
    BOOST_TEST(!temple->isProductionDisabled());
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
        world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
        for(unsigned i = 0; i < numBuildings; i++)
        {
            const MapPoint pos = world.makeMapPoint(hqPos + Position(24 + (i % 4) * 4, (i / 4) * 4 - 10));
            BOOST_TEST_REQUIRE(
              BuildingFactory::createBuilding(world, BuildingType::Barracks, pos, curPlayer, Nation::Romans));
        }
        ai = AIFactory::create(AI::Info(AI::Type::Advanced, AI::Level::Hard), curPlayer, world);
    }
    void addSoldiers(Job job, unsigned count)
    {
        GoodsAndPeopleCounts soldiers;
        soldiers.people[job] = count;
        world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(soldiers, true);
    }
    bool addsMilitary(unsigned numGFs)
    {
        const BuildingRegister& blds = world.getPlayer(curPlayer).getBuildingRegister();
        for(unsigned gf = 0; gf < numGFs; ++gf)
        {
            em.executeNextGF();
            ai->runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai->fetchGameCommands())
                gc->execute(world, curPlayer);
            if(helpers::containsIf(blds.getBuildingSites(), [](const noBuildingSite* site) {
                   return BuildingProperties::isMilitary(site->getBuildingType());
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
    addSoldiers(Job::Private, 40);
    BOOST_TEST(addsMilitary(3000));
}

// Without coal there won't be any new weapons, so more land is worth spreading the soldiers
BOOST_FIXTURE_TEST_CASE(AdvancedAIReplacesUsedUpCoal, ManyMilitaryBuildingsFixture)
{
    const auto mountain = world.getDescription().terrain.find(
      [](const TerrainDesc& desc) { return desc.kind == TerrainKind::Mountain && desc.is(ETerrain::Mineable); });
    BOOST_TEST_REQUIRE(!!mountain);
    for(const MapPoint& pt : world.getPointsInRadiusWithCenter(world.makeMapPoint(hqPos - Position(14, 0)), 3))
    {
        world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = mountain;
        world.setResource(pt, Resource(ResourceType::Coal, 7));
    }
    world.initAfterLoad();
    addSoldiers(Job::Private, numBuildings + 4);
    BOOST_TEST_REQUIRE(!addsMilitary(3000));
    BuildingFactory::createBuilding(world, BuildingType::Ironsmelter, world.makeMapPoint(hqPos + Position(0, 5)),
                                    curPlayer, Nation::Romans);
    BOOST_TEST(addsMilitary(5000));
}

// Same for iron: Without it there will never be another soldier, so waiting for more of them would take forever
BOOST_FIXTURE_TEST_CASE(AdvancedAIClaimsIronWithFewSoldiers, ManyMilitaryBuildingsFixture)
{
    addSoldiers(Job::Private, numBuildings + 4);
    BOOST_TEST_REQUIRE(!addsMilitary(3000));
    const auto mountain = world.getDescription().terrain.find(
      [](const TerrainDesc& desc) { return desc.kind == TerrainKind::Mountain && desc.is(ETerrain::Mineable); });
    BOOST_TEST_REQUIRE(!!mountain);
    for(const MapPoint& pt : world.getPointsInRadiusWithCenter(world.makeMapPoint(hqPos - Position(14, 0)), 3))
    {
        world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = mountain;
        world.setResource(pt, Resource(ResourceType::Iron, 7));
    }
    world.initAfterLoad();
    BOOST_TEST(addsMilitary(5000));
}

// If no enemy is in range even the strongest army needs new buildings first
BOOST_FIXTURE_TEST_CASE(AdvancedAIAdvancesWithIdleArmy, ManyMilitaryBuildingsFixture)
{
    addSoldiers(Job::Private, 2);
    addSoldiers(Job::General, numBuildings);
    BOOST_TEST(!addsMilitary(5000));
    BOOST_TEST(addsMilitary(3000));
}

// On a narrow land bridge every road to the land behind it starts at the building which claimed it
BOOST_FIXTURE_TEST_CASE(AdvancedAIAdvancesBeyondOutpost, LargeWorldWithGCExecution2P)
{
    const MapPoint hqPos = world.getPlayer(curPlayer).getHQPos();
    const MapPoint hqFlagPos = world.getNeighbour(hqPos, Direction::SouthEast);
    const MapPoint outpostPos = world.makeMapPoint(hqPos + Position(14, 0));
    const auto water = getWaterTerrain(world.getDescription());
    RTTR_FOREACH_PT(MapPoint, world.getSize())
    {
        if(pt.y != hqPos.y && pt.x >= outpostPos.x - 5 && pt.x <= outpostPos.x + 3)
            world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = water;
    }
    world.initAfterLoad();
    auto* outpost = static_cast<nobMilitary*>(
      BuildingFactory::createBuilding(world, BuildingType::Fortress, outpostPos, curPlayer, Nation::Romans));
    world.addFigure(outpostPos, std::make_unique<nofPassiveSoldier>(outpostPos, curPlayer, outpost, outpost, 0))
      .walkToGoal();
    world.getPlayer(curPlayer).increaseInventoryJob(Job::Private, 1);
    this->BuildRoad(hqFlagPos, false, std::vector<Direction>(14, Direction::East));
    BOOST_TEST_REQUIRE(outpost->getFlag()->getRoute(Direction::West));
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    goods.people[Job::General] = 30;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);

    const auto ai = AIFactory::create(AI::Info(AI::Type::Advanced, AI::Level::Hard), curPlayer, world);
    const auto advances = [&] {
        return helpers::containsIf(
          world.getPlayer(curPlayer).getBuildingRegister().getBuildingSites(), [&](const noBuildingSite* site) {
              return site->getPos().x > outpostPos.x + 3 && site->getPos().x < outpostPos.x + 12 && site->isConnected()
                     && BuildingProperties::isMilitary(site->getBuildingType());
          });
    };
    for(unsigned gf = 0; gf < 5000 && !advances(); ++gf)
    {
        em.executeNextGF();
        // The AI compares the strength with the help of the statistics
        if(gf % 750 == 0)
        {
            for(unsigned i = 0; i < world.getNumPlayers(); i++)
                world.getPlayer(i).statisticStep();
        }
        ai->runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai->fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST(advances());
}

// New soldiers always go to the front first, so nobody would be left to be promoted
BOOST_FIXTURE_TEST_CASE(AdvancedAISendsPrivatesFromTheFrontToPromotion, LargeWorldWithGCExecution2P)
{
    GamePlayer& player = world.getPlayer(curPlayer);
    const MapPoint hqPos = player.getHQPos();
    const MapPoint hqFlagPos = world.getNeighbour(hqPos, Direction::SouthEast);
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Coins] = 9; // Too few to give any to the front
    goods.people[Job::Helper] = 40;
    hq->addToInventory(goods, true);

    player.changeMilitarySettings(MILITARY_SETTINGS_SCALE); // Occupy all buildings fully
    const auto addMilitary = [&](BuildingType type, int offset, Direction dir) {
        const MapPoint pos = world.makeMapPoint(hqPos + Position(offset, 0));
        auto* bld =
          static_cast<nobMilitary*>(BuildingFactory::createBuilding(world, type, pos, curPlayer, Nation::Romans));
        BOOST_TEST_REQUIRE(bld);
        for(unsigned i = 0; i < bld->getMaxTroopsCt(); i++)
        {
            auto& soldier = world.addFigure(pos, std::make_unique<nofPassiveSoldier>(pos, curPlayer, bld, bld, 0));
            player.increaseInventoryJob(Job::Private, 1);
            soldier.walkToGoal();
        }
        // The road needs the land gained by the soldiers
        this->BuildRoad(hqFlagPos, false, std::vector<Direction>(std::abs(offset), dir));
        BOOST_TEST_REQUIRE(bld->getFlag()->getRoute(dir == Direction::West ? Direction::East : Direction::West));
        return bld;
    };
    nobMilitary* inland = addMilitary(BuildingType::Watchtower, -14, Direction::West);
    nobMilitary* front = addMilitary(BuildingType::Fortress, 6, Direction::East);
    // A nearby enemy makes one of them the front
    const MapPoint enemyPos = world.makeMapPoint(front->getPos() + Position(14, 0));
    auto* enemy = static_cast<nobMilitary*>(
      BuildingFactory::createBuilding(world, BuildingType::Barracks, enemyPos, curPlayer + 1, Nation::Romans));
    BOOST_TEST_REQUIRE(enemy);
    world.addFigure(enemyPos, std::make_unique<nofPassiveSoldier>(enemyPos, curPlayer + 1, enemy, enemy, 0))
      .walkToGoal();
    world.getPlayer(curPlayer + 1).increaseInventoryJob(Job::Private, 1);
    front->lookForEnemyBuildings();
    BOOST_TEST_REQUIRE((front->getFrontierDistance() != FrontierDistance::Far));
    BOOST_TEST_REQUIRE((inland->getFrontierDistance() == FrontierDistance::Far));

    auto ai = AIFactory::create(AI::Info(AI::Type::Advanced, AI::Level::Hard), curPlayer, world);
    bool sendsPrivates = false;
    for(unsigned gf = 0; gf < 20000 && !sendsPrivates; ++gf)
    {
        em.executeNextGF();
        ai->runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai->fetchGameCommands())
        {
            // The enemy has to stay, otherwise there is no front
            if(!dynamic_cast<gc::Attack*>(gc.get()))
                gc->execute(world, curPlayer);
        }
        sendsPrivates = front->getTroopLimit(0) < front->getMaxTroopsCt();
    }
    BOOST_TEST(sendsPrivates);
    // The front only gives as many as needed
    BOOST_TEST(front->getTroopLimit(0) == front->getMaxTroopsCt() - 1u);
    // Soldiers of higher ranks are still welcome
    BOOST_TEST(front->getTroopLimit(MAX_MILITARY_RANK) == front->getMaxTroopsCt());
    // Only privates are missing in the other building
    BOOST_TEST(inland->getTotalSoldiersByRank()[0] < 3u);
    BOOST_TEST(inland->getNumCoins() + player.getInventory()[GoodType::Coins] > 0u);
}

// Generals waiting in the HQ win nothing: They have to get to buildings from which they can attack, even if those were
// conquered and hence aren't connected to any road
BOOST_FIXTURE_TEST_CASE(AdvancedAISendsIdleArmyToTheFront, LargeWorldWithGCExecution2P)
{
    GamePlayer& player = world.getPlayer(curPlayer);
    const MapPoint hqPos = player.getHQPos();
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    BOOST_TEST_REQUIRE(hq);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 200;
    goods.people[Job::Helper] = 50;
    goods.people[Job::General] = 40;
    hq->addToInventory(goods, true);

    const auto addMilitary = [&](BuildingType type, MapPoint pos, unsigned owner) {
        auto* bld = static_cast<nobMilitary*>(BuildingFactory::createBuilding(world, type, pos, owner, Nation::Romans));
        BOOST_TEST_REQUIRE(bld);
        world.addFigure(pos, std::make_unique<nofPassiveSoldier>(pos, owner, bld, bld, 0)).walkToGoal();
        world.getPlayer(owner).increaseInventoryJob(Job::Private, 1);
        return bld;
    };
    const MapPoint frontPos = world.makeMapPoint(hqPos + Position(12, 0));
    nobMilitary* front = addMilitary(BuildingType::Fortress, frontPos, curPlayer);
    // In attack range but not at the border
    const MapPoint enemyPos = world.makeMapPoint(frontPos + Position(23, 0));
    addMilitary(BuildingType::Barracks, enemyPos, curPlayer + 1);
    front->lookForEnemyBuildings();
    BOOST_TEST_REQUIRE((front->getFrontierDistance() == FrontierDistance::Mid));
    BOOST_TEST_REQUIRE(front->getNumTroops() == 1u);

    auto ai = AIFactory::create(AI::Info(AI::Type::Advanced, AI::Level::Hard), curPlayer, world);
    const unsigned maxTroops = front->getMaxTroopsCt();
    for(unsigned gf = 0; gf < 20000 && front->getNumTroops() < maxTroops; ++gf)
    {
        em.executeNextGF();
        if(gf % 750 == 0)
        {
            for(unsigned i = 0; i < world.getNumPlayers(); i++)
                world.getPlayer(i).statisticStep();
        }
        ai->runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai->fetchGameCommands())
            gc->execute(world, curPlayer);
        BOOST_TEST_REQUIRE(world.getSpecObj<nobMilitary>(frontPos) == front);
    }
    BOOST_TEST(front->getNumTroops() == maxTroops);
}

namespace {
struct FrontFixture : LargeWorldWithGCExecution2P
{
    const MapPoint hqPos;
    std::unique_ptr<AIPlayer> ai;
    unsigned elapsedGFs = 0; ///< Added to the GF seen by the AI

    explicit FrontFixture(unsigned numStones = 200) : hqPos(world.getPlayer(curPlayer).getHQPos())
    {
        GoodsAndPeopleCounts goods;
        goods.goods[GoodType::Boards] = 200;
        goods.goods[GoodType::Stones] = numStones;
        goods.people[Job::Helper] = 50;
        goods.people[Job::Builder] = 10;
        // Stays there as the reserve
        goods.people[Job::Private] = 1;
        world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
        ai = AIFactory::create(AI::Info(AI::Type::Advanced, AI::Level::Hard), curPlayer, world);
    }
    MapPoint addMilitary(BuildingType type, MapPoint pos, unsigned owner, unsigned numSoldiers, unsigned rank)
    {
        auto* bld = static_cast<nobMilitary*>(BuildingFactory::createBuilding(world, type, pos, owner, Nation::Romans));
        BOOST_TEST_REQUIRE(bld);
        for(unsigned i = 0; i < numSoldiers; i++)
        {
            world.addFigure(pos, std::make_unique<nofPassiveSoldier>(pos, owner, bld, bld, rank)).walkToGoal();
            world.getPlayer(owner).increaseInventoryJob(SOLDIER_JOBS[rank], 1);
        }
        bld->lookForEnemyBuildings();
        // The AI must not build on top of it
        world.recalcBQAroundPointBig(pos);
        return pos;
    }
    void connectEastwards(MapPoint pos, unsigned length)
    {
        world.BuildRoad(curPlayer, false, world.getNeighbour(pos, Direction::SouthEast),
                        std::vector<Direction>(length, Direction::East));
    }
    template<class T_Condition>
    bool runUntil(unsigned maxGFs, T_Condition&& condition)
    {
        for(unsigned gf = 0; gf < maxGFs; ++gf)
        {
            em.executeNextGF();
            if(gf % 750 == 0)
            {
                for(unsigned i = 0; i < world.getNumPlayers(); i++)
                    world.getPlayer(i).statisticStep();
            }
            ai->runGF(em.getCurrentGF() + elapsedGFs, true);
            for(gc::GameCommandPtr& gc : ai->fetchGameCommands())
                gc->execute(world, curPlayer);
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
    const MapPoint frontPos = world.makeMapPoint(hqPos + Position(12, 0));
    const MapPoint enemyPos = world.makeMapPoint(frontPos + Position(14, 0));
    addMilitary(BuildingType::Barracks, enemyPos, curPlayer + 1, 1, 0);
    addMilitary(BuildingType::Barracks, frontPos, curPlayer, 2, 4);
    BOOST_TEST_REQUIRE(world.calcVisiblityWithAllies(enemyPos, curPlayer) != Visibility::Visible);
    const BuildingRegister& blds = world.getPlayer(curPlayer).getBuildingRegister();
    MapPoint towerPos = MapPoint::invalid();
    BOOST_TEST_REQUIRE(runUntil(30000, [&] {
        for(const noBuildingSite* site : blds.getBuildingSites())
            if(site->getBuildingType() == BuildingType::LookoutTower)
                towerPos = site->getPos();
        return towerPos.isValid();
    }));
    BOOST_TEST(world.calcDistance(towerPos, enemyPos) < VISUALRANGE_LOOKOUTTOWER);
}

// The only way to the tower starts at the flag of the military building and leads around the site across a field. The
// way around the field would cross the site
BOOST_FIXTURE_TEST_CASE(AdvancedAIConnectsLookoutTowerInNarrowSpace, FrontFixture)
{
    const MapPoint frontPos = world.makeMapPoint(hqPos + Position(12, 0));
    const MapPoint enemyPos = world.makeMapPoint(frontPos + Position(14, 0));
    addMilitary(BuildingType::Barracks, enemyPos, curPlayer + 1, 1, 0);
    addMilitary(BuildingType::Barracks, frontPos, curPlayer, 2, 4);
    connectEastwards(hqPos, 12);

    std::vector<MapPoint> freePts;
    MapPoint pt = world.getNeighbour(frontPos, Direction::SouthEast);
    for(const Direction dir : {Direction::East, Direction::East, Direction::East, Direction::East})
        freePts.push_back(pt = world.getNeighbour(pt, dir));
    const MapPoint towerPos = world.getNeighbour(pt, Direction::SouthEast);
    const MapPoint fieldPos = world.getNeighbour(pt, Direction::SouthWest);
    freePts.push_back(towerPos);
    freePts.push_back(fieldPos);
    freePts.push_back(world.getNeighbour(towerPos, Direction::SouthEast));
    freePts.push_back(world.getNeighbour(towerPos, Direction::SouthWest));
    const MapPoint farmPos =
      world.getNeighbour(world.getNeighbour(fieldPos, Direction::SouthWest), Direction::SouthWest);
    BuildingFactory::createBuilding(world, BuildingType::Farm, farmPos, curPlayer, Nation::Romans);
    for(const MapPoint cur : world.getPointsInRadius(frontPos, 10))
    {
        if(!helpers::contains(freePts, cur) && !world.isOnRoad(cur)
           && world.getNO(cur)->getType() == NodalObjectType::Nothing)
            world.setNO(cur, new noTree(cur, 0, 3));
    }
    world.initAfterLoad();
    const auto& sites = world.getPlayer(curPlayer).getBuildingRegister().getBuildingSites();
    BOOST_TEST(runUntil(10000, [&] {
        return helpers::containsIf(sites, [&](const noBuildingSite* site) {
            return site->getPos() == towerPos && world.isOnRoad(site->getFlagPos());
        });
    }));
}

// Without a scout for the new tower the hidden target stays hidden, so a tower without enemies in sight has to give up
// its
BOOST_FIXTURE_TEST_CASE(AdvancedAIMovesScoutToHiddenTarget, FrontFixture)
{
    GoodsAndPeopleCounts goods;
    goods.people[Job::Scout] = 1;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    const MapPoint oldTowerPos = world.makeMapPoint(hqPos - Position(6, 0));
    BuildingFactory::createBuilding(world, BuildingType::LookoutTower, oldTowerPos, curPlayer, Nation::Romans);
    world.initAfterLoad();
    const auto& towers = world.getPlayer(curPlayer).getBuildingRegister().getBuildings(BuildingType::LookoutTower);
    BOOST_TEST_REQUIRE(runUntil(10000, [&] { return towers.front()->hasWorker(); }));

    const MapPoint frontPos = world.makeMapPoint(hqPos + Position(12, 0));
    const MapPoint enemyPos = world.makeMapPoint(frontPos + Position(14, 0));
    addMilitary(BuildingType::Barracks, enemyPos, curPlayer + 1, 1, 0);
    addMilitary(BuildingType::Barracks, frontPos, curPlayer, 2, 4);
    BOOST_TEST(runUntil(40000, [&] {
        return helpers::containsIf(towers, [&](const nobUsual* tower) {
            return tower->hasWorker() && world.calcDistance(tower->getPos(), enemyPos) < VISUALRANGE_LOOKOUTTOWER;
        });
    }));
}

namespace {
struct CatapultFixture : FrontFixture
{
    const BuildingRegister& blds;
    MapPoint enemyPos;

    explicit CatapultFixture(unsigned numStones = 400)
        : FrontFixture(numStones), blds(world.getPlayer(curPlayer).getBuildingRegister())
    {
        const MapPoint frontPos = world.makeMapPoint(hqPos + Position(12, 0));
        enemyPos = world.makeMapPoint(frontPos + Position(12, 0));
        // Too strong for the few own soldiers
        addMilitary(BuildingType::Fortress, enemyPos, curPlayer + 1, 9, 4);
        addMilitary(BuildingType::Barracks, frontPos, curPlayer, 1, 0);
        world.setVisibility(enemyPos, curPlayer, Visibility::Visible);
    }
    MapPoint findSite() const
    {
        for(const noBuildingSite* site : blds.getBuildingSites())
            if(site->getBuildingType() == BuildingType::Catapult)
                return site->getPos();
        return MapPoint::invalid();
    }
    bool buildsCatapult(unsigned maxGFs)
    {
        return runUntil(maxGFs, [&] { return findSite().isValid(); });
    }
};
} // namespace

BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsCatapultInRangeOfEnemy, CatapultFixture)
{
    BOOST_TEST_REQUIRE(buildsCatapult(20000));
    BOOST_TEST(world.calcDistance(findSite(), enemyPos) <= CATAPULT_MAX_TARGET_RANGE);
    // It gets a worker and stones and hits the enemy
    const unsigned numTroops = world.getSpecObj<nobMilitary>(enemyPos)->getNumTroops();
    BOOST_TEST_REQUIRE(numTroops > 0u);
    BOOST_TEST(runUntil(30000, [&] {
        const auto* enemyBld = world.getSpecObj<nobMilitary>(enemyPos);
        return !enemyBld || enemyBld->getNumTroops() < numTroops;
    }));
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIRespectsCatapultLimit, CatapultFixture)
{
    constexpr unsigned noCatapults = 2;
    ggs.setSelection(AddonId::LIMIT_CATAPULTS, noCatapults);
    BOOST_TEST_REQUIRE(!world.getPlayer(curPlayer).canBuildCatapult());
    BOOST_TEST(!buildsCatapult(20000));
}

// Enough for a catapult but not for anything else
BOOST_AUTO_TEST_CASE(AdvancedAIBuildsNoCatapultWithoutSpareStones)
{
    CatapultFixture fixture(10);
    BOOST_TEST(!fixture.buildsCatapult(20000));
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsNoCatapultWithoutTarget, CatapultFixture)
{
    // The last soldier leaves nothing to shoot at
    world.destroyNO(enemyPos);
    BOOST_TEST(!buildsCatapult(20000));
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIGivesUpCatapultWithoutTarget, CatapultFixture)
{
    const MapPoint uselessPos = world.makeMapPoint(hqPos - Position(6, 0));
    const MapPoint usefulPos = world.makeMapPoint(enemyPos - Position(9, 0));
    for(const MapPoint pos : {uselessPos, usefulPos})
        BOOST_TEST_REQUIRE(
          BuildingFactory::createBuilding(world, BuildingType::Catapult, pos, curPlayer, Nation::Romans));
    world.initAfterLoad();
    world.setVisibility(enemyPos, curPlayer, Visibility::Visible);
    const auto exists = [&](const MapPoint pos) {
        return helpers::containsIf(blds.getBuildings(BuildingType::Catapult),
                                   [&](const nobUsual* catapult) { return catapult->getPos() == pos; });
    };
    BOOST_TEST(!runUntil(10000, [&] { return !exists(uselessPos); }));
    BOOST_TEST(runUntil(5000, [&] { return !exists(uselessPos); }));
    BOOST_TEST(exists(usefulPos));
}

namespace {
/// An army that has to pass a barrier between the own building in the west and the enemy in the east
struct PassageFixture : FrontFixture
{
    const MapPoint frontPos, enemyPos;

    PassageFixture()
        : FrontFixture(400), frontPos(world.makeMapPoint(hqPos + Position(12, 0))),
          enemyPos(world.makeMapPoint(hqPos + Position(26, 0)))
    {
        GoodsAndPeopleCounts goods;
        goods.people[Job::General] = 100;
        world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
        addMilitary(BuildingType::Barracks, frontPos, curPlayer, 2, 4);
        addMilitary(BuildingType::Barracks, enemyPos, curPlayer + 1, 1, 0);
    }
    /// Shallow water that can be crossed on roads only
    void addFord(int x)
    {
        const auto water = world.getDescription().terrain.find(
          [](const TerrainDesc& t) { return t.kind == TerrainKind::Water && t.is(ETerrain::Shippable); });
        for(MapPoint pt(world.makeMapPoint(hqPos + Position(x, 0)).x, 0); pt.y < world.getHeight(); ++pt.y)
        {
            world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = water;
            world.getNodeWriteable(world.getNeighbour(pt, Direction::East)).t1 = water;
        }
        start();
    }
    /// Only this building is not covered by rocks
    MapPoint addRocksAround(const BuildingType bt)
    {
        MapPoint gapPos = world.makeMapPoint(hqPos + Position(16, 0));
        // Otherwise there would be a way past it over its flag
        if(world.getNeighbour(gapPos, Direction::SouthEast).x == gapPos.x)
            ++gapPos.y;
        BuildingFactory::createBuilding(world, bt, gapPos, curPlayer, Nation::Romans);
        for(MapPoint pt(gapPos.x, 0); pt.y < world.getHeight(); ++pt.y)
        {
            if(pt != gapPos)
            {
                world.destroyNO(pt, false);
                world.setNO(pt, new noStaticObject(pt, 500));
            }
        }
        start();
        return gapPos;
    }
    void start()
    {
        world.initAfterLoad();
        world.setVisibility(enemyPos, curPlayer, Visibility::Visible);
        BOOST_TEST_REQUIRE(!hasWay());
    }
    bool hasWay() const
    {
        return world
          .findHumanPath(world.getNeighbour(frontPos, Direction::SouthEast),
                         world.getNeighbour(enemyPos, Direction::SouthEast), MAX_ATTACKING_RUN_DISTANCE)
          .hasValue();
    }
};
} // namespace

// Soldiers cross shallow water on roads only, and the enemy has no road here
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsRoadThroughFordForArmy, PassageFixture)
{
    // Otherwise it would build a road to a building over there
    const auto mountain =
      world.getDescription().terrain.find([](const TerrainDesc& t) { return t.is(ETerrain::Mineable); });
    for(int x = 17; x < 25; ++x)
    {
        for(MapPoint pt(world.makeMapPoint(hqPos + Position(x, 0)).x, 0); pt.y < world.getHeight(); ++pt.y)
            world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = mountain;
    }
    addFord(16);
    BOOST_TEST(runUntil(8000, [&] { return hasWay(); }));
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsCatapultsAgainstBuildingAtFord, PassageFixture)
{
    // The land there belongs to the enemy
    addFord(22);
    const auto& sites = world.getPlayer(curPlayer).getBuildingRegister().getBuildingSites();
    // A single one would take too long
    BOOST_TEST(runUntil(10000, [&] {
        return std::count_if(
                 sites.begin(), sites.end(),
                 [](const noBuildingSite* site) { return site->getBuildingType() == BuildingType::Catapult; })
               > 1;
    }));
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIDestroysOwnBuildingInPassage, PassageFixture)
{
    const MapPoint gapPos = addRocksAround(BuildingType::Well);
    BOOST_TEST(runUntil(15000, [&] { return !world.getSpecObj<noBuilding>(gapPos); }));
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIKeepsStorehouseInPassage, PassageFixture)
{
    const MapPoint gapPos = addRocksAround(BuildingType::Storehouse);
    BOOST_TEST(!runUntil(15000, [&] { return !world.getSpecObj<noBuilding>(gapPos); }));
}

// On crowded roads tools must not wait behind bulk goods
BOOST_FIXTURE_TEST_CASE(AdvancedAICarriesToolsFirst, FrontFixture)
{
    BOOST_TEST_REQUIRE(runUntil(3000, [&] {
        const GamePlayer& player = world.getPlayer(curPlayer);
        return player.getTransportPriority(GoodType::PickAxe) < player.getTransportPriority(GoodType::Boards);
    }));
    const GamePlayer& player = world.getPlayer(curPlayer);
    BOOST_TEST(player.getTransportPriority(GoodType::Coins) < player.getTransportPriority(GoodType::PickAxe));
    BOOST_TEST(player.getTransportPriority(GoodType::Sword) < player.getTransportPriority(GoodType::PickAxe));
}

// Without any road from the headquarters nothing can be built, so a slow one is better than none
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsFirstRoadWithoutSpaceForFlags, FrontFixture)
{
    const MapPoint hqFlagPos = world.getNeighbour(hqPos, Direction::SouthEast);
    // Only a lane leads through the forest and flags next to it prevent further ones
    constexpr int kLaneLength = 5;
    for(const MapPoint pt : world.getPointsInRadius(hqPos, 15))
    {
        const Position diff = Position(pt) - Position(hqFlagPos);
        const bool isOpen = diff.x > kLaneLength || (diff.y == 0 && diff.x >= 0);
        if(!isOpen && !world.getNode(pt).obj)
            world.setNO(pt, new noTree(pt, 0, 3));
    }
    for(const int x : {2, 4})
    {
        const MapPoint pt = world.getNeighbour(world.makeMapPoint(hqFlagPos + Position(x, 0)), Direction::NorthEast);
        world.destroyNO(pt, false);
        world.setNO(pt, new noFlag(pt, curPlayer + 1));
    }
    world.initAfterLoad();
    for(int x = 1; x < kLaneLength; ++x)
        BOOST_TEST(
          (world.getBQ(world.makeMapPoint(hqFlagPos + Position(x, 0)), curPlayer) == BuildingQuality::Nothing));
    const auto* hqFlag = world.getSpecObj<noFlag>(hqFlagPos);
    BOOST_TEST_REQUIRE(hqFlag);
    BOOST_TEST(runUntil(10000, [&] { return hqFlag->getRoute(Direction::East) != nullptr; }));
}

// Without new land there is no ore either, even when all free spots are far from the existing roads
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsLongRoadsForNewLand, FrontFixture)
{
    GoodsAndPeopleCounts goods;
    goods.people[Job::Private] = 5;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    // Too strong to advance towards
    goods.people[Job::General] = 30;
    const unsigned enemy = curPlayer + 1;
    world.getSpecObj<nobBaseWarehouse>(world.getPlayer(enemy).getHQPos())->addToInventory(goods, true);
    addMilitary(BuildingType::Fortress, world.makeMapPoint(hqPos + Position(14, -4)), curPlayer, 1, 0);
    // Only a narrow lane leads through the forest to the open land in the east
    const int laneY = world.getNeighbour(hqPos, Direction::SouthEast).y - hqPos.y;
    for(int y = -20; y <= 20; ++y)
    {
        for(int x = -20; x <= 30; ++x)
        {
            const MapPoint pt = world.makeMapPoint(hqPos + Position(x, y));
            const bool isOpen = x >= 19 || (y == laneY && x >= 0);
            if(!isOpen && !world.getNode(pt).obj)
                world.setNO(pt, new noTree(pt, 0, 3));
        }
    }
    world.initAfterLoad();
    const AIInterface& aii = ai->getAIInterface();
    BOOST_TEST(runUntil(20000, [&]() {
        return helpers::containsIf(aii.getBuildingSites(), [](const noBuildingSite* site) {
            return BuildingProperties::isMilitary(site->getBuildingType());
        });
    }));
}

namespace {
/// Two of the buildings behind the front hold the same land
struct HinterlandFixture : FrontFixture
{
    MapPoint needlessPos;

    void addBuildings()
    {
        const MapPoint frontPos = world.makeMapPoint(hqPos + Position(12, 0));
        addMilitary(BuildingType::Barracks, world.makeMapPoint(frontPos + Position(16, 0)), curPlayer + 1, 1, 0);
        addMilitary(BuildingType::Fortress, frontPos, curPlayer, 1, 4);
        const MapPoint rearPos = world.makeMapPoint(hqPos - Position(7, 0));
        addMilitary(BuildingType::Guardhouse, rearPos, curPlayer, 1, 4);
        needlessPos = addMilitary(BuildingType::Barracks, world.makeMapPoint(hqPos - Position(3, 0)), curPlayer, 1, 4);
        connectEastwards(rearPos, 4);
        // Weapons can be made, so no soldier is moved to claim more land
        for(const auto& mine : {std::make_pair(BuildingType::CoalMine, -6), std::make_pair(BuildingType::IronMine, 6)})
            BuildingFactory::createBuilding(world, mine.first, world.makeMapPoint(hqPos + Position(0, mine.second)),
                                            curPlayer, Nation::Romans);
        connectEastwards(needlessPos, 3);
    }
};
} // namespace

// The last soldier of a building never attacks: Buildings whose land is also held by others only tie down soldiers
BOOST_FIXTURE_TEST_CASE(AdvancedAIGivesUpNeedlessBuildingsInTheHinterland, HinterlandFixture)
{
    addBuildings();
    BOOST_TEST(runUntil(30000, [&] { return world.getSpecObj<nobMilitary>(needlessPos) == nullptr; }));
}

namespace {
struct HinterlandAtSeaFixture : HinterlandFixture
{
    const MapPoint harborPos = MapPoint(hqPos.x, hqPos.y - 15);

    HinterlandAtSeaFixture()
    {
        ggs.setSelection(AddonId::SEA_ATTACK, 0);
        BOOST_TEST_REQUIRE(ggs.isEnabled(AddonId::SEA_ATTACK));
        const auto water = getWaterTerrain(world.getDescription());
        for(MapPoint pt(0, 0); pt.y < harborPos.y - 1; ++pt.y)
        {
            for(pt.x = 0; pt.x < world.getWidth(); ++pt.x)
                world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = water;
        }
        BOOST_TEST_REQUIRE(MapLoader::initSeasAndHarbors(world, {harborPos}));
        world.initAfterLoad();
        BOOST_TEST_REQUIRE(world.getNumHarborPoints() == 1u);
    }
};
} // namespace

// Nobody attacks from the sea unless there is an enemy harbor
BOOST_FIXTURE_TEST_CASE(AdvancedAIGivesUpNeedlessBuildingsOnMapWithHarbors, HinterlandAtSeaFixture)
{
    addBuildings();
    BOOST_TEST(runUntil(30000, [&] { return world.getSpecObj<nobMilitary>(needlessPos) == nullptr; }));
}

// Only soldiers from buildings next to the harbor can attack with ships
BOOST_FIXTURE_TEST_CASE(AdvancedAIKeepsNeedlessBuildingsAtHarbor, HinterlandAtSeaFixture)
{
    BOOST_TEST_REQUIRE(
      BuildingFactory::createBuilding(world, BuildingType::HarborBuilding, harborPos, curPlayer, Nation::Romans));
    addBuildings();
    BOOST_TEST_REQUIRE(world.calcDistance(needlessPos, harborPos) <= BASE_ATTACKING_DISTANCE);
    BOOST_TEST(!runUntil(30000, [&] { return world.getSpecObj<nobMilitary>(needlessPos) == nullptr; }));
}

// Right after a building was captured there is often only one soldier in it, so it is worth a less promising attack
BOOST_FIXTURE_TEST_CASE(AdvancedAIRetakesLostBuilding, FrontFixture)
{
    const MapPoint frontPos = world.makeMapPoint(hqPos + Position(12, 0));
    const MapPoint lostPos = world.makeMapPoint(frontPos + Position(12, 0));
    addMilitary(BuildingType::Fortress, frontPos, curPlayer, 2, 4);
    addMilitary(BuildingType::Barracks, lostPos, curPlayer + 1, 1, 4);
    const auto isAttacked = [&] { return world.getSpecObj<nobMilitary>(lostPos)->isUnderAttack(); };
    // Both sides are equally strong, that is not enough for any other target
    BOOST_TEST_REQUIRE(!runUntil(2000, isAttacked));
    world.getNotifications().publish(BuildingNote(BuildingNote::Lost, curPlayer, lostPos, BuildingType::Barracks));
    BOOST_TEST(runUntil(500, isAttacked));
}

// Buildings waiting for soldiers prevent new ones, but without them a superior army might never reach anyone
BOOST_FIXTURE_TEST_CASE(AdvancedAIAdvancesWithoutAttacksForLong, FrontFixture)
{
    constexpr int numBuildings = 12;
    for(int i = 0; i < numBuildings; i++)
        addMilitary(BuildingType::Barracks, world.makeMapPoint(hqPos + Position((i % 4) * 4, 14 + (i / 4) * 4)),
                    curPlayer, 0, 0);
    // Not in the warehouse, so they are not idle
    world.getPlayer(curPlayer).increaseInventoryJob(Job::Private, numBuildings + 1);
    const auto addsMilitary = [&] {
        return helpers::containsIf(
          world.getPlayer(curPlayer).getBuildingRegister().getBuildingSites(),
          [](const noBuildingSite* site) { return BuildingProperties::isMilitary(site->getBuildingType()); });
    };
    elapsedGFs = 100000;
    BOOST_TEST(!runUntil(5000, addsMilitary));
    elapsedGFs = 150000;
    BOOST_TEST(runUntil(3000, addsMilitary));
}

// The last buildings of an enemy may be far away from its destroyed headquarters
BOOST_FIXTURE_TEST_CASE(AdvancedAIAdvancesToLastLandOfEnemy, FrontFixture)
{
    const unsigned enemy = curPlayer + 1;
    const MapPoint lastEnemyPos = world.makeMapPoint(hqPos - Position(0, 22));
    addMilitary(BuildingType::Barracks, lastEnemyPos, enemy, 2, 0);
    // The AI knows where every player started
    runUntil(1, [] { return true; });
    world.destroyNO(world.getPlayer(enemy).getHQPos());
    BOOST_TEST_REQUIRE(!world.getPlayer(enemy).isDefeated());
    // Too few soldiers for more buildings which don't lead to the enemy
    constexpr int numBuildings = 14;
    constexpr int spacing = 3;
    for(const int x : {-4 * spacing, 4 * spacing})
        addMilitary(BuildingType::Fortress, world.makeMapPoint(hqPos + Position(x, 0)), curPlayer, 1, 0);
    for(int i = -numBuildings / 2; i <= numBuildings / 2; i++)
    {
        const MapPoint pos = world.makeMapPoint(hqPos + Position(i * spacing, 0));
        if(!world.getSpecObj<noBuilding>(pos))
            addMilitary(BuildingType::Barracks, pos, curPlayer, 0, 0);
        if(i > -numBuildings / 2)
            connectEastwards(world.makeMapPoint(pos - Position(spacing, 0)), spacing);
    }
    world.getPlayer(curPlayer).increaseInventoryJob(Job::Private, numBuildings + 1);
    const noBuildingSite* site = nullptr;
    const auto addsMilitary = [&] {
        for(const noBuildingSite* curSite : world.getPlayer(curPlayer).getBuildingRegister().getBuildingSites())
            if(BuildingProperties::isMilitary(curSite->getBuildingType()))
                site = curSite;
        return site != nullptr;
    };
    elapsedGFs = 100000;
    BOOST_TEST_REQUIRE(!runUntil(5000, addsMilitary));
    elapsedGFs = 150000;
    BOOST_TEST_REQUIRE(runUntil(3000, addsMilitary));
    BOOST_TEST(world.calcDistance(site->getPos(), lastEnemyPos) <= 16u);
}

namespace {
/// The enemy in the west can be reached and is too strong, while the own garrison there is not complete
struct WeakFrontFixture : HinterlandAtSeaFixture
{
    const MapPoint frontPos;
    WeakFrontFixture() : frontPos(world.makeMapPoint(hqPos - Position(17, 0)))
    {
        addMilitary(BuildingType::Fortress, world.makeMapPoint(frontPos - Position(17, 0)), curPlayer + 1, 9, 4);
        addMilitary(BuildingType::Fortress, frontPos, curPlayer, 3, 0);
    }
    const nobMilitary& addFullTower(const unsigned distance)
    {
        const MapPoint pos = world.makeMapPoint(hqPos + Position(distance, 0));
        addMilitary(BuildingType::Watchtower, pos, curPlayer, 6, 0);
        // Without a road the soldiers can't leave
        const MapPoint flagPos = world.getNeighbour(pos, Direction::SouthEast);
        world.BuildRoad(curPlayer, false, flagPos, std::vector<Direction>(distance, Direction::West));
        BOOST_TEST_REQUIRE(world.getSpecObj<noFlag>(flagPos)->getRoute(Direction::West));
        return *world.getSpecObj<nobMilitary>(pos);
    }
};
} // namespace

// Soldiers can't attack anyone behind the rocks and nobody can attack them
BOOST_FIXTURE_TEST_CASE(AdvancedAIThinsOutFrontWithoutWayToEnemy, WeakFrontFixture)
{
    const MapPoint enemyPos = world.makeMapPoint(hqPos + Position(28, 0));
    for(MapPoint pt(world.makeMapPoint(hqPos + Position(20, 0)).x, 0); pt.y < world.getHeight(); ++pt.y)
    {
        world.destroyNO(pt, false);
        world.setNO(pt, new noStaticObject(pt, 500));
    }
    addMilitary(BuildingType::Barracks, enemyPos, curPlayer + 1, 2, 4);
    connectEastwards(frontPos, 17);
    const nobMilitary& tower = addFullTower(12);
    BOOST_TEST_REQUIRE(tower.getNumTroops() == 6u);
    BOOST_TEST_REQUIRE((tower.getFrontierDistance() == FrontierDistance::Near));
    BOOST_TEST_REQUIRE(!world.findHumanPath(tower.getFlagPos(), world.getNeighbour(enemyPos, Direction::SouthEast),
                                            MAX_ATTACKING_RUN_DISTANCE));
    BOOST_TEST(runUntil(3000, [&] { return tower.getNumTroops() == 1u; }));
}

// Without an own harbor the soldiers at the coast can't attack anyone
BOOST_FIXTURE_TEST_CASE(AdvancedAIThinsOutCoast, WeakFrontFixture)
{
    connectEastwards(frontPos, 17);
    const nobMilitary& tower = addFullTower(7);
    BOOST_TEST_REQUIRE(tower.getNumTroops() == 6u);
    BOOST_TEST_REQUIRE((tower.getFrontierDistance() == FrontierDistance::Harbor));
    BOOST_TEST(runUntil(3000, [&] { return tower.getNumTroops() == 1u; }));
}

// Without a road, nobody can reinforce the front
BOOST_FIXTURE_TEST_CASE(AdvancedAIKeepsCoastWhenFrontIsCutOff, WeakFrontFixture)
{
    const MapPoint frontFlagPos = world.getNeighbour(frontPos, Direction::SouthEast);
    // Soldiers can walk through a forest, but there is no space for a road
    for(const MapPoint pt : world.getPointsInRadius(frontFlagPos, 3))
    {
        if(!world.getNode(pt).obj)
            world.setNO(pt, new noTree(pt, 0, 3));
    }
    const nobMilitary& tower = addFullTower(7);
    BOOST_TEST_REQUIRE(tower.getNumTroops() == 6u);
    BOOST_TEST(!runUntil(3000, [&] { return tower.getNumTroops() == 1u; }));
}

// Idle soldiers are to be shipped to the enemy, but can only board from there
BOOST_FIXTURE_TEST_CASE(AdvancedAIKeepsGarrisonsAtHarborForLanding, WeakFrontFixture)
{
    BOOST_TEST_REQUIRE(
      BuildingFactory::createBuilding(world, BuildingType::HarborBuilding, harborPos, curPlayer, Nation::Romans));
    connectEastwards(frontPos, 17);
    // More space than required for a landing
    for(const int y : {-10, -5})
    {
        for(const int x : {-15, -10, -5, 0, 5, 10})
            addMilitary(BuildingType::Fortress, world.makeMapPoint(hqPos + Position(x, y)), curPlayer, 0, 0);
    }
    GoodsAndPeopleCounts goods;
    goods[Job::General] = 200;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    const nobMilitary& tower = addFullTower(7);
    BOOST_TEST_REQUIRE(tower.getNumTroops() == 6u);
    BOOST_TEST_REQUIRE(world.calcDistance(tower.getPos(), harborPos) <= BASE_ATTACKING_DISTANCE);
    BOOST_TEST(!runUntil(1500, [&] { return tower.getNumTroops() < 6u; }));
}

// Single soldiers at the front are quickly overrun by a stronger enemy, so others must not sit alone far behind it
BOOST_FIXTURE_TEST_CASE(AdvancedAIGivesUpHinterlandForThinFront, FrontFixture)
{
    const MapPoint frontPos = world.makeMapPoint(hqPos + Position(12, 0));
    addMilitary(BuildingType::Fortress, world.makeMapPoint(frontPos + Position(16, 0)), curPlayer + 1, 9, 4);
    addMilitary(BuildingType::Fortress, frontPos, curPlayer, 1, 4);
    // Holds some land of its own but nothing stands there
    const MapPoint rearPos = world.makeMapPoint(hqPos - Position(7, 0));
    addMilitary(BuildingType::Guardhouse, rearPos, curPlayer, 1, 4);
    connectEastwards(rearPos, 7);
    for(const auto& mine : {std::make_pair(BuildingType::CoalMine, -6), std::make_pair(BuildingType::IronMine, 6)})
        BuildingFactory::createBuilding(world, mine.first, world.makeMapPoint(hqPos + Position(0, mine.second)),
                                        curPlayer, Nation::Romans);
    BOOST_TEST(runUntil(10000, [&] { return world.getSpecObj<nobMilitary>(rearPos) == nullptr; }));
}

// With overwhelming strength another attacker is worth more than some land and workplaces
BOOST_FIXTURE_TEST_CASE(AdvancedAIGivesUpHinterlandWhenDominant, FrontFixture)
{
    const MapPoint frontPos = world.makeMapPoint(hqPos + Position(12, 0));
    addMilitary(BuildingType::Barracks, world.makeMapPoint(frontPos + Position(16, 0)), curPlayer + 1, 1, 0);
    addMilitary(BuildingType::Fortress, frontPos, curPlayer, 1, 4);
    const MapPoint rearPos = world.makeMapPoint(hqPos - Position(4, 0));
    addMilitary(BuildingType::Guardhouse, rearPos, curPlayer, 1, 4);
    connectEastwards(rearPos, 4);
    // Stands on land only the guardhouse holds
    BuildingFactory::createBuilding(world, BuildingType::Woodcutter, world.makeMapPoint(hqPos - Position(11, 0)),
                                    curPlayer, Nation::Romans);
    for(const auto& mine : {std::make_pair(BuildingType::CoalMine, -6), std::make_pair(BuildingType::IronMine, 6)})
        BuildingFactory::createBuilding(world, mine.first, world.makeMapPoint(hqPos + Position(0, mine.second)),
                                        curPlayer, Nation::Romans);
    BOOST_TEST(runUntil(30000, [&] { return world.getSpecObj<nobMilitary>(rearPos) == nullptr; }));
}

namespace {
/// The enemy has a warehouse behind a weakly manned building
struct EconomyModeFrontFixture : FrontFixture
{
    MapPoint enemyPos;

    void startGame(unsigned numMinutes, unsigned numCounterAttackers)
    {
        ggs.objective = GameObjective::EconomyMode;
        world.setEconHandler(std::make_unique<EconomyModeHandler>(em.getCurrentGF() + numMinutes * 1200));
        const MapPoint frontPos = world.makeMapPoint(hqPos + Position(12, 0));
        enemyPos = world.makeMapPoint(frontPos + Position(16, 0));
        addMilitary(BuildingType::Barracks, enemyPos, curPlayer + 1, 1, 0);
        BuildingFactory::createBuilding(world, BuildingType::Storehouse, world.makeMapPoint(enemyPos + Position(4, 0)),
                                        curPlayer + 1, Nation::Romans);
        if(numCounterAttackers > 0)
            addMilitary(BuildingType::Fortress, world.makeMapPoint(enemyPos + Position(0, 8)), curPlayer + 1,
                        numCounterAttackers, 4);
        addMilitary(BuildingType::Fortress, frontPos, curPlayer, 8, 4);
        // The border is close enough to see the target
        world.makeVisibleAroundPoint(enemyPos, 10, curPlayer);
        for(const MapPoint pt : world.getPointsInRadius(enemyPos, 10))
            world.getNodeWriteable(pt).fow[curPlayer].visibility = Visibility::Visible;
    }
    bool isAttacked()
    {
        const auto* target = world.getSpecObj<nobMilitary>(enemyPos);
        return !target || target->getPlayer() == curPlayer || target->isUnderAttack();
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
    world.setEconHandler(std::make_unique<EconomyModeHandler>(em.getCurrentGF() + numMinutes * 1200));
    const auto goals = advai::planEconomyGoals(world.getEconHandler()->getGoodTypesToCollect(), 3u, 7u, 0u);
    // The goods are chosen randomly, use any workplace that wastes them
    std::optional<BuildingType> type;
    for(const BuildingType bt : {BuildingType::Sawmill, BuildingType::Mill, BuildingType::Bakery, BuildingType::Mint,
                                 BuildingType::Brewery, BuildingType::Ironsmelter})
    {
        if(goals.paused[bt])
            type = bt;
    }
    BOOST_TEST_REQUIRE(type.has_value());
    const MapPoint pos = world.makeMapPoint(hqPos + Position(4, 0));
    const auto* workplace =
      dynamic_cast<nobUsual*>(BuildingFactory::createBuilding(world, *type, pos, curPlayer, Nation::Romans));
    BOOST_TEST_REQUIRE(workplace);

    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto runMinutes = [&](unsigned minutes) {
        for(unsigned gf = 0; gf < minutes * 1200; gf++)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
        }
    };
    runMinutes(2);
    BOOST_TEST(!workplace->isProductionDisabled());
    runMinutes(5);
    BOOST_TEST(workplace->isProductionDisabled());
    // The game may go on afterwards
    runMinutes(5);
    BOOST_TEST(!workplace->isProductionDisabled());
}

namespace {
/// Land where military buildings fit only at a single spot close to the border in the east
struct SingleMilitarySiteFixture : FrontFixture
{
    const MapPoint sitePos;

    explicit SingleMilitarySiteFixture(int distance = 7, unsigned siteRadius = 2)
        : sitePos(world.makeMapPoint(hqPos + Position(distance, 0)))
    {
        GoodsAndPeopleCounts goods;
        goods.goods[GoodType::Axe] = 10;
        goods.goods[GoodType::PickAxe] = 10;
        goods.people[Job::Private] = 20;
        world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
        // Too strong to advance towards
        goods.people[Job::General] = 30;
        world.getSpecObj<nobBaseWarehouse>(world.getPlayer(curPlayer + 1).getHQPos())->addToInventory(goods, true);
        const auto mountain =
          world.getDescription().terrain.find([](const TerrainDesc& t) { return t.is(ETerrain::Mineable); });
        // The other buildings fit around the HQ and west of the spot
        RTTR_FOREACH_PT(MapPoint, world.getSize())
        {
            if(world.calcDistance(pt, hqPos) < 5 || world.calcDistance(pt, hqPos) > static_cast<unsigned>(distance) + 5
               || world.calcDistance(pt, sitePos) <= siteRadius
               || world.calcDistance(pt, world.makeMapPoint(sitePos - Position(6, 0))) <= 3)
                continue;
            MapNode& node = world.getNodeWriteable(pt);
            node.t1 = node.t2 = mountain;
        }
        world.initAfterLoad();
    }
    bool runUntilExpanded(unsigned maxGFs)
    {
        const BuildingRegister& blds = world.getPlayer(curPlayer).getBuildingRegister();
        const std::size_t numBuildings = blds.getMilitaryBuildings().size();
        return runUntil(maxGFs, [&] { return blds.getMilitaryBuildings().size() > numBuildings; });
    }
};
/// The same far away from the HQ
struct DistantMilitarySiteFixture : SingleMilitarySiteFixture
{
    DistantMilitarySiteFixture() : SingleMilitarySiteFixture(22, 3)
    {
        const MapPoint fortressPos = world.makeMapPoint(hqPos + Position(16, 0));
        addMilitary(BuildingType::Fortress, fortressPos, curPlayer, 1, 0);
        connectEastwards(hqPos, 16);
    }
};
} // namespace

BOOST_FIXTURE_TEST_CASE(AdvancedAIGivesUpBuildingForMilitary, SingleMilitarySiteFixture)
{
    // The only spot is taken, but there is another sawmill
    for(const MapPoint pt : {sitePos, world.makeMapPoint(hqPos - Position(4, 0))})
        BOOST_TEST_REQUIRE(
          BuildingFactory::createBuilding(world, BuildingType::Sawmill, pt, curPlayer, Nation::Romans));
    world.BuildRoad(curPlayer, false, world.getNeighbour(sitePos, Direction::SouthEast),
                    std::vector<Direction>(7, Direction::West));
    BOOST_TEST(runUntilExpanded(30000));
}

// Without more land the game is lost, so even the only sawmill has to go
BOOST_FIXTURE_TEST_CASE(AdvancedAIGivesUpOnlySawmillForFirstMilitary, SingleMilitarySiteFixture)
{
    BOOST_TEST_REQUIRE(
      BuildingFactory::createBuilding(world, BuildingType::Sawmill, sitePos, curPlayer, Nation::Romans));
    world.BuildRoad(curPlayer, false, world.getNeighbour(sitePos, Direction::SouthEast),
                    std::vector<Direction>(7, Direction::West));
    BOOST_TEST(runUntilExpanded(30000));
}

// Foresters would plant trees on the only spot again and again
BOOST_FIXTURE_TEST_CASE(AdvancedAIPausesForesterWhenHemmedIn, SingleMilitarySiteFixture)
{
    for(const MapPoint pt : world.getPointsInRadiusWithCenter(sitePos, 2))
        if(!world.getNode(pt).obj)
            world.setNO(pt, new noTree(pt, 0, 3));
    BOOST_TEST_REQUIRE(BuildingFactory::createBuilding(
      world, BuildingType::Sawmill, world.makeMapPoint(hqPos - Position(4, 0)), curPlayer, Nation::Romans));
    for(const Position offset : {Position(-3, 3), Position(-3, -3)})
        BOOST_TEST_REQUIRE(BuildingFactory::createBuilding(
          world, BuildingType::Woodcutter, world.makeMapPoint(hqPos + offset), curPlayer, Nation::Romans));
    const auto* forester = static_cast<const nobUsual*>(BuildingFactory::createBuilding(
      world, BuildingType::Forester, world.makeMapPoint(hqPos + Position(3, 2)), curPlayer, Nation::Romans));
    BOOST_TEST_REQUIRE(forester);
    world.initAfterLoad();
    BOOST_TEST(runUntil(10000, [&] { return forester->isProductionDisabled(); }));
    // With the new land there is no reason to pause anymore
    BOOST_TEST(runUntilExpanded(30000));
    BOOST_TEST(runUntil(10000, [&] { return !forester->isProductionDisabled(); }));
}

// There are already enough woodcutters but none of them is close
BOOST_FIXTURE_TEST_CASE(AdvancedAIClearsTreesForMilitary, DistantMilitarySiteFixture)
{
    for(const Position& offset :
        {Position(-4, 0), Position(-2, -3), Position(1, -4), Position(-2, 3), Position(1, 4), Position(3, -2)})
        BOOST_TEST_REQUIRE(BuildingFactory::createBuilding(
          world, BuildingType::Woodcutter, world.makeMapPoint(hqPos + offset), curPlayer, Nation::Romans));
    // They stay as long as there are trees
    for(const MapPoint pt : world.getPointsInRadius(hqPos, 7))
        if(pt.x < hqPos.x && world.calcDistance(pt, hqPos) >= 5 && !world.getNode(pt).obj)
            world.setNO(pt, new noTree(pt, 0, 3));
    for(const MapPoint pt : world.getPointsInRadiusWithCenter(sitePos, 3))
        if(!world.getNode(pt).obj)
            world.setNO(pt, new noTree(pt, 0, 3));
    world.initAfterLoad();
    BOOST_TEST(runUntilExpanded(32000));
}

// There is no axe left for another woodcutter
BOOST_FIXTURE_TEST_CASE(AdvancedAIMovesWoodcutterForMilitary, DistantMilitarySiteFixture)
{
    const std::vector<Position> hutOffsets{Position(-4, 0), Position(-2, -3), Position(1, -4),
                                           Position(-2, 3), Position(1, 4),   Position(3, -2)};
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    // The carriers of the road have to be gone before the HQ gets cleared
    for(unsigned gf = 0; gf < 1000; gf++)
        em.executeNextGF();
    hq->clear();
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 250;
    goods.goods[GoodType::Stones] = 100;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    goods.people[Job::Private] = 20;
    goods.people[Job::Woodcutter] = static_cast<unsigned>(hutOffsets.size());
    hq->addToInventory(goods, true);
    for(const Position& offset : hutOffsets)
        BOOST_TEST_REQUIRE(BuildingFactory::createBuilding(
          world, BuildingType::Woodcutter, world.makeMapPoint(hqPos + offset), curPlayer, Nation::Romans));
    // They stay as long as there are trees
    for(const MapPoint pt : world.getPointsInRadius(hqPos, 7))
        if(pt.x < hqPos.x && world.calcDistance(pt, hqPos) >= 5 && !world.getNode(pt).obj)
            world.setNO(pt, new noTree(pt, 0, 3));
    for(const MapPoint pt : world.getPointsInRadiusWithCenter(sitePos, 3))
        if(!world.getNode(pt).obj)
            world.setNO(pt, new noTree(pt, 0, 3));
    world.initAfterLoad();
    // Later on one of the huts is given up anyway because it runs out of trees
    BOOST_TEST(runUntilExpanded(17000));
}

namespace {
/// The only place for a hut close to the trees is taken by another building
struct TakenHutSpotFixture : DistantMilitarySiteFixture
{
    const MapPoint takenPos;

    explicit TakenHutSpotFixture(BuildingType type = BuildingType::Forester)
        : takenPos(world.makeMapPoint(hqPos + Position(17, 3)))
    {
        const auto mountain =
          world.getDescription().terrain.find([](const TerrainDesc& t) { return t.is(ETerrain::Mineable); });
        for(const MapPoint pt : world.getPointsInRadius(world.makeMapPoint(hqPos + Position(16, 0)), 6))
        {
            if(world.calcDistance(pt, takenPos) > 1 && world.calcDistance(pt, sitePos) > 3)
            {
                MapNode& node = world.getNodeWriteable(pt);
                node.t1 = node.t2 = mountain;
            }
        }
        for(const Position& offset : {Position(-4, 0), Position(-2, -3), Position(-2, 3)})
            BOOST_TEST_REQUIRE(BuildingFactory::createBuilding(
              world, BuildingType::Woodcutter, world.makeMapPoint(hqPos + offset), curPlayer, Nation::Romans));
        BOOST_TEST_REQUIRE(BuildingFactory::createBuilding(world, type, takenPos, curPlayer, Nation::Romans));
        BOOST_TEST_REQUIRE(BuildingFactory::createBuilding(
          world, BuildingType::Forester, world.makeMapPoint(hqPos + Position(3, -2)), curPlayer, Nation::Romans));
        for(const MapPoint pt : world.getPointsInRadiusWithCenter(sitePos, 3))
            if(!world.getNode(pt).obj)
                world.setNO(pt, new noTree(pt, 0, 3));
        world.initAfterLoad();
    }
    bool runUntilSpotIsFree(unsigned maxGFs)
    {
        return runUntil(maxGFs, [&] { return !world.getSpecObj<nobUsual>(takenPos); });
    }
};
struct FarmAtHutSpotFixture : TakenHutSpotFixture
{
    FarmAtHutSpotFixture() : TakenHutSpotFixture(BuildingType::Farm) {}
};
} // namespace

BOOST_FIXTURE_TEST_CASE(AdvancedAIGivesUpForesterForWoodcutter, TakenHutSpotFixture)
{
    BOOST_TEST(runUntilSpotIsFree(3000));
    BOOST_TEST(runUntilExpanded(20000));
}

// With more land there is no hurry, but it must not stop growing either
BOOST_FIXTURE_TEST_CASE(AdvancedAIGivesUpFarmWhenLandIsFull, FarmAtHutSpotFixture)
{
    for(const Position& offset : {Position(-3, 2), Position(0, 4), Position(3, 2)})
        addMilitary(BuildingType::Barracks, world.makeMapPoint(hqPos + offset), curPlayer, 1, 0);
    world.initAfterLoad();
    BOOST_TEST(!runUntilSpotIsFree(3000));
    BOOST_TEST(runUntilSpotIsFree(10000));
    BOOST_TEST(runUntilExpanded(20000));
}

// The spot itself is free but no road leads there
BOOST_FIXTURE_TEST_CASE(AdvancedAIClearsWayToMilitarySite, DistantMilitarySiteFixture)
{
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 100;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    // There are already enough woodcutters but none of them is close
    for(const Position& offset :
        {Position(-4, 0), Position(-2, -3), Position(1, -4), Position(-2, 3), Position(1, 4), Position(3, -2)})
        BOOST_TEST_REQUIRE(BuildingFactory::createBuilding(
          world, BuildingType::Woodcutter, world.makeMapPoint(hqPos + offset), curPlayer, Nation::Romans));
    for(const MapPoint pt : world.getPointsInRadius(hqPos, 7))
        if(pt.x < hqPos.x && world.calcDistance(pt, hqPos) >= 5 && !world.getNode(pt).obj)
            world.setNO(pt, new noTree(pt, 0, 3));
    for(const MapPoint pt : world.getPointsInRadius(sitePos, 6))
        if(world.calcDistance(pt, sitePos) >= 3 && !world.getNode(pt).obj)
            world.setNO(pt, new noTree(pt, 0, 3));
    // They replant the trees as fast as they get cut
    for(const Position& offset : {Position(13, 2), Position(14, -3)})
        BOOST_TEST_REQUIRE(BuildingFactory::createBuilding(
          world, BuildingType::Forester, world.makeMapPoint(hqPos + offset), curPlayer, Nation::Romans));
    world.initAfterLoad();
    BOOST_TEST_REQUIRE(world.getBQ(sitePos, curPlayer) >= BuildingQuality::Hut);
    BOOST_TEST(runUntilExpanded(20000));
}

// The flag of the outpost is the only one from which a road leads to the last free spot
BOOST_FIXTURE_TEST_CASE(AdvancedAIExpandsBeyondOutpostWithFewSoldiers, DistantMilitarySiteFixture)
{
    const MapPoint fortressPos = world.makeMapPoint(hqPos + Position(16, 0));
    const auto water = getWaterTerrain(world.getDescription());
    RTTR_FOREACH_PT(MapPoint, world.getSize())
    {
        if(pt.y != hqPos.y && pt.x >= fortressPos.x - 9 && pt.x <= fortressPos.x + 3)
            world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = water;
    }
    world.initAfterLoad();
    BOOST_TEST_REQUIRE(world.getBQ(sitePos, curPlayer) >= BuildingQuality::Hut);
    BOOST_TEST(runUntilExpanded(20000));
}

// The flag is already part of a road, so it doesn't matter that there is no space for another one
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsAtConnectedFlag, SingleMilitarySiteFixture)
{
    const MapPoint flagPos = world.getNeighbour(sitePos, Direction::SouthEast);
    world.SetFlag(flagPos, curPlayer);
    world.BuildRoad(curPlayer, false, flagPos, std::vector<Direction>(7, Direction::West));
    // This keeps the road in use
    BOOST_TEST_REQUIRE(BuildingFactory::createBuilding(
      world, BuildingType::Sawmill, world.makeMapPoint(hqPos + Position(6, 2)), curPlayer, Nation::Romans));
    world.BuildRoad(curPlayer, false, flagPos, std::vector<Direction>(2, Direction::SouthWest));
    // Nowhere else is any space left
    for(const MapPoint pt : world.getPointsInRadius(sitePos, 3))
    {
        if(!world.getNode(pt).obj && !world.isOnRoad(pt))
            world.setNO(pt, new noStaticObject(pt, 500));
    }
    world.initAfterLoad();
    BOOST_TEST_REQUIRE(world.getBQ(sitePos, curPlayer) >= BuildingQuality::Hut);
    BOOST_TEST(runUntilExpanded(20000));
}

namespace {
/// The only way out leads across a narrow land bridge blocked by trees
struct TreesOnLandBridgeFixture : SingleMilitarySiteFixture
{
    const MapPoint treePos;

    TreesOnLandBridgeFixture() : treePos(world.makeMapPoint(hqPos + Position(4, 0)))
    {
        const auto water = getWaterTerrain(world.getDescription());
        RTTR_FOREACH_PT(MapPoint, world.getSize())
        {
            if(pt.y != hqPos.y && pt.x >= hqPos.x + 3 && pt.x <= hqPos.x + 5)
                world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = water;
        }
        for(const MapPoint pt : {treePos, world.getNeighbour(treePos, Direction::SouthEast)})
            world.setNO(pt, new noTree(pt, 0, 3));
        world.initAfterLoad();
        BOOST_TEST_REQUIRE(world.getBQ(sitePos, curPlayer) >= BuildingQuality::Hut);
    }
};
} // namespace

// Without the way out the game is lost, so another building has to make room for the woodcutter
BOOST_FIXTURE_TEST_CASE(AdvancedAIGivesUpBuildingForWayOut, TreesOnLandBridgeFixture)
{
    const MapPoint farmPos = world.makeMapPoint(hqPos + Position(1, -3));
    for(const auto& bld :
        {std::make_pair(BuildingType::Farm, Position(1, -3)), std::make_pair(BuildingType::Sawmill, Position(-4, 0)),
         std::make_pair(BuildingType::Woodcutter, Position(-2, -3)),
         std::make_pair(BuildingType::Woodcutter, Position(-2, 3))})
    {
        BOOST_TEST_REQUIRE(BuildingFactory::createBuilding(world, bld.first, world.makeMapPoint(hqPos + bld.second),
                                                           curPlayer, Nation::Romans));
    }
    world.BuildRoad(curPlayer, false, world.getNeighbour(farmPos, Direction::SouthEast),
                    std::vector<Direction>(3, Direction::SouthWest));
    world.initAfterLoad();
    for(const MapPoint pt : world.getPointsInRadius(treePos, 6))
    {
        if(pt.x < treePos.x && !world.getNode(pt).obj && world.getBQ(pt, curPlayer) >= BuildingQuality::Hut)
            world.setNO(pt, new noStaticObject(pt, 500));
    }
    world.initAfterLoad();
    BOOST_TEST(runUntilExpanded(40000));
    // The woodcutter may stand in the same place
    BOOST_TEST(world.getPlayer(curPlayer).getBuildingRegister().getBuildings(BuildingType::Farm).empty());
}

// The only road from there would lead across the building itself
BOOST_FIXTURE_TEST_CASE(AdvancedAIAvoidsSiteBlockingItsOwnRoad, SingleMilitarySiteFixture)
{
    const MapPoint flagPos = world.getNeighbour(sitePos, Direction::SouthEast);
    for(const Direction dir :
        {Direction::West, Direction::NorthEast, Direction::East, Direction::SouthEast, Direction::SouthWest})
    {
        const MapPoint pt = world.getNeighbour(flagPos, dir);
        world.setNO(pt, new noStaticObject(pt, 500));
    }
    world.initAfterLoad();
    BOOST_TEST_REQUIRE(world.getBQ(sitePos, curPlayer) >= BuildingQuality::Hut);
    BOOST_TEST(!runUntil(20000, [&] { return world.getSpecObj<noBuildingSite>(sitePos) != nullptr; }));
}

// Without ore there are never more soldiers, only new land may bring some
BOOST_FIXTURE_TEST_CASE(AdvancedAIExpandsWithStalledArmy, FrontFixture)
{
    // Too few soldiers for that many buildings, and each one is at the border
    for(const int y : {-14, 14})
    {
        for(int x = -21; x <= 21; x += 6)
            addMilitary(BuildingType::Barracks, world.makeMapPoint(hqPos + Position(x, y)), curPlayer, 1, 0);
    }
    RTTR_FOREACH_PT(MapPoint, world.getSize())
        world.getNodeWriteable(pt).resources = Resource();
    GoodsAndPeopleCounts goods;
    goods.people[Job::Private] = 7;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    // Too strong to advance towards
    goods.people[Job::General] = 30;
    world.getSpecObj<nobBaseWarehouse>(world.getPlayer(curPlayer + 1).getHQPos())->addToInventory(goods, true);
    world.initAfterLoad();
    const auto& sites = world.getPlayer(curPlayer).getBuildingRegister().getBuildingSites();
    const auto hasMilitarySite = [&] {
        return helpers::containsIf(
          sites, [](const noBuildingSite* site) { return BuildingProperties::isMilitary(site->getBuildingType()); });
    };
    BOOST_TEST(!runUntil(10000, hasMilitarySite));
    BOOST_TEST(runUntil(5000, hasMilitarySite));
}

// Barely manned buildings are quickly lost to a close enemy, so new soldiers have to strengthen the existing ones first
BOOST_FIXTURE_TEST_CASE(AdvancedAIStopsSpreadingItsSoldiersNearEnemy, FrontFixture)
{
    const MapPoint frontPos = world.makeMapPoint(hqPos + Position(12, 0));
    // One of them could attack, but not successfully
    addMilitary(BuildingType::Fortress, frontPos, curPlayer, 2, 0);
    for(int x = -21; x <= 21; x += 10)
        addMilitary(BuildingType::Barracks, world.makeMapPoint(hqPos + Position(x, 14)), curPlayer, 1, 0);
    addMilitary(BuildingType::Barracks, world.makeMapPoint(frontPos + Position(12, 0)), curPlayer + 1, 2, 4);
    // Ore would be worth another building even with few soldiers
    RTTR_FOREACH_PT(MapPoint, world.getSize())
        world.getNodeWriteable(pt).resources = Resource();
    // Too strong to advance towards
    GoodsAndPeopleCounts goods;
    goods.people[Job::General] = 30;
    world.getSpecObj<nobBaseWarehouse>(world.getPlayer(curPlayer + 1).getHQPos())->addToInventory(goods, true);
    goods.people[Job::General] = 0;
    goods.people[Job::Private] = 5;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    world.initAfterLoad();
    const BuildingRegister& blds = world.getPlayer(curPlayer).getBuildingRegister();
    const auto countMilitary = [&] {
        return blds.getMilitaryBuildings().size()
               + helpers::countIf(blds.getBuildingSites(), [](const noBuildingSite* site) {
                     return BuildingProperties::isMilitary(site->getBuildingType());
                 });
    };
    const auto addSoldiers = [&](unsigned count) {
        GoodsAndPeopleCounts soldiers;
        soldiers.people[Job::Private] = count;
        world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(soldiers, true);
    };
    // The enemy has to be noticed first
    runUntil(1000, [] { return false; });
    // There are now more than two soldiers for each of ten buildings
    addSoldiers(12);
    BOOST_TEST(!runUntil(6000, [&] { return countMilitary() > 10; }));
    addSoldiers(60);
    BOOST_TEST(runUntil(3000, [&] { return countMilitary() > 10; }));
}

// Gold is worthless without a mint, even a long way is better than none at all
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsFirstMintFarFromGoldMine, FrontFixture)
{
    elapsedGFs = economyFirstGFs;
    const MapPoint minePos = world.makeMapPoint(hqPos - Position(18, 0));
    addMilitary(BuildingType::Fortress, world.makeMapPoint(hqPos - Position(13, 3)), curPlayer, 1, 0);
    BOOST_TEST_REQUIRE(
      BuildingFactory::createBuilding(world, BuildingType::GoldMine, minePos, curPlayer, Nation::Romans));
    // Only huts fit close to the mine
    constexpr unsigned searchRadius = 14;
    for(const MapPoint pt : world.getPointsInRadius(minePos, searchRadius + 2))
        if(world.calcDistance(pt, hqPos) > 2)
            world.getNodeWriteable(pt).altitude = 10 + (pt.x % 2) * 3;
    world.initAfterLoad();
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Coal] = 20;
    goods.goods[GoodType::Gold] = 20;
    goods.people[Job::IronFounder] = 2; // Otherwise the crucibles are kept for them
    goods.people[Job::Minter] = 1;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    BOOST_TEST(runUntil(8000, [&] {
        return helpers::containsIf(
          world.getPlayer(curPlayer).getBuildingRegister().getBuildingSites(),
          [](const noBuildingSite* site) { return site->getBuildingType() == BuildingType::Mint; });
    }));
}

// Without new stones the last ones are for the buildings which turn ore into soldiers
BOOST_FIXTURE_TEST_CASE(AdvancedAISavesStonesForFirstWeapons, LargeWorldWithGCExecution)
{
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 200;
    goods.goods[GoodType::Stones] = 14;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    goods.people[Job::Planer] = 10;
    goods.people[Job::Private] = 20;
    goods.people[Job::IronFounder] = 1;
    goods.people[Job::Armorer] = 1;
    goods.people[Job::Brewer] = 1;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    // The opening is done
    const std::pair<BuildingType, Position> buildings[] = {
      {BuildingType::Sawmill, {-4, 0}},   {BuildingType::Woodcutter, {-7, 0}}, {BuildingType::Woodcutter, {-7, 4}},
      {BuildingType::Forester, {-7, -4}}, {BuildingType::Quarry, {-4, -4}},    {BuildingType::Quarry, {4, -4}},
      {BuildingType::CoalMine, {4, 0}},   {BuildingType::IronMine, {7, 0}},    {BuildingType::Sawmill, {-4, 4}},
      {BuildingType::Farm, {0, -5}},      {BuildingType::Farm, {0, 5}}};
    for(const auto& bld : buildings)
        BOOST_TEST_REQUIRE(BuildingFactory::createBuilding(world, bld.first, world.makeMapPoint(hqPos + bld.second),
                                                           curPlayer, Nation::Romans));
    world.initAfterLoad();
    const BuildingRegister& blds = world.getPlayer(curPlayer).getBuildingRegister();
    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto canArmSoldiers = [&]() {
        return !blds.getBuildings(BuildingType::Ironsmelter).empty() && !blds.getBuildings(BuildingType::Armory).empty()
               && !blds.getBuildings(BuildingType::Brewery).empty();
    };
    for(unsigned gf = 0; gf < 30000 && !canArmSoldiers(); gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF() + economyFirstGFs, true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST(canArmSoldiers());
}

// Swords only become soldiers with beer
BOOST_FIXTURE_TEST_CASE(AdvancedAIPlansBreweriesForUnusedSwords, FrontFixture)
{
    elapsedGFs = economyFirstGFs;
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Sword] = 30;
    for(const Tool tool : helpers::enumRange<Tool>())
        goods.goods[TOOL_TO_GOOD[tool]] = 20;
    goods.people[Job::Helper] = 50;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    // Farms need a lot of land
    for(const Position& offset : {Position(-14, 0), Position(0, -14), Position(0, 14)})
        addMilitary(BuildingType::Fortress, world.makeMapPoint(hqPos + offset), curPlayer, 1, 0);
    int x = -6;
    for(const BuildingType bt : {BuildingType::Armory, BuildingType::Brewery, BuildingType::Ironsmelter})
    {
        x += 3;
        if(x == 0)
            x += 3;
        const MapPoint pos = world.makeMapPoint(hqPos + Position(x, 4));
        BOOST_TEST_REQUIRE(BuildingFactory::createBuilding(world, bt, pos, curPlayer, Nation::Romans));
        world.recalcBQAroundPointBig(pos);
    }

    const BuildingRegister& blds = world.getPlayer(curPlayer).getBuildingRegister();
    // One brewery is enough for a single armory, the others need grain too
    BOOST_TEST(runUntil(8000, [&] {
        return blds.getBuildings(BuildingType::Farm).size()
                 + helpers::countIf(
                   blds.getBuildingSites(),
                   [](const noBuildingSite* site) { return site->getBuildingType() == BuildingType::Farm; })
               >= 6u;
    }));
}

// Grain is better used for soldiers than for bread, even if the farms do not yield much yet
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsMoreBreweriesForUnusedSwords, FrontFixture)
{
    elapsedGFs = economyFirstGFs;
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Sword] = 30;
    goods.people[Job::Brewer] = 5;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    addMilitary(BuildingType::Fortress, world.makeMapPoint(hqPos + Position(-14, 0)), curPlayer, 1, 0);
    const std::pair<BuildingType, Position> buildings[] = {{BuildingType::Armory, {-3, 4}},
                                                           {BuildingType::Brewery, {3, 4}},
                                                           {BuildingType::Ironsmelter, {6, 4}},
                                                           {BuildingType::Farm, {0, -5}},
                                                           {BuildingType::Well, {4, -3}}};
    for(const auto& bld : buildings)
    {
        const MapPoint pos = world.makeMapPoint(hqPos + bld.second);
        BOOST_TEST_REQUIRE(BuildingFactory::createBuilding(world, bld.first, pos, curPlayer, Nation::Romans));
        world.recalcBQAroundPointBig(pos);
    }
    const BuildingRegister& blds = world.getPlayer(curPlayer).getBuildingRegister();
    BOOST_TEST(runUntil(8000, [&] { return containsBldType(blds.getBuildingSites(), BuildingType::Brewery); }));
}

// Nothing but flags fits next to granite, so workplaces need somebody to clear it even if there are enough stones
BOOST_FIXTURE_TEST_CASE(AdvancedAIClearsGraniteForWorkplaces, FrontFixture)
{
    const MapPoint sitePos = world.makeMapPoint(hqPos + Position(7, 0));
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::PickAxe] = 20;
    goods.goods[GoodType::Stones] = 500;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    // Everywhere else there is only space for huts
    RTTR_FOREACH_PT(MapPoint, world.getSize())
    {
        if(world.calcDistance(pt, hqPos) > 2 && world.calcDistance(pt, sitePos) > 3)
            world.getNodeWriteable(pt).altitude = 10 + (pt.x % 2) * 3;
    }
    // The opening is done
    const std::pair<BuildingType, Position> buildings[] = {
      {BuildingType::Sawmill, {-4, 0}},   {BuildingType::Woodcutter, {-7, 0}}, {BuildingType::Woodcutter, {-7, 4}},
      {BuildingType::Forester, {-7, -4}}, {BuildingType::Quarry, {-4, -4}},    {BuildingType::Woodcutter, {-10, 0}},
      {BuildingType::Quarry, {-10, 4}},   {BuildingType::Farm, {0, -5}},       {BuildingType::Farm, {0, 5}},
      {BuildingType::Sawmill, {-4, 4}}};
    for(const auto& bld : buildings)
        BOOST_TEST_REQUIRE(BuildingFactory::createBuilding(world, bld.first, world.makeMapPoint(hqPos + bld.second),
                                                           curPlayer, Nation::Romans));
    for(const MapPoint pt : world.getNeighbours(sitePos))
        if(!world.getNode(pt).obj)
            world.setNO(pt, new noGranite(GraniteType::One, 0));
    world.initAfterLoad();
    // The farms need a mill
    BOOST_TEST(runUntil(32000, [&] {
        return !world.getPlayer(curPlayer).getBuildingRegister().getBuildings(BuildingType::Mill).empty();
    }));
}

namespace {
/// A conquered building whose land is separated from the land around the HQ by a neutral strip
struct CutOffLandFixture : LargeWorldWithGCExecution2P
{
    const MapPoint hqPos;
    const nobMilitary* cutOff = nullptr;

    explicit CutOffLandFixture(unsigned numAxes = 10) : hqPos(world.getPlayer(curPlayer).getHQPos())
    {
        auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
        GoodsAndPeopleCounts goods;
        goods.goods[GoodType::Boards] = 200;
        goods.goods[GoodType::Stones] = 200;
        goods.goods[GoodType::Axe] = numAxes;
        goods.people[Job::Helper] = 100;
        goods.people[Job::Builder] = 10;
        goods.people[Job::General] = 60;
        hq->addToInventory(goods, true);

        const MapPoint pos = world.makeMapPoint(hqPos + Position(24, 0));
        auto* bld = static_cast<nobMilitary*>(
          BuildingFactory::createBuilding(world, BuildingType::Barracks, pos, curPlayer, Nation::Romans));
        world.addFigure(pos, std::make_unique<nofPassiveSoldier>(pos, curPlayer, bld, bld, 0)).walkToGoal();
        world.getPlayer(curPlayer).increaseInventoryJob(Job::Private, 1);
        cutOff = bld;
    }

    /// Across the whole height of the land
    void plantForest(int fromX, int toX)
    {
        for(int y = -20; y <= 20; ++y)
        {
            for(int x = fromX; x <= toX; ++x)
            {
                const MapPoint pt = world.makeMapPoint(hqPos + Position(x, y));
                if(!world.getNode(pt).obj)
                    world.setNO(pt, new noTree(pt, 0, 3));
            }
        }
        world.initAfterLoad();
    }

    template<class T_Condition>
    bool runUntil(unsigned maxGFs, T_Condition&& condition)
    {
        const auto ai = AIFactory::create(AI::Info(AI::Type::Advanced, AI::Level::Hard), curPlayer, world);
        bool isDone = false;
        for(unsigned gf = 0; gf < maxGFs && !isDone; ++gf)
        {
            em.executeNextGF();
            if(gf % 750 == 0)
            {
                for(unsigned i = 0; i < world.getNumPlayers(); i++)
                    world.getPlayer(i).statisticStep();
            }
            const bool isNWF = gf % 5 == 0;
            ai->runGF(em.getCurrentGF(), isNWF);
            if(isNWF)
            {
                for(gc::GameCommandPtr& gc : ai->fetchGameCommands())
                    gc->execute(world, curPlayer);
            }
            isDone = condition(*ai);
        }
        return isDone;
    }

    bool runUntilConnected(unsigned maxGFs)
    {
        const noFlag& hqFlag = *world.getSpecObj<nobBaseWarehouse>(hqPos)->getFlag();
        return runUntil(
          maxGFs, [&](const auto& ai) { return ai.getAIInterface().findPathOnRoads(*cutOff->getFlag(), hqFlag); });
    }
};
struct CutOffLandWithoutAxesFixture : CutOffLandFixture
{
    CutOffLandWithoutAxesFixture() : CutOffLandFixture(0) {}
};
} // namespace

// No soldiers get to conquered buildings as long as there is foreign land in between
BOOST_FIXTURE_TEST_CASE(AdvancedAIJoinsCutOffLand, CutOffLandFixture)
{
    BOOST_TEST(runUntilConnected(8000));
}

// Reinforcements only arrive on roads, even if the enemy is stronger and close
BOOST_FIXTURE_TEST_CASE(AdvancedAIConnectsBuildingAtFrontToStrongerEnemy, LargeWorldWithGCExecution2P)
{
    const MapPoint hqPos = world.getPlayer(curPlayer).getHQPos();
    GoodsAndPeopleCounts goods;
    goods.people[Job::Helper] = 100;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    goods.people[Job::General] = 100;
    world.getSpecObj<nobBaseWarehouse>(world.getPlayer(1 - curPlayer).getHQPos())->addToInventory(goods, true);

    const auto addMilitary = [&](BuildingType type, int distance, unsigned char player) {
        const MapPoint pos = world.makeMapPoint(hqPos + Position(distance, 0));
        auto* bld =
          static_cast<nobMilitary*>(BuildingFactory::createBuilding(world, type, pos, player, Nation::Romans));
        world.addFigure(pos, std::make_unique<nofPassiveSoldier>(pos, player, bld, bld, 0)).walkToGoal();
        world.getPlayer(player).increaseInventoryJob(Job::Private, 1);
        return bld;
    };
    const nobMilitary* conquered = addMilitary(BuildingType::Watchtower, 10, curPlayer);
    addMilitary(BuildingType::Watchtower, 24, 1 - curPlayer);
    BOOST_TEST_REQUIRE((conquered->getFrontierDistance() != FrontierDistance::Far));

    const auto ai = AIFactory::create(AI::Info(AI::Type::Advanced, AI::Level::Hard), curPlayer, world);
    const noFlag& hqFlag = *world.getSpecObj<nobBaseWarehouse>(hqPos)->getFlag();
    const auto isConnected = [&]() { return ai->getAIInterface().findPathOnRoads(*conquered->getFlag(), hqFlag); };
    for(unsigned gf = 0; gf < 3000 && !isConnected(); ++gf)
    {
        em.executeNextGF();
        if(gf % 750 == 0)
        {
            for(unsigned i = 0; i < world.getNumPlayers(); i++)
                world.getPlayer(i).statisticStep();
        }
        ai->runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai->fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST(isConnected());
}

// Behind the building is a lot of unused land, but there is only one way through the water
BOOST_FIXTURE_TEST_CASE(AdvancedAIDestroysBuildingOnOnlyWayToOwnLand, LargeWorldWithGCExecution)
{
    const auto water = world.getDescription().terrain.find(
      [](const TerrainDesc& desc) { return desc.kind == TerrainKind::Water && !desc.is(ETerrain::Walkable); });
    BOOST_TEST_REQUIRE(!!water);
    const MapPoint passagePos = world.makeMapPoint(hqPos + Position(0, 4));
    for(int y = 3; y <= 4; ++y)
    {
        for(MapPoint pt(0, world.makeMapPoint(hqPos + Position(0, y)).y); pt.x < world.getWidth(); ++pt.x)
        {
            if(pt != passagePos && pt != world.getNeighbour(passagePos, Direction::NorthWest))
                world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = water;
        }
    }
    world.getNodeWriteable(passagePos).t2 = water;
    world.initAfterLoad();
    const MapPoint behindPos = world.makeMapPoint(hqPos + Position(0, 7));
    const MapPoint hqFlagPos = world.getNeighbour(hqPos, Direction::SouthEast);
    BOOST_TEST_REQUIRE(!!world.findHumanPath(hqFlagPos, behindPos, 20));
    BuildingFactory::createBuilding(world, BuildingType::PigFarm, passagePos, curPlayer, Nation::Romans);
    BOOST_TEST_REQUIRE(!world.findHumanPath(hqFlagPos, behindPos, 20));
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 50;
    goods.goods[GoodType::Stones] = 50;
    goods.people[Job::Helper] = 50;
    goods.people[Job::Builder] = 10;
    goods.people[Job::Planer] = 10;
    goods.people[Job::Private] = 10;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);

    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    const auto isBlocked = [&] { return world.getSpecObj<noBaseBuilding>(passagePos) != nullptr; };
    for(unsigned gf = 0; gf < 6000 && isBlocked(); gf++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST(!isBlocked());
}

// Neither roads nor military buildings can be built in a dense forest
BOOST_FIXTURE_TEST_CASE(AdvancedAIClearsForestTowardsCutOffLand, CutOffLandFixture)
{
    plantForest(7, 20);
    BOOST_TEST(runUntilConnected(45000));
}

// Nobody clears anything from an empty hut
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsNoHutsInForestWithoutAxe, CutOffLandWithoutAxesFixture)
{
    plantForest(7, 20);
    runUntilConnected(20000);
    const GamePlayer& player = world.getPlayer(curPlayer);
    const BuildingRegister& blds = player.getBuildingRegister();
    const auto numSites = helpers::countIf(blds.getBuildingSites(), [](const noBuildingSite* site) {
        return site->getBuildingType() == BuildingType::Woodcutter;
    });
    const auto numHuts = blds.getBuildings(BuildingType::Woodcutter).size() + numSites;
    BOOST_TEST(numHuts <= player.getInventory()[Job::Woodcutter] + player.getInventory()[GoodType::Axe]);
}

// The army waits while all axes are used in the hinterland
BOOST_FIXTURE_TEST_CASE(AdvancedAIMovesAxesToForestAtFront, CutOffLandWithoutAxesFixture)
{
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 1000;
    goods.people[Job::Woodcutter] = 8;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    const MapPoint fortressPos = world.makeMapPoint(hqPos - Position(14, 0));
    auto* fortress = static_cast<nobMilitary*>(
      BuildingFactory::createBuilding(world, BuildingType::Fortress, fortressPos, curPlayer, Nation::Romans));
    world.addFigure(fortressPos, std::make_unique<nofPassiveSoldier>(fortressPos, curPlayer, fortress, fortress, 0))
      .walkToGoal();
    world.getPlayer(curPlayer).increaseInventoryJob(Job::Private, 1);
    const MapPoint hqFlagPos = world.getSpecObj<nobBaseWarehouse>(hqPos)->getFlagPos();
    MapPoint previousFlag = hqFlagPos;
    int previousDistance = 0;
    for(const int distance : {4, 6, 8, 10, 14, 18, 20, 22, 24})
    {
        const MapPoint pos = world.makeMapPoint(hqPos - Position(distance, 0));
        if(pos != fortressPos)
            BOOST_TEST_REQUIRE(
              BuildingFactory::createBuilding(world, BuildingType::Woodcutter, pos, curPlayer, Nation::Romans));
        world.BuildRoad(curPlayer, false, previousFlag,
                        std::vector<Direction>(distance - previousDistance, Direction::West));
        previousFlag = world.makeMapPoint(hqFlagPos - Position(distance, 0));
        previousDistance = distance;
    }
    // Enough wood for all of them
    for(const MapPoint pt : world.getPointsInRadius(fortressPos, 11))
    {
        if(world.calcDistance(pt, world.makeMapPoint(Position(pt.x, hqPos.y))) >= 3 && !world.getNode(pt).obj)
            world.setNO(pt, new noTree(pt, 0, 3));
    }
    // No way around the forest
    RTTR_FOREACH_PT(MapPoint, world.getSize())
    {
        const int distance = static_cast<int>(pt.x) - static_cast<int>(hqPos.x);
        if((distance < -26 || distance > 26 || (distance >= 7 && distance <= 20)) && !world.getNode(pt).obj)
            world.setNO(pt, new noTree(pt, 0, 3));
    }
    world.initAfterLoad();
    const MapPoint edgePos = world.makeMapPoint(hqPos + Position(6, 0));
    BOOST_TEST(runUntil(40000, [&](const auto&) {
        const auto& woodcutters =
          world.getPlayer(curPlayer).getBuildingRegister().getBuildings(BuildingType::Woodcutter);
        return helpers::countIf(woodcutters,
                                [&](const nobUsual* hut) { return world.calcDistance(hut->getPos(), edgePos) <= 10; })
               >= 3;
    }));
}

// The same applies if the own land isn't interrupted
BOOST_FIXTURE_TEST_CASE(AdvancedAIClearsForestOnOwnLand, CutOffLandFixture)
{
    const MapPoint pos = world.makeMapPoint(hqPos + Position(19, 4));
    auto* bld = static_cast<nobMilitary*>(
      BuildingFactory::createBuilding(world, BuildingType::Fortress, pos, curPlayer, Nation::Romans));
    world.addFigure(pos, std::make_unique<nofPassiveSoldier>(pos, curPlayer, bld, bld, 0)).walkToGoal();
    world.getPlayer(curPlayer).increaseInventoryJob(Job::Private, 1);
    for(int x = 0; x <= 24; ++x)
        BOOST_TEST_REQUIRE(world.getNode(world.makeMapPoint(hqPos + Position(x, 0))).owner == curPlayer + 1);
    plantForest(6, 16);
    BOOST_TEST(runUntilConnected(45000));
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIGivesUpForesterWhereItClearsForest, CutOffLandFixture)
{
    const MapPoint pos = world.makeMapPoint(hqPos + Position(19, 4));
    auto* bld = static_cast<nobMilitary*>(
      BuildingFactory::createBuilding(world, BuildingType::Fortress, pos, curPlayer, Nation::Romans));
    world.addFigure(pos, std::make_unique<nofPassiveSoldier>(pos, curPlayer, bld, bld, 0)).walkToGoal();
    world.getPlayer(curPlayer).increaseInventoryJob(Job::Private, 1);
    // It would replant the forest as fast as it gets cleared
    const MapPoint foresterPos = world.makeMapPoint(hqPos + Position(11, 2));
    BOOST_TEST_REQUIRE(
      BuildingFactory::createBuilding(world, BuildingType::Forester, foresterPos, curPlayer, Nation::Romans));
    plantForest(6, 16);
    runUntilConnected(25000);
    const auto* forester = world.getSpecObj<noBuilding>(foresterPos);
    BOOST_TEST((!forester || forester->getBuildingType() != BuildingType::Forester));
}

// From the headquarters every board takes ages to get to a building site at the front
BOOST_FIXTURE_TEST_CASE(AdvancedAIStocksWarehouseAtFront, FrontFixture)
{
    for(const int distance : {14, 28, 42})
        addMilitary(BuildingType::Fortress, world.makeMapPoint(hqPos + Position(distance, 4)), curPlayer, 2, 0);
    constexpr unsigned distanceToStorehouse = 44;
    const MapPoint storehousePos = world.makeMapPoint(hqPos + Position(distanceToStorehouse, 0));
    auto* storehouse = static_cast<nobBaseWarehouse*>(
      BuildingFactory::createBuilding(world, BuildingType::Storehouse, storehousePos, curPlayer, Nation::Romans));
    BOOST_TEST_REQUIRE(storehouse);
    // With many carriers
    for(unsigned x = 0; x < distanceToStorehouse; x += 2)
        connectEastwards(world.makeMapPoint(hqPos + Position(x, 0)), 2);
    BOOST_TEST_REQUIRE(storehouse->getFlag()->getRoute(Direction::West));
    GoodsAndPeopleCounts goods;
    // Enough as a reserve in case of a lost headquarters
    goods.goods[GoodType::Boards] = goods.goods[GoodType::Stones] = 25;
    storehouse->addToInventory(goods, true);
    goods.goods[GoodType::Boards] = 500;
    goods.people[Job::General] = 30;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    world.initAfterLoad();
    BOOST_TEST(runUntil(10000, [&] { return storehouse->getNumRealWares(GoodType::Boards) >= 50u; }));
}

// Soldiers in a warehouse without a connection to the others would never get to the front
BOOST_FIXTURE_TEST_CASE(AdvancedAISpreadsBuildingMaterial, LargeWorldWithGCExecution)
{
    const MapPoint storehousePos = world.makeMapPoint(hqPos + Position(6, 0));
    const auto* storehouse = static_cast<nobBaseWarehouse*>(
      BuildingFactory::createBuilding(world, BuildingType::Storehouse, storehousePos, curPlayer, Nation::Romans));
    BOOST_TEST_REQUIRE(storehouse);
    world.initAfterLoad();
    auto* hq = world.getSpecObj<nobBaseWarehouse>(hqPos);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 500;
    goods.goods[GoodType::Stones] = 500;
    hq->addToInventory(goods, true);

    auto ai = AIFactory::create(AI::Info(AI::Type::Advanced, AI::Level::Hard), curPlayer, world);
    const auto hasReserve = [&]() {
        return storehouse->getNumRealWares(GoodType::Boards) >= 8u
               && storehouse->getNumRealWares(GoodType::Stones) >= 8u;
    };
    const auto isCollecting = [&]() {
        return storehouse->getInventorySetting(GoodType::Boards).isSet(EInventorySetting::Collect)
               || storehouse->getInventorySetting(GoodType::Stones).isSet(EInventorySetting::Collect);
    };
    BOOST_TEST_REQUIRE(!hasReserve());
    for(unsigned gf = 0; gf < 20000 && (!hasReserve() || isCollecting()); ++gf)
    {
        em.executeNextGF();
        ai->runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai->fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST(hasReserve());
    // Only a reserve: Most of it stays where it is
    BOOST_TEST(!isCollecting());
    BOOST_TEST(hq->getNumRealWares(GoodType::Boards) > storehouse->getNumRealWares(GoodType::Boards));
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIConnectsItsWarehouses, LargeWorldWithGCExecution)
{
    GamePlayer& player = world.getPlayer(curPlayer);
    const MapPoint storehousePos = world.makeMapPoint(hqPos + Position(6, 0));
    const auto* storehouse = static_cast<nobBaseWarehouse*>(
      BuildingFactory::createBuilding(world, BuildingType::Storehouse, storehousePos, curPlayer, Nation::Romans));
    BOOST_TEST_REQUIRE(storehouse);
    const auto* hqFlag = world.getSpecObj<nobBaseWarehouse>(hqPos)->getFlag();

    auto ai = AIFactory::create(AI::Info(AI::Type::Advanced, AI::Level::Hard), curPlayer, world);
    const auto isConnected = [&]() { return ai->getAIInterface().findPathOnRoads(*storehouse->getFlag(), *hqFlag); };
    BOOST_TEST_REQUIRE(player.getBuildingRegister().getStorehouses().size() == 2u);
    BOOST_TEST_REQUIRE(!isConnected());
    for(unsigned gf = 0; gf < 2000 && !isConnected(); ++gf)
    {
        em.executeNextGF();
        ai->runGF(em.getCurrentGF(), true);
        for(gc::GameCommandPtr& gc : ai->fetchGameCommands())
            gc->execute(world, curPlayer);
    }
    BOOST_TEST(isConnected());
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIFinishesSawmillWithVeryLowWares, BiggerWorldWithGCExecution)
{
    ggs.startWares = StartWares::VLow;
    addStartResources();
    for(const MapPoint& pt : world.getPointsInRadius(hqPos + MapPoint(5, 0), 2))
    {
        if(!world.getNode(pt).obj)
            world.setNO(pt, new noTree(pt, 0, 3));
    }
    world.initAfterLoad();

    const GamePlayer& player = world.getPlayer(curPlayer);
    const BuildingRegister& blds = player.getBuildingRegister();
    const unsigned startBoards = player.getInventory()[GoodType::Boards];
    BOOST_TEST_REQUIRE(startBoards > 0u);

    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    for(unsigned gf = 0; gf < 10000 && blds.getBuildings(BuildingType::Sawmill).empty(); gf++)
    {
        em.executeNextGF();
        const bool isNWF = gf % 5 == 0;
        if(isNWF)
        {
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
        }
        ai.runGF(em.getCurrentGF(), isNWF);

        // Until boards are produced only the start boards can be used
        unsigned boardsNeeded = 0;
        for(const noBuildingSite* site : blds.getBuildingSites())
            boardsNeeded += BUILDING_COSTS[site->getBuildingType()].boards;
        BOOST_TEST_REQUIRE(boardsNeeded <= startBoards);
    }
    BOOST_TEST(!blds.getBuildings(BuildingType::Sawmill).empty());
}

namespace {
struct WoodSupplyFixture : LargeWorldWithGCExecution
{
    static constexpr unsigned woodcutterRadius = 6;
    std::unique_ptr<AIPlayer> ai;

    WoodSupplyFixture()
    {
        GoodsAndPeopleCounts goods;
        goods.goods[GoodType::Axe] = 4;
        goods.goods[GoodType::Saw] = 2;
        goods.goods[GoodType::Shovel] = 4;
        goods.people[Job::Helper] = 50;
        goods.people[Job::Builder] = 5;
        goods.people[Job::Planer] = 5;
        world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    }
    void addGoods(GoodType good, unsigned count)
    {
        GoodsAndPeopleCounts goods;
        goods.goods[good] = count;
        world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
    }
    void plantTrees(MapPoint center, unsigned radius)
    {
        for(const MapPoint pt : world.getPointsInRadiusWithCenter(center, radius))
        {
            if(!world.getNode(pt).obj)
                world.setNO(pt, new noTree(pt, 0, 3));
        }
        world.initAfterLoad();
    }
    unsigned countTrees(MapPoint center, unsigned radius) const
    {
        const auto pts = world.getPointsInRadius(center, radius);
        return static_cast<unsigned>(std::count_if(
          pts.begin(), pts.end(), [this](MapPoint pt) { return world.getNO(pt)->getType() == NodalObjectType::Tree; }));
    }
    template<class T>
    bool runUntil(unsigned maxGFs, const T& condition)
    {
        if(!ai)
            ai = AIFactory::create(AI::Info(AI::Type::Advanced, AI::Level::Hard), curPlayer, world);
        for(unsigned gf = 0; gf < maxGFs && !condition(); ++gf)
        {
            em.executeNextGF();
            const bool isNWF = gf % 5 == 0;
            ai->runGF(em.getCurrentGF(), isNWF);
            if(isNWF)
            {
                for(gc::GameCommandPtr& gc : ai->fetchGameCommands())
                    gc->execute(world, curPlayer);
            }
        }
        return condition();
    }
    /// Is a woodcutter being built where it has trees to cut?
    bool hasWoodcutterSiteAtTrees() const
    {
        const BuildingRegister& blds = world.getPlayer(curPlayer).getBuildingRegister();
        return helpers::containsIf(blds.getBuildingSites(), [this](const noBuildingSite* site) {
            return site->getBuildingType() == BuildingType::Woodcutter
                   && countTrees(site->getPos(), woodcutterRadius) >= 3;
        });
    }
};
} // namespace

BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsWoodcuttersAtTrees, WoodSupplyFixture)
{
    addGoods(GoodType::Boards, 30);
    addGoods(GoodType::Stones, 30);
    plantTrees(world.makeMapPoint(hqPos + Position(-9, 0)), 1);
    const BuildingRegister& blds = world.getPlayer(curPlayer).getBuildingRegister();
    const auto hasWoodcutters = [&]() { return blds.getBuildings(BuildingType::Woodcutter).size() >= 2u; };
    BOOST_TEST_REQUIRE(runUntil(6000, hasWoodcutters));
    for(const nobUsual* woodcutter : blds.getBuildings(BuildingType::Woodcutter))
        BOOST_TEST(countTrees(woodcutter->getPos(), woodcutterRadius) >= 3u);
}

namespace {
struct NumWoodcuttersFixture : WorldWithGCExecution<1, 90, 90>
{
    /// Without soldiers the number of woodcutters depends only on the starting wares and the space for foresters
    unsigned countWoodcutters(const StartWares wares)
    {
        ggs.startWares = wares;
        GoodsAndPeopleCounts goods;
        goods.goods[GoodType::Boards] = 300;
        goods.goods[GoodType::Stones] = 300;
        goods.goods[GoodType::Axe] = goods.goods[GoodType::Saw] = goods.goods[GoodType::Shovel] = 20;
        goods.people[Job::Helper] = 80;
        goods.people[Job::Builder] = 15;
        goods.people[Job::Planer] = 15;
        world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
        const auto& woodcutters =
          world.getPlayer(curPlayer).getBuildingRegister().getBuildings(BuildingType::Woodcutter);
        advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
        std::size_t numWoodcutters = 0;
        for(unsigned gf = 0; gf < 15000; gf++)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
            numWoodcutters = std::max(numWoodcutters, woodcutters.size());
        }
        return numWoodcutters;
    }
};
} // namespace

// More wood means more land, but with few starting wares the boards are needed elsewhere first
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsMoreWoodcuttersWithNormalWares, NumWoodcuttersFixture)
{
    BOOST_TEST(countWoodcutters(StartWares::Normal) == 8u);
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsFewerWoodcuttersWithLowWares, NumWoodcuttersFixture)
{
    BOOST_TEST(countWoodcutters(StartWares::Low) == 6u);
}

// Two woodcutters run out of trees soon, then there are no boards for the military buildings that bring new land
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsFourWoodcuttersWithoutPlantSpace, NumWoodcuttersFixture)
{
    const auto barren = world.getDescription().terrain.find(
      [](const TerrainDesc& desc) { return desc.is(ETerrain::Buildable) && !desc.isVital(); });
    BOOST_TEST_REQUIRE(!!barren);
    RTTR_FOREACH_PT(MapPoint, world.getSize())
        world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = barren;
    for(const Position offset : {Position(-7, 0), Position(7, 0)})
    {
        for(const MapPoint pt : world.getPointsInRadiusWithCenter(world.makeMapPoint(hqPos + offset), 1))
            world.setNO(pt, new noTree(pt, 0, 3));
    }
    world.initAfterLoad();
    BOOST_TEST(countWoodcutters(StartWares::Low) == 4u);
}

namespace {
struct LandBeforeFarmsFixture : WorldWithGCExecution<1, 90, 90>
{
    /// Number of military buildings when the first farm is started
    unsigned countMilitaryBeforeFarm(const StartWares wares, const bool isScarce)
    {
        ggs.startWares = wares;
        if(isScarce)
        {
            // Further away from the HQ there is only space for huts between the trees
            RTTR_FOREACH_PT(MapPoint, world.getSize())
            {
                if(world.calcDistance(pt, hqPos) > 5 && pt.x % 3 == 0 && pt.y % 2 == 0
                   && world.getNO(pt)->getBM() == BlockingManner::None)
                    world.setNO(pt, new noTree(pt, 0, 3));
            }
            world.initAfterLoad();
        }
        GoodsAndPeopleCounts goods;
        goods.goods[GoodType::Boards] = 300;
        goods.goods[GoodType::Stones] = 300;
        goods.goods[GoodType::Axe] = goods.goods[GoodType::Saw] = goods.goods[GoodType::Shovel] = 20;
        goods.goods[GoodType::Scythe] = goods.goods[GoodType::Bow] = 5;
        goods.people[Job::Helper] = 80;
        goods.people[Job::Builder] = goods.people[Job::Planer] = 15;
        goods.people[Job::Private] = 40;
        world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(goods, true);
        const BuildingRegister& blds = world.getPlayer(curPlayer).getBuildingRegister();
        const auto countSites = [&](const auto& matches) {
            return helpers::countIf(blds.getBuildingSites(),
                                    [&](const noBuildingSite* site) { return matches(site->getBuildingType()); });
        };
        advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
        for(unsigned gf = 0; gf < 25000; gf++)
        {
            em.executeNextGF();
            ai.runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai.fetchGameCommands())
                gc->execute(world, curPlayer);
            if(countSites([](BuildingType bt) { return bt == BuildingType::Farm; }) > 0)
                break;
        }
        return blds.getMilitaryBuildings().size()
               + countSites([](BuildingType bt) { return BuildingProperties::isMilitary(bt); });
    }
};
} // namespace

// New land brings more than the first bread and beer if there is hardly any space left
BOOST_FIXTURE_TEST_CASE(AdvancedAITakesLandBeforeFarmsIfSpaceIsScarce, LandBeforeFarmsFixture)
{
    BOOST_TEST(countMilitaryBeforeFarm(StartWares::Low, true) >= 8u);
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsFarmsEarlyWithEnoughSpace, LandBeforeFarmsFixture)
{
    BOOST_TEST(countMilitaryBeforeFarm(StartWares::Low, false) < 8u);
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsFarmsEarlyWithNormalWares, LandBeforeFarmsFixture)
{
    BOOST_TEST(countMilitaryBeforeFarm(StartWares::Normal, true) < 8u);
}

// Otherwise the last boards are spread over the building sites and there will never be new ones
BOOST_FIXTURE_TEST_CASE(AdvancedAIUsesLastBoardsForWood, WoodSupplyFixture)
{
    addGoods(GoodType::Boards, 2);
    BuildingFactory::createBuilding(world, BuildingType::Sawmill, world.makeMapPoint(hqPos + Position(4, 0)), curPlayer,
                                    Nation::Romans);
    plantTrees(world.makeMapPoint(hqPos + Position(-8, 0)), 1);
    for(const Position offset : {Position(4, 4), Position(0, 5), Position(0, -5)})
    {
        const MapPoint pos = world.makeMapPoint(hqPos + offset);
        world.SetBuildingSite(BuildingType::Mill, pos, curPlayer);
        BOOST_TEST_REQUIRE(world.getSpecObj<noBuildingSite>(pos));
    }
    BOOST_TEST(runUntil(12000, [this]() { return hasWoodcutterSiteAtTrees(); }));
}

// Without sawmills only the boards which are left can be used, so the other building sites must not take them
BOOST_FIXTURE_TEST_CASE(AdvancedAIReplacesLostSawmill, WoodSupplyFixture)
{
    addGoods(GoodType::Boards, 40);
    addGoods(GoodType::Stones, 40);
    plantTrees(world.makeMapPoint(hqPos + Position(-9, 0)), 1);
    const GamePlayer& player = world.getPlayer(curPlayer);
    const BuildingRegister& blds = player.getBuildingRegister();
    const auto& sawmills = blds.getBuildings(BuildingType::Sawmill);
    BOOST_TEST_REQUIRE(runUntil(20000, [&]() { return sawmills.size() >= 2u && blds.getBuildingSites().empty(); }));

    const unsigned numBoards = player.getInventory()[GoodType::Boards];
    unsigned boardsNeeded = 0;
    for(const MapPoint pt : world.getPointsInRadius(hqPos, 12))
    {
        world.SetBuildingSite(BuildingType::Mill, pt, curPlayer);
        if(world.getSpecObj<noBuildingSite>(pt))
            boardsNeeded += BUILDING_COSTS[BuildingType::Mill].boards;
        if(boardsNeeded > numBoards)
            break;
    }
    BOOST_TEST_REQUIRE(boardsNeeded > numBoards);
    while(!sawmills.empty())
        world.DestroyBuilding(sawmills.front()->getPos(), curPlayer);
    BOOST_TEST(runUntil(10000, [&]() { return !sawmills.empty(); }));
}

// More woodcutters would take every board of the only sawmill although it already has more wood than it can use
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsSawmillForPiledUpWood, WoodSupplyFixture)
{
    addGoods(GoodType::Stones, 40);
    addGoods(GoodType::Wood, 100);
    addGoods(GoodType::Axe, 10);
    for(const Position offset : {Position(-4, 0), Position(0, 5)})
        BuildingFactory::createBuilding(world, BuildingType::Woodcutter, world.makeMapPoint(hqPos + offset), curPlayer,
                                        Nation::Romans);
    BuildingFactory::createBuilding(world, BuildingType::Sawmill, world.makeMapPoint(hqPos + Position(4, 0)), curPlayer,
                                    Nation::Romans);
    world.BuildRoad(curPlayer, false, world.getNeighbour(hqPos, Direction::SouthEast),
                    std::vector<Direction>(4, Direction::East));
    // The more military buildings there are the more woodcutters the AI wants to have
    for(const int y : {-9, 9})
    {
        for(const int x : {-8, -5, -2, 1, 4, 7})
            BuildingFactory::createBuilding(world, BuildingType::Barracks, world.makeMapPoint(hqPos + Position(x, y)),
                                            curPlayer, Nation::Romans);
    }
    for(const int x : {-9, 9})
        plantTrees(world.makeMapPoint(hqPos + Position(x, 0)), 2);
    const BuildingRegister& blds = world.getPlayer(curPlayer).getBuildingRegister();
    BOOST_TEST_REQUIRE(runUntil(20000, [&]() {
        return helpers::containsIf(blds.getBuildingSites(), [](const noBuildingSite* site) {
            return site->getBuildingType() == BuildingType::Sawmill;
        });
    }));
    BOOST_TEST(blds.getBuildings(BuildingType::Woodcutter).size() <= 3u);
}

// Without space for another sawmill saving the boards for it only delays all other buildings
BOOST_FIXTURE_TEST_CASE(AdvancedAISavesNoBoardsForSawmillWithoutSpot, WoodSupplyFixture)
{
    addGoods(GoodType::Stones, 40);
    addGoods(GoodType::Wood, 100);
    for(const Position offset : {Position(-4, 0), Position(0, 5), Position(-3, 5)})
        BuildingFactory::createBuilding(world, BuildingType::Woodcutter, world.makeMapPoint(hqPos + offset), curPlayer,
                                        Nation::Romans);
    BuildingFactory::createBuilding(world, BuildingType::Forester, world.makeMapPoint(hqPos + Position(4, 5)),
                                    curPlayer, Nation::Romans);
    BuildingFactory::createBuilding(world, BuildingType::Sawmill, world.makeMapPoint(hqPos + Position(4, 0)), curPlayer,
                                    Nation::Romans);
    // Only huts fit
    RTTR_FOREACH_PT(MapPoint, world.getSize())
    {
        if(world.calcDistance(pt, hqPos) > 2)
            world.getNodeWriteable(pt).altitude = 10 + (pt.x % 2) * 3;
    }
    plantTrees(world.makeMapPoint(hqPos + Position(2, 9)), 2);
    // The first boards of the sawmill are enough for a hut
    const auto& sites = world.getPlayer(curPlayer).getBuildingRegister().getBuildingSites();
    BOOST_TEST(runUntil(1000, [&] { return !sites.empty(); }));
}

// Sawmills without wood make no boards, so planning with them leaves many sites without material
BOOST_FIXTURE_TEST_CASE(AdvancedAIPlansOnlyWithSuppliedSawmills, WoodSupplyFixture)
{
    addGoods(GoodType::Boards, 20);
    addGoods(GoodType::Stones, 100);
    addGoods(GoodType::Saw, 2);
    GoodsAndPeopleCounts soldiers;
    soldiers.people[Job::Private] = 30;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(soldiers, true);
    BuildingFactory::createBuilding(world, BuildingType::Woodcutter, world.makeMapPoint(hqPos + Position(0, 5)),
                                    curPlayer, Nation::Romans);
    for(const Position offset : {Position(4, 0), Position(-4, 0), Position(-5, 5)})
        BuildingFactory::createBuilding(world, BuildingType::Sawmill, world.makeMapPoint(hqPos + offset), curPlayer,
                                        Nation::Romans);
    plantTrees(world.makeMapPoint(hqPos + Position(0, 9)), 3);
    const GamePlayer& player = world.getPlayer(curPlayer);
    int minFreeBoards = 0;
    runUntil(6000, [&]() {
        int freeBoards = player.getInventory()[GoodType::Boards];
        for(const noBuildingSite* site : player.getBuildingRegister().getBuildingSites())
            freeBoards -= BUILDING_COSTS[site->getBuildingType()].boards - site->getBoards() - site->getUsedBoards();
        minFreeBoards = std::min(minFreeBoards, freeBoards);
        return false;
    });
    BOOST_TEST(minFreeBoards >= -4);
}

// Woodcutters alone use up the few trees. Then there are no boards for a mine either
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsFirstForesterBeforeMine, WoodSupplyFixture)
{
    addGoods(GoodType::Stones, 100);
    GoodsAndPeopleCounts miners;
    miners.people[Job::Miner] = 2;
    world.getSpecObj<nobBaseWarehouse>(hqPos)->addToInventory(miners, true);
    for(const Position offset : {Position(0, 5), Position(4, 5)})
        BuildingFactory::createBuilding(world, BuildingType::Woodcutter, world.makeMapPoint(hqPos + offset), curPlayer,
                                        Nation::Romans);
    BuildingFactory::createBuilding(world, BuildingType::Sawmill, world.makeMapPoint(hqPos + Position(4, 0)), curPlayer,
                                    Nation::Romans);
    const auto mountain = world.getDescription().terrain.find(
      [](const TerrainDesc& desc) { return desc.kind == TerrainKind::Mountain && desc.is(ETerrain::Mineable); });
    BOOST_TEST_REQUIRE(!!mountain);
    for(const MapPoint pt : world.getPointsInRadiusWithCenter(world.makeMapPoint(hqPos - Position(6, 0)), 3))
    {
        world.getNodeWriteable(pt).t1 = world.getNodeWriteable(pt).t2 = mountain;
        world.setResource(pt, Resource(ResourceType::Iron, 7));
    }
    plantTrees(world.makeMapPoint(hqPos + Position(2, 9)), 1);
    // The opening always includes a forester
    const MapPoint foresterPos = world.makeMapPoint(hqPos + Position(-4, 5));
    BuildingFactory::createBuilding(world, BuildingType::Forester, foresterPos, curPlayer, Nation::Romans);
    runUntil(500, [] { return false; });
    world.DestroyBuilding(foresterPos, curPlayer);
    const auto& sites = world.getPlayer(curPlayer).getBuildingRegister().getBuildingSites();
    BOOST_TEST_REQUIRE(runUntil(2000, [&] {
        // One by one, so that they are enough for a forester first
        if(em.getCurrentGF() % 50 == 0)
            addGoods(GoodType::Boards, 1);
        return !sites.empty();
    }));
    BOOST_TEST((sites.front()->getBuildingType() == BuildingType::Forester));
}

// In an emergency no other site gets boards, but as long as they wait for the last ones there are none for a sawmill
BOOST_FIXTURE_TEST_CASE(AdvancedAIGivesUpSitesForFirstSawmill, WoodSupplyFixture)
{
    addGoods(GoodType::Boards, 6);
    addGoods(GoodType::Stones, 40);
    addGoods(GoodType::Wood, 40);
    const BuildingRegister& blds = world.getPlayer(curPlayer).getBuildingRegister();
    for(const MapPoint pt : world.getPointsInRadius(hqPos, 12))
    {
        if(blds.getBuildingSites().size() >= 3u)
            break;
        world.SetBuildingSite(BuildingType::Mill, pt, curPlayer);
    }
    BOOST_TEST_REQUIRE(blds.getBuildingSites().size() == 3u);
    BOOST_TEST(runUntil(10000, [&]() { return !blds.getBuildings(BuildingType::Sawmill).empty(); }));
}

// Nodes next to buildings are free but a forester can't plant anything there
BOOST_FIXTURE_TEST_CASE(AdvancedAIGivesUpForesterWithoutSpace, WoodSupplyFixture)
{
    addGoods(GoodType::Boards, 30);
    const MapPoint foresterPos = world.makeMapPoint(hqPos + Position(5, 0));
    const auto* forester = static_cast<nobUsual*>(
      BuildingFactory::createBuilding(world, BuildingType::Forester, foresterPos, curPlayer, Nation::Romans));
    BOOST_TEST_REQUIRE(forester);
    for(const MapPoint pt : world.getPointsInRadius(foresterPos, 7))
    {
        // Leave the way to the HQ open
        const bool isRoad = pt.y == forester->getFlagPos().y && pt.x < foresterPos.x;
        if(world.calcDistance(pt, foresterPos) > 1 && !isRoad && !world.getNode(pt).obj)
            world.setNO(pt, new noGranite(GraniteType::One, 5));
    }
    world.initAfterLoad();
    BOOST_TEST(runUntil(12000, [&]() {
        const auto* bld = world.getSpecObj<noBuilding>(foresterPos);
        return !bld || bld->getBuildingType() != BuildingType::Forester;
    }));
}

// Trees which nobody cuts only take away building sites
BOOST_FIXTURE_TEST_CASE(AdvancedAIBuildsForestersAtWoodcutters, WoodSupplyFixture)
{
    addGoods(GoodType::Boards, 200);
    addGoods(GoodType::Stones, 100);
    // There is no space for new trees around the first woodcutters, only on the other side of the HQ
    const std::array<MapPoint, 3> positions = {world.makeMapPoint(hqPos + Position(-7, 0)),
                                               world.makeMapPoint(hqPos + Position(-6, 4)),
                                               world.makeMapPoint(hqPos + Position(-6, -4))};
    for(const MapPoint pos : positions)
    {
        BOOST_TEST_REQUIRE(
          BuildingFactory::createBuilding(world, BuildingType::Woodcutter, pos, curPlayer, Nation::Romans));
    }
    for(const MapPoint pos : positions)
    {
        for(const MapPoint pt : world.getPointsInRadius(pos, woodcutterRadius))
        {
            if(world.calcDistance(pt, pos) > 1 && world.calcDistance(pt, hqPos) > 3 && !world.getNode(pt).obj)
                world.setNO(pt, new noGranite(GraniteType::One, 5));
        }
    }
    world.initAfterLoad();
    const BuildingRegister& blds = world.getPlayer(curPlayer).getBuildingRegister();
    const auto hasForesterSite = [&]() {
        return helpers::containsIf(blds.getBuildingSites(), [](const noBuildingSite* site) {
            return site->getBuildingType() == BuildingType::Forester;
        });
    };
    BOOST_TEST(!runUntil(10000, hasForesterSite));

    for(const Position offset : {Position(6, 3), Position(6, -3)})
    {
        BOOST_TEST_REQUIRE(BuildingFactory::createBuilding(
          world, BuildingType::Woodcutter, world.makeMapPoint(hqPos + offset), curPlayer, Nation::Romans));
    }
    BOOST_TEST(runUntil(10000, hasForesterSite));
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIGivesUpForesterWithoutWoodcutters, WoodSupplyFixture)
{
    addGoods(GoodType::Boards, 200);
    addGoods(GoodType::Stones, 100);
    // Too far away from each other to share a woodcutter
    const std::array<MapPoint, 3> positions = {world.makeMapPoint(hqPos + Position(-14, 0)),
                                               world.makeMapPoint(hqPos + Position(14, 0)),
                                               world.makeMapPoint(hqPos + Position(0, 14))};
    for(const MapPoint pos : positions)
    {
        BOOST_TEST_REQUIRE(
          BuildingFactory::createBuilding(world, BuildingType::Forester, pos, curPlayer, Nation::Romans));
    }
    const BuildingRegister& blds = world.getPlayer(curPlayer).getBuildingRegister();
    BOOST_TEST(runUntil(40000, [&]() {
        const auto& woodcutters = blds.getBuildings(BuildingType::Woodcutter);
        const auto& foresters = blds.getBuildings(BuildingType::Forester);
        return !woodcutters.empty() && std::all_of(foresters.begin(), foresters.end(), [&](const nobUsual* forester) {
            return helpers::containsIf(woodcutters, [&](const nobUsual* woodcutter) {
                return world.calcDistance(woodcutter->getPos(), forester->getPos()) <= woodcutterRadius;
            });
        });
    }));
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIChangesTacticWithSettingsAndPacts, WorldWithGCExecution2P)
{
    ggs.setSelection(AddonId::PEACEFULMODE, 1);
    {
        advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
        ai.runGF(em.getCurrentGF(), true);
        BOOST_TEST_REQUIRE(ai.getTactic().has_value());
        BOOST_TEST((*ai.getTactic() == advai::Tactic::SafeBuildup));
    }
    ggs.setSelection(AddonId::PEACEFULMODE, 0);

    advai::AdvancedAIPlayer ai(curPlayer, world, AI::Level::Hard);
    ai.runGF(em.getCurrentGF(), true);
    BOOST_TEST_REQUIRE(ai.getTactic().has_value());
    BOOST_TEST((*ai.getTactic() != advai::Tactic::SafeBuildup));

    // Without attackable enemies the AI only builds up
    for(unsigned i = 0; i < world.getNumPlayers(); i++)
        world.getPlayer(i).team = Team::Team1;
    for(unsigned i = 0; i < world.getNumPlayers(); i++)
        world.getPlayer(i).makeStartPacts();
    for(unsigned i = 0; i < 1200; i++)
    {
        em.executeNextGF();
        ai.runGF(em.getCurrentGF(), false);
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
        for(unsigned i = 0; i < world.getNumPlayers(); i++)
        {
            world.getPlayer(i).team = i < 2 ? Team::Team1 : Team::Team2;
            world.getPlayer(i).name = "Player " + std::to_string(i);
        }
        for(unsigned i = 0; i < world.getNumPlayers(); i++)
            world.getPlayer(i).makeStartPacts();
        ai = AIFactory::create(AI::Info(AI::Type::Advanced, AI::Level::Hard), curPlayer, world);
    }
    nobBaseWarehouse& hq(unsigned playerId)
    {
        return *world.getSpecObj<nobBaseWarehouse>(world.getPlayer(playerId).getHQPos());
    }
    void run(unsigned numGFs)
    {
        for(unsigned i = 0; i < numGFs; ++i)
        {
            em.executeNextGF();
            ai->runGF(em.getCurrentGF(), true);
            for(gc::GameCommandPtr& gc : ai->fetchGameCommands())
                gc->execute(world, curPlayer);
            for(const auto& msg : ai->getAIInterface().fetchChatMessages())
            {
                if(msg->destination == ChatDestination::Allies)
                    teamMessages.push_back(msg->text);
            }
        }
    }
    bool hasMessage(const std::string& part) const
    {
        return helpers::containsIf(teamMessages,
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
    hq(curPlayer).addToInventory(goods, true);
    const auto numCoalOfAlly = [&] { return world.getPlayer(0).getInventory()[GoodType::Coal]; };
    const unsigned oldCoal = numCoalOfAlly();
    run(10);

    // Not for enemies and not from the public chat
    ai->onChatMessage(2, ChatDestination::Allies, "I need coal (7)");
    ai->onChatMessage(0, ChatDestination::All, "I need coal (7)");
    run(500);
    BOOST_TEST(!hasMessage("On the way"));

    ai->onChatMessage(0, ChatDestination::Allies, "I need coal (7)");
    run(500);
    BOOST_TEST(hasMessage("On the way to Player 0: coal (7)."));
    run(20 * (world.calcDistance(hq(0).getPos(), hq(1).getPos()) + 60));
    BOOST_TEST(numCoalOfAlly() == oldCoal + 7u);

    // The ally is human, so tell why nothing is sent
    ai->onChatMessage(0, ChatDestination::Allies, "I need gold");
    run(500);
    BOOST_TEST(hasMessage("I can't spare any gold right now"));

    // Remembered until there is enough, but told only once
    teamMessages.clear();
    run(3000);
    BOOST_TEST(!hasMessage("gold"));
    GoodsAndPeopleCounts gold;
    gold.goods[GoodType::Gold] = 50;
    hq(curPlayer).addToInventory(gold, true);
    run(3000);
    // The number depends on the remaining donkeys
    BOOST_TEST(std::count_if(teamMessages.begin(), teamMessages.end(),
                             [](const std::string& msg) { return msg.find("On the way to Player 0: gold (") == 0; })
               == 1);
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIForgetsFulfilledRequests, TeamFixture)
{
    world.getPlayer(2).team = Team::Team1;
    for(unsigned i = 0; i < world.getNumPlayers(); i++)
        world.getPlayer(i).makeStartPacts();
    GoodsAndPeopleCounts people;
    people.people[Job::Helper] = 20;
    people.people[Job::PackDonkey] = 20;
    hq(curPlayer).addToInventory(people, true);
    run(10);
    ai->onChatMessage(0, ChatDestination::Allies, "I need food (10)");
    ai->onChatMessage(2, ChatDestination::Allies, "I need food (10)");
    run(500);
    // Only the request of player 0 is fulfilled, any food counts
    ai->onChatMessage(2, ChatDestination::Allies, "On the way to Player 0: meat (10).");
    run(10);
    GoodsAndPeopleCounts food;
    food.goods[GoodType::Fish] = 100;
    hq(curPlayer).addToInventory(food, true);
    run(1500);
    BOOST_TEST(hasMessage("On the way to Player 2: fish"));
    BOOST_TEST(!hasMessage("On the way to Player 0"));
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIAsksForMissingBoards, TeamFixture)
{
    auto& wh = hq(curPlayer);
    GoodsAndPeopleCounts goods;
    goods.goods[GoodType::Boards] = 1;
    goods.people[Job::Helper] = 20;
    goods.people[Job::Builder] = 5;
    wh.addToInventory(goods, true);
    const MapPoint sitePos = world.makeMapPoint(wh.getPos() + Position(5, 0));
    world.SetBuildingSite(BuildingType::Storehouse, sitePos, curPlayer);
    BOOST_TEST_REQUIRE(world.getSpecObj<noBuildingSite>(sitePos));
    run(7000);
    BOOST_TEST(hasMessage("I need boards"));
}

// Soldiers are only given away if there are more than needed to claim more land
BOOST_FIXTURE_TEST_CASE(AdvancedAIKeepsSoldiersNeededItself, TeamFixture)
{
    const auto addSoldiers = [&](unsigned count) {
        GoodsAndPeopleCounts people;
        people.people[Job::Private] = count;
        people.people[Job::Helper] = 20;
        hq(curPlayer).addToInventory(people, true);
    };
    const MapPoint frontPos = world.makeMapPoint(hq(0).getPos() + Position(0, 5));
    auto* front = static_cast<nobMilitary*>(
      BuildingFactory::createBuilding(world, BuildingType::Barracks, frontPos, 0, Nation::Romans));
    front->newEnemyMilitaryBuilding(FrontierDistance::Near);
    addSoldiers(60);
    run(8000);
    BOOST_TEST_REQUIRE((front->getFrontierDistance() == FrontierDistance::Near));
    BOOST_TEST(!hasMessage("soldiers"));
    addSoldiers(150);
    run(5000);
    BOOST_TEST(hasMessage("soldiers"));
}

BOOST_FIXTURE_TEST_CASE(AdvancedAIAttacksTogetherWithAlly, TeamFixture)
{
    const auto addMilitary = [&](BuildingType type, MapPoint pos, unsigned owner, unsigned numSoldiers) {
        auto* bld = static_cast<nobMilitary*>(BuildingFactory::createBuilding(world, type, pos, owner, Nation::Romans));
        BOOST_TEST_REQUIRE(bld);
        for(unsigned i = 0; i < numSoldiers; i++)
        {
            world.addFigure(pos, std::make_unique<nofPassiveSoldier>(pos, owner, bld, bld, 0)).walkToGoal();
            world.getPlayer(owner).increaseInventoryJob(Job::Private, 1);
        }
        return bld;
    };
    const MapPoint ownPos = world.makeMapPoint(world.getPlayer(curPlayer).getHQPos() + Position(0, 14));
    const MapPoint enemyPos = world.makeMapPoint(ownPos + Position(12, 0));
    GoodsAndPeopleCounts goods;
    goods.people[Job::Private] = 30;
    hq(curPlayer).addToInventory(goods, true);
    // Not enough to win alone
    auto* own = addMilitary(BuildingType::Fortress, ownPos, curPlayer, 9);
    auto* enemy = addMilitary(BuildingType::Fortress, enemyPos, 2, 9);
    own->lookForEnemyBuildings();
    enemy->lookForEnemyBuildings();
    run(10);
    const std::string pos = "(" + std::to_string(enemyPos.x) + ", " + std::to_string(enemyPos.y) + ")";

    // Still too weak together
    ai->onChatMessage(0, ChatDestination::Allies, "Who will attack at " + pos + " with me? I only have 10 %");
    run(10);
    BOOST_TEST(!hasMessage("Count me in"));
    BOOST_TEST(own->getNumTroops() == 9u);

    ai->onChatMessage(0, ChatDestination::Allies, "Who will attack at " + pos + " with me? I only have 90 %");
    run(100);
    BOOST_TEST(hasMessage("Count me in, my soldiers are marching to " + pos + "!"));
    BOOST_TEST(own->getNumTroops() < 9u);
}

namespace {
void forceExpansion(const GamePlayer& player, GameWorld& world)
{
    // No space for saw mill due to altitude diff of 3 in range 2 -> Huts only
    for(unsigned y = 0; y < world.getHeight(); y += 2)
    {
        for(unsigned x = 0; x < world.getWidth(); x += 2)
            world.changeAltitude(MapPoint(x, y), 13);
    }
    RTTR_FOREACH_PT(MapPoint, world.getSize())
    {
        BOOST_TEST_REQUIRE(world.getBQ(pt, player.getPlayerId()) <= BuildingQuality::Hut);
    }
}

void runUntilMilitaryBuildingSiteFound(TestEventManager& em, unsigned curPlayer, GameWorld& world,
                                       const std::list<noBuildingSite*>& bldSites)
{
    auto ai = AIFactory::create(AI::Info(AI::Type::Default, AI::Level::Hard), curPlayer, world);
    for(unsigned gf = 0; gf < 2000;)
    {
        std::vector<gc::GameCommandPtr> aiGcs = ai->fetchGameCommands();
        for(unsigned i = 0; i < 5; i++, gf++)
        {
            em.executeNextGF();
            ai->runGF(em.getCurrentGF(), i == 0);
        }
        for(gc::GameCommandPtr& gc : aiGcs)
        {
            gc->execute(world, curPlayer);
        }
        if(containsBldType(bldSites, BuildingType::Barracks) || containsBldType(bldSites, BuildingType::Guardhouse))
            break;
    }
}
} // namespace

BOOST_FIXTURE_TEST_CASE(ExpandWhenNoSpace, BiggerWorldWithGCExecution)
{
    const auto& player = world.getPlayer(curPlayer);
    const auto& bldSites = player.getBuildingRegister().getBuildingSites();

    forceExpansion(player, world);
    runUntilMilitaryBuildingSiteFound(em, curPlayer, world, bldSites);

    BOOST_TEST_REQUIRE(
      (containsBldType(bldSites, BuildingType::Barracks) || containsBldType(bldSites, BuildingType::Guardhouse)));
}

BOOST_FIXTURE_TEST_CASE(DoNotBuildMilitaryBuildingsWithinComputerBarrier, BiggerWorldWithGCExecution)
{
    const auto& player = world.getPlayer(curPlayer);
    const auto& bldSites = player.getBuildingRegister().getBuildingSites();

    const auto& barrierPt = player.getHQPos();
    constexpr auto radius = HQ_RADIUS;

    world.setComputerBarrier(barrierPt, radius);
    forceExpansion(player, world);
    runUntilMilitaryBuildingSiteFound(em, curPlayer, world, bldSites);

    BOOST_TEST_REQUIRE(
      !(containsBldType(bldSites, BuildingType::Barracks) || containsBldType(bldSites, BuildingType::Guardhouse)));
}

BOOST_FIXTURE_TEST_CASE(DoBuildMilitaryBuildingsOutsideComputerBarrier, BiggerWorldWithGCExecution)
{
    const auto& player = world.getPlayer(curPlayer);
    const auto& bldSites = player.getBuildingRegister().getBuildingSites();

    auto barrierPt = player.getHQPos();
    // move barrier 2 tiles west of HQ, now military buildings should be buildable to the east
    barrierPt.x -= 2;
    constexpr auto radius = HQ_RADIUS;

    world.setComputerBarrier(barrierPt, radius);
    forceExpansion(player, world);
    runUntilMilitaryBuildingSiteFound(em, curPlayer, world, bldSites);

    BOOST_TEST_REQUIRE(
      (containsBldType(bldSites, BuildingType::Barracks) || containsBldType(bldSites, BuildingType::Guardhouse)));

    for(noBuildingSite* bldSite : bldSites)
        BOOST_TEST_REQUIRE(!world.checkPointsInRadius(
          barrierPt, radius,
          [bldSite](const MapPoint& pt, unsigned) {
              const auto type = bldSite->getBuildingType();
              return (type == BuildingType::Barracks || type == BuildingType::Guardhouse) && pt == bldSite->getPos();
          },
          true));
}

BOOST_AUTO_TEST_SUITE_END()
