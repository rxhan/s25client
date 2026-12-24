// Copyright (C) 2005 - 2026 Settlers Freaks (sf-team at siedler25.org)
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "HeadlessGame.h"
#include "EconomyModeHandler.h"
#include "EventManager.h"
#include "GamePlayer.h"
#include "GameSetup.h"
#include "GlobalGameSettings.h"
#include "HeadlessConsole.h"
#include "PlayerInfo.h"
#include "Savegame.h"
#include "ai/AIInterface.h"
#include "ai/advai/AdvancedAIPlayer.h"
#include "buildings/nobMilitary.h"
#include "factories/AIFactory.h"
#include "network/GameMessage_Chat.h"
#include "network/PlayerGameCommands.h"
#include "world/GameWorld.h"
#include "gameTypes/MapInfo.h"
#include "gameData/GameConsts.h"
#include "gameData/GoodConsts.h"
#include "s25util/colors.h"
#include <boost/nowide/fstream.hpp>
#include <boost/nowide/iostream.hpp>
#include <chrono>
#include <numeric>
#include <sstream>

std::vector<PlayerInfo> generatePlayerInfo(const std::vector<AI::Info>& ais, const std::vector<Team>& teams);

/// Interval between two recorded snapshots: 15 minutes at normal game speed
constexpr unsigned SNAPSHOT_INTERVAL_GF = 15 * 60 * 20;
/// Interval between two statistic steps, see Game::runGF
constexpr unsigned STATISTIC_INTERVAL_GF = 30 * 20;
/// Indices into the merchandise statistics, see GamePlayer::IncreaseMerchandiseStatistic
constexpr unsigned MERCHANDISE_BOARDS = 1;
constexpr unsigned MERCHANDISE_COINS = 10;
constexpr unsigned MERCHANDISE_WEAPONS = 12;

namespace bfs = boost::filesystem;
namespace bnw = boost::nowide;

using bfs::canonical;

HeadlessGame::HeadlessGame(const GlobalGameSettings& ggs, const bfs::path& map, const std::vector<AI::Info>& ais,
                           const bfs::path& luaPath, const std::vector<Team>& teams)
    : map_(map), game_(ggs, std::make_unique<EventManager>(0), generatePlayerInfo(ais, teams)), world_(game_.world_),
      em_(*static_cast<EventManager*>(game_.em_.get()))
{
    MapInfo mapInfo;
    mapInfo.type = MapType::OldMap;
    mapInfo.filepath = map;
    mapInfo.luaFilepath = luaPath;
    setupGameWorld(game_, mapInfo, localState_, nullptr);

    if(world_.hasLua())
    {
        world_.getLua().setSuppressStdout(true);
        luaPath_ = luaPath;
        bnw::cout << "Lua script loaded: " << luaPath << '\n';
    }

    for(unsigned playerId = 0; playerId < world_.getNumPlayers(); ++playerId)
        players_.push_back(AIFactory::create(world_.getPlayer(playerId).aiInfo, playerId, world_));
    producedGoods_.resize(world_.getNumPlayers());
}

HeadlessGame::~HeadlessGame()
{
    close();
}

