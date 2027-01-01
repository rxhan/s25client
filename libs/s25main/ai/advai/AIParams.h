// AIParams – extern konfigurierbare Tuning-Parameter der KI.
//
// Werden einmalig aus der Datei im Umgebungs­variablen-Pfad RTTR_AI_PARAMS
// geladen (Format: key=value je Zeile, '#'=Kommentar). Fehlt die Datei, gelten
// die Defaults. So kann der Self-play-Optimierer (siehe harness/) die KI
// tunen, ohne neu zu kompilieren.
//
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "gameData/MaxPlayers.h"
#include <array>
#include <cstdlib>
#include <fstream>
#include <map>
#include <string>
#include <unordered_map>

namespace advai {

struct AIParams
{
    // Takte der deliberativen Planer (Game-Frames)
    // HINWEIS: Diese Defaults stammen aus der automatischen Self-play-Optimierung
    // (harness/optimize_selfplay.py), BALANCIERTER Lauf (Kampf + Wirtschaft).
    // Ergebnis ggü. Ausgangsstand (~-7 Kampf / -64 ALASKA40k): Kampf ~-3,5 UND
    // ALASKA40k ~-22,6 (großer Wirtschaftsgewinn bei kleinem Kampf-Verlust).
    // Ein rein kampf-optimierter Satz liegt in harness/best.aiparams (Kampf ~0,
    // aber Wirtschaft schwach) – via RTTR_AI_PARAMS als "Rush"-Profil nutzbar.
    unsigned econInterval = 93;
    unsigned expandInterval = 98;
    unsigned militaryInterval = 140;
    unsigned scoutInterval = 669;
    unsigned seaInterval = 600; // (nicht optimiert)
    unsigned settingsInterval = 855;
    unsigned roadOptInterval = 672;

    // Expansion / Militär
    int expandPerTick = 4;      // Militärbauten je Expansions-Takt (optimiert)
    unsigned milSpacing = 5;    // optimiert
    int attackMinSoldiers = 8;  // optimiert: höhere Angriffsschwelle (weniger riskant)
    int attackFractionPct = 33; // optimiert: kleinere Angriffswellen
    // Mindest-Landgewinn (nutzbare, noch nicht eigene Landfelder im Militärradius),
    // damit ein Expansions-Militärgebäude überhaupt gebaut wird. Verhindert
    // sinnlose Posten am Wasser-/Gebirgsrand, deren Radius nur Wasser/Felsen
    // "erobert". 0 = Gate aus (altes Verhalten, für A/B-Messung).
    int minExpansionLandGain = 12;

    // Platzierungs-Scoring
    int placeResourceWeight = 15; // optimiert
    int placeDistanceBase = 253;  // optimiert

    // Katapulte aus überschüssigen Steinen, 0 = aus. "catapults0", "catapults1", ... legen es für einen einzelnen
    // Spieler fest.
    int catapults = 1;
    std::array<int, MAX_PLAYERS> playerCatapults = make_filled(1);
    int catapultMinStones = 15; // so viele Steine müssen übrig sein ...
    int catapultStonesEach = 4; // ... und so viele mehr je vorhandenem Katapult
    int catapultsPerTarget = 3; // höchstens so viele schießen auf dasselbe Gebäude

    // Grundtaktik (s. Tactics.h): 0 = nach Lage wählen (Default), 1 = Dauerdruck,
    // 2 = Fläche und Elite, 3 = Sicherer Aufbau, -1 = keine (Grundverhalten, für A/B-Messung).
    // "tactic0", "tactic1", ... legen sie für einen einzelnen Spieler fest.
    int tactic = 0;
    std::array<int, MAX_PLAYERS> playerTactic = {};
    /// Einträge "profile.NAME=Wert" ersetzen Werte im Profil der gewählten Taktik (Namen wie in
    /// TacticProfile, Militärregler als mil0 bis mil7), für A/B-Messung.
    std::map<std::string, int> profileOverrides;

    // Holz-Ökonomie (karten-skalierter Ausbau der Holzkette).
    // Vor dem ersten Bau wird die verfügbare Waldfläche geprüft (surveyWoodResources);
    // auf normalen Karten wird die Kette in Einheiten (1 Säge + 2 Holzfäller + 1 Förster)
    // bis zur verfügbaren Fläche hochgezogen. "Sehr kleine" Karten bleiben genügsam
    // (dort ist der Güterdurchsatz der Engpass, s. ITERATION-BEFUNDE).
    int woodChainScaling = 1;     // 1 = karten-skalierte Holzkette an (Default), 0 = altes Verhalten (für A/B-Messung)
    int woodMaxUnits = 4;         // max. Holzketten-Einheiten (je 2 Holzfäller / 1 Förster / 1 Säge)
    int woodMaxUnitsFewWares = 3; // ... mit weniger als normalen Startwaren, dort fehlen sonst zu früh Bretter
    int woodMinUnits = 2;         // min. Holzketten-Einheiten, auch bei wenig freier Fläche
    int foresterPlantReserve = 14; // geforderte freie Pflanzplätze je Förster (vorher fix 10)
    // Holzfäller und Förster nach den Bäumen und Pflanzplätzen setzen, die sie wirklich erreichen, und bei
    // drohender Holznot nur noch die Holzkette bauen. 1 = an (Default), 0 = altes Verhalten (für A/B-Messung)
    int woodPlan = 1;
    int firstMinesBeforeGold = 1; // fehlt der Bergmann für die erste Kohle- oder Eisenmine, weicht eine Goldmine
    // ersten Hafen und erste Werft auch bauen, wenn das Material schon verplant ist. 2: sie bekommen es auch zuerst
    int firstHarborFirst = 2;
    int seaProbeAfterGF =
      12000; // Kam so lange kein Seeangriff zustande, Lager mit halb so vielen Soldaten angreifen, 0 = nie
    int keepHarborGarrison = 1;   // Militärgebäude, aus denen Schiffe Angreifer holen, nicht für andere aufgeben
    int roadsViaOutposts = 1;     // Wartet eine Armee, Straßen notfalls an der Fahne eines Militärgebäudes beginnen
    int roadOverShipyardSpot = 1; // Der Weg zum ersten Hafenplatz darf über den Platz für die Werft führen
    int harborRoadFirst = 1;      // Die Werft erst bauen, wenn der erste Hafen angeschlossen ist, 0 = aus
    int clearWayToHarbor = 1;     // Bäume auf dem Weg zum ersten Hafenplatz früh fällen, 0 = aus
    int clearHarborRoad = 1;      // Bäume fällen, die dem ersten Hafen jeden Weg versperren
    int scoutsForShips = 2;  // Erkunder für ein Schiff vor Jägern, 1 = erst mit Hafen, 2 = auf Inseln schon vorher
    int clearBridgehead = 1; // Eroberte Militärgebäude abreißen, die am Brückenkopf den Hafenplatz verbauen
    int recallShips = 2; // Schiffe zurückholen, die vor einer fremden Küste liegen und dort die Erkundung verhindern
    // Ohne Goldmine auch an Meeren, hinter denen freies Gold liegt, Hafen und Werft bauen, 2 = Platz dafür erobern
    int goldSeaHarbor = 2;
    // Auch an Meeren mit freiem Land, wenn die Schiffe sonst keines mehr erreichen, 2 = Platz dafür erobern
    int landSeaHarbor = 2;
    int attackFromColonies = 1; // Angreifen, sobald Kolonien an Gegner grenzen, 0 = nur mit Weg von daheim
    int fillFrontOverseas =
      1; // Ohne Seeziele die Soldaten von den Häfen an die Front jenseits des Meeres holen, 0 = aus
    int spareForHarbors = 30; // ... außer so viele warten trotzdem im Lager, 0 = aus
    int keepHammers = 2;      // so viele Hämmer vor dem ersten Schiffsbauer nicht für Geologen verbrauchen, 0 = aus
    int shipsPerSea = 2;      // so viele Schiffe auf jedem Meer zum Gegner, Angriffe nur mit Schiff dort, 0 = aus
    int concentrateOverseas = 1;   // Hinterland auch dann räumen, wenn die Front jenseits des Meeres liegt
    int harmlessStrengthPct = 400; // ab dieser Übermacht hält kein fremder Hafen mehr Soldaten daheim fest, 0 = aus
    int frontStock = 30;           // so viele Bretter und Steine ins Lager an einer fernen Front bringen, 0 = aus
    int reserveStock = 8;          // so viele Bretter und Steine auch in einem zweiten Lager halten, 0 = aus
    int replaceLastSawmill = 1;    // Bretter zuerst in ein neues Sägewerk, wenn fast alle verloren sind
    int woodScarce = 10;      // bei weniger Holz in Aussicht zählt für Holzfäller und Förster nicht mehr der Weg
    int woodReserve = 6;      // so viele Bretter müssen nach einem anderen Bau noch in Aussicht sein
    int foresterMinSpots = 8; // so viele Pflanzplätze braucht ein neuer Förster wirklich
    int woodcuttersPerForester = 2;    // Holzfäller je Förster auf der ganzen Karte. Mit 3 fehlt bald Holz
    int foresterMinWoodcutters = 2;    // so viele Holzfäller braucht jeder Förster in seinem Umkreis, 0 = egal
    int foresterWoodcutterShare = 100; // ... und dieser Anteil daran in Prozent, wenn andere Förster sie mitversorgen
    int woodcutterAtForester = 300;    // so viel zählt ein Platz bei einem Förster mehr, dem Holzfäller fehlen
    int giveUpLonelyForesters = 1;     // Förster abreißen, bei denen dauerhaft niemand fällt
    int foresterMinCapacity = 6;   // mit weniger Bäumen und Pflanzplätzen im Umkreis lohnt ein Förster nicht mehr
    int foresterKeepCapacity = 14; // andere Gebäude lassen einem Förster mindestens so viele Bäume und Pflanzplätze
    int spareBoardsReserve = 10;   // so viele freie Bretter behält die KI, wenn ein Verbündeter welche braucht
    int smallMapArea = 4096;       // Karten mit Fläche x*y < diesem Wert gelten als "sehr klein"

