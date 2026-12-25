// Copyright (C) 2005 - 2026 Settlers Freaks (sf-team at siedler25.org)
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "ReplayBattle.h"
#include "Cheats.h"
#include "EconomyModeHandler.h"
#include "EventManager.h"
#include "GameInterface.h"
#include "GamePlayer.h"
#include "GameSetup.h"
#include "ILocalGameState.h"
#include "PlayerInfo.h"
#include "RttrForeachPt.h"
#include "ai/random.h"
#include "buildings/noBuildingSite.h"
#include "buildings/nobMilitary.h"
#include "buildings/nobUsual.h"
#include "factories/AIFactory.h"
#include "factories/GameCommandFactory.h"
#include "figures/nofFarmhand.h"
#include "helpers/containerUtils.h"
#include "random/Random.h"
#include "variant.h"
#include "world/GameWorld.h"
#include "nodeObjs/noFlag.h"
#include "gameTypes/BuildingQuality.h"
#include "gameTypes/Inventory.h"
#include "gameTypes/MapInfo.h"
#include "gameData/GoodConsts.h"
#include <boost/nowide/fstream.hpp>
#include <algorithm>
#include <limits>
#include <numeric>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace bfs = boost::filesystem;

namespace {
/// The commands of the AIs are executed at the same interval as in ai-battle
constexpr unsigned AI_COMMAND_INTERVAL_GF = 20;
/// Interval between two statistic steps, see Game::runGF
constexpr unsigned STATISTIC_INTERVAL_GF = 600;
constexpr unsigned SNAPSHOT_INTERVAL_GF = 5 * 1200;
constexpr unsigned TRACK_INTERVAL_GF = 20;
/// Indices into the merchandise statistics, see GamePlayer::IncreaseMerchandiseStatistic
constexpr unsigned MERCHANDISE_BOARDS = 1;
constexpr unsigned MERCHANDISE_COINS = 10;
constexpr unsigned MERCHANDISE_WEAPONS = 12;

struct LocalGameState : ILocalGameState
{
    unsigned getPlayerId() const override { return 0; }
    bool isHost() const override { return true; }
    std::string formatGFTime(unsigned) const override { return ""; }
    void systemChat(const std::string&) override {}
};

/// The scripts keep a reference
LocalGameState localGameState;

/// The economy mode expects an interface to report the winner to
struct NullGameInterface : GameInterface, GameCommandFactory
{
    explicit NullGameInterface(GameWorldBase& world) : cheats(world, *this) {}

    void GI_PlayerDefeated(unsigned) override {}
    void GI_UpdateMinimap(MapPoint) override {}
    void GI_FlagDestroyed(MapPoint) override {}
    void GI_TreatyOfAllianceChanged(unsigned) override {}
    void GI_Winner(unsigned) override {}
    void GI_TeamWinner(unsigned) override {}
    void GI_StartRoadBuilding(MapPoint, bool) override {}
    void GI_CancelRoadBuilding() override {}
    void GI_BuildRoad() override {}
    Cheats& GI_GetCheats() override { return cheats; }
    bool addGC(gc::GameCommandPtr) override { return false; }

    Cheats cheats;
};

std::string escapeJson(const std::string& text)
{
    std::string result;
    for(const char c : text)
    {
        if(c == '"' || c == '\\')
            result += '\\';
        if(static_cast<unsigned char>(c) >= 0x20)
            result += c;
    }
    return result;
}

template<class T>
std::string optionalToJson(const std::optional<T>& value)
{
    return value ? std::to_string(*value) : "null";
}
} // namespace