void HeadlessGame::run(unsigned maxGF)
{
    AsyncChecksum checksum;
    gameStartTime_ = std::chrono::steady_clock::now();
    auto nextReport = gameStartTime_ + std::chrono::seconds(1);

    game_.start(false);

    const auto isEconomyModeOver = [this] { return world_.getEconHandler() && world_.getEconHandler()->isOver(); };
    while(em_.getCurrentGF() < maxGF && !game_.isGameFinished() && !isEconomyModeOver())
    {
        // In the actual game, the network frame intervall is based on ping (highestPing < NFW-length < 20*gf_length).
        bool isnfw = em_.getCurrentGF() % 20 == 0;

        if(isnfw)
        {
            if(replay_.isRecording())
                checksum = AsyncChecksum::create(game_);
            for(unsigned playerId = 0; playerId < world_.getNumPlayers(); ++playerId)
            {
                world_.getPlayer(playerId);
                AIPlayer* player = players_[playerId].get();
                PlayerGameCommands cmds;
                cmds.gcs = player->fetchGameCommands();

                if(replay_.isRecording() && !cmds.gcs.empty())
                {
                    cmds.checksum = checksum;
                    replay_.addGameCommand(em_.getCurrentGF(), playerId, cmds);
                }

                for(const gc::GameCommandPtr& gc : cmds.gcs)
                    gc->execute(world_, player->getPlayerId());
            }
            for(unsigned playerId = 0; playerId < world_.getNumPlayers(); ++playerId)
                deliverChat(playerId);
        }

        for(auto& player : players_)
            player->runGF(em_.getCurrentGF(), isnfw);

        game_.runGF();

        if(em_.getCurrentGF() % STATISTIC_INTERVAL_GF == 0)
            countProducedGoods();
        if(em_.getCurrentGF() % SNAPSHOT_INTERVAL_GF == 0)
            takeSnapshot();

        if(replay_.isRecording())
            replay_.updateLastGF(em_.getCurrentGF());

        if(std::chrono::steady_clock::now() > nextReport)
        {
            nextReport += std::chrono::seconds(1);
            if(!quiet_)
                printState();
        }
    }
    if(snapshots_.empty() || snapshots_.back().gf != em_.getCurrentGF())
        takeSnapshot();
    if(!quiet_)
        printState();
}

void HeadlessGame::deliverChat(const unsigned playerId)
{
    const GamePlayer& sender = world_.getPlayer(playerId);
    for(const auto& msg : players_[playerId]->getAIInterface().fetchChatMessages())
    {
        // See GameClient::onGameMessage
        if(sender.isDefeated() && msg->destination != ChatDestination::All)
            continue;
        if(printChat_)
        {
            bnw::cout << "[chat] "
                      << formatClock(std::chrono::duration_cast<std::chrono::milliseconds>(
                           SPEED_GF_LENGTHS[GameSpeed::Normal] * em_.getCurrentGF()))
                      << " " << sender.name << (msg->destination == ChatDestination::Allies ? " (Team): " : ": ")
                      << msg->text << "\n";
        }
        for(unsigned recipient = 0; recipient < players_.size(); ++recipient)
        {
            const bool isAlly = sender.isAlly(recipient);
            if((msg->destination == ChatDestination::Allies && !isAlly)
               || (msg->destination == ChatDestination::Enemies && isAlly && recipient != playerId))
                continue;
            players_[recipient]->onChatMessage(playerId, msg->destination, msg->text);
        }
    }
}

void HeadlessGame::close()
{
    bnw::cout << '\n';

    if(replay_.isRecording())
    {
        replay_.stopRecording();
        bnw::cout << "Replay written to " << canonical(replayPath_) << '\n';
    }

    replay_.close();
}

void HeadlessGame::recordReplay(const bfs::path& path, unsigned random_init)
{
    // Remove old replay
    bfs::remove(path);

    replayPath_ = path;

    MapInfo mapInfo;
    mapInfo.filepath = map_;
    mapInfo.mapData.compressFromFile(mapInfo.filepath, &mapInfo.mapChecksum);
    mapInfo.type = MapType::OldMap;

    if(!luaPath_.empty() && bfs::exists(luaPath_))
    {
        mapInfo.luaFilepath = luaPath_;
        mapInfo.luaData.compressFromFile(luaPath_, &mapInfo.luaChecksum);
    }

    for(auto& player : world_.getPlayers())
        replay_.addPlayer(player);
    replay_.ggs = game_.ggs_;
    if(!replay_.startRecording(path, mapInfo, random_init))
        throw std::runtime_error("Replayfile could not be opened!");
}

