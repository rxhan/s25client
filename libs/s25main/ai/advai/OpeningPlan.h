// Eröffnungsplan der AdvancedAI: leitet aus dem TATSÄCHLICHEN Startbestand
// (Waren, Arbeiter, Werkzeug) ab, welche Gebäude zuerst gebaut werden.
// Reine Funktionen ohne Zugriff auf die Spielwelt -> einzeln testbar.
//
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "helpers/EnumArray.h"
#include "gameTypes/BuildingType.h"
#include "gameTypes/JobTypes.h"
#include <vector>

struct Inventory;

namespace advai {

/// Was die Umgebung des HQ hergibt (vom Aufrufer aus der Karte ermittelt).
struct OpeningSurroundings
{
    unsigned trees = 1000; ///< fällbare Bäume im eigenen Gebiet
    bool smallMap = false; ///< sehr kleine Karte (Wege-Engpass) -> nur eine Holz-Einheit
    int minSawmills = 2;   ///< so viele Sägewerke, soweit besetzbar und bezahlbar, auch bei wenigen Bäumen
    /// So viele Förster gehören gleich zu den Holz-Einheiten, einer je Einheit
    int earlyForesters = 0;
    bool earlyHunter = true; ///< Jäger gleich nach der Holzkette, wenn die Nahrung nur für wenige Erze reicht
};

struct OpeningPlan
{
    /// Bauvorhaben in Prioritätsreihenfolge (ein Eintrag je Gebäude).
    /// Barracks steht für ein beliebiges Militärgebäude, das die Expansion auswählt.
    std::vector<BuildingType> order;
    /// Summe je Gebäudetyp aus order.
    helpers::EnumArray<int, BuildingType> target{};
};

/// Wie viele Personen dieses Berufs kann es höchstens geben: vorhandene (auch
/// bereits beschäftigte) plus aus Gehilfen + Werkzeug ausbildbare.
int maxWorkers(const Inventory& inventory, Job job);

/// Berechnet die Eröffnung aus dem Bestand:
///  - Größe der Holzkette = Minimum aus besetzbaren Sägewerken, besetzbaren
///    Holzfällern, bezahlbarem Material und Baumbestand
///  - Ein zweites Sägewerk auch bei wenigen Bäumen: Es verarbeitet die mitgebrachten Stämme
///    und das Holz der übrigen Holzfäller, die ohnehin bald folgen
///  - Ein Jäger, wenn die Nahrung für die ersten Bergwerke knapp ist
///  - Steinbruch nur, wenn die Steine nicht weit reichen
///  - Schmelze + Schlosserei, wenn Werkzeug für die Holzkette fehlt und der
///    Startbestand an Erz und Kohle dafür genutzt werden kann
OpeningPlan computeOpeningPlan(const Inventory& inventory, const OpeningSurroundings& surroundings);

} // namespace advai
