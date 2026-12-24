// Weinwirtschaft: Der Tempel macht aus Wein, Fleisch und Brot Rohstoffe, die sonst aus Bergwerken kommen. Er kostet
// mehr Nahrung als ein Bergwerk, lohnt sich also nur für das, was es im eigenen Land nicht (mehr) gibt.
// Reine Funktionen ohne Zugriff auf die Spielwelt -> einzeln testbar.
//
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "gameTypes/TempleProductionMode.h"
#include <optional>

namespace advai {

struct TempleSupply
{
    /// Was sich im eigenen Land nicht gewinnen lässt
    bool lacksCoal = false, lacksIron = false, lacksGold = false, lacksStones = false;
    /// Bestand
    int coal = 0, iron = 0, stones = 0;
};

/// Was die Tempel herstellen sollen. Leer, wenn sie nichts Fehlendes liefern können.
std::optional<ProductionMode> chooseTempleProduction(const TempleSupply& supply);

} // namespace advai
