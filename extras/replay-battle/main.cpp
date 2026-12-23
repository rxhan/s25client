// Copyright (C) 2005 - 2026 Settlers Freaks (sf-team at siedler25.org)
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "QuickStartGame.h"
#include "ReplayBattle.h"
#include "RttrConfig.h"
#include "s25util/Log.h"
#include <boost/filesystem.hpp>
#include <boost/nowide/args.hpp>
#include <boost/nowide/filesystem.hpp>
#include <boost/nowide/iostream.hpp>
#include <boost/program_options.hpp>

namespace bnw = boost::nowide;
namespace po = boost::program_options;

int main(int argc, char** argv)
{
    bnw::nowide_filesystem();
    bnw::args _(argc, argv);

    ReplayBattleOptions options;
    po::options_description desc("Plays a recorded game again, optionally with an AI in place of one of the players");
    // clang-format off
    desc.add_options()
        ("help,h", "Show help")
        ("replay,r", po::value<std::string>()->required(), "Replay which starts at the beginning of the game")
        ("result", po::value<std::string>()->required(), "Filename to write the statistics to as JSON")
        ("seat", po::value<unsigned>(), "Index of the player to replace by an AI (optional)")
        ("ai", po::value<std::string>()->default_value("advai"), "AI to use for that player, see ai-battle")
        ("live_ais", "Let the AIs of the recorded game play again instead of repeating their commands")
        ("strict", "Execute the commands exactly as recorded, even if they do not fit anymore")
        ("free_play", "Ignore the objective of the recorded game (AIs do not attack in economy mode)")
        ("seed", po::value(&options.seed), "Use other random numbers than the recorded game (0 = same)")
        ("maxGF", po::value(&options.maxGF), "Stop after this game frame (0 = at the end of the replay)")
        ;
    // clang-format on

    try
    {
        po::variables_map args;
        po::store(po::command_line_parser(argc, argv).options(desc).run(), args);
        if(args.count("help"))
        {
            bnw::cout << desc << std::endl;
            return 0;
        }
        po::notify(args);

        if(args.count("seat"))
            options.seat = args["seat"].as<unsigned>();
        options.ai = ParseAIOptions({args["ai"].as<std::string>()}).front();
        options.liveAIs = args.count("live_ais") > 0;
        options.freePlay = args.count("free_play") > 0;
        options.repair = args.count("strict") == 0;

        // The working directory is changed during the initialization
        const auto replayPath = boost::filesystem::absolute(args["replay"].as<std::string>());
        const auto resultPath = boost::filesystem::absolute(args["result"].as<std::string>());
        RTTRCONFIG.Init();
        LOG.setLogFilepath(boost::filesystem::temp_directory_path());

        ReplayBattle battle(replayPath, options);
        battle.Run();
        battle.WriteResult(resultPath);
    } catch(const std::exception& e)
    {
        bnw::cerr << "Error: " << e.what() << std::endl;
        return 1;
    }
    return 0;
}