    // Eröffnung aus dem Startbestand (s. OpeningPlan.h) und Bauen nach Materiallage.
    int openingPlan = 1;           // 1 = an (Default), 0 = altes Verhalten (für A/B-Messung)
    int boardsAheadPerSawmill = 2; // so viele künftige Bretter je Sägewerk dürfen schon verplant werden
    // ... und nach der Eröffnung mit mindestens zwei Sägewerken. Zu streng geplant kommen sonst
    // Bergwerke und Schmelzen zu spät, weil Militärgebäude jedes freie Brett verbrauchen.
    int boardsAheadAfterOpening = 8;
    int woodPerSuppliedSawmill = 10; // dabei zählt ein Sägewerk nur mit Holzfällern oder so viel Holz, 0 = immer
    int stonesAheadPerQuarry = 3;    // dasselbe für Steine je Steinbruch
    int maxOpenSites = 8;            // höchstens so viele offene Baustellen zu Beginn, 0 = unbegrenzt
    int buildingsPerExtraSite = 4;   // je so viele fertige Gebäude eine Baustelle mehr
    // Mit so vielen unverplanten Brettern und so vielen Soldaten je Militärgebäude
    // wird dichter gebaut (Abstand milSpacingSurplus statt milSpacing).
    int surplusBoards = 12;
    int surplusSoldiersPerMil = 3;
    unsigned milSpacingSurplus = 2;

