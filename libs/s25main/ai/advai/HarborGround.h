// Copyright (C) 2005 - 2026 Settlers Freaks (sf-team at siedler25.org)
//
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "gameTypes/BuildingType.h"
#include "gameTypes/MapCoordinates.h"

class World;

namespace advai {

/// Ob das Planieren für ein Gebäude bei pt den Boden am Hafenplatz so uneben macht, dass dort nie mehr ein Hafen passt
bool ruinsHarborGround(const World& world, BuildingType bt, MapPoint pt, MapPoint harborSpot);

} // namespace advai
