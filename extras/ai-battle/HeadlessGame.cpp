// Copyright (C) 2005 - 2024 Settlers Freaks (sf-team at siedler25.org)
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "HeadlessGame.h"
#include "EconomyModeHandler.h"
#include "EventManager.h"
#include "GlobalGameSettings.h"
#include "PlayerInfo.h"
#include "Savegame.h"
#include "ai/AIInterface.h"
#include "ai/advai/AdvancedAIPlayer.h"
#include "buildings/nobMilitary.h"
#include "factories/AIFactory.h"
#include "network/GameMessage_Chat.h"
#include "network/PlayerGameCommands.h"
#include "world/GameWorld.h"
#include "world/MapLoader.h"
#include "gameTypes/MapInfo.h"
#include "gameData/GameConsts.h"
#include "gameData/GoodConsts.h"
#include <boost/nowide/fstream.hpp>
#include <boost/nowide/iostream.hpp>
#include <chrono>
#include <cstdio>
#include <numeric>
#include <sstream>
#ifdef WIN32
#    include "Windows.h"
#endif

std::vector<PlayerInfo> GeneratePlayerInfo(const std::vector<AI::Info>& ais, const std::vector<Team>& teams);
std::string ToString(const std::chrono::milliseconds& time);
std::string HumanReadableNumber(unsigned num);

/// Interval between two recorded snapshots: 15 minutes at normal game speed
constexpr unsigned SNAPSHOT_INTERVAL_GF = 15 * 60 * 20;
/// Interval between two statistic steps, see Game::RunGF
constexpr unsigned STATISTIC_INTERVAL_GF = 30 * 20;
/// Indices into the merchandise statistics, see GamePlayer::IncreaseMerchandiseStatistic
constexpr unsigned MERCHANDISE_BOARDS = 1;
constexpr unsigned MERCHANDISE_COINS = 10;
constexpr unsigned MERCHANDISE_WEAPONS = 12;

namespace bfs = boost::filesystem;
namespace bnw = boost::nowide;
using bfs::canonical;

#ifdef WIN32
HANDLE setupStdOut();
#endif

