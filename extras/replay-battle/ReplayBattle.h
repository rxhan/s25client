// Copyright (C) 2005 - 2026 Settlers Freaks (sf-team at siedler25.org)
//
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "Game.h"
#include "GhostPlayer.h"
#include "Replay.h"
#include "ai/AIPlayer.h"
#include "gameTypes/AIInfo.h"
#include "gameTypes/StatisticTypes.h"
#include <boost/filesystem/path.hpp>
#include <array>
#include <map>
#include <memory>
#include <optional>
#include <ostream>
#include <string>
#include <vector>

class GameInterface;
class GamePlayer;
class GameWorld;

struct ReplayBattleOptions
{
    /// Player to be replaced by an AI
    std::optional<unsigned> seat;
    AI::Info ai;
    /// Let the AIs of the recorded game play again instead of repeating their commands
    bool liveAIs = false;
    /// Adapt commands that do not fit anymore, see GhostPlayer
    bool repair = true;
    /// Continue with other random numbers than the recorded game, 0 = same
    unsigned seed = 0;
    unsigned maxGF = 0;
    /// play without objective. Otherwise an AI does not attack in economy mode, although humans do
    bool freePlay = false;
};

/// Plays a recorded game again where one of the players may be replaced by an AI
class ReplayBattle
{
public:
    ReplayBattle(const boost::filesystem::path& replayPath, const ReplayBattleOptions& options);
    ~ReplayBattle();

    void run();
    void writeResult(const boost::filesystem::path& path) const;

private:
    struct MilitaryBuilding
    {
        unsigned char player;
        unsigned objId;
    };

    void executeReplayCommands();
    void executeAICommands();
    void countProducedGoods();
    void trackMilitaryBuildings();
    void takeSnapshot();
    /// Buildings, stock and miners which limit the production of weapons
    static void writeWeaponChain(std::ostream& os, const GamePlayer& player);
    /// Wares waiting at flags, which shows traffic jams
    static void writeTraffic(std::ostream& os, const GameWorld& world, unsigned playerId);
    /// Position of the wells, free building spots and what blocks them
    static void writeSpace(std::ostream& os, const GameWorld& world, unsigned playerId);
    /// Which foresters and woodcutters work in the same area
    static void writeWoodSupply(std::ostream& os, const GameWorld& world, unsigned playerId);

    ReplayBattleOptions options_;
    Replay replay_;
    std::unique_ptr<GameInterface> interface_;
    std::unique_ptr<Game> game_;
    std::optional<unsigned> nextReplayGF_;
    unsigned endGF_;
    /// First GF at which the game differs from the recorded one
    std::optional<unsigned> asyncGF_;

    std::vector<std::unique_ptr<GhostPlayer>> ghosts_;
    std::vector<std::unique_ptr<AIPlayer>> ais_;

    std::vector<std::array<unsigned, NUM_STAT_MERCHANDISE_TYPES>> producedGoods_;
    /// Military buildings by the id of their position
    std::map<unsigned, MilitaryBuilding> militaryBuildings_;
    /// captured_[a][b]: Number of buildings of b captured by a
    std::vector<std::vector<unsigned>> captured_;
    std::vector<std::optional<unsigned>> defeatedGF_;
    std::vector<std::string> snapshots_;
};
