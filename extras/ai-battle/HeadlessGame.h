// Copyright (C) 2005 - 2026 Settlers Freaks (sf-team at siedler25.org)
//
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "Game.h"
#include "HeadlessConsole.h"
#include "ILocalGameState.h"
#include "Replay.h"
#include "ai/AIPlayer.h"
#include "gameTypes/AIInfo.h"
#include "gameTypes/StatisticTypes.h"
#include "gameTypes/TeamTypes.h"
#include <boost/filesystem.hpp>
#include <array>
#include <chrono>
#include <limits>
#include <string>
#include <vector>

class GameWorld;
class GlobalGameSettings;
class EventManager;

/// Run an ai-only game without user-interface.
class HeadlessGame
{
public:
    /// teams: optional per-player team assignment (index -> Team). Players sharing a team get start
    /// pacts (ally + non-aggression), so only opposing teams fight. Defaults to no teams.
    HeadlessGame(const GlobalGameSettings& ggs, const boost::filesystem::path& map, const std::vector<AI::Info>& ais,
                 const boost::filesystem::path& luaPath = {}, const std::vector<Team>& teams = {});
    ~HeadlessGame();

    void run(unsigned maxGF = std::numeric_limits<unsigned>::max());
    /// Do not print the state table while running
    void setQuiet(bool quiet) { quiet_ = quiet; }
    /// Print all chat messages of the AIs
    void setPrintChat(bool printChat) { printChat_ = printChat; }
    void close();

    void recordReplay(const boost::filesystem::path& path, unsigned random_init);
    void saveGame(const boost::filesystem::path& path) const;
    /// Write the outcome and the recorded statistics of all players as JSON
    void writeResult(const boost::filesystem::path& path) const;

private:
    /// Values of all players at a given time
    struct Snapshot
    {
        unsigned gf;
        std::vector<std::string> players; // One JSON object per player
    };

    /// Deliver the chat messages of the given player to all recipients like the real game does
    void deliverChat(unsigned playerId);
    void printState();
    void countProducedGoods();
    void takeSnapshot();

    NullLocalGameState localState_;
    boost::filesystem::path map_;
    Game game_;
    GameWorld& world_;
    EventManager& em_;
    std::vector<std::unique_ptr<AIPlayer>> players_;

    Replay replay_;
    boost::filesystem::path replayPath_;
    boost::filesystem::path luaPath_;

    bool quiet_ = false;
    bool printChat_ = false;
    std::vector<Snapshot> snapshots_;
    /// Goods produced since the start of the game per player and merchandise statistics type
    std::vector<std::array<unsigned, NUM_STAT_MERCHANDISE_TYPES>> producedGoods_;

    unsigned lastReportGf_ = 0;
    std::chrono::steady_clock::time_point gameStartTime_;
    StatsTablePrinter statsPrinter_;
};