ReplayBattle::ReplayBattle(const bfs::path& replayPath, const ReplayBattleOptions& options) : options_(options)
{
    MapInfo mapInfo;
    if(!replay_.loadHeader(replayPath) || !replay_.loadGameData(mapInfo))
        throw std::runtime_error("Invalid replay: " + replay_.getLastErrorMsg());
    if(mapInfo.type != MapType::OldMap)
        throw std::runtime_error("The replay must start at the beginning of the game");

    std::vector<PlayerInfo> players;
    for(unsigned i = 0; i < replay_.getNumPlayers(); ++i)
        players.emplace_back(replay_.getPlayer(i));
    if(options_.seat && (*options_.seat >= players.size() || !players[*options_.seat].isUsed()))
        throw std::runtime_error("There is no such player in the replay");

    if(options_.freePlay)
        replay_.ggs.objective = GameObjective::None;

    // Use the recorded seed for loading as it decides on the start positions
    RANDOM.init(replay_.getSeed());
    game_ = std::make_unique<Game>(replay_.ggs, 0u, players);
    GameWorld& world = game_->world_;
    interface_ = std::make_unique<NullGameInterface>(world);
    world.setGameInterface(interface_.get());
    setupGameWorld(*game_, mapInfo, localGameState, &replay_);

    if(options_.seed != 0)
        RANDOM.init(replay_.getSeed() + options_.seed);
    AI::getRandomGenerator().seed(replay_.getSeed() + options_.seed);

    ghosts_.resize(players.size());
    ais_.resize(players.size());
    for(unsigned i = 0; i < players.size(); ++i)
    {
        if(!players[i].isUsed())
            continue;
        if(options_.seat == i)
            ais_[i] = AIFactory::create(options_.ai, i, world);
        else if(options_.liveAIs && players[i].ps == PlayerState::AI)
            ais_[i] = AIFactory::create(players[i].aiInfo, i, world);
        else
            ghosts_[i] = std::make_unique<GhostPlayer>(world, i, options_.repair);
    }

    producedGoods_.resize(players.size());
    captured_.resize(players.size(), std::vector<unsigned>(players.size()));
    defeatedGF_.resize(players.size());
    endGF_ = replay_.getLastGF();
    if(options_.maxGF)
        endGF_ = std::min(endGF_, options_.maxGF);
    if(const auto gf = replay_.readGF())
        nextReplayGF_ = *gf;
}

ReplayBattle::~ReplayBattle() = default;

void ReplayBattle::run()
{
    game_->start(false);
    trackMilitaryBuildings();
    while(game_->em_->getCurrentGF() < endGF_)
    {
        const unsigned gf = game_->em_->getCurrentGF();
        executeReplayCommands();
        const bool isCommandGF = gf % AI_COMMAND_INTERVAL_GF == 0;
        if(isCommandGF)
            executeAICommands();
        for(const auto& ghost : ghosts_)
        {
            if(ghost)
                ghost->runGF(gf);
        }
        for(const auto& ai : ais_)
        {
            if(ai)
                ai->runGF(gf, isCommandGF);
        }

        game_->runGF();

        const unsigned newGF = game_->em_->getCurrentGF();
        if(newGF % TRACK_INTERVAL_GF == 0)
            trackMilitaryBuildings();
        if(newGF % STATISTIC_INTERVAL_GF == 0)
            countProducedGoods();
        if(newGF % SNAPSHOT_INTERVAL_GF == 0)
            takeSnapshot();
    }
}

void ReplayBattle::executeReplayCommands()
{
    const unsigned gf = game_->em_->getCurrentGF();
    if(!nextReplayGF_ || *nextReplayGF_ != gf)
        return;
    const AsyncChecksum checksum = AsyncChecksum::create(*game_);
    while(nextReplayGF_ && *nextReplayGF_ == gf)
    {
        const auto cmd = replay_.readCommand();
        if(const auto* gameCmd = boost::variant2::get_if<Replay::GameCommand>(&cmd))
        {
            const AsyncChecksum& recorded = gameCmd->cmds.checksum;
            if(!asyncGF_ && recorded.randChecksum != 0 && recorded != checksum)
                asyncGF_ = gf;
            if(ghosts_.at(gameCmd->player))
            {
                for(const gc::GameCommandPtr& gc : gameCmd->cmds.gcs)
                    ghosts_[gameCmd->player]->execute(gc, gf);
            }
        }
        if(const auto nextGF = replay_.readGF())
            nextReplayGF_ = *nextGF;
        else
            nextReplayGF_ = std::nullopt;
    }
}

void ReplayBattle::executeAICommands()
{
    for(const auto& ai : ais_)
    {
        if(!ai)
            continue;
        for(const gc::GameCommandPtr& gc : ai->fetchGameCommands())
            gc->execute(game_->world_, ai->getPlayerId());
    }
}

void ReplayBattle::countProducedGoods()
{
    // The game resets its counters with every statistic step, so add up the values of each step
    for(unsigned playerId = 0; playerId < producedGoods_.size(); ++playerId)
    {
        const auto& stat = game_->world_.getPlayer(playerId).getStatistic(StatisticTime::T15Minutes);
        for(unsigned i = 0; i < NUM_STAT_MERCHANDISE_TYPES; ++i)
            producedGoods_[playerId][i] += stat.merchandiseData[i][stat.currentIndex];
    }
}

