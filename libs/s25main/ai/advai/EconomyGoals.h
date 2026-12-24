// Wirtschaftsmodus: Dort gewinnt, wer am Ende von den meisten Warensorten am meisten besitzt. Legt fest, welche
// Betriebe dafür zusätzlich entstehen und welche gegen Ende stillstehen, weil sie gesuchte Waren verbrauchen.
// Reine Funktionen ohne Zugriff auf die Spielwelt -> einzeln testbar.
//
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "helpers/EnumArray.h"
#include "gameTypes/BuildingType.h"
#include "gameTypes/GoodTypes.h"
#include <optional>
#include <vector>

namespace advai {

struct EconomyGoals
{
    /// Zu sammelnde Waren
    helpers::EnumArray<bool, GoodType> collected{};
    /// Zusätzlich gewünschte Betriebe
    helpers::EnumArray<int, BuildingType> extra{};
    /// Diese Betriebe verbrauchen nur noch, was für das Spielziel zählt
    helpers::EnumArray<bool, BuildingType> paused{};
    /// Münzen behalten, statt Soldaten damit zu befördern
    bool keepCoins = false;
    /// Rüstungen behalten, statt sie Soldaten zu geben
    bool keepArmor = false;
    /// Bretter und Steine behalten, statt damit zu bauen
    bool stopBuilding = false;
    /// Die Schlosserei stellt nur noch gesuchte Werkzeuge her
    bool onlyCollectedTools = false;
};

/// minutesLeft: Restzeit bis zur Wertung, leer ohne Zeitlimit.
/// stopMinutes: So lange vor der Wertung enden Verbrauch und Ausbau, die dem Ziel nicht mehr dienen.
/// soldierStopMinutes: Dasselbe für Betriebe, die Soldaten versorgen, und für Beförderungen.
EconomyGoals planEconomyGoals(const std::vector<GoodType>& goodsToCollect, std::optional<unsigned> minutesLeft,
                              unsigned stopMinutes, unsigned soldierStopMinutes);

} // namespace advai