#if defined(__MINGW32__) && !defined(__clang__)
void printConsole(const char* fmt, ...) __attribute__((format(gnu_printf, 1, 2)));
#elif defined __GNUC__
void printConsole(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
#else
void printConsole(const char* fmt, ...);
#endif

HeadlessGame::HeadlessGame(const GlobalGameSettings& ggs, const bfs::path& map, const std::vector<AI::Info>& ais,
                           const std::vector<Team>& teams)
    : map_(map), game_(ggs, std::make_unique<EventManager>(0), GeneratePlayerInfo(ais, teams)), world_(game_.world_),
      em_(*static_cast<EventManager*>(game_.em_.get()))
{
    for(unsigned playerId = 0; playerId < world_.GetNumPlayers(); ++playerId)
        world_.GetPlayer(playerId).MakeStartPacts();

    MapLoader loader(world_);
    if(!loader.Load(map))
        throw std::runtime_error("Could not load " + map.string());

    players_.clear();
    for(unsigned playerId = 0; playerId < world_.GetNumPlayers(); ++playerId)
        players_.push_back(AIFactory::Create(world_.GetPlayer(playerId).aiInfo, playerId, world_));

    world_.InitAfterLoad();
    producedGoods_.resize(world_.GetNumPlayers());
}

HeadlessGame::~HeadlessGame()
{
    Close();
}

void HeadlessGame::Run(unsigned maxGF)
{
    AsyncChecksum checksum;
    gameStartTime_ = std::chrono::steady_clock::now();
    auto nextReport = gameStartTime_ + std::chrono::seconds(1);

    game_.Start(false);

    const auto isEconomyModeOver = [this] { return world_.getEconHandler() && world_.getEconHandler()->isOver(); };
    while(em_.GetCurrentGF() < maxGF && !game_.IsGameFinished() && !isEconomyModeOver())
    {
        // In the actual game, the network frame intervall is based on ping (highest_ping < NFW-length < 20*gf_length).
        bool isnfw = em_.GetCurrentGF() % 20 == 0;

        if(isnfw)
        {
            if(replay_.IsRecording())
                checksum = AsyncChecksum::create(game_);
            for(unsigned playerId = 0; playerId < world_.GetNumPlayers(); ++playerId)
            {
                world_.GetPlayer(playerId);
                AIPlayer* player = players_[playerId].get();
                PlayerGameCommands cmds;
                cmds.gcs = player->FetchGameCommands();

                if(replay_.IsRecording() && !cmds.gcs.empty())
                {
                    cmds.checksum = checksum;
                    replay_.AddGameCommand(em_.GetCurrentGF(), playerId, cmds);
                }

                for(const gc::GameCommandPtr& gc : cmds.gcs)
                    gc->Execute(world_, player->GetPlayerId());
            }
            for(unsigned playerId = 0; playerId < world_.GetNumPlayers(); ++playerId)
                DeliverChat(playerId);
        }

        for(auto& player : players_)
            player->RunGF(em_.GetCurrentGF(), isnfw);

        game_.RunGF();

        if(em_.GetCurrentGF() % STATISTIC_INTERVAL_GF == 0)
            CountProducedGoods();
        if(em_.GetCurrentGF() % SNAPSHOT_INTERVAL_GF == 0)
            TakeSnapshot();

        if(replay_.IsRecording())
            replay_.UpdateLastGF(em_.GetCurrentGF());

        if(std::chrono::steady_clock::now() > nextReport)
        {
            nextReport += std::chrono::seconds(1);
            if(!quiet_)
                PrintState();
        }
    }
    if(snapshots_.empty() || snapshots_.back().gf != em_.GetCurrentGF())
        TakeSnapshot();
    if(!quiet_)
        PrintState();
}

void HeadlessGame::DeliverChat(const unsigned playerId)
{
    const GamePlayer& sender = world_.GetPlayer(playerId);
    for(const auto& msg : players_[playerId]->getAIInterface().FetchChatMessages())
    {
        // See GameClient::OnGameMessage
        if(sender.IsDefeated() && msg->destination != ChatDestination::All)
            continue;
        if(printChat_)
        {
            bnw::cout << "[chat] " << ToString(SPEED_GF_LENGTHS[GameSpeed::Normal] * em_.GetCurrentGF()) << " "
                      << sender.name << (msg->destination == ChatDestination::Allies ? " (Team): " : ": ") << msg->text
                      << "\n";
        }
        for(unsigned recipient = 0; recipient < players_.size(); ++recipient)
        {
            const bool isAlly = sender.IsAlly(recipient);
            if((msg->destination == ChatDestination::Allies && !isAlly)
               || (msg->destination == ChatDestination::Enemies && isAlly && recipient != playerId))
                continue;
            players_[recipient]->OnChatMessage(playerId, msg->destination, msg->text);
        }
    }
}

void HeadlessGame::Close()
{
    bnw::cout << '\n';

    if(replay_.IsRecording())
    {
        replay_.StopRecording();
        bnw::cout << "Replay written to " << canonical(replayPath_) << '\n';
    }

    replay_.Close();
}

void HeadlessGame::RecordReplay(const bfs::path& path, unsigned random_init)
{
    // Remove old replay
    bfs::remove(path);

    replayPath_ = path;

    MapInfo mapInfo;
    mapInfo.filepath = map_;
    mapInfo.mapData.CompressFromFile(mapInfo.filepath, &mapInfo.mapChecksum);
    mapInfo.type = MapType::OldMap;

    for(unsigned playerId = 0; playerId < world_.GetNumPlayers(); ++playerId)
        replay_.AddPlayer(world_.GetPlayer(playerId));
    replay_.ggs = game_.ggs_;
    if(!replay_.StartRecording(path, mapInfo, random_init))
        throw std::runtime_error("Replayfile could not be opened!");
}

void HeadlessGame::SaveGame(const bfs::path& path) const
{
    // Remove old savegame
    bfs::remove(path);

    Savegame save;
    for(unsigned playerId = 0; playerId < world_.GetNumPlayers(); ++playerId)
        save.AddPlayer(world_.GetPlayer(playerId));
    save.ggs = game_.ggs_;
    save.ggs.exploration = Exploration::Disabled; // no FOW
    save.start_gf = em_.GetCurrentGF();
    save.sgd.MakeSnapshot(game_);
    save.Save(path, "AI Battle");

    bnw::cout << "Savegame written to " << canonical(path) << '\n';
}

void HeadlessGame::CountProducedGoods()
{
    // The game resets its counters with every statistic step, so add up the values of each step
    for(unsigned playerId = 0; playerId < world_.GetNumPlayers(); ++playerId)
    {
        const auto& stat = world_.GetPlayer(playerId).GetStatistic(StatisticTime::T15Minutes);
        for(unsigned i = 0; i < NUM_STAT_MERCHANDISE_TYPES; ++i)
            producedGoods_[playerId][i] += stat.merchandiseData[i][stat.currentIndex];
    }
}

void HeadlessGame::TakeSnapshot()
{
    Snapshot snapshot{em_.GetCurrentGF(), {}};
    for(unsigned playerId = 0; playerId < world_.GetNumPlayers(); ++playerId)
    {
        const GamePlayer& player = world_.GetPlayer(playerId);
        const auto& produced = producedGoods_[playerId];
        const unsigned producedTotal = std::accumulate(produced.begin(), produced.end(), 0u);

        std::ostringstream ss;
        ss << "{\"defeated\":" << (player.IsDefeated() ? "true" : "false")
           << ",\"land\":" << player.GetStatisticCurrentValue(StatisticType::Country)
           << ",\"buildings\":" << player.GetStatisticCurrentValue(StatisticType::Buildings)
           << ",\"military_buildings\":" << player.GetBuildingRegister().GetMilitaryBuildings().size()
           << ",\"harbors\":" << player.GetBuildingRegister().GetHarbors().size()
           << ",\"ships\":" << player.GetNumShips()
           << ",\"inhabitants\":" << player.GetStatisticCurrentValue(StatisticType::Inhabitants)
           << ",\"military\":" << player.GetStatisticCurrentValue(StatisticType::Military)
           << ",\"productivity\":" << player.GetStatisticCurrentValue(StatisticType::Productivity)
           << ",\"vanquished\":" << player.GetStatisticCurrentValue(StatisticType::Vanquished)
           << ",\"produced\":" << producedTotal << ",\"boards\":" << produced[MERCHANDISE_BOARDS]
           << ",\"weapons\":" << produced[MERCHANDISE_WEAPONS] << ",\"coins\":" << produced[MERCHANDISE_COINS];
        const auto* advAI = dynamic_cast<const advai::AdvancedAIPlayer*>(players_[playerId].get());
        if(advAI && advAI->getTactic())
            ss << ",\"tactic\":\"" << advai::toString(*advAI->getTactic()) << "\"";
        ss << "}";
        snapshot.players.push_back(ss.str());
    }
    snapshots_.push_back(std::move(snapshot));
}

void HeadlessGame::WriteResult(const bfs::path& path) const
{
    // The game is decided only if exactly one player or team is left
    int winner = -1;
    Team winnerTeam = Team::None;
    bool sameTeam = true;
    unsigned numAlive = 0;
    for(unsigned playerId = 0; playerId < world_.GetNumPlayers(); ++playerId)
    {
        if(!world_.GetPlayer(playerId).IsDefeated())
        {
            const Team team = world_.GetPlayer(playerId).team;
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
        economyMode->UpdateAmounts();
        winner = -1;
        unsigned mostWins = 0;
        for(const EconomyModeHandler::EconTeam& team : economyMode->GetTeams())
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
    file << "{\"end_gf\":" << em_.GetCurrentGF() << ",\"finished\":" << (game_.IsGameFinished() ? "true" : "false")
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
        const std::vector<GoodType>& goods = economyMode->GetGoodTypesToCollect();
        file << ",\"economy\":{\"goods\":[";
        for(size_t i = 0; i < goods.size(); ++i)
            file << (i ? "," : "") << "\"" << WARE_NAMES[goods[i]] << "\"";
        file << "],\"amounts\":[";
        for(unsigned playerId = 0; playerId < world_.GetNumPlayers(); ++playerId)
        {
            file << (playerId ? ",[" : "[");
            for(size_t i = 0; i < goods.size(); ++i)
                file << (i ? "," : "") << economyMode->GetAmount(i, playerId);
            file << "]";
        }
        file << "]}";
    }
    file << "}\n";
    if(!file.flush())
        throw std::runtime_error("Could not write result to " + path.string());
}

std::string ToString(const std::chrono::milliseconds& time)
{
    char buffer[90];
    const auto hours = std::chrono::duration_cast<std::chrono::hours>(time);
    const auto minutes = std::chrono::duration_cast<std::chrono::minutes>(time % std::chrono::hours(1));
    const auto seconds = std::chrono::duration_cast<std::chrono::seconds>(time % std::chrono::minutes(1));
    snprintf(buffer, std::size(buffer), "%03ld:%02ld:%02ld", static_cast<long int>(hours.count()),
             static_cast<long int>(minutes.count()), static_cast<long int>(seconds.count()));
    return std::string(buffer);
}

std::string HumanReadableNumber(unsigned num)
{
    std::stringstream ss;
    ss.imbue(std::locale(""));
    ss << std::fixed << num;
    return ss.str();
}

void HeadlessGame::PrintState()
{
    static bool first_run = true;
    if(first_run)
        first_run = false;
    else
        printConsole("\x1b[%dA", 8 + world_.GetNumPlayers()); // Move cursor back up

    printConsole("┌───────────────┬───────────────────────┬───────────────────────┬────────────────┐\n");
    printConsole(
      "│ GF %10s │ Game Clock  %s │ Wall Clock  %s │ %7s GF/sec │\n", HumanReadableNumber(em_.GetCurrentGF()).c_str(),
      ToString(SPEED_GF_LENGTHS[GameSpeed::Normal] * em_.GetCurrentGF()).c_str(), // elapsed time
      ToString(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - gameStartTime_))
        .c_str(),                                                       // wall clock
      HumanReadableNumber(em_.GetCurrentGF() - lastReportGf_).c_str()); // GF per second
    printConsole("└───────────────┴───────────────────────┴───────────────────────┴────────────────┘\n");
    printConsole("\n");
    printConsole("┌────────────────────────┬─────────────────┬─────────────┬───────────┬───────────┐\n");
    printConsole("│ Player                 │ Country         │ Buildings   │ Military  │ Gold      │\n");
    printConsole("├────────────────────────┼─────────────────┼─────────────┼───────────┼───────────┤\n");
    for(unsigned playerId = 0; playerId < world_.GetNumPlayers(); ++playerId)
    {
        const GamePlayer& player = world_.GetPlayer(playerId);
        printConsole("│ %s%-22s%s │ %15s │ %11s │ %9s │ %9s │\n", player.IsDefeated() ? "\x1b[9m" : "",
                     player.name.c_str(), player.IsDefeated() ? "\x1b[29m" : "",
                     HumanReadableNumber(player.GetStatisticCurrentValue(StatisticType::Country)).c_str(),
                     HumanReadableNumber(player.GetStatisticCurrentValue(StatisticType::Buildings)).c_str(),
                     HumanReadableNumber(player.GetStatisticCurrentValue(StatisticType::Military)).c_str(),
                     HumanReadableNumber(player.GetStatisticCurrentValue(StatisticType::Gold)).c_str());
    }
    printConsole("└────────────────────────┴─────────────────┴─────────────┴───────────┴───────────┘\n");

    lastReportGf_ = em_.GetCurrentGF();
}

std::vector<PlayerInfo> GeneratePlayerInfo(const std::vector<AI::Info>& ais, const std::vector<Team>& teams)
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
        pi.team = ret.size() < teams.size() ? teams[ret.size()] : Team::None;
        ret.push_back(pi);
    }
    return ret;
}

#ifdef WIN32
HANDLE setupStdOut()
{
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    SetConsoleMode(h, ENABLE_PROCESSED_OUTPUT | ENABLE_VIRTUAL_TERMINAL_PROCESSING);
    SetConsoleOutputCP(65001);
    return h;
}
#endif

void printConsole(const char* fmt, ...)
{
    char buffer[512];
    va_list args;
    va_start(args, fmt);
    const int len = vsnprintf(buffer, sizeof(buffer), fmt, args);
    va_end(args);
    if(len > 0 && (size_t)len < sizeof(buffer))
    {
#ifdef WIN32
        static auto h = setupStdOut();
        WriteConsoleA(h, buffer, len, 0, 0);
#else
        bnw::cout << buffer;
#endif
    }
}