void ReplayBattle::trackMilitaryBuildings()
{
    const GameWorld& world = game_->world_;
    std::map<unsigned, MilitaryBuilding> buildings;
    for(unsigned playerId = 0; playerId < world.getNumPlayers(); ++playerId)
    {
        const GamePlayer& player = world.getPlayer(playerId);
        if(!player.isUsed())
            continue;
        if(player.isDefeated() && !defeatedGF_[playerId])
            defeatedGF_[playerId] = game_->em_->getCurrentGF();
        for(const nobMilitary* building : player.getBuildingRegister().getMilitaryBuildings())
        {
            const unsigned idx = world.getIdx(building->getPos());
            buildings[idx] = MilitaryBuilding{static_cast<unsigned char>(playerId), building->getObjId()};
            // A captured building stays the same object
            const auto it = militaryBuildings_.find(idx);
            if(it != militaryBuildings_.end() && it->second.objId == building->getObjId()
               && it->second.player != playerId)
                ++captured_[playerId][it->second.player];
        }
    }
    militaryBuildings_ = std::move(buildings);
}

void ReplayBattle::writeWeaponChain(std::ostream& os, const GamePlayer& player)
{
    // For each building: finished, under construction, sum of the productivity in percent
    constexpr std::array<std::pair<BuildingType, const char*>, 21> chain = {
      {{BuildingType::Farm, "farm"},
       {BuildingType::Mill, "mill"},
       {BuildingType::Bakery, "bakery"},
       {BuildingType::Fishery, "fishery"},
       {BuildingType::Hunter, "hunter"},
       {BuildingType::Brewery, "brewery"},
       {BuildingType::CoalMine, "coal_mine"},
       {BuildingType::IronMine, "iron_mine"},
       {BuildingType::GoldMine, "gold_mine"},
       {BuildingType::Ironsmelter, "smelter"},
       {BuildingType::Mint, "mint"},
       {BuildingType::Metalworks, "metalworks"},
       {BuildingType::Armory, "armory"},
       {BuildingType::Sawmill, "sawmill"},
       {BuildingType::Woodcutter, "woodcutter"},
       {BuildingType::Forester, "forester"},
       {BuildingType::Quarry, "quarry"},
       {BuildingType::Well, "well"},
       {BuildingType::PigFarm, "pig_farm"},
       {BuildingType::Slaughterhouse, "slaughterhouse"},
       {BuildingType::DonkeyBreeder, "donkey_breeder"}}};
    const BuildingRegister& buildings = player.getBuildingRegister();
    os << "\"chain\":{";
    for(const auto& entry : chain)
    {
        unsigned productivity = 0;
        for(const nobUsual* building : buildings.getBuildings(entry.first))
            productivity += building->getProductivity();
        const auto& sites = buildings.getBuildingSites();
        const auto numSites = std::count_if(sites.begin(), sites.end(), [&entry](const noBuildingSite* site) {
            return site->getBuildingType() == entry.first;
        });
        os << "\"" << entry.second << "\":[" << buildings.getBuildings(entry.first).size() << "," << numSites << ","
           << productivity << "],";
    }
    const Inventory& inventory = player.getInventory();
    os << "\"stock\":{\"boards\":" << inventory[GoodType::Boards] << ",\"stones\":" << inventory[GoodType::Stones]
       << ",\"coal\":" << inventory[GoodType::Coal] << ",\"iron_ore\":" << inventory[GoodType::IronOre]
       << ",\"iron\":" << inventory[GoodType::Iron] << ",\"gold\":" << inventory[GoodType::Gold]
       << ",\"food\":" << inventory[GoodType::Fish] + inventory[GoodType::Meat] + inventory[GoodType::Bread]
       << ",\"beer\":" << inventory[GoodType::Beer] << ",\"swords\":" << inventory[GoodType::Sword]
       << ",\"pickaxes\":" << inventory[GoodType::PickAxe] << "},\"miners\":" << inventory[Job::Miner] << "}";
}

void ReplayBattle::writeTraffic(std::ostream& os, const GameWorld& world, unsigned playerId)
{
    constexpr unsigned maxWares = 8;
    unsigned flags = 0, wares = 0, busyFlags = 0, fullFlags = 0, busyJunctions = 0;
    RTTR_FOREACH_PT(MapPoint, world.getSize())
    {
        const auto* flag = world.getSpecObj<noFlag>(pt);
        if(!flag || flag->getPlayer() != playerId)
            continue;
        const unsigned numWares = flag->getNumWares();
        ++flags;
        wares += numWares;
        if(numWares >= maxWares)
            ++fullFlags;
        if(numWares < maxWares - 2)
            continue;
        ++busyFlags;
        const auto got = world.getNO(world.getNeighbour(pt, Direction::NorthWest))->getType();
        if(got != NodalObjectType::Building && got != NodalObjectType::Buildingsite)
            ++busyJunctions;
    }
    os << "\"traffic\":{\"flags\":" << flags << ",\"wares\":" << wares << ",\"busy_flags\":" << busyFlags
       << ",\"full_flags\":" << fullFlags << ",\"busy_flags_without_building\":" << busyJunctions
       << ",\"storehouses\":" << world.getPlayer(playerId).getBuildingRegister().getStorehouses().size() << "}";
}

