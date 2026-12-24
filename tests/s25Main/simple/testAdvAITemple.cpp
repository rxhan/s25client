// Copyright (C) 2005 - 2026 Settlers Freaks (sf-team at siedler25.org)
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "ai/advai/Temple.h"
#include <boost/test/unit_test.hpp>

using namespace advai;

BOOST_AUTO_TEST_SUITE(AdvAITempleSuite)

BOOST_AUTO_TEST_CASE(NeedsNoTempleIfNothingIsMissing)
{
    TempleSupply supply;
    BOOST_TEST(!chooseTempleProduction(supply));
    supply.coal = supply.iron = supply.stones = 100;
    BOOST_TEST(!chooseTempleProduction(supply));
}

BOOST_AUTO_TEST_CASE(ProducesWhatIsMissing)
{
    TempleSupply supply;
    supply.lacksIron = true;
    BOOST_TEST((chooseTempleProduction(supply) == ProductionMode::IronOre));
    supply.lacksIron = false;
    supply.lacksCoal = true;
    BOOST_TEST((chooseTempleProduction(supply) == ProductionMode::Coal));
    // There is no mode for gold only
    supply.lacksCoal = false;
    supply.lacksGold = true;
    BOOST_TEST((chooseTempleProduction(supply) == ProductionMode::Default));
}

BOOST_AUTO_TEST_CASE(BalancesCoalAndIron)
{
    // A weapon takes 2 coal and 1 iron ore
    TempleSupply supply;
    supply.lacksCoal = supply.lacksIron = supply.lacksGold = true;
    supply.coal = 9;
    supply.iron = 5;
    BOOST_TEST((chooseTempleProduction(supply) == ProductionMode::Coal));
    supply.coal = 10;
    BOOST_TEST((chooseTempleProduction(supply) == ProductionMode::IronOre));
    // Gold can wait until there is enough for weapons
    supply.coal = supply.iron = 50;
    BOOST_TEST((chooseTempleProduction(supply) == ProductionMode::Default));
}

BOOST_AUTO_TEST_CASE(ProducesStonesFirst)
{
    TempleSupply supply;
    supply.lacksStones = supply.lacksCoal = supply.lacksIron = true;
    BOOST_TEST((chooseTempleProduction(supply) == ProductionMode::Stone));
    supply.stones = 50;
    BOOST_TEST((chooseTempleProduction(supply) == ProductionMode::IronOre));
}

BOOST_AUTO_TEST_SUITE_END()
