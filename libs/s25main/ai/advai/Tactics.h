// Grundtaktiken der AdvancedAI: bewertet die Lage (Spieleinstellungen, Karte,
// Kräfteverhältnis), wählt daraus eine Taktik und beschreibt, was sie am Verhalten ändert.
// Reine Funktionen ohne Zugriff auf die Spielwelt -> einzeln testbar.
//
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "helpers/EnumArray.h"
#include "gameTypes/GameSettingTypes.h"
#include <boost/optional.hpp>
#include <array>
#include <map>
#include <string>

namespace advai {

enum class Tactic
{
    Pressure,   ///< Dauerdruck: viel Bergbau, frühe Waffen, ständig kleine Angriffe
    LandElite,  ///< Fläche und Elite: schnell Land, Festungen, wenige gut ausgebildete Soldaten
    SafeBuildup ///< Sicherer Aufbau: keine Angriffe, Produktion und Soldatenrang steigern
};
constexpr auto maxEnumValue(Tactic)
{
    return Tactic::SafeBuildup;
}

const char* toString(Tactic tactic);

/// Alles, wonach sich die Wahl richtet (vom Aufrufer aus Welt und Einstellungen ermittelt).
struct Situation
{
    // --- Spieleinstellungen ---
    StartWares startWares = StartWares::Normal;
    unsigned maxRank = 4;
    /// Ob es sich lohnt, anzugreifen (nicht im friedlichen Modus oder im Wirtschaftsmodus)
    bool attacksUseful = true;

    // --- Karte ---
    /// Laufweg zum nächsten angreifbaren Gegner. Leer: keiner zu Fuß erreichbar.
    boost::optional<unsigned> enemyDistance;
    /// Gegner, den nur Schiffe erreichen, bei erlaubten Seeangriffen
    bool enemyBySea = false;
    /// Nutzbare Felder, die noch niemandem gehören und näher am eigenen Startplatz als an anderen liegen
    unsigned openLand = 0;
    unsigned coalAndIron = 0; ///< Felder mit Kohle oder Eisen in der eigenen Umgebung
    unsigned gold = 0;        ///< Felder mit Gold in der eigenen Umgebung

    // --- Spielverlauf ---
    unsigned minutes = 0;
    /// Eigene Militärstärke in Prozent des stärksten erreichbaren Gegners. Leer: unbekannt.
    boost::optional<unsigned> strengthPercent;
};

/// Eignung jeder Taktik in Punkten. Negativ: in dieser Lage nicht wählbar.
using TacticScores = helpers::EnumArray<int, Tactic>;
TacticScores rateTactics(const Situation& situation);

/// Merkt sich die gewählte Taktik und wechselt nur, wenn sich das klar lohnt.
class TacticSelector
{
public:
    /// Bewertet die Lage neu. true, wenn sich die Taktik geändert hat (auch bei der ersten Wahl).
    bool update(const Situation& situation);
    /// Legt die Taktik unabhängig von der Lage fest.
    void force(Tactic tactic) { current_ = tactic; }
    const boost::optional<Tactic>& current() const { return current_; }

private:
    boost::optional<Tactic> current_;
    unsigned chosenAtMinute_ = 0;
};

/// Abweichungen einer Taktik vom Grundverhalten. Die Vorgabewerte ändern nichts.
struct TacticProfile
{
    // --- Angriff (Prozent des jeweiligen Werts in AIParams) ---
    bool attack = true;
    unsigned attackIntervalPct = 100;
    unsigned attackMinSoldiersPct = 100;
    unsigned attackFractionPct = 100;

    // --- Expansion ---
    int expandPerTickBonus = 0;
    /// Festungen und Wachtürme ab so vielen Militärgebäuden weniger als sonst
    int bigMilitaryEarlier = 0;

    // --- Wirtschaft (zusätzlich gewünschte Gebäude) ---
    int extraOreMines = 0; ///< je Kohle und Eisen
    int extraGoldMines = 0;
    int extraFarms = 0;
    unsigned armoriesPer100Smelters = 50;
    /// Eisen zuerst für Spitzhacken, solange Bergleute fehlen
    bool pickaxesFirst = false;
    /// Erst Betriebe ausbauen, dann Waffen (s. AIParams::weaponsFromEconomy)
    bool economyFirst = true;

    // --- Militärregler (Zuschlag zu AIParams::milSettings) ---
    std::array<int, 8> milSettingsBonus = {{0, 0, 0, 0, 0, 0, 0, 0}};
};

TacticProfile getProfile(Tactic tactic);

/// Ersetzt einzelne Werte des Profils, um sie ohne Neubau zu messen (s. AIParams::profileOverrides).
void applyProfileOverrides(TacticProfile& profile, const std::map<std::string, int>& overrides);

} // namespace advai