void ReplayBattle::writeSpace(std::ostream& os, const GameWorld& world, unsigned playerId)
{
    // Water has to be carried to these buildings, so wells should be close to them
    constexpr std::array<BuildingType, 5> waterConsumers = {BuildingType::Bakery, BuildingType::Brewery,
                                                            BuildingType::DonkeyBreeder, BuildingType::PigFarm,
                                                            BuildingType::Vineyard};
    constexpr unsigned farAway = 12;
    const GamePlayer& player = world.getPlayer(playerId);
    const BuildingRegister& buildings = player.getBuildingRegister();
    std::vector<MapPoint> consumers;
    for(const BuildingType bt : waterConsumers)
    {
        for(const nobUsual* building : buildings.getBuildings(bt))
            consumers.push_back(building->getPos());
    }
    unsigned sumDistance = 0, numFar = 0;
    for(const nobUsual* well : buildings.getBuildings(BuildingType::Well))
    {
        unsigned distance = std::numeric_limits<unsigned>::max();
        for(const MapPoint pt : consumers)
            distance = std::min(distance, world.calcDistance(well->getPos(), pt));
        if(distance > farAway)
            ++numFar;
        if(!consumers.empty())
            sumDistance += distance;
    }
    unsigned huts = 0, houses = 0, castles = 0, trees = 0, granite = 0;
    RTTR_FOREACH_PT(MapPoint, world.getSize())
    {
        if(world.getNode(pt).owner != playerId + 1)
            continue;
        const auto got = world.getNO(pt)->getType();
        trees += got == NodalObjectType::Tree;
        granite += got == NodalObjectType::Granite;
        const BuildingQuality bq = world.getBQ(pt, playerId);
        huts += canUseBq(bq, BuildingQuality::Hut);
        houses += canUseBq(bq, BuildingQuality::House);
        castles += canUseBq(bq, BuildingQuality::Castle);
    }
    os << "\"wells\":{\"consumers\":" << consumers.size() << ",\"far\":" << numFar << ",\"distance\":" << sumDistance
       << ",\"water\":" << player.getInventory()[GoodType::Water] << "},\"space\":{\"hut\":" << huts
       << ",\"house\":" << houses << ",\"castle\":" << castles << ",\"trees\":" << trees << ",\"granite\":" << granite
       << "}";
}

void ReplayBattle::writeWoodSupply(std::ostream& os, const GameWorld& world, unsigned playerId)
{
    // For each hut: productivity in percent and number of finished huts of the other type within the work radius
    const BuildingRegister& buildings = world.getPlayer(playerId).getBuildingRegister();
    const auto writeHuts = [&](const char* name, BuildingType bt, BuildingType partner) {
        const unsigned radius = nofFarmhand::getWorkRadius(world.getGGS(), Job::Forester);
        os << "\"" << name << "\":[";
        bool isFirst = true;
        for(const nobUsual* hut : buildings.getBuildings(bt))
        {
            const auto numPartners = helpers::countIf(buildings.getBuildings(partner), [&](const nobUsual* other) {
                return world.calcDistance(hut->getPos(), other->getPos()) <= radius;
            });
            os << (isFirst ? "[" : ",[") << hut->getProductivity() << "," << numPartners << "]";
            isFirst = false;
        }
        os << "]";
    };
    os << "\"wood\":{";
    writeHuts("foresters", BuildingType::Forester, BuildingType::Woodcutter);
    os << ",";
    writeHuts("woodcutters", BuildingType::Woodcutter, BuildingType::Forester);
    os << "}";
}

