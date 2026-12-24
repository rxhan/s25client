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
#include <boost/optional.hpp>
#include <array>
#include <map>
#include <memory>
#include <ostream>
#include <string>
#include <vector>

class GameInterface;
class GamePlayer;
class GameWorld;

/// Replay which also accepts files of the next version, whose format is the same
class LenientReplay : public Replay
{
public:
    uint8_t GetLatestMinorVersion() const override { return 4; }
};

struct ReplayBattleOptions
{
    /// Player to be replaced by an AI
    boost::optional<unsigned> seat;
    AI::Info ai;
    /// Let the AIs of the recorded game play again instead of repeating their commands
    bool liveAIs = false;
    /// Adapt commands that do not fit anymore, see GhostPlayer
    bool repair = true;
    /// Continue with other random numbers than the recorded game, 0 = same
    unsigned seed = 0;
    unsigned maxGF = 0;
    /// Play without objective. Otherwise an AI does not attack in economy mode, although humans do
    bool freePlay = false;
};

/// Plays a recorded game again where one of the players may be replaced by an AI
class ReplayBattle
{
public:
    ReplayBattle(const boost::filesystem::path& replayPath, const ReplayBattleOptions& options);
    ~ReplayBattle();

    void Run();
    void WriteResult(const boost::filesystem::path& path) const;

private:
    struct MilitaryBuilding
    {
        unsigned char player;
        unsigned objId;
    };

    void ExecuteReplayCommands();
    void ExecuteAICommands();
    void CountProducedGoods();
    void TrackMilitaryBuildings();
    void TakeSnapshot();
    /// Buildings, stock and miners which limit the production of weapons
    static void WriteWeaponChain(std::ostream& os, const GamePlayer& player);
    /// Wares waiting at flags, which shows traffic jams
    static void WriteTraffic(std::ostream& os, const GameWorld& world, unsigned playerId);

    ReplayBattleOptions options_;
    LenientReplay replay_;
    std::unique_ptr<GameInterface> interface_;
    std::unique_ptr<Game> game_;
    boost::optional<unsigned> nextReplayGF_;
    unsigned endGF_;
    /// First GF at which the game differs from the recorded one
    boost::optional<unsigned> asyncGF_;

    std::vector<std::unique_ptr<GhostPlayer>> ghosts_;
    std::vector<std::unique_ptr<AIPlayer>> ais_;

    std::vector<std::array<unsigned, NUM_STAT_MERCHANDISE_TYPES>> producedGoods_;
    /// Military buildings by the id of their position
    std::map<unsigned, MilitaryBuilding> militaryBuildings_;
    /// captured_[a][b]: Number of buildings of b captured by a
    std::vector<std::vector<unsigned>> captured_;
    std::vector<boost::optional<unsigned>> defeatedGF_;
    std::vector<std::string> snapshots_;
};