    // Spiel nach der ersten Stunde, je 1 = an (Default), 0 = altes Verhalten (für A/B-Messung).
    int miningPlan = 1;    // Bergwerke nach Erzvorrat im Umkreis setzen, doppelt so viel Kohle wie Eisen
    int soldierBudget = 1; // Militärgebäude nur, wenn sie sich besetzen lassen, dann nach Landgewinn
    int attackPlan = 1;    // Angriffsziel nach Kräfteverhältnis wählen statt das erstbeste
    // Angriffe im Wirtschaftsmodus: 0 = wenn sie dem Sammeln helfen (Default, s. EconomyAttack.h), -1 = nie
    // und nur aufbauen, 1 = angreifen wie bei der Eroberung (beides für A/B-Messung).
    // "economyAttack0", "economyAttack1", ... legen es für einen einzelnen Spieler fest.
    int economyAttack = 0;
    std::array<int, MAX_PLAYERS> playerEconomyAttack = {};
    // Kürzere Partien im Wirtschaftsmodus sind vorbei, bevor sich eine auf Angriffe ausgelegte Taktik auszahlt
    int economyTacticMinutes = 90;
    // Wirtschaft im Wirtschaftsmodus auf die gesuchten Waren ausrichten (s. EconomyGoals.h): 1 = an (Default),
    // 0 = aus (für A/B-Messung). "economyGoals0", "economyGoals1", ... legen es für einen einzelnen Spieler fest.
    int economyGoals = 1;
    std::array<int, MAX_PLAYERS> playerEconomyGoals = make_filled(1);
    int economyGoalsFrom = 45;              // zusätzliche Betriebe dafür erst ab so vielen Wirtschaftsgebäuden
    int economyGoalsStopMinutes = 7;        // so lange vor der Wertung enden Verbrauch und Ausbau ohne Nutzen dafür
    int economyGoalsSoldierStopMinutes = 3; // ... und so lange davor Waffen, Bier und Beförderungen
    int economyGoalsLastMinutes = 45;       // ... und nur in den letzten Minuten vor der Wertung, 0 = von Anfang an
    int economyGoalsMinStrength = 0;        // ... und nur mit so viel Prozent der Stärke des stärksten Gegners
    int economyGoalsTools = 3;              // so viele gesuchte Werkzeuge werden zusätzlich bestellt
    int goldSpread = 1; // ohne Kaserne: Münzen an alle Militärgebäude statt nur an ein Beförderungs-Gebäude
    // Fehlen an der Front Soldaten, bleibt anderswo nur einer je Gebäude: 1 = nahe am Gegner, aber ohne Weg zu ihm,
    // 2 = auch an der Küste, 0 = aus
    int thinFalseFronts = 2;
    int promotionHub = 1; // Kaserne: Münzen dort bündeln, wo jede bis zu vier Soldaten befördert
    int hubSupply = 1;    // Fehlen der Kaserne Gefreite, schicken die übrigen Gebäude ihre dorthin
    // Kaserne behalten, solange es jemanden zu befördern gibt, und nirgends mehr Münzen annehmen als nötig:
    // 1 = an (Default), 0 = nur ab hubMinPrivates (für A/B-Messung). "steadyHub0", "steadyHub1", ... legen es
    // für einen einzelnen Spieler fest.
    int steadyHub = 1;
    int roadsWithoutFlags = 1; // die erste Straße am Lager notfalls ohne Platz für Zwischenfahnen, 0 = aus
    int roadsAroundSites = 1;  // nur Bauplätze, deren Straße auch neben dem fertigen Gebäude noch Platz hat, 0 = aus
    std::array<int, MAX_PLAYERS> playerSteadyHub = make_filled(1);
    int extraHubs = 3;     // so viele weitere Kasernen, wenn die eine mit dem Befördern nicht nachkommt, 0 = aus
    int extraHubFrom = 20; // ... je so vielen Münzen und Gefreiten, die warten
    // Mit wenigen Startwaren und so vielen Schritten bis zum nächsten Gegner erst die Wirtschaft ausbauen, 0 = aus
    int farEnemyDistance = 80;
    int farForesters = 3;       // so viele Förster gleich in der Eröffnung
    int farWoodMaxUnits = 5;    // wie woodMaxUnitsFewWares
    int farMetalworks = 3;      // so viele Schlossereien, solange noch keine Schmieden gebaut werden
    int farWeaponsEconomy = 60; // wie weaponsFromEconomy
    int coinSurplusLimit = 15;  // so viele Münzen oder Gold im Lager, mindestens eins je Gefreiten, 0 = surplusLimit
    int denseFrom = 10;         // ab so vielen Militärgebäuden braucht jedes weitere mehrere Soldaten, 0 = aus
    int denseSoldiers = 3;      // so viele sind es dann je weiterem Gebäude
    int denseFromNearEnemy = 6; // wie denseFrom, wenn vor Kurzem ein Gegner in Reichweite war
    int denseSoldiersNearEnemy = 5;
    int idleArmyGF = 6000; // erreicht eine starke Armee so lange keinen Gegner, rückt sie trotzdem vor, 0 = aus
    int stalledArmyGF =
      12000;                // wächst die Armee so lange nicht, nimmt sie ohne Gegner in Reichweite mehr Land, 0 = aus
    int siegeCatapults = 3; // Katapulte, wenn trotz Übermacht kein Weg zum nahen Gegner führt, 0 = aus
    int idleGeneralsPct = 100;    // stark heißt: so viele Generäle je 100 Militärgebäude
    int idleSoldiers = 10;        // ab so vielen untätigen Soldaten in den Lagern rückt die Armee vor, 0 = aus
    int stuckArmyGF = 24000;      // greift sie so lange nicht an, rückt sie auch ohne untätige Soldaten vor, 0 = aus
    int stuckArmyFromGF = 144000; // aber erst ab dieser Zeit
    int stuckArmyStrengthPct = 200; // aber nur mit so viel Übermacht
    int advanceStrengthPct = 130;   // und nur, wenn sie im Vergleich zum stärksten Gegner so stark ist
    int concentrateSoldiers = 1;    // bei Übermacht entbehrliche Gebäude an der Front aufgeben
    int freeHinterland = 40; // ... und bei Übermacht im Hinterland, wenn höchstens so viel Land verloren geht, 0 = aus
    int thinHinterland = 300;      // ... und so viel ohne Übermacht, wenn Soldaten für die Front fehlen, 0 = aus
    int dominantStrengthPct = 300; // ab dieser Übermacht genügt für Angriffe dominantAttackPct, 0 = aus
    int dominantAttackPct = 90;
    int dominantHinterland = 150; // ... und im Hinterland darf so viel Land samt Betrieben verloren gehen, 0 = aus
    int fillMidGarrisons = 1;     // dann auch Gebäude in Angriffsreichweite des Gegners voll besetzen
    int connectFront = 1;      // auch eroberte Gebäude an der Front ans Wegenetz anschließen, 0 = nur im Hinterland
    int advanceToEnemy = 1;    // dann neue Militärgebäude in Richtung des Gegners bauen
    int seekLastLand = 1;      // ... nach dem Verlust seines Hauptquartiers zum übrigen Land, 0 = aus
    int targetAccessGF = 2400; // ... und bis zu seinen Gebäuden, wenn sie so lange keiner erreicht, 0 = nur zur Grenze
    int advanceOverHarborSpots = 1; // ... und dafür auch Plätze für weitere Häfen hergeben
    int longRoadsToEnemy = 1;       // ... und dorthin auch lange Straßen
    // Gebäude abreißen, das den einzigen Weg zu so vielen eigenen Bauplätzen versperrt, 0 = aus
    int ownPassageLand = 20;
    int openPassages = 1;        // Gebäude beseitigen, die der Armee den einzigen Weg zum Gegner versperren, 0 = aus
    int lookoutsHidingCoast = 1; // Spähtürme abreißen, die Erkundungsschiffe vom Gegner fernhalten, 0 = aus
    int coloniesWhenTrapped = 1; // ohne Platz für Militär das eigene Land wie eine Insel behandeln, 0 = aus
    int spareHarborSpots = 6;  // so weit um einen Hafen keine Plätze am selben Ufer für weitere freihalten, 0 = immer
    int trappedLandGF = 12000; // ... mit Militärgebäuden erst, wenn so lange keines mehr dazukam, 0 = nie
    int colonyBoards = 25;     // ... und mit weniger Brettern im Lager keine weiteren Schiffe bauen, 0 = aus
    int woodGlut = 15;         // ab so viel Holz im Lager je Sägewerk geht ein weiteres vor, 0 = nie
    int foresterMinWood = 30;  // bei weniger Holz in Aussicht geht der erste Förster vor, 0 = nie
    int strandedGarrisons = 1; // abgeschnittene Gebäude jenseits des Meeres aufgeben, 0 = aus
    int lookoutTowers = 1;     // Spähturm, wenn nahe Ziele nicht zu sehen sind
    int keepNetworkWhole = 1;  // kein Militärgebäude aufgeben, das die Wege zwischen zwei Lagern hält
    int spareTroopsForOre = 1; // überzählige Soldaten zu einem leeren Gebäude am fehlenden Erz schicken
    int mineBesideGold = 1;    // Erstes Goldbergwerk neben dem Gold, wenn darauf kein Platz ist, 0 = aus
    int goldMineAtOwnFlag = 1; // ... und an einer Fahne, die schon an einer eigenen Straße steht
    int ignorePoorOre = 1;     // Erz, das kein Bergwerk lohnt, zählt nicht als eigenes Vorkommen
    int minOreWithoutMine = 3; // Ohne Bergwerk dieser Art genügt so viel Erz am Platz, 0 = immer 8
    int reconnectSites = 1;    // abgeschnittene Baustellen wieder anschließen oder aufgeben
    int joinRoadNetworks = 1;  // getrennte Wegenetze der Lager wieder verbinden
    int farmlandRoadCost = 2;  // so viele Punkte Umweg je vermiedenem Punkt auf Feldern, 0 = aus
    int smallMilitaryPct = 85; // kleineres Militärgebäude, wenn es so viel Prozent des Landes bringt, 0 = aus
    int bigMilitaryFirst = 2;  // erst ab so vielen großen dieser Art
    int toolsPerJob = 1;       // freie Arbeiter besetzen nur Betriebe ihres eigenen Berufs, 0 = aus
    int clearNeedsAxe = 1;     // Holzfäller zum Roden vor der Front nur mit freier Axt, 0 = aus
    int moveAxesToFront = 500; // ab so vielen übrigen Brettern gibt das Hinterland dafür Äxte ab, 0 = aus
    int farmsBesideRoads = 1;  // Felder eines Bauernhofs zählen nur, wenn keine Straße darauf liegt, 0 = aus
    int reliefRoads = 1;       // Wege an vollen Fahnen vorbei bauen
    int surplusLimit = 250;    // ab so vielen ungenutzten Waren im Lager halten ihre Erzeuger an, 0 = aus
    int buildingsPerStorehouse = 35; // ein Lager je so viele Gebäude, 0 = höchstens drei zusätzliche
    int mainRoadMinLoad = 10;        // Straße ab so vielen Betrieben dahinter für freie Esel ausbauen, 0 = aus
    int donkeysPerBreeder = 15;      // eine Eselzucht je so viele Straßen, denen ein Esel fehlt, 0 = aus
    int joinCutOffLand = 2; // Land ohne Verbindung zum Wegenetz anschließen, 2 = auch hinter dichtem Wald, 0 = aus
    // Fehlen Soldaten, während so viele Bretter, Bier und Nahrung liegen, geht Eisen in Waffen statt in Werkzeuge
    int boardsForSoldiers = 60; // 0 = nie
    int beerForSoldiers = 3;
    int foodForSoldiers = 20;
    // Bei wenigen Startwaren und wenigen freien Hausplätzen erst so viele Militärgebäude, dann Bauernhöfe
    int militaryBeforeFood = 8; // 0 = aus
    int scarceHouseSpots = 60;  // ab so vielen freien Hausplätzen ist genug Platz da
    int staffFirstMines = 1;    // unbesetztes Kohle- oder Eisenbergwerk bekommt den Bergmann eines anderen
    int keepMinerForIron = 1;  // einen Bergmann für das erste Eisenbergwerk freihalten, auch bevor es einen Platz gibt
    int earlyGoldMine = 1;     // einen Bergmann für das erste Goldbergwerk freihalten
    int minersForNextGold = 8; // ... und ab so vielen Bergleuten auch für jedes weitere gewünschte, 0 = nie
    int nextGoldAfterMint = 1; // weitere Goldbergwerke erst, wenn eine Münzprägerei begonnen ist, 0 = aus
    int goldFoodShare = 10;    // so viel Nahrung bekommt Gold mindestens (Kohle 10), 0 = nach Zahl der Bergwerke
    int mintPerGoldMine = 1;   // eine Münzprägerei je Goldbergwerk statt einer für zwei
    int crucibleForUnusedOre =
      6; // ab so viel liegendem Eisenerz und Kohle kommt der Tiegel der nächsten Schmelze zuerst, 0 = aus
    int cruciblesForIron = 2;           // so viele Schmelztiegel lassen die Münzprägereien den Eisenschmelzen übrig
    int coalForReachableIron = 1;       // Kohlebergwerke nur für Eisen planen, das es im eigenen Land gibt, 0 = aus
    int reservedMilitarySpots = 3;      // so viele Plätze für Militärgebäude nicht mit Betrieben verbauen, 0 = aus
    int reserveSpotsUntilMilitary = 10; // ... solange es weniger Militärgebäude gibt
    int minesNeedUsers = 1; // Kohle und Eisen erst fördern, wenn Schmelze oder Prägerei Platz haben, 0 = aus
    int mintMinPct = 60;    // keine weitere, solange die vorhandenen im Mittel weniger ausgelastet sind, 0 = aus
    // Die erste Prägerei darf auf einen für Militärgebäude freigehaltenen Platz, wenn so viel Gold und Kohle
    // bereitliegt, 0 = aus
    int firstMintMinGold = 5;
    int firstMintMinMilitary = 5; // ... und so viele Militärgebäude stehen
    int openingHunter = 1;   // bei wenig Nahrung gleich ein Jäger, sonst stehen die ersten Bergwerke still, 0 = aus
    int openingSawmills = 2; // so viele Sägewerke gleich zu Beginn, auch bei wenigen Bäumen, 0 = nach Baumbestand
    int firstMinesFirst = 1; // Bretter zuerst für das erste Eisen- und das erste Kohlebergwerk, 0 = aus
    // Reicht noch kein Militärgebäude an so viele Eisenfelder heran, sofort eins dort bauen und notfalls den Platz
    // dafür freiräumen, 0 = aus
    int ironSiteFields = 6;
    // Ohne Gold im eigenen Land zuerst dorthin ausbreiten: 1 = sobald es ein Kohle- und ein Eisenbergwerk gibt,
    // 2 = sobald es ein Kohlebergwerk gibt, 3 = sofort, 0 = aus
    int claimFirstIron = 1;         // mit knappen Soldaten zuerst zum Eisen, ohne Waffen kommt nie ein Soldat hinzu
    int ironDespiteFewSoldiers = 1; // ... auch wenn die Soldaten sonst zu dünn verteilt sind
    int claimFirstGold = 3;
    int goldApproachWeight = 8; // ... und je Feld, das ein Militärgebäude weiter entferntem Gold näher kommt, 0 = aus
    int weaponsBeforeGranite = 1;  // Granitbergwerk erst, wenn Kohle und Eisen je einen Bergmann haben
    int clearingWoodcutters = 4;   // so viele Holzfäller gleichzeitig roden Wald auf dem Weg nach vorn, 0 = aus
    int noForestersAtClearing = 1; // ... und dort keine Förster, die den Wald wieder aufforsten
    int siteClearers = 3;          // so viele Hütten je Art machen Plätze für Militärgebäude frei, 0 = aus
    int movingHutBoards = 100; // ab so vielen übrigen Brettern zieht dafür notfalls eine andere Hütte um, 0 = aus
    // Ist kein weiteres Militärgebäude möglich, auch an Fahnen bauen, von denen keine neue Straße wegführt, 0 = aus
    int useConnectedFlags = 1;
    int clearWayFirst = 1;            // versperren Bäume den einzigen Ausweg, zuerst nur diese fällen, 0 = aus
    int movingHutBoardsHemmedIn = 12; // ... wenn ohne Rodung gar kein Militärgebäude mehr möglich ist, 0 = aus
    int giveUpForesterHemmedIn = 1; // ... und ein Förster macht dafür Platz, wenn sonst keine Hütte an den Wald passt
    int giveUpForMilitary = 1;      // ... und Betriebe weichen, wenn sonst nirgends Platz ist
    int pauseHemmedForester = 1;    // ... und Förster pflanzen dort nichts, solange genug Bretter da sind
    int hubMinPrivates = 10;        // so viele Gefreite braucht es, damit sich eine Kaserne lohnt
    int privatesPerGoldMine = 40;   // je so viele unbeförderte Soldaten ein Goldbergwerk mehr, 0 = aus
    int goldLandWeight = 3;         // Zuschlag je Goldfeld beim Expandieren, solange ein Goldbergwerk fehlt
    int inlandReserve = 0;          // Besatzung im Hinterland ohne Kaserne (0 = je ein Soldat), -1 = Regler mil4
    int duelStrength = 1;           // Kampfstärke nach Zweikampf-Chancen statt nach Trefferpunkten
    int wellPlan = 1;               // ein Brunnen je Bäckerei, Brauerei und Eselzucht statt einer für zwei
    int wellsAtConsumers = 1;       // Brunnen bei den Abnehmern, der erste schon vorher beim Hof, sonst wie wellPlan
    int wellMaxWater = 30;          // ... und weitere nur, solange nicht so viel Wasser ungenutzt im Lager liegt
    int workplaceClearers = 2;      // so viele Hütten je Art machen Plätze für mittlere Häuser frei, 0 = aus
    int pauseForesters = 1;         // ... und Förster daneben pflanzen solange nicht nach
    int mineBalance = 1;            // Bergleute zwischen Kohle und Eisen umverteilen, wenn eines davon liegen bleibt
    int relocateSoldiers = 1;       // ohne Waffen Soldaten aus dem Hinterland an die Grenze umziehen lassen
    int replaceUnmanned = 1;        // dann auch unbesetzte Militärgebäude durch welche an besseren Stellen ersetzen
    int relocateAtCoast = 2;        // ... auch von der Küste, wenn der Gegner nur über See kommt, 1 = nur für Erz
    int relocateForOre = 20;        // fehlt Kohle oder Eisen ganz, darf ein Umzug Betriebe kosten: je Betrieb so viele
                                    // Felder, 0 = aus
    int oreLandWeight = 8;          // Zuschlag je Feld mit Kohle oder Eisen, solange dafür Bergwerke fehlen
    int toolPlan = 1;               // Werkzeug nach Dringlichkeit, Schlosserei ohne Bedarf aus, Schmieden laufen weiter
    int ordersPerMetalworks = 3;    // so viele offene Werkzeugbestellungen je Schlosserei (nur mit Addon)
    int scarceIronOre = 60;         // liegt weniger Eisenerz im eigenen Land, geht das Eisen zuerst in Waffen, 0 = aus
    int onlyStoredCoal = 1;         // als Vorrat zählt nur Kohle im Lager, nicht die auf den Straßen
    int longRoadsForLand = 1;       // ohne Kohle oder Eisen im Land Militärgebäude auch mit langer Straße bauen
    int minersBeforeWeapons = 5;    // bis zu so vielen Bergleuten geht das Eisen zuerst in Spitzhacken, 0 = aus
    int economyBeforeWeapons = 60;  // bis zu so vielen Betrieben geht Eisen zuerst in fehlendes Werkzeug, 0 = aus
    int weaponsFromEconomy = 40;    // ab so vielen Betrieben Schmiede, Brauerei und Eselzucht bauen, 0 = sofort
    int breweryMinSmelters = 2;     // die erste Brauerei vor allen anderen Betrieben erst ab so vielen Eisenschmelzen
    int grainForBeer = 1; // Getreide zuerst in die Brauerei, solange so viele Schwerter auf Bier warten, 0 = aus
    int economyFirstUntilGF = 72000; // spätestens dann enden beide Regeln, auf kleinen Karten ist der Platz begrenzt
    int economyFirstStrength = 70; // ... und sobald die eigene Stärke unter so viel Prozent des stärksten Gegners liegt
    int armoryPctPerBrewery = 330; // eine Brauerei je so viel Prozent Auslastung aller Schmieden zusammen
    int swordsForBrewerySpot = 6;  // ab so vielen Schwertern ohne Bier weicht ein Betrieb der ersten Brauerei, 0 = aus
    int farmPctPerBrewery = 250;   // höchstens eine Brauerei je so viel Prozent Auslastung aller Höfe zusammen
    int beerForSwords = 1;         // für Schwerter ohne Bier auch mehr Brauereien als das, 0 = aus
    int swordsPerBrewery = 6;      // eine Brauerei mehr je so viele Schwerter, für die kein Bier da ist, 0 = aus
    int coalGlut = 30;             // ab so viel mehr Kohle als Erz geht das Essen in die anderen Bergwerke, 0 = aus
    int mintBeforeWeapons = 1;     // Tiegel für eine unbesetzte Münzprägerei vor den Waffen
    int toolTransport = 1;         // Werkzeuge vor den Massenwaren tragen, sonst bleiben sie auf vollen Straßen liegen
    int extraHunters = 2;          // so viele Jäger mehr als einer je hunterMilDiv Militärgebäude
    int hunterMilDiv = 3;          // ein Jäger je so viele Militärgebäude
    int bowsFirst = 1;             // Bögen gleich nach den Spitzhacken, Jäger brauchen keine weiteren Betriebe
    int foodPlan = 1;              // Nahrung an die Bergwerke verteilen, deren Erz gerade fehlt
    int minMineProductivity = 90;  // darunter fehlt Nahrung: erst Werkzeug für Nahrung, dann Spitzhacken, 0 = aus
    int toolIronShare = 10;        // Anteil der Schlossereien am Eisen (Schmieden: 8), 0 = Voreinstellung des Spiels
    int shovelForForester = 1;     // mit wenigen Startwaren kommt die Schaufel für Förster gleich nach Säge und Axt
    int oreForCoalShare = 20;      // ab so viel liegendem Eisenerz bekommt die Schmelze zuerst Kohle, 0 = aus
    int coinsForCoalShare = 5;     // ... wenn auch so viele Münzen unbenutzt liegen
    int mintCoalShare = 3;         // ... und die Münzprägerei nur diesen Anteil
    int maxMetalworks = 2;         // so viele Schlossereien, solange mehrere Werkzeuge fehlen
    int quarriesBeforeMines = 4;   // ab so vielen Steinbrüchen gehen Spitzhacken zuerst an Bergleute, 0 = aus
    int armoryIronPlan = 1;        // Schmieden nach dem Eisen, das sie wirklich brauchen (halbe Kosten per Addon)
    int ironPerExtraArmory = 10; // eine Schmiede mehr je so viel ungenutztes Eisen, auch vor anderen Gebäuden, 0 = nie
    int hunterMinTrees = 20;     // ab so vielen Bäumen kommt stets neues Wild, 0 = Jäger ohne Wild gleich abreißen
    unsigned hunterMaxIdleGF = 12000; // mit weniger Bäumen so lange auf Wild warten
    int graniteMines = 1;             // Granitbergwerke, wenn die Steinbrüche nicht mehr reichen
    int attackStrengthPct = 130;      // so stark müssen die Angreifer im Vergleich zu den Verteidigern sein
    int retakePct = 60; // ... und so stark gegen ein gerade verlorenes Gebäude, 0 = nie gleich zurückerobern