void HeadlessGame::saveGame(const bfs::path& path) const
{
    // Remove old savegame
    bfs::remove(path);

    Savegame save;
    for(auto& player : world_.getPlayers())
        save.addPlayer(player);
    save.ggs = game_.ggs_;
    save.ggs.exploration = Exploration::Disabled; // no FOW
    save.start_gf = em_.getCurrentGF();
    save.sgd.makeSnapshot(game_);
    save.save(path, "AI Battle");

    bnw::cout << "Savegame written to " << canonical(path) << '\n';
}

void HeadlessGame::countProducedGoods()
{
    // The game resets its counters with every statistic step, so add up the values of each step
    for(unsigned playerId = 0; playerId < world_.getNumPlayers(); ++playerId)
    {
        const auto& stat = world_.getPlayer(playerId).getStatistic(StatisticTime::T15Minutes);
        for(unsigned i = 0; i < NUM_STAT_MERCHANDISE_TYPES; ++i)
            producedGoods_[playerId][i] += stat.merchandiseData[i][stat.currentIndex];
    }
}

void HeadlessGame::takeSnapshot()
{
    Snapshot snapshot{em_.getCurrentGF(), {}};
    for(unsigned playerId = 0; playerId < world_.getNumPlayers(); ++playerId)
    {
        const GamePlayer& player = world_.getPlayer(playerId);
        const auto& produced = producedGoods_[playerId];
        const unsigned producedTotal = std::accumulate(produced.begin(), produced.end(), 0u);
        const auto& armored = player.getInventory().armoredSoldiers;
        const unsigned armoredSoldiers = std::accumulate(armored.begin(), armored.end(), 0u);

        std::ostringstream ss;
        ss << "{\"defeated\":" << (player.isDefeated() ? "true" : "false")
           << ",\"land\":" << player.getStatisticCurrentValue(StatisticType::Country)
           << ",\"buildings\":" << player.getStatisticCurrentValue(StatisticType::Buildings)
           << ",\"military_buildings\":" << player.getBuildingRegister().getMilitaryBuildings().size()
           << ",\"harbors\":" << player.getBuildingRegister().getHarbors().size()
           << ",\"ships\":" << player.getNumShips()
           << ",\"inhabitants\":" << player.getStatisticCurrentValue(StatisticType::Inhabitants)
           << ",\"military\":" << player.getStatisticCurrentValue(StatisticType::Military)
           << ",\"productivity\":" << player.getStatisticCurrentValue(StatisticType::Productivity)
           << ",\"vanquished\":" << player.getStatisticCurrentValue(StatisticType::Vanquished)
           << ",\"produced\":" << producedTotal << ",\"boards\":" << produced[MERCHANDISE_BOARDS]
           << ",\"weapons\":" << produced[MERCHANDISE_WEAPONS] << ",\"coins\":" << produced[MERCHANDISE_COINS]
           << ",\"armored_soldiers\":" << armoredSoldiers;
        const auto* advAI = dynamic_cast<const advai::AdvancedAIPlayer*>(players_[playerId].get());
        if(advAI && advAI->getTactic())
            ss << ",\"tactic\":\"" << advai::toString(*advAI->getTactic()) << "\"";
        ss << "}";
        snapshot.players.push_back(ss.str());
    }
    snapshots_.push_back(std::move(snapshot));
}

