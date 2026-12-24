// Weinwirtschaft – siehe Temple.h.
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Temple.h"

namespace advai {

std::optional<ProductionMode> chooseTempleProduction(const TempleSupply& supply)
{
    constexpr int kFewStones = 10;
    constexpr int kEnoughOre = 15;
    // Ohne Steine entsteht kein Militärgebäude mehr
    if(supply.lacksStones && supply.stones < kFewStones)
        return ProductionMode::Stone;
    const bool needsCoal = supply.lacksCoal && supply.coal < 2 * kEnoughOre;
    const bool needsIron = supply.lacksIron && supply.iron < kEnoughOre;
    // Schmelze und Schmiede brauchen je eine Kohle, aber zusammen nur ein Erz
    if(needsCoal && (!needsIron || supply.coal < 2 * supply.iron))
        return ProductionMode::Coal;
    if(needsIron)
        return ProductionMode::IronOre;
    // Gold gibt es nur im gemischten Betrieb
    if(supply.lacksGold)
        return ProductionMode::Default;
    if(supply.lacksCoal)
        return ProductionMode::Coal;
    if(supply.lacksIron)
        return ProductionMode::IronOre;
    if(supply.lacksStones)
        return ProductionMode::Stone;
    return std::nullopt;
}

} // namespace advai