    // Mit weniger unverplanten Brettern auf die Baustelle neben dem besten Platz warten, statt woanders zu bauen
    int boardsForMoreFronts = 12;
    int boardsForMoreFrontsSea = 40; // ... auf dem Weg zu einem fernen Hafenplatz, der den Gegner erst erreichbar macht
    // Ohne Platz an der Grenze Militärgebäude auch dahinter bauen, wenn sie so viele freie Felder gewinnen. 0 = nie
    int secondRowMinGain = 15;

    // Leder- und Weinwirtschaft und Köhler, nur mit den Addons: 1 = an (Default), 0 = aus (für A/B-Messung).
    // "leather0", "wine0", "charburner0", ... gelten für einen einzelnen Spieler.
    int leather = 1;
    int wine = 1;
    int charburner = 1;
    std::array<int, MAX_PLAYERS> playerLeather = make_filled(1);
    std::array<int, MAX_PLAYERS> playerWine = make_filled(1);
    std::array<int, MAX_PLAYERS> playerCharburner = make_filled(1);
    int armoriesPerLeatherChain = 3; // je so viele Schmieden eine Kette vom Fell bis zur Rüstung
    int leatherFromEconomy = 45;     // ... und erst ab so vielen Betrieben
    // Eigene Schweine für die Felle: 0 = nie, 1 = immer, 2 = nur wenn der Kürschner zu wenig Wild findet
    int leatherPigs = 2;
    unsigned leatherPigsWaitGF = 12000; // ... und das schon so lange
    int armorLimit = 30;                // ab so vielen Rüstungen im Lager pausiert die Kette, 0 = nie
    int templeFromEconomy = 60;         // Tempel erst ab so vielen Betrieben
    unsigned templeWaitGF = 36000;      // ... und wenn das Erz schon so lange fehlt
    int maxTemples = 3;
    int vineyardsPerTemple = 2;
    int charburnerFromEconomy = 40;    // Köhler erst ab so vielen Betrieben
    unsigned charburnerWaitGF = 12000; // ... und wenn die Kohle schon so lange knapp ist
    int maxCharburners = 3;

