// Copyright (C) 2005 - 2024 Settlers Freaks (sf-team at siedler25.org)
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "GlobalGameSettings.h"
#include "HeadlessGame.h"
#include "QuickStartGame.h"
#include "RTTR_Version.h"
#include "RttrConfig.h"
#include "addons/AddonEconomyModeGameLength.h"
#include "addons/const_addons.h"
#include "ai/random.h"
#include "files.h"
#include "helpers/containerUtils.h"
#include "random/Random.h"
#include "s25util/System.h"

#include <boost/filesystem.hpp>
#include <boost/nowide/args.hpp>
#include <boost/nowide/filesystem.hpp>
#include <boost/nowide/iostream.hpp>
#include <boost/optional.hpp>
#include <boost/program_options.hpp>

namespace bnw = boost::nowide;
namespace bfs = boost::filesystem;
namespace po = boost::program_options;

int main(int argc, char** argv)
{
    bnw::nowide_filesystem();
    bnw::args _(argc, argv);

    boost::optional<std::string> replay_path;
    boost::optional<std::string> savegame_path;
    boost::optional<std::string> result_path;
    unsigned random_init = static_cast<unsigned>(std::chrono::high_resolution_clock::now().time_since_epoch().count());
    unsigned random_ai_init = random_init;

    po::options_description desc("Allowed options");
    // clang-format off
    desc.add_options()
        ("help,h", "Show help")
        ("map,m", po::value<std::string>()->required(),"Map to load")
        ("ai", po::value<std::vector<std::string>>()->required(),"AI player(s) to add")
        ("objective", po::value<std::string>()->default_value("domination"),"domination(default)|conquer|economy")
        ("economy_minutes", po::value<unsigned>()->default_value(120),"Length of a game in economy mode, see the addon")
        ("start_wares", po::value<std::string>()->default_value("normal"),"vlow|low|normal(default)|alot")
        ("team", po::value<std::vector<unsigned>>()->default_value({}, ""),"Team of each AI in the same order: 1-4 or 0 for none (optional)")
        ("trade", "Allow trading with allies (addon, disabled by default)")
        ("chat", "Print the chat messages of the AIs")
        ("sea_attack", "Allow sea attacks including attacks on harbors (addon, disabled by default)")
        ("result", po::value(&result_path),"Filename to write the outcome and statistics to as JSON (optional)")
        ("quiet,q", "Do not print the state of the game while running")
        ("replay", po::value(&replay_path),"Filename to write replay to (optional)")
        ("save", po::value(&savegame_path),"Filename to write savegame to (optional)")
        ("random_init", po::value(&random_init),"Seed value for the random number generator (optional)")
        ("random_ai_init", po::value(&random_ai_init),"Seed value for the AI random number generator (optional)")
        ("maxGF", po::value<unsigned>()->default_value(std::numeric_limits<unsigned>::max()),"Maximum number of game frames to run (optional)")
        ("version", "Show version information and exit")
        ;
    // clang-format on

    if(argc == 1)
    {
        bnw::cerr << desc << std::endl;
        return 1;
    }

    po::variables_map options;
    try
    {
        po::store(po::command_line_parser(argc, argv).options(desc).run(), options);

        if(options.count("help"))
        {
            bnw::cout << desc << std::endl;
            return 0;
        }
        if(options.count("version"))
        {
            bnw::cout << rttr::version::GetTitle() << " v" << rttr::version::GetVersion() << "-"
                      << rttr::version::GetRevision() << std::endl
                      << "Compiled with " << System::getCompilerName() << " for " << System::getOSName() << std::endl;
            return 0;
        }

        po::notify(options);
    } catch(const std::exception& e)
    {
        bnw::cerr << "Error: " << e.what() << std::endl;
        bnw::cerr << desc << std::endl;
        return 1;
    }

    try
    {
        // We print arguments and seed in order to be able to reproduce crashes.
        for(int i = 0; i < argc; ++i)
            bnw::cout << argv[i] << " ";
        bnw::cout << std::endl;
        bnw::cout << "random_init: " << random_init << std::endl;
        bnw::cout << "random_ai_init: " << random_ai_init << std::endl;
        bnw::cout << std::endl;

        RTTRCONFIG.Init();
        RANDOM.Init(random_init);
        AI::getRandomGenerator().seed(random_ai_init);

        const bfs::path mapPath = RTTRCONFIG.ExpandPath(options["map"].as<std::string>());
        const std::vector<AI::Info> ais = ParseAIOptions(options["ai"].as<std::vector<std::string>>());

        GlobalGameSettings ggs;
        const auto objective = options["objective"].as<std::string>();
        if(objective == "domination")
            ggs.objective = GameObjective::TotalDomination;
        else if(objective == "conquer")
            ggs.objective = GameObjective::Conquer3_4;
        else if(objective == "economy")
        {
            ggs.objective = GameObjective::EconomyMode;
            const std::chrono::minutes length(options["economy_minutes"].as<unsigned>());
            const int selection = helpers::indexOf(AddonEconomyModeGameLengthList, length);
            if(selection <= 0)
            {
                bnw::cerr << "unsupported length for the economy mode: " << length.count() << std::endl;
                return 1;
            }
            ggs.setSelection(AddonId::ECONOMY_MODE_GAME_LENGTH, static_cast<unsigned>(selection));
        } else
        {
            bnw::cerr << "unknown objective: " << objective << std::endl;
            return 1;
        }

        const auto startWares = options["start_wares"].as<std::string>();
        if(startWares == "vlow")
            ggs.startWares = StartWares::VLow;
        else if(startWares == "low")
            ggs.startWares = StartWares::Low;
        else if(startWares == "normal")
            ggs.startWares = StartWares::Normal;
        else if(startWares == "alot")
            ggs.startWares = StartWares::ALot;
        else
        {
            bnw::cerr << "unknown start wares: " << startWares << std::endl;
            return 1;
        }

        if(options.count("sea_attack"))
            ggs.setSelection(AddonId::SEA_ATTACK, 0);

        if(options.count("trade"))
            ggs.setSelection(AddonId::TRADE, 1);

        std::vector<Team> teams;
        for(const unsigned team : options["team"].as<std::vector<unsigned>>())
        {
            if(team > NUM_TEAMS)
            {
                bnw::cerr << "invalid team: " << team << std::endl;
                return 1;
            }
            teams.push_back(team == 0 ? Team::None : Team(static_cast<unsigned>(Team::Team1) + team - 1));
        }
        // Otherwise allied players can't win together
        ggs.lockedTeams = !teams.empty();

        HeadlessGame game(ggs, mapPath, ais, teams);
        game.SetPrintChat(options.count("chat") > 0);
        game.SetQuiet(options.count("quiet") > 0);
        if(replay_path)
            game.RecordReplay(*replay_path, random_init);

        game.Run(options["maxGF"].as<unsigned>());
        game.Close();
        if(result_path)
            game.WriteResult(*result_path);
        if(savegame_path)
            game.SaveGame(*savegame_path);
    } catch(const std::exception& e)
    {
        bnw::cerr << e.what() << std::endl;
        return 1;
    }

    return 0;
}
