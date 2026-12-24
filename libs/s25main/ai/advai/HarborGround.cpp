// Copyright (C) 2005 - 2026 Settlers Freaks (sf-team at siedler25.org)
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "HarborGround.h"
#include "helpers/EnumRange.h"
#include "world/World.h"
#include "gameData/BuildingConsts.h"
#include <cstdlib>

namespace advai {

bool ruinsHarborGround(const World& world, const BuildingType bt, const MapPoint pt, const MapPoint harborSpot)
{
    const BuildingQuality size = BUILDING_SIZE[bt];
    if((size != BuildingQuality::House && size != BuildingQuality::Castle) || world.CalcDistance(pt, harborSpot) > 3)
        return false;
    // So viel Höhenunterschied verträgt ein Hafen rundherum, siehe BQCalculator
    constexpr int kMaxDiffNextTo = 3;
    constexpr int kMaxDiffAround = 2;
    constexpr int kMaxFlagAbove = 1;
    const int newDiff =
      static_cast<int>(world.GetNode(pt).altitude) - static_cast<int>(world.GetNode(harborSpot).altitude);
    for(const Direction dir : helpers::enumRange<Direction>())
    {
        // Der Planierer bringt alles außer der Flagge auf die Höhe der Baustelle
        if(dir == Direction::SouthEast)
            continue;
        const MapPoint leveled = world.GetNeighbour(pt, dir);
        const unsigned distance = world.CalcDistance(leveled, harborSpot);
        if((distance == 1 && std::abs(newDiff) > kMaxDiffNextTo)
           || (distance == 2 && std::abs(newDiff) > kMaxDiffAround)
           || (leveled == world.GetNeighbour(harborSpot, Direction::SouthEast) && newDiff > kMaxFlagAbove))
            return true;
    }
    return false;
}

} // namespace advai