    // Zusammenspiel mit Verbündeten, je 1 = an (Default), 0 = aus (für A/B-Messung)
    // "teamTrade0", "teamAttack0", ... gelten für einen einzelnen Spieler.
    int teamTrade = 1;          // Waren und Soldaten schicken und erbitten (nur mit Addon Handel)
    int teamSoldiersFrom = 100; // ... Soldaten aber erst ab so vielen im Lager von sich aus, 0 = nur auf Hilferuf
    int teamAttack = 1;         // Angriffe absprechen und um Hilfe rufen
    std::array<int, MAX_PLAYERS> playerTeamTrade = {};
    std::array<int, MAX_PLAYERS> playerTeamAttack = {};
    int teamFocusPct = 150;  // Ziele beim gemeinsamen Gegner zählen so viel Prozent
    int teamProposePct = 40; // ab so viel Prozent der nötigen Stärke Mitstreiter für einen Angriff suchen

    // Seefahrt und Seeangriffe
    int seaAttack = 1;           // 1 = Seeangriffe an (Default), 0 = aus (für A/B-Messung)
    int seaMinMilitary = 6;      // Hafen ab so vielen Militärgebäuden, wenn der Gegner nur per Schiff erreichbar ist
    int seaMinMilitaryLand = 15; // ... und sonst: an Land wird die Partie früher entschieden
    int fullLandGF = 12000;      // ... oder ohne Platz so lange nach dem letzten Militärgebäude, 0 = aus
    int harborSpotClearing = 6; // ab so vielen Militärgebäuden Steine und Bäume vom ersten Hafenplatz räumen, 0 = aus
    int quarryAtHarborSpot = 1; // 1 = früh einen Steinbruch dorthin, wo er den ersten Hafenplatz freiräumt, 0 = aus
    int shipwrightFirst = 1;    // 1 = Hammer für den ersten Schiffsbauer vor anderem Werkzeug, 0 = der Reihe nach
    int shipyardClearing =
      1; // 1 = ist am Hafen alles verbaut, weicht ein mehrfach vorhandener Betrieb der Werft, 0 = aus
    int shipyardForestHuts = 2; // so viele Holzfäller roden, wenn nur Wald die erste Werft verhindert, 0 = aus
    int shortHarborRoads = 4;   // so lang darf die Straße zur Werft ohne Platz für eine weitere Fahne sein
    int shortRoadToHarbor = 7;  // ... und die zum Hafen, für den es keinen anderen Platz gibt
    int shipSpotsAtYard = 3;    // so viele freie Uferplätze braucht eine Werft am Hafen in Reichweite, 0 = beliebig
    int harborSpotWeight = 80;  // Zuschlag für Militärgebäude, die den ersten Hafenplatz einnehmen
    int colonyWeight = 60;      // Zuschlag für Militärgebäude in Kolonien, sonst bleiben sie beim Hafen stehen
    int harborToEnemyFirst = 1; // Auch der erste Hafen am Meer des Gegners wartet nicht auf übrige Steine, 0 = aus
    int fellForApproach = 1; // Wald auch vor Plätzen roden, die weit vor dem Hafenplatz näher heranführen, 0 = aus
    /// So viele Felder näher am Hafenplatz genügen einem Militärgebäude, wenn die KI dorthin seit
    /// stuckApproachGF nicht weiterkam (0 = es bleibt immer bei sieben)
    int stuckApproach = 3;
    int stuckApproachGF = 18000;
    int manNewHarbor = 1;      // Die Besatzung daneben zieht in einen neuen Hafen dicht am Gegner um, 0 = aus
    int fellForCoal = 1;       // Wald vor Plätzen für Kohlebergwerke roden, wenn den Schmelzen welche fehlen, 0 = aus
    int fellForGarrisons = 1;  // Wald zwischen einem Hafen in Übersee und eroberten Gebäuden roden, 0 = aus
    int slowRoadsOverseas = 1; // Straßen ohne Platz für Fahnen zu eroberten Gebäuden in Übersee, 0 = aus
    int slowRoadsToCoal = 1;   // ... und zu Kohlebergwerken, wenn den Schmelzen welche fehlen, 0 = aus
    int slowRoadsToHarbor = 1; // Auch Militärgebäude auf dem Weg zum ersten Hafenplatz, 0 = aus
    int fellAtFullLandGF = 6000; // so lange kein neues Militärgebäude: auch Betriebe weichen dem Holzfäller, 0 = aus
    int homeReserve = 5;         // ohne Platz für Militär daheim so viele Soldaten in HQ und Hafen behalten, 0 = aus
    int colonyGuard = 30;        // so viele Soldaten hält jeder Hafen in Übersee zur Verteidigung bereit, 0 = aus
    int colonyGuardHome = 15;    // ... solange zu Hause mehr als so viele ohne Aufgabe sind
    int maxShips = 6;
    int maxShipsBySea = 40;  // ... wenn der Gegner nur per Schiff erreichbar ist
    int harborGarrison = 24; // so viele Soldaten sollen am Hafen für Seeangriffe Platz haben
    int harborArmy = 30;     // ab so vielen Soldaten ohne Aufgabe auch ohne Front an Land, 0 = nur, wenn der Gegner
                             // allein per Schiff zu erreichen ist
    int harborArmyBesidesFront = 60; // ab so vielen auch neben einer Front an Land, 0 = nur ohne Front
    int quietFrontGF = 5000; // ist dort so lange kein Ziel zu Fuß erreichbar, zählt sie bei Übermacht nicht, 0 = aus
    int maxHarborGarrison = 80; // ... und bis zu so viele, wenn im Lager Soldaten ohne Platz warten
    int maxSitesOverseas = 8; // Betriebe, die jenseits des Meeres gleichzeitig im Bau sein dürfen (0 = beliebig viele)
    int seaMinAttackers = 5;  // kleinere Landungen lohnen die Überfahrt nicht
    int coalLandWeight = 3;   // Zuschlag je freiem Kohlefeld, wenn der Gegner nur per Schiff kommt, 0 = aus
    int colonyCoal = 12; // ... für die Wahl der Kolonien, wenn daheim nicht jede Schmelze ein Bergwerk hat, 0 = aus
    /// So viele Militärgebäude stellt die KI höchstens auf ein Land ohne Gegner jenseits des Meeres, solange dort nicht
    /// benötigte Kohle liegt. Jedes bindet einen Soldaten, der an der Front fehlt (0 = unbegrenzt)
    int maxIdleColony = 12;
    int replaceUsedUpCoal = 1; // ... oder wenn im eigenen Land keine Kohle mehr zu fördern ist
    int coalSpotsWanted = 25;  // ... solange Kohlebergwerke und freie Plätze dafür zusammen weniger sind
    int coalPerUser =
      15; // ... und so viel Kohle je Schmelze und Schmiede als Vorrat, bevor kein Bergwerk mehr dazukommt
    int goldYieldsToCoal = 1; // ... und Goldbergwerke geben Bergleute ab, wenn Erz ohne Kohle liegen bleibt, 0 = aus
    int seaWaves = 1;         // 1 = mehrere Ziele nacheinander mit passenden Gruppen angreifen, 0 = alle auf eins
    int seaGatherGF =
      6000; // ohne Seeangriff so lange warten, dann bei Übermacht Soldaten an den Häfen sammeln, 0 = nie
    int gatherForFirstLanding = 1; // ... auch wenn noch nie ein Angriff gelang, gezählt ab dem ersten Ziel
    /// ... und so lange keine neuen Militärgebäude, sie nähmen die Soldaten auf (1 = außer für fehlendes Eisen: Sind
    /// die Bergwerke daheim leer, gälte das für immer, 2 = auch dafür nicht)
    int gatherBeforeExpanding = 2;
    int seaShareShips = 1;  // 1 = weitere Ziele am selben Landeplatz angreifen, das Schiff nimmt die Soldaten mit
    int seaFullShips = 20;  // fahren alle Schiffe schon, mindestens so viele Soldaten je Angriff
    int holdBridgehead = 1; // 1 = kleine Besatzungen am Brückenkopf bleiben sitzen, solange Seeangriffe möglich sind
    int seaStrengthPct = 150; // wie attackStrengthPct, mit Reserve: Nachschub kommt nur per Schiff
    int seaAidPct = 100;      // so viel zählen Verteidiger, die aus Nachbargebäuden zu Hilfe kommen, 0 = gar nicht
    int bridgeheadHarbor = 1; // 1 = Hafen auf erobertem Land jenseits des Meers bauen, für Nachschub (Default), 0 = aus
    int secondBridgeheadGF =
      6000; // ... so lange ohne Angriff auch einen weiteren, wenn vom ersten keine Straße zur Front führt, 0 = nie
    int minColonyValue = 60; // so viele freie Bauplätze (Gold zählt mehr) braucht eine Kolonie

