// Angriffe im Wirtschaftsmodus: Dort gewinnt, wer am Ende von den meisten Warensorten am meisten besitzt.
// Ein Angriff lohnt sich nur, wenn er dem Gegner solche Waren nimmt, die restliche Zeit dafür reicht und
// der Gegenschlag nicht mehr kostet. Reine Funktionen ohne Zugriff auf die Spielwelt -> einzeln testbar.
//
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "helpers/EnumArray.h"
#include "gameTypes/BuildingType.h"
#include "gameTypes/GoodTypes.h"
#include <boost/optional.hpp>
#include <vector>

namespace advai {

/// Wie wichtig jede Ware für das Spielziel ist: 6 = zu sammeln, 3 = Rohstoff dafür, 1 = Rohstoff für den Rohstoff
using GoodImportance = helpers::EnumArray<unsigned, GoodType>;
GoodImportance rateGoods(const std::vector<GoodType>& goodsToCollect);
/// Wichtigkeit eines Betriebs, also die seiner Ware
unsigned rateWorkplace(BuildingType type, const GoodImportance& importance);

/// Was über einen möglichen Angriff bekannt ist (vom Aufrufer aus der sichtbaren Welt ermittelt)
struct EconomyAttack
{
    /// Verbleibende Spielzeit nach dem Kampf. Leer: ohne Zeitlimit
    boost::optional<unsigned> minutesLeft;

    // --- Was der Gegner verliert ---
    unsigned warehouses = 0;    ///< Lager, die mit ihrem Bestand verschwinden, auch Hauptquartier und Hafen
    unsigned workplaces = 0;    ///< Summe der Wichtigkeit seiner Betriebe auf dem Land
    unsigned resourceSpots = 0; ///< Summe der Wichtigkeit der Bodenschätze auf dem Land

    // --- Kampf ---
    unsigned attackers = 0;
    unsigned defenders = 0;
    unsigned attackStrength = 0;
    unsigned defenceStrength = 0;
    /// So viele zu sammelnde Waren trägt jeder Soldat (Schwert, Bier), sie gehen mit ihm verloren
    unsigned goodsPerSoldier = 0;

    // --- Gegenschlag ---
    unsigned counterStrength = 0; ///< Sichtbare Gegner in Reichweite der Gebäude, aus denen die Angreifer kommen
    unsigned homeStrength = 0;    ///< Eigene Soldaten, die dort zurückbleiben
    /// Eigene Militärstärke in Prozent des stärksten erreichbaren Gegners. Leer: unbekannt.
    boost::optional<unsigned> strengthPercent;
};

/// Nutzen abzüglich Kosten und Risiko in Punkten. Nur bei einem Wert über 0 lohnt sich der Angriff.
int rateEconomyAttack(const EconomyAttack& attack);

/// So stark sollen die Angreifer im Vergleich zu den Verteidigern sein, in Prozent
constexpr unsigned kEconomyAttackRatio = 150;

} // namespace advai