void ReplayBattle::takeSnapshot()
{
    std::ostringstream ss;
    ss << "{\"gf\":" << game_->em_->getCurrentGF() << ",\"players\":[";
    for(unsigned playerId = 0; playerId < producedGoods_.size(); ++playerId)
    {
        const GamePlayer& player = game_->world_.getPlayer(playerId);
        if(playerId)
            ss << ",";
        if(!player.isUsed())
        {
            ss << "null";
            continue;
        }
        const auto& produced = producedGoods_[playerId];
        const auto& people = player.getInventory().people;
        ss << "{\"land\":" << player.getStatisticCurrentValue(StatisticType::Country)
           << ",\"buildings\":" << player.getStatisticCurrentValue(StatisticType::Buildings)
           << ",\"military_buildings\":" << player.getBuildingRegister().getMilitaryBuildings().size()
           << ",\"military\":" << player.getStatisticCurrentValue(StatisticType::Military)
           << ",\"vanquished\":" << player.getStatisticCurrentValue(StatisticType::Vanquished) << ",\"soldiers\":["
           << people[Job::Private] << "," << people[Job::PrivateFirstClass] << "," << people[Job::Sergeant] << ","
           << people[Job::Officer] << "," << people[Job::General]
           << "],\"produced\":" << std::accumulate(produced.begin(), produced.end(), 0u)
           << ",\"boards\":" << produced[MERCHANDISE_BOARDS] << ",\"weapons\":" << produced[MERCHANDISE_WEAPONS]
           << ",\"coins\":" << produced[MERCHANDISE_COINS] << ",\"goods\":[";
        for(unsigned i = 0; i < produced.size(); ++i)
            ss << (i ? "," : "") << produced[i];
        ss << "],\"sites\":" << player.getBuildingRegister().getBuildingSites().size() << ",\"captured\":[";
        for(unsigned i = 0; i < captured_[playerId].size(); ++i)
            ss << (i ? "," : "") << captured_[playerId][i];
        ss << "],";
        writeWeaponChain(ss, player);
        ss << ",";
        writeTraffic(ss, game_->world_, playerId);
        ss << ",";
        writeSpace(ss, game_->world_, playerId);
        ss << ",";
        writeWoodSupply(ss, game_->world_, playerId);
        ss << "}";
    }
    ss << "]}";
    snapshots_.push_back(ss.str());
}

void ReplayBattle::writeResult(const bfs::path& path) const
{
    boost::nowide::ofstream file(path);
    file << "{\"seat\":" << optionalToJson(options_.seat) << ",\"seed\":" << options_.seed
         << ",\"repair\":" << (options_.repair ? "true" : "false") << ",\"replay_gf\":" << replay_.getLastGF()
         << ",\"end_gf\":" << game_->em_->getCurrentGF() << ",\"async_gf\":" << optionalToJson(asyncGF_)
         << ",\"objective\":" << static_cast<unsigned>(game_->ggs_.objective)
         << ",\"start_wares\":" << static_cast<unsigned>(game_->ggs_.startWares) << ",\"map\":\""
         << escapeJson(replay_.getMapName()) << "\",\"players\":[";
    for(unsigned i = 0; i < ghosts_.size(); ++i)
    {
        const GamePlayer& player = game_->world_.getPlayer(i);
        file << (i ? "," : "");
        if(!player.isUsed())
        {
            file << "null";
            continue;
        }
        // The names are left out on purpose: Results can be shared without personal data
        file << "{\"human\":" << (player.ps == PlayerState::Occupied ? "true" : "false")
             << ",\"team\":" << static_cast<unsigned>(player.team)
             << ",\"defeated_gf\":" << optionalToJson(defeatedGF_[i]);
        if(ghosts_[i])
        {
            const GhostPlayer::Stats& stats = ghosts_[i]->getStats();
            file << ",\"ghost\":{\"sites\":" << stats.sites << ",\"sites_retried\":" << stats.sitesRetried
                 << ",\"sites_moved\":" << stats.sitesMoved << ",\"sites_failed\":" << stats.sitesFailed
                 << ",\"roads\":" << stats.roads << ",\"roads_retried\":" << stats.roadsRetried
                 << ",\"roads_failed\":" << stats.roadsFailed << ",\"detours\":" << stats.detours
                 << ",\"connected\":" << stats.connected << ",\"attacks\":" << stats.attacks
                 << ",\"attacks_redirected\":" << stats.attacksRedirected
                 << ",\"attacks_failed\":" << stats.attacksFailed << "}";
        }
        file << "}";
    }
    file << "],\"snapshots\":[";
    for(size_t i = 0; i < snapshots_.size(); ++i)
        file << (i ? "," : "") << snapshots_[i];
    file << "]";
    if(EconomyModeHandler* economyMode = game_->world_.getEconHandler())
    {
        economyMode->updateAmounts();
        const std::vector<GoodType>& goods = economyMode->getGoodTypesToCollect();
        file << ",\"economy\":{\"end_gf\":" << economyMode->getEndFrame() << ",\"goods\":[";
        for(size_t i = 0; i < goods.size(); ++i)
            file << (i ? "," : "") << "\"" << WARE_NAMES[goods[i]] << "\"";
        file << "],\"amounts\":[";
        for(unsigned playerId = 0; playerId < ghosts_.size(); ++playerId)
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