    // Militär-Schieberegler (8 Werte). Maxima lt. MILITARY_SETTINGS_SCALE:
    // {10,5,5,5,8,8,8,8}. Alle 8 optimiert; [4]=Inland klein (Auslagerung an Front),
    // [7]=Grenze voll. [0]Rekrut [1]VerteidStärke [2]aktiveVert [3]Angriff
    // [4]Inland [5]Mittel [6]Hafen [7]Grenze
    std::array<int, 8> milSettings = {{8, 5, 3, 5, 5, 3, 7, 8}};

    /// Einmalig (lazy) geladene Instanz.
    static const AIParams& get()
    {
        // Für Duelle: eigene Werte je Spieler aus RTTR_AI_PARAMS_P<n>, sonst aus RTTR_AI_PARAMS
        static const std::array<AIParams, MAX_PLAYERS> inst = [] {
            std::array<AIParams, MAX_PLAYERS> all;
            for(unsigned i = 0; i < MAX_PLAYERS; ++i)
                all[i] = load(i);
            return all;
        }();
        return inst[current()];
    }
    static unsigned& current()
    {
        static unsigned player = 0;
        return player;
    }

private:
    static std::array<int, MAX_PLAYERS> make_filled(int value)
    {
        std::array<int, MAX_PLAYERS> result{};
        result.fill(value);
        return result;
    }

