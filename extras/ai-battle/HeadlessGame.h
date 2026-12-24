// Copyright (C) 2005 - 2024 Settlers Freaks (sf-team at siedler25.org)
//
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "Game.h"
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
    /// teams holds the team of each AI, missing entries mean no team
    HeadlessGame(const GlobalGameSettings& ggs, const boost::filesystem::path& map, const std::vector<AI::Info>& ais,
                 const std::vector<Team>& teams = {});
    ~HeadlessGame();

    void Run(unsigned maxGF = std::numeric_limits<unsigned>::max());
    /// Do not print the state table while running
    void SetQuiet(bool quiet) { quiet_ = quiet; }
    /// Print all chat messages of the AIs
    void SetPrintChat(bool printChat) { printChat_ = printChat; }
    void Close();

    void RecordReplay(const boost::filesystem::path& path, unsigned random_init);
    void SaveGame(const boost::filesystem::path& path) const;
    /// Write the outcome and the recorded statistics of all players as JSON
    void WriteResult(const boost::filesystem::path& path) const;

private:
    /// Values of all players at a given time
    struct Snapshot
    {
        unsigned gf;
        std::vector<std::string> players; // One JSON object per player
    };

    /// Deliver the chat messages of the given player to all recipients like the real game does
    void DeliverChat(unsigned playerId);
    void PrintState();
    void CountProducedGoods();
    void TakeSnapshot();

    boost::filesystem::path map_;
    Game game_;
    GameWorld& world_;
    EventManager& em_;
    std::vector<std::unique_ptr<AIPlayer>> players_;

    Replay replay_;
    boost::filesystem::path replayPath_;

    bool quiet_ = false;
    bool printChat_ = false;
    std::vector<Snapshot> snapshots_;
    /// Goods produced since the start of the game per player and merchandise statistics type
    std::vector<std::array<unsigned, NUM_STAT_MERCHANDISE_TYPES>> producedGoods_;

    unsigned lastReportGf_ = 0;
    std::chrono::steady_clock::time_point gameStartTime_;
};