void HeadlessGame::writeResult(const bfs::path& path) const
{
    // The game is decided only if exactly one player or team is left
    int winner = -1;
    Team winnerTeam = Team::None;
    bool sameTeam = true;
    unsigned numAlive = 0;
    for(unsigned playerId = 0; playerId < world_.getNumPlayers(); ++playerId)
    {
        if(!world_.getPlayer(playerId).isDefeated())
        {
            const Team team = world_.getPlayer(playerId).team;
            if(numAlive > 0 && team != winnerTeam)
                sameTeam = false;
            winnerTeam = team;
            ++numAlive;
            winner = static_cast<int>(playerId);
        }
    }
    if(numAlive != 1)
        winner = -1;

    EconomyModeHandler* economyMode = world_.getEconHandler();
    if(economyMode)
    {
        // Here the most goods count, a draw has no winner
        economyMode->updateAmounts();
        winner = -1;
        unsigned mostWins = 0;
        for(const EconomyModeHandler::EconTeam& team : economyMode->getTeams())
        {
            if(team.goodTypeWins == mostWins)
                winner = -1;
            else if(team.goodTypeWins > mostWins)
            {
                mostWins = team.goodTypeWins;
                winner = 0;
                while(!team.containsPlayer(winner))
                    ++winner;
            }
        }
    }

    bnw::ofstream file(path);
    file << "{\"end_gf\":" << em_.getCurrentGF() << ",\"finished\":" << (game_.isGameFinished() ? "true" : "false")
         << ",\"winner\":" << winner << ",\"winner_team\":"
         << (numAlive > 0 && sameTeam && isTeam(winnerTeam) ?
               static_cast<int>(winnerTeam) - static_cast<int>(Team::Team1) + 1 :
               0)
         << ",\"snapshots\":[";
    for(size_t i = 0; i < snapshots_.size(); ++i)
    {
        file << (i ? "," : "") << "{\"gf\":" << snapshots_[i].gf << ",\"players\":[";
        for(size_t j = 0; j < snapshots_[i].players.size(); ++j)
            file << (j ? "," : "") << snapshots_[i].players[j];
        file << "]}";
    }
    file << "]";
    if(economyMode)
    {
        const std::vector<GoodType>& goods = economyMode->getGoodTypesToCollect();
        file << ",\"economy\":{\"goods\":[";
        for(size_t i = 0; i < goods.size(); ++i)
            file << (i ? "," : "") << "\"" << WARE_NAMES[goods[i]] << "\"";
        file << "],\"amounts\":[";
        for(unsigned playerId = 0; playerId < world_.getNumPlayers(); ++playerId)
        {
            file << (playerId ? ",[" : "[");
            for(size_t i = 0; i < goods.size(); ++i)
                file << (i ? "," : "") << economyMode->getAmount(i, playerId);
            file << "]";
        }
        file << "]}";
    }
    file << "}\n";
    if(!file.flush())
        throw std::runtime_error("Could not write result to " + path.string());
}

void HeadlessGame::printState()
{
    HeadlessStats stats;
    stats.currentGF = em_.getCurrentGF();
    stats.gameTime =
      std::chrono::duration_cast<std::chrono::milliseconds>(SPEED_GF_LENGTHS[GameSpeed::Normal] * em_.getCurrentGF());
    stats.wallTime =
      std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - gameStartTime_);
    stats.gfPerSecond = em_.getCurrentGF() - lastReportGf_;
    statsPrinter_.print(stats, world_);
    lastReportGf_ = em_.getCurrentGF();
}

std::vector<PlayerInfo> generatePlayerInfo(const std::vector<AI::Info>& ais, const std::vector<Team>& teams)
{
    std::vector<PlayerInfo> ret;
    for(const AI::Info& ai : ais)
    {
        PlayerInfo pi;
        pi.ps = PlayerState::AI;
        pi.aiInfo = ai;
        switch(ai.type)
        {
            case AI::Type::Default: pi.name = "AIJH " + std::to_string(ret.size()); break;
            case AI::Type::Advanced: pi.name = "AdvAI " + std::to_string(ret.size()); break;
            case AI::Type::Dummy:
            default: pi.name = "Dummy " + std::to_string(ret.size()); break;
        }
        pi.nation = Nation::Romans;
        pi.team = (ret.size() < teams.size()) ? teams[ret.size()] : Team::None;
        pi.color = PLAYER_COLORS[ret.size() % PLAYER_COLORS.size()];
        ret.push_back(pi);
    }
    return ret;
}