    static AIParams load(unsigned player)
    {
        AIParams p;
        // Gilt auch ohne Datei
        p.playerTeamTrade.fill(p.teamTrade);
        p.playerTeamAttack.fill(p.teamAttack);
        const char* path = std::getenv(("RTTR_AI_PARAMS_P" + std::to_string(player)).c_str());
        if(!path)
            path = std::getenv("RTTR_AI_PARAMS");
        if(!path)
            return p;
        std::ifstream f(path);
        if(!f)
            return p;

        std::unordered_map<std::string, std::string> kv;
        std::string line;
        auto trim = [](std::string& s) {
            while(!s.empty() && (s.front() == ' ' || s.front() == '\t'))
                s.erase(s.begin());
            while(!s.empty() && (s.back() == ' ' || s.back() == '\t' || s.back() == '\r'))
                s.pop_back();
        };
        while(std::getline(f, line))
        {
            if(line.empty() || line[0] == '#')
                continue;
            const auto pos = line.find('=');
            if(pos == std::string::npos)
                continue;
            std::string k = line.substr(0, pos);
            std::string v = line.substr(pos + 1);
            trim(k);
            trim(v);
            if(!k.empty())
                kv[k] = v;
        }

        auto getU = [&](const char* key, unsigned& dst) {
            auto it = kv.find(key);
            if(it == kv.end())
                return;
            try
            {
                const unsigned long val = std::stoul(it->second);
                if(val > 0)
                    dst = static_cast<unsigned>(val);
            } catch(...)
            {}
        };
        auto getI = [&](const char* key, int& dst) {
            auto it = kv.find(key);
            if(it == kv.end())
                return;
            try
            {
                dst = std::stoi(it->second);
            } catch(...)
            {}
        };

        getU("econInterval", p.econInterval);
        getU("expandInterval", p.expandInterval);
        getU("militaryInterval", p.militaryInterval);
        getU("scoutInterval", p.scoutInterval);
        getU("seaInterval", p.seaInterval);
        getU("settingsInterval", p.settingsInterval);
        getU("roadOptInterval", p.roadOptInterval);
        getU("milSpacing", p.milSpacing);
        getI("expandPerTick", p.expandPerTick);
        getI("attackMinSoldiers", p.attackMinSoldiers);
        getI("attackFractionPct", p.attackFractionPct);
        getI("minExpansionLandGain", p.minExpansionLandGain);
        getI("tactic", p.tactic);
        p.playerTactic.fill(p.tactic);
        for(unsigned i = 0; i < p.playerTactic.size(); ++i)
            getI(("tactic" + std::to_string(i)).c_str(), p.playerTactic[i]);
        const std::string profilePrefix = "profile.";
        for(const auto& entry : kv)
        {
            if(entry.first.compare(0, profilePrefix.size(), profilePrefix) == 0)
                getI(entry.first.c_str(), p.profileOverrides[entry.first.substr(profilePrefix.size())]);
        }
        getI("placeResourceWeight", p.placeResourceWeight);
        getI("placeDistanceBase", p.placeDistanceBase);
        getI("woodChainScaling", p.woodChainScaling);
        getI("woodMaxUnits", p.woodMaxUnits);
        getI("woodMinUnits", p.woodMinUnits);
        getI("woodMaxUnitsFewWares", p.woodMaxUnitsFewWares);
        getI("foresterPlantReserve", p.foresterPlantReserve);
        getI("woodPlan", p.woodPlan);
        getI("replaceLastSawmill", p.replaceLastSawmill);
        getI("firstMinesBeforeGold", p.firstMinesBeforeGold);
        getI("firstHarborFirst", p.firstHarborFirst);
        getI("seaProbeAfterGF", p.seaProbeAfterGF);
        getI("keepHarborGarrison", p.keepHarborGarrison);
        getI("roadsViaOutposts", p.roadsViaOutposts);
        getI("roadOverShipyardSpot", p.roadOverShipyardSpot);
        getI("harborRoadFirst", p.harborRoadFirst);
        getI("clearWayToHarbor", p.clearWayToHarbor);
        getI("clearHarborRoad", p.clearHarborRoad);
        getI("scoutsForShips", p.scoutsForShips);
        getI("clearBridgehead", p.clearBridgehead);
        getI("recallShips", p.recallShips);
        getI("goldSeaHarbor", p.goldSeaHarbor);
        getI("landSeaHarbor", p.landSeaHarbor);
        getI("attackFromColonies", p.attackFromColonies);
        getI("fillFrontOverseas", p.fillFrontOverseas);
        getI("spareForHarbors", p.spareForHarbors);
        getI("keepHammers", p.keepHammers);
        getI("shipsPerSea", p.shipsPerSea);
        getI("harmlessStrengthPct", p.harmlessStrengthPct);
        getI("concentrateOverseas", p.concentrateOverseas);
        getI("frontStock", p.frontStock);
        getI("reserveStock", p.reserveStock);
        getI("woodScarce", p.woodScarce);
        getI("woodReserve", p.woodReserve);
        getI("foresterMinSpots", p.foresterMinSpots);
        getI("woodcuttersPerForester", p.woodcuttersPerForester);
        getI("foresterMinWoodcutters", p.foresterMinWoodcutters);
        getI("foresterWoodcutterShare", p.foresterWoodcutterShare);
        getI("woodcutterAtForester", p.woodcutterAtForester);
        getI("giveUpLonelyForesters", p.giveUpLonelyForesters);
        getI("foresterMinCapacity", p.foresterMinCapacity);
        getI("foresterKeepCapacity", p.foresterKeepCapacity);
        getI("spareBoardsReserve", p.spareBoardsReserve);
        getI("smallMapArea", p.smallMapArea);
        getI("openingPlan", p.openingPlan);
        getI("boardsAheadPerSawmill", p.boardsAheadPerSawmill);
        getI("boardsAheadAfterOpening", p.boardsAheadAfterOpening);
        getI("woodPerSuppliedSawmill", p.woodPerSuppliedSawmill);
        getI("stonesAheadPerQuarry", p.stonesAheadPerQuarry);
        getI("maxOpenSites", p.maxOpenSites);
        getI("surplusBoards", p.surplusBoards);
        getI("boardsForMoreFronts", p.boardsForMoreFronts);
        getI("boardsForMoreFrontsSea", p.boardsForMoreFrontsSea);
        getI("secondRowMinGain", p.secondRowMinGain);
        getI("surplusSoldiersPerMil", p.surplusSoldiersPerMil);
        getU("milSpacingSurplus", p.milSpacingSurplus);
        getI("buildingsPerExtraSite", p.buildingsPerExtraSite);
        getI("miningPlan", p.miningPlan);
        getI("soldierBudget", p.soldierBudget);
        getI("attackPlan", p.attackPlan);
        getI("economyAttack", p.economyAttack);
        getI("economyTacticMinutes", p.economyTacticMinutes);
        p.playerEconomyAttack.fill(p.economyAttack);
        for(unsigned i = 0; i < p.playerEconomyAttack.size(); ++i)
            getI(("economyAttack" + std::to_string(i)).c_str(), p.playerEconomyAttack[i]);
        getI("economyGoals", p.economyGoals);
        p.playerEconomyGoals.fill(p.economyGoals);
        for(unsigned i = 0; i < p.playerEconomyGoals.size(); ++i)
            getI(("economyGoals" + std::to_string(i)).c_str(), p.playerEconomyGoals[i]);
        getI("economyGoalsFrom", p.economyGoalsFrom);
        getI("economyGoalsStopMinutes", p.economyGoalsStopMinutes);
        getI("economyGoalsSoldierStopMinutes", p.economyGoalsSoldierStopMinutes);
        getI("economyGoalsLastMinutes", p.economyGoalsLastMinutes);
        getI("economyGoalsMinStrength", p.economyGoalsMinStrength);
        getI("economyGoalsTools", p.economyGoalsTools);
        getI("goldSpread", p.goldSpread);
        getI("wellPlan", p.wellPlan);
        getI("wellsAtConsumers", p.wellsAtConsumers);
        getI("wellMaxWater", p.wellMaxWater);
        getI("workplaceClearers", p.workplaceClearers);
        getI("pauseForesters", p.pauseForesters);
        getI("mineBalance", p.mineBalance);
        getI("relocateSoldiers", p.relocateSoldiers);
        getI("replaceUnmanned", p.replaceUnmanned);
        getI("relocateAtCoast", p.relocateAtCoast);
        getI("relocateForOre", p.relocateForOre);
        getI("oreLandWeight", p.oreLandWeight);
        getI("thinFalseFronts", p.thinFalseFronts);
        getI("promotionHub", p.promotionHub);
        getI("hubSupply", p.hubSupply);
        getI("steadyHub", p.steadyHub);
        getI("extraHubs", p.extraHubs);
        getI("extraHubFrom", p.extraHubFrom);
        getI("farEnemyDistance", p.farEnemyDistance);
        getI("farForesters", p.farForesters);
        getI("farWoodMaxUnits", p.farWoodMaxUnits);
        getI("farMetalworks", p.farMetalworks);
        getI("farWeaponsEconomy", p.farWeaponsEconomy);
        getI("coinSurplusLimit", p.coinSurplusLimit);
        p.playerSteadyHub.fill(p.steadyHub);
        for(unsigned i = 0; i < p.playerSteadyHub.size(); ++i)
            getI(("steadyHub" + std::to_string(i)).c_str(), p.playerSteadyHub[i]);
        getI("roadsWithoutFlags", p.roadsWithoutFlags);
        getI("roadsAroundSites", p.roadsAroundSites);
        getI("denseFrom", p.denseFrom);
        getI("denseSoldiers", p.denseSoldiers);
        getI("denseFromNearEnemy", p.denseFromNearEnemy);
        getI("denseSoldiersNearEnemy", p.denseSoldiersNearEnemy);
        getI("idleArmyGF", p.idleArmyGF);
        getI("stalledArmyGF", p.stalledArmyGF);
        getI("siegeCatapults", p.siegeCatapults);
        getI("idleGeneralsPct", p.idleGeneralsPct);
        getI("idleSoldiers", p.idleSoldiers);
        getI("stuckArmyGF", p.stuckArmyGF);
        getI("stuckArmyFromGF", p.stuckArmyFromGF);
        getI("stuckArmyStrengthPct", p.stuckArmyStrengthPct);
        getI("advanceStrengthPct", p.advanceStrengthPct);
        getI("concentrateSoldiers", p.concentrateSoldiers);
        getI("freeHinterland", p.freeHinterland);
        getI("thinHinterland", p.thinHinterland);
        getI("dominantStrengthPct", p.dominantStrengthPct);
        getI("dominantAttackPct", p.dominantAttackPct);
        getI("dominantHinterland", p.dominantHinterland);
        getI("fillMidGarrisons", p.fillMidGarrisons);
        getI("connectFront", p.connectFront);
        getI("advanceToEnemy", p.advanceToEnemy);
        getI("seekLastLand", p.seekLastLand);
        getI("advanceOverHarborSpots", p.advanceOverHarborSpots);
        getI("longRoadsToEnemy", p.longRoadsToEnemy);
        getI("openPassages", p.openPassages);
        getI("ownPassageLand", p.ownPassageLand);
        getI("targetAccessGF", p.targetAccessGF);
        getI("lookoutsHidingCoast", p.lookoutsHidingCoast);
        getI("coloniesWhenTrapped", p.coloniesWhenTrapped);
        getI("spareHarborSpots", p.spareHarborSpots);
        getI("trappedLandGF", p.trappedLandGF);
        getI("colonyBoards", p.colonyBoards);
        getI("woodGlut", p.woodGlut);
        getI("foresterMinWood", p.foresterMinWood);
        getI("strandedGarrisons", p.strandedGarrisons);
        getI("lookoutTowers", p.lookoutTowers);
        getI("catapults", p.catapults);
        p.playerCatapults.fill(p.catapults);
        for(unsigned i = 0; i < p.playerCatapults.size(); ++i)
            getI(("catapults" + std::to_string(i)).c_str(), p.playerCatapults[i]);
        getI("catapultMinStones", p.catapultMinStones);
        getI("catapultStonesEach", p.catapultStonesEach);
        getI("catapultsPerTarget", p.catapultsPerTarget);
        getI("keepNetworkWhole", p.keepNetworkWhole);
        getI("spareTroopsForOre", p.spareTroopsForOre);
        getI("mineBesideGold", p.mineBesideGold);
        getI("goldMineAtOwnFlag", p.goldMineAtOwnFlag);
        getI("ignorePoorOre", p.ignorePoorOre);
        getI("minOreWithoutMine", p.minOreWithoutMine);
        getI("reconnectSites", p.reconnectSites);
        getI("joinRoadNetworks", p.joinRoadNetworks);
        getI("farmlandRoadCost", p.farmlandRoadCost);
        getI("smallMilitaryPct", p.smallMilitaryPct);
        getI("bigMilitaryFirst", p.bigMilitaryFirst);
        getI("toolsPerJob", p.toolsPerJob);
        getI("clearNeedsAxe", p.clearNeedsAxe);
        getI("moveAxesToFront", p.moveAxesToFront);
        getI("farmsBesideRoads", p.farmsBesideRoads);
        getI("reliefRoads", p.reliefRoads);
        getI("surplusLimit", p.surplusLimit);
        getI("buildingsPerStorehouse", p.buildingsPerStorehouse);
        getI("mainRoadMinLoad", p.mainRoadMinLoad);
        getI("donkeysPerBreeder", p.donkeysPerBreeder);
        getI("joinCutOffLand", p.joinCutOffLand);
        getI("clearingWoodcutters", p.clearingWoodcutters);
        getI("noForestersAtClearing", p.noForestersAtClearing);
        getI("siteClearers", p.siteClearers);
        getI("movingHutBoards", p.movingHutBoards);
        getI("giveUpForesterHemmedIn", p.giveUpForesterHemmedIn);
        getI("movingHutBoardsHemmedIn", p.movingHutBoardsHemmedIn);
        getI("clearWayFirst", p.clearWayFirst);
        getI("useConnectedFlags", p.useConnectedFlags);
        getI("giveUpForMilitary", p.giveUpForMilitary);
        getI("pauseHemmedForester", p.pauseHemmedForester);
        getI("boardsForSoldiers", p.boardsForSoldiers);
        getI("beerForSoldiers", p.beerForSoldiers);
        getI("foodForSoldiers", p.foodForSoldiers);
        getI("militaryBeforeFood", p.militaryBeforeFood);
        getI("scarceHouseSpots", p.scarceHouseSpots);
        getI("staffFirstMines", p.staffFirstMines);
        getI("keepMinerForIron", p.keepMinerForIron);
        getI("earlyGoldMine", p.earlyGoldMine);
        getI("minersForNextGold", p.minersForNextGold);
        getI("mintPerGoldMine", p.mintPerGoldMine);
        getI("goldFoodShare", p.goldFoodShare);
        getI("nextGoldAfterMint", p.nextGoldAfterMint);
        getI("cruciblesForIron", p.cruciblesForIron);
        getI("crucibleForUnusedOre", p.crucibleForUnusedOre);
        getI("ironSiteFields", p.ironSiteFields);
        getI("claimFirstIron", p.claimFirstIron);
        getI("ironDespiteFewSoldiers", p.ironDespiteFewSoldiers);
        getI("claimFirstGold", p.claimFirstGold);
        getI("firstMinesFirst", p.firstMinesFirst);
        getI("reservedMilitarySpots", p.reservedMilitarySpots);
        getI("reserveSpotsUntilMilitary", p.reserveSpotsUntilMilitary);
        getI("minesNeedUsers", p.minesNeedUsers);
        getI("mintMinPct", p.mintMinPct);
        getI("firstMintMinGold", p.firstMintMinGold);
        getI("firstMintMinMilitary", p.firstMintMinMilitary);
        getI("openingHunter", p.openingHunter);
        getI("openingSawmills", p.openingSawmills);
        getI("coalForReachableIron", p.coalForReachableIron);
        getI("goldApproachWeight", p.goldApproachWeight);
        getI("weaponsBeforeGranite", p.weaponsBeforeGranite);
        getI("hubMinPrivates", p.hubMinPrivates);
        getI("privatesPerGoldMine", p.privatesPerGoldMine);
        getI("goldLandWeight", p.goldLandWeight);
        getI("inlandReserve", p.inlandReserve);
        getI("duelStrength", p.duelStrength);
        getI("graniteMines", p.graniteMines);
        getI("hunterMinTrees", p.hunterMinTrees);
        getU("hunterMaxIdleGF", p.hunterMaxIdleGF);
        getI("toolPlan", p.toolPlan);
        getI("ordersPerMetalworks", p.ordersPerMetalworks);
        getI("minersBeforeWeapons", p.minersBeforeWeapons);
        getI("scarceIronOre", p.scarceIronOre);
        getI("onlyStoredCoal", p.onlyStoredCoal);
        getI("longRoadsForLand", p.longRoadsForLand);
        getI("economyBeforeWeapons", p.economyBeforeWeapons);
        getI("weaponsFromEconomy", p.weaponsFromEconomy);
        getI("breweryMinSmelters", p.breweryMinSmelters);
        getI("grainForBeer", p.grainForBeer);
        getI("economyFirstUntilGF", p.economyFirstUntilGF);
        getI("economyFirstStrength", p.economyFirstStrength);
        getI("armoryPctPerBrewery", p.armoryPctPerBrewery);
        getI("swordsForBrewerySpot", p.swordsForBrewerySpot);
        getI("farmPctPerBrewery", p.farmPctPerBrewery);
        getI("beerForSwords", p.beerForSwords);
        getI("swordsPerBrewery", p.swordsPerBrewery);
        getI("coalGlut", p.coalGlut);
        getI("mintBeforeWeapons", p.mintBeforeWeapons);
        getI("extraHunters", p.extraHunters);
        getI("hunterMilDiv", p.hunterMilDiv);
        getI("bowsFirst", p.bowsFirst);
        getI("foodPlan", p.foodPlan);
        getI("toolTransport", p.toolTransport);
        getI("minMineProductivity", p.minMineProductivity);
        getI("toolIronShare", p.toolIronShare);
        getI("shovelForForester", p.shovelForForester);
        getI("oreForCoalShare", p.oreForCoalShare);
        getI("coinsForCoalShare", p.coinsForCoalShare);
        getI("mintCoalShare", p.mintCoalShare);
        getI("maxMetalworks", p.maxMetalworks);
        getI("armoryIronPlan", p.armoryIronPlan);
        getI("ironPerExtraArmory", p.ironPerExtraArmory);
        getI("quarriesBeforeMines", p.quarriesBeforeMines);
        getI("attackStrengthPct", p.attackStrengthPct);
        getI("retakePct", p.retakePct);
        getI("teamTrade", p.teamTrade);
        getI("teamSoldiersFrom", p.teamSoldiersFrom);
        getI("teamAttack", p.teamAttack);
        p.playerTeamTrade.fill(p.teamTrade);
        p.playerTeamAttack.fill(p.teamAttack);
        for(unsigned i = 0; i < p.playerTeamTrade.size(); ++i)
        {
            getI(("teamTrade" + std::to_string(i)).c_str(), p.playerTeamTrade[i]);
            getI(("teamAttack" + std::to_string(i)).c_str(), p.playerTeamAttack[i]);
        }
        getI("leather", p.leather);
        getI("wine", p.wine);
        getI("charburner", p.charburner);
        p.playerLeather.fill(p.leather);
        p.playerWine.fill(p.wine);
        p.playerCharburner.fill(p.charburner);
        for(unsigned i = 0; i < p.playerLeather.size(); ++i)
        {
            getI(("leather" + std::to_string(i)).c_str(), p.playerLeather[i]);
            getI(("wine" + std::to_string(i)).c_str(), p.playerWine[i]);
            getI(("charburner" + std::to_string(i)).c_str(), p.playerCharburner[i]);
        }
        getI("armoriesPerLeatherChain", p.armoriesPerLeatherChain);
        getI("leatherFromEconomy", p.leatherFromEconomy);
        getI("leatherPigs", p.leatherPigs);
        getU("leatherPigsWaitGF", p.leatherPigsWaitGF);
        getI("armorLimit", p.armorLimit);
        getI("templeFromEconomy", p.templeFromEconomy);
        getU("templeWaitGF", p.templeWaitGF);
        getI("maxTemples", p.maxTemples);
        getI("vineyardsPerTemple", p.vineyardsPerTemple);
        getI("charburnerFromEconomy", p.charburnerFromEconomy);
        getU("charburnerWaitGF", p.charburnerWaitGF);
        getI("maxCharburners", p.maxCharburners);
        getI("teamFocusPct", p.teamFocusPct);
        getI("teamProposePct", p.teamProposePct);
        getI("seaAttack", p.seaAttack);
        getI("seaMinMilitary", p.seaMinMilitary);
        getI("seaMinMilitaryLand", p.seaMinMilitaryLand);
        getI("fullLandGF", p.fullLandGF);
        getI("harborSpotClearing", p.harborSpotClearing);
        getI("quarryAtHarborSpot", p.quarryAtHarborSpot);
        getI("shipwrightFirst", p.shipwrightFirst);
        getI("shipyardClearing", p.shipyardClearing);
        getI("shipyardForestHuts", p.shipyardForestHuts);
        getI("shortHarborRoads", p.shortHarborRoads);
        getI("shortRoadToHarbor", p.shortRoadToHarbor);
        getI("shipSpotsAtYard", p.shipSpotsAtYard);
        getI("harborSpotWeight", p.harborSpotWeight);
        getI("homeReserve", p.homeReserve);
        getI("fellAtFullLandGF", p.fellAtFullLandGF);
        getI("slowRoadsOverseas", p.slowRoadsOverseas);
        getI("slowRoadsToCoal", p.slowRoadsToCoal);
        getI("slowRoadsToHarbor", p.slowRoadsToHarbor);
        getI("harborToEnemyFirst", p.harborToEnemyFirst);
        getI("fellForApproach", p.fellForApproach);
        getI("stuckApproach", p.stuckApproach);
        getI("stuckApproachGF", p.stuckApproachGF);
        getI("manNewHarbor", p.manNewHarbor);
        getI("fellForCoal", p.fellForCoal);
        getI("fellForGarrisons", p.fellForGarrisons);
        getI("colonyGuard", p.colonyGuard);
        getI("colonyGuardHome", p.colonyGuardHome);
        getI("colonyWeight", p.colonyWeight);
        getI("maxShips", p.maxShips);
        getI("maxShipsBySea", p.maxShipsBySea);
        getI("harborGarrison", p.harborGarrison);
        getI("maxHarborGarrison", p.maxHarborGarrison);
        getI("harborArmy", p.harborArmy);
        getI("harborArmyBesidesFront", p.harborArmyBesidesFront);
        getI("quietFrontGF", p.quietFrontGF);
        getI("maxSitesOverseas", p.maxSitesOverseas);
        getI("seaMinAttackers", p.seaMinAttackers);
        getI("coalLandWeight", p.coalLandWeight);
        getI("colonyCoal", p.colonyCoal);
        getI("maxIdleColony", p.maxIdleColony);
        getI("replaceUsedUpCoal", p.replaceUsedUpCoal);
        getI("coalSpotsWanted", p.coalSpotsWanted);
        getI("coalPerUser", p.coalPerUser);
        getI("goldYieldsToCoal", p.goldYieldsToCoal);
        getI("seaWaves", p.seaWaves);
        getI("seaGatherGF", p.seaGatherGF);
        getI("gatherForFirstLanding", p.gatherForFirstLanding);
        getI("gatherBeforeExpanding", p.gatherBeforeExpanding);
        getI("seaShareShips", p.seaShareShips);
        getI("seaFullShips", p.seaFullShips);
        getI("holdBridgehead", p.holdBridgehead);
        getI("seaStrengthPct", p.seaStrengthPct);
        getI("seaAidPct", p.seaAidPct);
        getI("bridgeheadHarbor", p.bridgeheadHarbor);
        getI("secondBridgeheadGF", p.secondBridgeheadGF);
        getI("minColonyValue", p.minColonyValue);
        for(int i = 0; i < 8; ++i)
            getI(("mil" + std::to_string(i)).c_str(), p.milSettings[i]);
        return p;
    }
};

} // namespace advai
