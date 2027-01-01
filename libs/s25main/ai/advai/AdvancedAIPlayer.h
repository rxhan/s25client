// AdvancedAIPlayer – ein KI-Gegenspieler für Return to the Roots,
// umgesetzt nach RTTR-KI-KONZEPT.md (hierarchische, pollende Architektur).
//
// Schichten:
//   - Wahrnehmung:  direkte Abfragen über AIInterface (Ground Truth jeden Tick)
//   - Ökonomie:     Produktionsketten-Planer mit Bedarfslogik + Deadlock-Schutz
//   - Expansion:    militärische Landnahme zur Grenze hin
//   - Militär:      opportunistische Angriffe, Verteidigung über Einstellungen
//   - Ausführung:   GameCommands via AIInterface (GameCommandFactory)
//
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "ChatComments.h"
#include "EconomyAttack.h"
#include "EconomyGoals.h"
#include "OpeningPlan.h"
#include "Tactics.h"
#include "TeamChat.h"
#include "ai/AIEventManager.h"
#include "ai/AIPlayer.h"
#include "ai/AIResource.h"
#include "helpers/EnumArray.h"
#include "notifications/Subscription.h"
#include "gameTypes/AIInfo.h"
#include "gameTypes/BuildingType.h"
#include "gameTypes/ChatDestination.h"
#include "gameTypes/Direction.h"
#include "gameTypes/GoodTypes.h"
#include "gameTypes/JobTypes.h"
#include "gameTypes/MapCoordinates.h"
#include "gameTypes/SettingsTypes.h"
#include "gameTypes/ShipDirection.h"
#include "gameTypes/TempleProductionMode.h"
#include <limits>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

struct BuildingNote;
class GameWorldBase;
class nobBaseMilitary;
class nobMilitary;
class noFlag;
class noRoadNode;
class nofPassiveSoldier;
namespace AIEvent {
class Base;
}

namespace advai {

class AdvancedAIPlayer final : public AIPlayer
{
public:
    AdvancedAIPlayer(unsigned char playerId, const GameWorldBase& gwb, AI::Level level);

    /// Herzschlag – wird von der Engine für jeden Game-Frame aufgerufen.
    void runGF(unsigned gf, bool gfisnwf) override;
    void onChatMessage(unsigned sendPlayerId, ChatDestination destination, const std::string& msg) override;

    /// Aktuelle Grundtaktik. Leer, solange keine gewählt oder die Taktikwahl abgeschaltet ist.
    const std::optional<Tactic>& getTactic() const { return tacticSelector_.current(); }

private:
    // ---- Schicht-Einstiegspunkte (amortisiert getaktet) ----
    void runInit();
    void runEconomy();
    void runExpansion();
    void runMilitary();
    void runScouting();
    void adjustSettings();
    void adjustMilitarySettings();
    /// Bedarfsgerechte Werkzeugproduktion: produziert/bestellt nur Werkzeuge, für
    /// die offene Arbeitsplätze fehlen; sonst 0 (Produktion aus -> Eisen frei für
    /// die Schmiede). Nutzt Direkt-Bestellung, wenn das Addon TOOL_ORDERING aktiv ist.
    void adjustToolProduction();
    void manageRecruitWarehouse();

    // ---- Grundtaktik (s. Tactics.h) ----
    /// Bewertet die Lage neu und stellt das Verhalten um, wenn sich die Taktik ändert.
    void updateTactic();
    Situation assessSituation() const;
    /// Mit wenigen Startwaren und einem fernen Gegner bleibt Zeit, erst die Wirtschaft aufzubauen
    bool hasTimeForEconomy() const;
    /// Laufwege vom eigenen Startplatz zu allen Feldern (nur Gelände, das ändert sich nicht)
    void calcWalkDistances();
    /// Schritte zu Fuß von den Startpunkten zu jedem Feld, UINT_MAX = nicht erreichbar
    std::vector<unsigned> walkDistancesFrom(std::vector<MapPoint> queue) const;
    /// Schritte zum nächsten bekannten Land eines Gegners, sonst zu seinem Startplatz oder, wenn der
    /// verloren ist, zu seinem übrigen Land
    std::vector<unsigned> walkDistancesToEnemy() const;
    /// Laufweg je Feld zum nächsten Gold, das noch niemandem gehört
    std::vector<unsigned> walkDistancesToFreeOre(AIResource ore) const;
    /// Kann von dieser Fahne aus keine Straße zu einem Lager führen, weil fremdes Land dazwischen liegt?
    bool isCutOff(MapPoint flagPos) const;
    void updateRoadLand() const;
    /// Je Feld das vorige auf dem Weg vom eigenen Wegenetz, der durch die wenigsten Bäume führt
    std::vector<MapPoint> waysThroughForest() const;
    /// Je Feld das vorige auf dem kürzesten Weg von der nächsten eigenen Straße, notfalls durch Wald. Der erste Baum
    /// muss dabei in firstTrees markiert sein, danach rücken die Holzfäller nach
    std::vector<MapPoint> shortestWaysWithFelling(const std::vector<char>& firstTrees) const;
    /// Felder, auf denen ein vorhandener oder am Wegenetz baubarer Holzfäller Bäume fällt
    std::vector<char> treesInReach() const;
    /// Schritte zum nächsten eroberten Gebäude ohne Landverbindung, leer wenn es keines gibt
    std::vector<unsigned> walkDistancesToCutOff() const;
    /// Wald auf dem Weg nach vorn lässt weder Straßen noch Militärgebäude zu
    void clearForestAhead(bool foundMilitarySite);
    /// Reißt im Hinterland die schlechteste Holzfällerhütte ab, damit die Axt vorn beim Roden hilft
    void moveAxeToFront(const std::vector<unsigned>& distances, unsigned minDistance);
    /// Pflanzt ein Förster hier in einen Wald, der gerade gerodet wird?
    bool isNearClearing(MapPoint pt) const;

    // ---- Wald und Granit als Hindernis (AdvancedAIPlayerForest.cpp) ----
    /// Wäre hier Platz für eine Hütte, wenn keine Bäume, Steine oder Gebäude im Weg wären?
    bool isBuildableWithoutObstacles(MapPoint pt) const;
    /// Gebäude, Baustellen und beauftragte Bauten dieses Typs
    std::vector<MapPoint> positionsOf(BuildingType bt) const;
    /// Plätze, an denen ein Militärgebäude neues Land brächte, auch wenn dort gerade etwas im Weg steht
    std::vector<MapPoint> possibleMilitarySites() const;
    /// Reißt einen eigenen Betrieb ab, der auf einem solchen Platz steht
    /// Kommt die KI schon mit wenigen Militärgebäuden nicht mehr weiter? Dann ist mehr Land wichtiger als jeder Betrieb
    bool isHemmedIn() const;
    void giveUpBlockingBuilding(const std::vector<MapPoint>& sites);
    /// Wurde der Platz gerade für ein Militärgebäude geräumt?
    bool isVacatedForMilitary(MapPoint pt) const;
    /// Sucht die besten Plätze für die nächsten Militärgebäude. Auf engem Startgelände verbauen Betriebe sie sonst
    void reserveMilitarySpots();
    bool isReservedForMilitary(MapPoint pt) const;
    /// Wartet Gold mit der nötigen Kohle auf die erste Prägerei? Münzen sind dann mehr wert als Land
    bool isFirstMintUrgent() const;
    /// Liegen Schwerter herum, weil es noch keine Brauerei gibt?
    bool isFirstBreweryUrgent() const;
    /// Baut die erste Brauerei vor allen anderen Betrieben. Fehlt der Platz, weicht ihr ein entbehrlicher Betrieb
    void buildFirstBrewery();
    /// Fehlt der Schmiede trotz ungenutzten Eisens ein Platz, macht ihr ein mehrfach vorhandener Betrieb seinen frei
    void buildFirstArmory();
    void buildFirstMint();
    /// Reißt den schwächsten Betrieb der ersten Art ab, von der es mehr als einen gibt
    void giveUpSurplusOf(const std::vector<BuildingType>& types);
    /// Gibt es einen Bauplatz für ein mittleres Haus, der nicht fürs Militär freigehalten wird?
    bool hasFreeHouseSpot() const;
    std::vector<MapPoint> militarySpots_;
    unsigned militarySpotsGF_ = 0;
    /// Räumt Bäume und Granit weg, wenn sie alle Plätze für neue Militärgebäude versperren
    void clearMilitarySites(bool foundMilitarySite);
    /// Versperren Bäume oder Granit alle Plätze, von denen aus ein Militärgebäude das erste Eisen erreicht, werden sie
    /// weggeräumt. Der beste Platz bleibt solange frei
    void clearSiteAtIron();
    /// Zu manchem Platz für ein Kohlebergwerk führt nur durch den Wald ein Weg. Fehlt Kohle, wird er gerodet
    void clearWayToCoal();
    /// So viele freie Eisenfelder bekäme das Militärgebäude dort
    int freeIronInReach(BuildingType bt, MapPoint pt) const;
    /// Baut dort, wo ein Militärgebäude das meiste Eisen erreicht
    bool claimIronFrom(const std::vector<MapPoint>& points);
    /// Nähme ein Militärgebäude dort dem am Eisen den Platz weg, ohne selbst heranzureichen?
    bool blocksSiteAtIron(MapPoint pt) const;
    MapPoint siteAtIron_ = MapPoint::invalid();
    unsigned nextIronSiteGF_ = 0;
    unsigned nextCoalWayGF_ = 0;
    std::vector<MapPoint> treesBeforeCoal_; ///< Dort pflanzt kein Förster nach
    /// Baut eine Hütte dort, wo sie am schnellsten die meisten Plätze frei macht
    std::optional<MapPoint> clearObstacles(BuildingType bt, std::vector<MapPoint> obstacles,
                                           const std::vector<int>& numBlockedSites,
                                           int maxHuts = std::numeric_limits<int>::max(), bool isUrgent = false);
    /// Kommt keine Hütte an die Bäume heran, die alles versperren, weicht dort ein Förster
    void giveUpForesterForHut(const std::vector<int>& numBlockedSites);
    /// Reißt die schlechteste andere Hütte ab, damit ihr Arbeiter für eine neue frei wird
    void giveUpHutExcept(BuildingType bt, const std::vector<MapPoint>& neededHuts);
    bool isNearBlockingTree(MapPoint pt) const;
    /// Steht neues Land nur hinter diesen Bäumen bereit, pflanzt dort kein Förster nach
    void keepWayClear(const std::vector<MapPoint>& treesOnWay);
    /// Holzfäller an die Bäume, die den einzigen Weg aus dem Startgebiet versperren
    void clearOnlyWay(const std::vector<MapPoint>& treesOnWay);
    /// Sorgt für einen Holzfäller an einem dieser Bäume. false, wenn dort kein Platz zu schaffen ist
    bool fellTrees(const std::vector<MapPoint>& trees);
    bool isNearWayClearer(MapPoint pt) const;
    void freeWoodcutterForWay();

    // ---- Sparsamer Umgang mit Bauplätzen (AdvancedAIPlayerSpace.cpp) ----
    int countWaterConsumers() const;
    /// Brunnen nach vorhandenen und geplanten Abnehmern und übrigem Wasser
    int wantedWells(int plannedConsumers) const;
    /// Abnehmer von Wasser ohne eigenen Brunnen, sonst alle. Gibt es keine, die Mühlen oder Höfe
    std::vector<MapPoint> wellCenters() const;
    /// Reißt den abgelegensten Brunnen ab, wenn viel Wasser übrig ist
    void giveUpNeedlessWell();
    /// Blieb vor Kurzem die Suche nach einem Platz für ein mittleres Haus vergeblich?
    bool lacksHouseSpots() const;
    /// Holz liegt ungenutzt herum, weil Wald den Platz für ein Sägewerk versperrt
    bool lacksSpotForFirstSawmill() const;
    bool lacksFarmSpots() const;
    /// Bäume und Granit, die hier ein mittleres Haus verhindern. Leer, wenn es noch andere Gründe gibt
    std::optional<std::vector<MapPoint>> obstaclesToHouse(MapPoint pt) const;
    /// Dasselbe für einen Bauernhof mit genügend Feldern
    std::optional<std::vector<MapPoint>> obstaclesToFarm(MapPoint pt) const;
    /// Bleibt für einen Steinmetz eine Spitzhacke übrig, wenn alle fehlenden Bergleute eine haben?
    bool hasSparePickaxe() const;
    /// Räumt Bäume und Granit weg, wenn der Platz für mittlere Häuser fehlt
    void clearWorkplaceSites();
    std::optional<unsigned> missingHouseSpotGF_;
    std::optional<unsigned> missingFarmSpotGF_;    // dasselbe für einen Bauernhof
    std::optional<unsigned> missingSawmillSpotGF_; ///< Zuletzt fehlte ein Platz für ein Sägewerk
    unsigned nextWellCheckGF_ = 0;
    unsigned nextWorkplaceClearingGF_ = 0;
    std::vector<MapPoint> workplaceClearings_; ///< Hütten, die dafür gebaut wurden

    /// Reicht das Eisenerz im eigenen Land nur noch für wenige Waffen?
    bool isIronOreScarce() const;
    /// Kohle, die sofort jemand verbrauchen kann
    int usableCoal() const;

    // ---- Kommentare im allgemeinen chat (s. ChatComments.h) ----
    void initChatComments();
    void runChatComments();
    void sendChatComment();
    /// AdvancedAIs, die etwas zur Begrüßung oder zu einem besiegten Gegner sagen könnten, auf jedem Rechner gleich
    std::vector<unsigned> commentingAIs(std::optional<unsigned> defeatedEnemy = std::nullopt) const;
    void onMilitaryBuildingLost(const BuildingNote& note);

    // ---- Reaktive Schicht (AIEvents -> sofortige Reaktion) ----
    void drainEvents();
    void handleEvent(const AIEvent::Base& ev);
    bool shouldKeepDepletedWoodcutter(MapPoint pos) const;
    bool shouldDestroyDepletedWoodcutter(MapPoint pos);
    void forgetDepletedWoodcutter(MapPoint pos);
    /// Genug Bäume im Jagdgebiet, dass regelmäßig neues Wild entsteht
    bool hasForestForGame(MapPoint pos) const;
    /// Jäger ohne Wild: nur abreißen, wenn er lange nichts findet und zu wenig Wald in der Nähe ist
    bool shouldDestroyIdleHunter(MapPoint pos);

    // ---- Eröffnung aus dem Startbestand (s. OpeningPlan.h) ----
    /// Arbeitet den Eröffnungsplan in Reihenfolge ab. true, solange noch bezahlt
    /// werden muss (dann baut die übrige Wirtschaft nichts).
    bool runOpening();
    /// Fehlt am Anfang so viel Platz, dass Militärgebäude mehr bringen als die ersten Bauernhöfe?
    bool needsLandBeforeFarms() const;
    /// Reißt ein Bergwerk ab, wenn sein Erz ungenutzt herumliegt und für das andere Erz Bergleute fehlen.
    void balanceMines();
    /// Bergwerk, das seinen Bergmann abgeben soll, weil sonst niemand Kohle oder Eisen fördert
    const nobUsual* findMineForUnstaffedOne(bool lacksCoal, bool lacksOre);
    /// Ohne das erste Kohle- und Eisenbergwerk gibt es keine Waffen
    bool isFirstMineMissing(BuildingType bt) const;
    /// Liegt Eisen auf derselben Landmasse in freiem oder eigenem Land?
    bool hasIronInReach(bool onlyFree) const;
    /// Ohne Eisenerz gibt es keine Spitzhacke für weitere Bergleute: Einer bleibt dafür frei
    bool keepsMinerForIron() const;
    /// Gold liegt im eigenen Land, aber alle Bergleute graben nach Kohle und Eisen
    bool missesFirstGoldMine() const;
    /// Ob Kohle- und Eisenbergwerke den nächsten Bergmann einem gewünschten Goldbergwerk überlassen
    bool keepsMinerForGold() const;
    /// Reicht das Material für ein weiteres Gebäude? Zieht ab, was offene Baustellen
    /// noch brauchen und was für den Eröffnungsplan zurückgelegt ist. Verhindert, dass
    /// sich wenige Bretter auf viele Baustellen verteilen und keine fertig wird.
    bool canAfford(BuildingType bt, bool isOpeningBuilding = false) const;
    struct Material
    {
        int boards, stones;
    };
    /// Material im Bestand, das keine (beauftragte) Baustelle mehr braucht. Kann negativ sein.
    Material uncommittedMaterial() const;
    /// Mindestabstand zwischen Militärgebäuden: Wer Bretter und Soldaten übrig hat
    /// (z.B. bei vielen Startwaren), baut dichter und nimmt schneller Land.
    unsigned militarySpacing() const;
    /// Höchstzahl an Gebäuden dieses Typs, für die es Arbeiter gibt oder sie sich
    /// mit vorhandenem Werkzeug ausbilden lassen.
    int staffableCount(BuildingType bt) const;
    /// Betriebe und Baustellen des Berufs, für die noch niemand ausgebildet ist
    int openWorkplaces(Job job) const;
    /// Steht ein fertiger Betrieb leer, weil das Werkzeug fehlt?
    bool lacksWorker(BuildingType bt) const;

    // ---- Ökonomie ----
    /// Gewünschte Gebäudezahl, begrenzt auf besetzbare Gebäude.
    int desiredCount(BuildingType bt) const;
    /// Gewünschte Gebäudezahl ohne Rücksicht auf fehlendes Werkzeug.
    int wantedCount(BuildingType bt) const;
    /// Dasselbe ohne die zusätzlichen Betriebe für gesuchte Waren im Wirtschaftsmodus
    int basicCount(BuildingType bt) const;
    /// Zusätzliche Goldbergwerke, wenn viele Soldaten auf ihre Beförderung warten.
    int goldMinesForPrivates() const;
    /// Prüft die verfügbaren Holz-Ressourcen (Wald/Pflanzfläche) im eigenen
    /// Territorium und leitet daraus die karten-skalierte Holzketten-Größe ab
    /// (woodUnits_). Läuft vor dem ersten Bau (runInit) und vor jeder Ökonomie-
    /// Planung erneut ("erneut prüfen").
    void surveyWoodResources();
    bool buildBuilding(BuildingType bt);
    helpers::EnumArray<int, Tool> calculateToolDemand() const;
    int totalToolPressure() const;
    /// Stehen die Bergwerke oft still, weil Nahrung fehlt?
    bool minersStarving() const;
    /// Verteilt die Nahrung so auf die Bergwerke, dass Kohle, Eisenerz und Gold zueinander passen,
    /// und gibt den Schlossereien mehr Eisen.
    void adjustDistribution();
    void adjustTransport();
    /// Liegt Gold bereit, das ohne Münzpräger niemand verarbeitet?
    bool mintNeedsCrucible() const;
    /// Fehlen nur noch Soldaten, während Bretter und Nahrung liegen bleiben? Dann ist Eisen für Waffen da
    bool needsIronForSoldiers() const;
    /// Bleiben Eisenerz und Kohle liegen, weil der nächsten Eisenschmelze der Schmelztiegel fehlt?
    bool smelterNeedsCrucible() const;
    /// Behält vom Bedarf nur so viele der dringendsten Werkzeuge, wie die Schlosserei bald schafft.
    void limitToolDemand(helpers::EnumArray<int, Tool>& demand) const;
    /// Zulieferer-Gebäudetypen einer Produktionsstufe (für räumliche Nähe):
    /// das Gebäude wird bevorzugt NAHE seiner Vorstufe platziert (kurze Wege).
    std::vector<BuildingType> supplierTypes(BuildingType bt) const;

    // ---- Platzierung & Wege ----
    // immediate=true: Straße sofort bauen (geringe Latenz, für Militär an der
    // Front wichtig). Sonst aufgeschoben über runConnect (Wirtschaft).
    bool placeAt(BuildingType bt, MapPoint pt, bool immediate = false, unsigned roadRadius = kConnectRadius);
    bool connectToNetwork(MapPoint bldPos);
    MapPoint nearestWarehouseFlag(MapPoint from) const;
    /// JH-artige Wegenetz-Anbindung: plant die beste Straße von bldFlag ins Netz
    /// (minimiert 2*Neubaulänge + Restweg zum Lager + Nicht-Fahnbarkeit). true +
    /// Route, wenn eine gültige Anbindung existiert.
    /// outTarget/outJunction (optional): Zielpunkt der Straße und ob dort eine
    /// neue Kreuzungsfahne (auf einer bestehenden Straße) gesetzt werden muss.
    /// newBuilding (optional): Das Gebäude steht noch nicht, die Straße muss aber um es herum passen.
    /// mayLackFlags: auch Straßen, an denen zwischendurch kein Platz für Fahnen ist
    bool planConnection(MapPoint bldFlag, std::vector<Direction>& outRoute, MapPoint* outTarget = nullptr,
                        bool* outJunction = nullptr, unsigned radius = kConnectRadius,
                        const BuildingType* newBuilding = nullptr, bool mayLackFlags = false) const;
    /// Wie planConnection, notfalls quer über den für die Werft reservierten Platz. Der wird dann aufgegeben
    bool planConnectionOverShipyardSpot(MapPoint bldFlag, std::vector<Direction>& outRoute, MapPoint* outTarget,
                                        bool* outJunction, unsigned radius, const BuildingType* newBuilding);
    /// Baut die Straße, sofern sie lang genug ist
    bool buildRoad(MapPoint startFlag, const std::vector<Direction>& route);
    /// Setzt Zwischenfahnen entlang einer frisch gebauten Straße (Abstand ~2).
    void setFlagsAlongRoad(MapPoint startFlag, const std::vector<Direction>& route);
    int scorePlacement(BuildingType bt, MapPoint pt, MapPoint center) const;
    int scoreStorehousePlacement(MapPoint pt) const;
    /// Erz, das ein Bergwerk dieses Typs an pt noch fördern kann. Was benachbarte
    /// Bergwerke gleichen Typs mit abbauen, zählt nur anteilig.
    int minableOre(BuildingType bt, MapPoint pt) const;
    /// Freie eigene Bergbauplätze, unter denen dieses Erz liegt
    int mineableSpots(AIResource res) const;
    bool mayMineBesideGold(BuildingType mine) const;
    bool hasSpotBesideOre(BuildingType mine) const;
    /// Weitere Schmieden für Eisen und Kohle, die ungenutzt im Lager liegen
    int armoriesForUnusedIron() const;
    /// Für diese Schmieden fehlt noch ein Waffenschmied
    bool armoryNeedsHammer() const;
    /// Setzt eine solche Schmiede vor allen anderen Gebäuden oder legt die Steine dafür zurück
    void reserveStonesForArmory();
    unsigned estimateWarehouseRoadDistance(MapPoint bldPos) const;
    int countNearbyBuildings(MapPoint pt, unsigned radius) const;
    int countNearbyOwnTerritory(MapPoint pt, unsigned radius) const;
    /// Typ-spezifische Platz-Eignung (Abstand/Freiraum), v.a. für Bauernhöfe
    /// (brauchen offene Felder) und Förster (nicht an Höfe).
    bool placementAllowed(BuildingType bt, MapPoint pt) const;
    int countForesterPlantSpots(MapPoint foresterPos, MapPoint blockedBuildingPos = MapPoint::invalid()) const;
    bool preservesForesterPlantReserve(MapPoint pt) const;

    // ---- Holzversorgung (AdvancedAIPlayerForest.cpp) ----
    /// Bäume, die Holz geben (auch junge), und freie Pflanzplätze
    struct WoodArea
    {
        int trees = 0, plantSpots = 0;
        int capacity() const { return trees + plantSpots; }
    };
    /// Kann ein eigener Förster hier nach den Spielregeln einen Baum pflanzen?
    bool canPlantTree(MapPoint pt) const;
    bool isWoodTree(MapPoint pt) const;
    /// Felder im Umkreis, zu denen ein Arbeiter aus einer Hütte an pos laufen kann
    std::vector<MapPoint> pointsInReach(MapPoint pos, unsigned radius) const;
    WoodArea woodAreaOfForester(MapPoint pos) const;
    /// Bäume in Reichweite eines Holzfällers. Teilt er sie mit anderen, zählen sie nur anteilig.
    int woodcutterValue(MapPoint pos) const;
    int foresterValue(MapPoint pos) const;
    /// So viele Holzfäller hätte ein Förster an dieser Stelle in seinem Umkreis.
    /// Wen mehrere Förster versorgen, der zählt für jeden nur anteilig
    double woodcuttersAtForester(MapPoint pos) const;
    bool hasEnoughWoodcutters(MapPoint foresterPos) const;
    /// Förster in der Nähe, dem noch Holzfäller fehlen?
    bool isNearLonelyForester(MapPoint woodcutterPos) const;
    /// Förster abreißen, bei denen niemand fällt. Ihr Wald versperrt nur Bauplätze
    void giveUpLonelyForester();
    /// Bretter, mit denen noch zu rechnen ist: Bestand, Stämme und erreichbare Bäume ohne den Bedarf der Baustellen
    int boardOutlook() const;
    /// Bäume, die vorhandene Holzfäller noch fällen, und was arbeitende Förster bald nachliefern
    int reachableWood() const;
    /// Holzfäller und Säger sind da oder lassen sich ausrüsten. Sonst hilft es nichts, Bretter dafür aufzuheben
    bool canMakeBoards() const;
    /// Holz für Bretter wird absehbar knapp, Holzfäller müssen dorthin, wo noch Bäume stehen
    bool isWoodScarce() const;
    /// Bald gibt es weder Bretter noch Holz: Nur noch bauen, was Holz bringt
    bool isWoodShort() const;
    /// Gibt Förster ohne Platz auf und bei Holznot auch Baustellen, für die noch nichts geliefert ist
    void manageWoodSupply();
    /// Sind alle Sägewerke verloren oder von vielen nur noch eines übrig? Dann sind die übrigen Bretter vielleicht die
    /// letzten.
    bool hasLostSawmills() const;
    /// Fehlt nach dem Verlust der Sägewerke oder für zu viel Holz noch die Baustelle für ein neues?
    bool needsNewSawmill() const;
    /// Liegt mehr Holz herum, als die Sägewerke schaffen? Mit weiteren Holzfällern gäbe es keine Bretter mehr
    bool hasUnsawnWood() const;
    /// Gibt es ohne einen Förster bald kein Holz mehr?
    bool needsFirstForester() const;
    /// Sägewerke, für die es Holz gibt: Aus den übrigen kommen vorerst keine Bretter
    int countSuppliedSawmills() const;
    /// Without a woodcutter and a sawmill the warehouses do not deliver to any other site when boards or stones are low
    void endEmergencyProgram();
    /// Gibt andere Baustellen auf, bis die Bretter und Steine für ein Sägewerk reichen
    void saveMaterialForSawmill();
    /// Verteilt etwas Baumaterial auf ein zweites Lager, damit mit dem größten nicht alles verloren geht
    void spreadBuildingMaterial();
    /// Liegt das Material weit hinter der Front, wartet dort jede Baustelle lange darauf: Welches Lager soll es
    /// sammeln?
    void chooseFrontWarehouse();

    // ---- Aufgeschobene Anbindung (korrekte Reihenfolge!) ----
    // Gebäude werden zuerst platziert; die Straße wird ERST gebaut, wenn die
    // Fahne real in der Welt existiert und gegen den AKTUELLEN Zustand verbunden
    // werden kann. Das verhindert Geisterfahnen, nicht angebundene Häuser und
    // sich überschneidende/unsinnige Straßen aus Stapel-Platzierung.
    void enqueueConnect(MapPoint flagPos, bool allowDestroy = true, unsigned radius = kConnectRadius);
    /// Bindet eigene Gebäude, die (durch Eroberung oder Gebietsverlust) vom
    /// Wegenetz getrennt sind, wieder an (ohne sie bei Misserfolg abzureißen).
    void reconnectOrphanedBuildings();
    /// Soldaten und Waren kommen nur an die Front, wenn alle Lager an einem gemeinsamen Netz hängen
    void joinRoadNetworks();
    /// Baut die kürzeste Straße zwischen zwei getrennten Wegenetzen. Liefert false, wenn es keine gibt
    bool joinRoadNetworks(const std::set<const noRoadNode*>& network, const std::set<const noRoadNode*>& otherNetwork);
    void runConnect();
    /// Reißt eine Baustelle ab, die sich nicht anbinden lässt
    void giveUpSite(MapPoint pt);
    static constexpr unsigned kMinMilitarySpacing = 4; // wie GameWorldBase::isMilitaryBuildingNearNode
    static constexpr unsigned kConnectRadius = 11;
    static constexpr unsigned kLongConnectRadius = 25;
    static constexpr unsigned kMinHarborApproach = 7; // so viel näher am Hafenplatz lohnt ein Militärgebäude
    /// Führt vom Lager noch gar keine Straße weg? Dann ist auch eine ohne Platz für Zwischenfahnen recht
    bool needsSlowRoad(MapPoint bldFlag) const;
    /// Im Gebirge ist oft kein Platz für Fahnen. Fehlt den Schmelzen Kohle, genügt auch eine Straße ohne
    bool needsSlowRoadToCoal() const;
    bool isFlagConnected(MapPoint flagPos) const;

    /// Periodische Wegenetz-Optimierung: erkennt Staus (volle Fahnen) und baut
    /// Abkürzungen/Querverbindungen zwischen Zweigen, wenn der bestehende
    /// On-Road-Umweg deutlich länger ist als eine neue direkte Straße.
    void runRoadOptimize();
    bool pruneDeadRoadBranch(const noFlag& startFlag, Direction excludeDir, bool hasExclude);
    bool pruneLongUnusedRoadDetour();
    /// Versucht von 'fromFlag' eine lohnende Abkürzung zu einer nahen,
    /// angebundenen Fahne zu bauen (Umweg >> Neubaulänge). true bei Bau.
    bool buildShortcutFrom(MapPoint fromFlag);

    // ---- Warenstaus (AdvancedAIPlayerTraffic.cpp) ----
    /// Sucht volle Fahnen und Straßen, denen ein Esel fehlt
    void surveyTraffic();
    int countJammedFlags(MapPoint pt, unsigned radius) const;
    /// Baut Wege an den vollsten Fahnen vorbei
    void relieveJams();
    /// Baut einen Weg um den Stau an dieser Fahne, wenn die Waren ihn dann auch nehmen
    bool buildReliefRoad(MapPoint fromFlag);
    bool canSetFlagsAlong(MapPoint start, const std::vector<Direction>& route) const;
    /// Hält Betriebe an, solange von ihrer Ware sehr viel ungenutzt im Lager liegt
    void limitSurplus();
    /// Ware dieses Betriebs, die im Lager liegt, ohne dass sie jemand abruft
    int unusedStock(BuildingType bt) const;
    int wantedDonkeyBreeders() const;
    struct RoadLoad
    {
        const RoadSegment* road;
        unsigned numBuildings; ///< So viele Betriebe und Baustellen erreichen darüber das nächste Lager
    };
    /// Alle Straßen zwischen zwei Fahnen, über die Betriebe das nächste Lager erreichen, die wichtigste zuerst
    std::vector<RoadLoad> rateRoadLoads() const;
    /// Schickt freie Esel auf die Straßen, die voraussichtlich am meisten zu tragen haben (nur mit Addon)
    void upgradeMainRoads();

    // ---- Militär ----
    bool placeMilitary(bool isOpeningBuilding = false);
    /// Ist an der Grenze kein Platz mehr, zählt auch einer weiter hinten, der noch freies Land gewinnt
    bool placeMilitaryInSecondRow(const std::vector<BuildingType>& buildTypes);
    void retireSafeInlandMilitary();
    /// Fehlt ein Bergwerk für Kohle oder Eisen und ein Soldat für ein fertiges Gebäude an der
    /// Grenze: das entbehrlichste im Hinterland abreißen. So wächst das Land auch ohne Waffen
    /// weiter, bis zu den fehlenden Erzen.
    void relocateSoldiers();
    /// Ersetzt ein unbesetztes Militärgebäude, wenn anderswo eines viel mehr Land oder Erz bringt
    bool replaceUnmannedBuilding();
    static constexpr int kUnmannedReserve = 2;
    /// Many buildings with few soldiers each are weak and leave nobody for promotions
    bool spreadsSoldiersTooThin() const;
    /// Own military strength compared to the strongest enemy
    std::optional<unsigned> strengthPercent() const;
    bool isSuperior() const;
    /// Gives up redundant buildings at the front when nobody is left to attack
    void concentrateSoldiers();
    unsigned nextConcentrationGF_ = 0;
    unsigned cutOffSinceGF_ = 0;          // seit dann sind Gebäude vorn ohne Landverbindung
    std::vector<MapPoint> blockingTrees_; // versperren Plätze für Militärgebäude
    std::vector<MapPoint> wayClearers_;   // Holzfäller, die den Weg zu solchen Plätzen freischlagen
    bool wasHemmedIn_ = false;            // seither auch nicht genug Militärgebäude
    unsigned nextSiteClearingGF_ = 0;
    MapPoint vacatedSite_ = MapPoint::invalid();
    /// Reißt die am schlechtesten ausgelastete der Hütten ab, damit deren Axt dort roden kann, wo es eilt
    void freeAxeOfWorst(const std::vector<const nobUsual*>& huts);
    unsigned axesForFrontUntilGF_ = 0; // bis dahin sind freie Äxte für eilige Rodungen bestimmt
    unsigned nextGiveUpGF_ = 0;
    unsigned spareSoldiersUntil_ = 0; // bis dahin braucht die Front jenseits des Meeres nicht alle Soldaten
    unsigned gatheringUntil_ = 0;     // bis dahin sammeln sich Soldaten an den Häfen
    unsigned nextGatheringGF_ = 0;
    /// Enemy buildings at a coast where our soldiers can land
    unsigned numSeaTargets_ = 0;
    unsigned firstSeaTargetGF_ = 0; // seitdem ist ein Ziel über See bekannt, 0 = noch nie
    /// Harbor points next to enemy buildings, but at a sea without a ship of ours
    std::vector<HarborId> landingsWithoutShip_;
    std::vector<MapPoint> clearings_; // Holzfäller, die Wald auf dem Weg nach vorn roden
    /// Soldiers waiting in warehouses who could fight
    int idleSoldiers() const;
    /// Are there more soldiers than the current garrisons need?
    bool hasIdleArmy() const;
    /// Was there no attack for long despite clear superiority because no building is close enough to the enemy?
    bool isArmyStuck() const;
    void adjustMidGarrisons();
    /// Enemy buildings can only be attacked when seen
    void buildLookoutTower();
    /// Katapulte gegen Gebäude in der Nähe, zu denen kein Weg führt
    void buildSiegeCatapults();

    // ---- Versperrte Durchgänge (AdvancedAIPlayerPassage.cpp) ----
    /// Gebäude oder Baustelle auf diesem Feld, auch wenn dort nur ein Teil davon steht
    const noBaseBuilding* buildingAt(MapPoint pt) const;
    /// Schritte zu Fuß bis zu einem dieser Ziele, höchstens so weit wie Angreifer laufen. Wahlweise mit Straßen durch
    /// seichtes Wasser und als stünde "ignored" nicht im Weg
    std::vector<unsigned> attackDistances(std::vector<MapPoint> queue, bool throughFords = false,
                                          const noBaseBuilding* ignored = nullptr) const;
    /// Straße durch seichtes Wasser zwischen Feldern, zu denen eigene Soldaten kommen, und solchen, von denen aus
    /// Ziele zu erreichen sind
    bool buildFordRoad(const std::vector<unsigned>& ownSide, const std::vector<unsigned>& enemySide);
    /// Kommt trotz Überlegenheit kein Soldat zum Gegner, eine Straße durch die Furt bauen, das Gebäude davor zum Ziel
    /// für Katapulte machen oder das eigene Gebäude abreißen, das im Weg steht
    void openBlockedPassage();
    /// Eigenes Land, zu dem von dort eine Straße führen kann, ohne ein Gebäude zu kreuzen. "ignored" steht nicht im Weg
    std::vector<char> landFrom(std::vector<MapPoint> queue, const noBaseBuilding* ignored = nullptr) const;
    /// Reißt ein eigenes Gebäude ab, das den einzigen Weg zu viel eigenem Land versperrt
    void openWayToOwnLand();
    std::vector<MapPoint> ownPassages_; ///< Hier stand schon einmal eins im Weg
    unsigned nextOwnPassageCheckGF_ = 0;
    MapPoint blockedPassage_ = MapPoint::invalid(); ///< Dieses Gebäude des Gegners hält die Furt
    std::vector<MapPoint> fordFlags_;               ///< Die Straße dazwischen trägt keine Waren, aber Soldaten
    unsigned nextPassageCheckGF_ = 0;
    /// Führt schon länger von keinem eigenen Gebäude ein Weg zu einem Ziel in der Nähe?
    void updateFrontAccess();
    bool isFrontBlocked_ = false;
    std::vector<HarborId> givenUpHarbors_;
    unsigned nextFrontCheckGF_ = 0;
    /// Fehlt einem Spähturm der Späher, gibt einer, der keinen Gegner mehr sieht, seinen ab
    void giveUpNeedlessLookoutTower();
    /// Einen Spähturm abreißen, der einen fremden Hafenplatz sieht, aber keine Gebäude dahinter
    void giveUpLookoutTowerHidingCoast();
    /// Ein erobertes Gebäude jenseits des Meeres abreißen, das niemand mehr verstärken kann. Dort kann der Gegner
    /// wieder bauen und wird damit über See angreifbar
    void giveUpStrandedGarrison();

    // ---- Katapulte (AdvancedAIPlayerCatapults.cpp) ----
    void manageCatapults();
    /// Würde ein Katapult in Reichweite auf dieses Gebäude schießen?
    bool isCatapultTarget(const nobBaseMilitary& building) const;
    bool hasCatapultTarget(MapPoint catapult) const;
    /// Reißt Katapulte ab, die lange kein Ziel mehr haben. Sie zählen sonst weiter zur Obergrenze
    void giveUpNeedlessCatapults();
    /// Werden die Steine knapp, gehen sie an die Baustellen
    void rationCatapultStones();
    /// Baut mit übrigen Steinen ein Katapult, wo es die meisten Ziele erreicht
    void buildCatapult();
    std::map<unsigned, unsigned> catapultIdleSince_;

    int extraMidGarrison_ = 0;
    /// Freie Kohle auf der eigenen Insel, wenn die im eigenen Land bald ausgeht. Leer, wenn der Gegner zu
    /// Fuß kommen kann und das neue Land verteidigt werden müsste
    std::vector<MapPoint> coalFieldsToClaim() const;
    /// Geht die Kohle im eigenen Land zu Ende, sodass Kolonien mit Kohle mehr wert sind?
    bool lacksCoalOverseas() const;
    /// Gehört das Kohlefeld niemandem und passt ein Bergwerk darauf?
    bool isFreeCoal(MapPoint pt) const;
    /// Ob Gold auf Inseln zurücksteht, weil Eisenerz ohne Kohle liegen bleibt: Ohne Waffen kommen keine
    /// Soldaten nach, die Münzen befördern könnten
    bool goldYieldsToCoal() const;
    /// Tools and further workplaces pay off more than weapons at the start
    bool growsEconomyFirst(int numWorkplaces) const;
    /// Land, das ohne dieses Gebäude verloren ginge. Leer: Es stehen eigene Gebäude darauf
    /// oder andere hängen an einem Weg, der dort entlangführt.
    /// Mit buildingCost > 0 zählen eigene Betriebe auf dem Land stattdessen je so viele Felder.
    std::optional<int> landLostWithout(const nobMilitary& building, int buildingCost = 0) const;
    /// Gibt es weder ein Bergwerk noch einen Bauplatz für eines?
    bool lacksOre(BuildingType mine, AIResource ore) const;
    /// Lohnt sich irgendwo im eigenen Land ein weiteres Bergwerk?
    bool hasSpotForMine(BuildingType mine, AIResource ore) const;
    /// Freie Felder mit Kohle oder Eisen, falls davon im eigenen Land gar nichts zu holen ist
    std::vector<MapPoint> lackingOreFields() const;
    /// Alle Fahnen, die über Wege mit einem Lager verbunden sind, ohne die Punkte in unusable
    std::set<const noRoadNode*> connectedNodes(const std::set<unsigned>& unusable) const;
    std::set<const noRoadNode*> connectedNodes(const std::vector<const noRoadNode*>& starts,
                                               const std::set<unsigned>& unusable) const;
    /// Wert des freien Landes, das ein Militärgebäude hier wirklich einnimmt: Feindliches Land
    /// gehört dem Gegner, solange seine Gebäude stehen.
    int neutralLandValue(MapPoint pt, unsigned radius) const;
    /// Zuschlag für ein Feld mit Kohle oder Eisen, solange dafür Bergwerke fehlen
    int missingOreBonus(MapPoint pt) const;
    /// Militärgebäude einschließlich Baustellen und beauftragter Bauten
    int totalMilitary() const;
    /// Reichen die Soldaten nicht mehr, um jedes Militärgebäude gut zu besetzen?
    bool soldiersScarce() const;
    bool tryAttack();
    /// Greift das Ziel mit dem besten Kräfteverhältnis an, falls es eines gibt.
    bool attackBestTarget();
    /// Greift gerade verlorene Militärgebäude an, solange dort meist nur ein Gegner sitzt
    void retakeLostBuildings();
    struct LandAttack
    {
        unsigned ratio = 0; ///< Stärke der Angreifer in Prozent der Verteidiger
        unsigned attackers = 0;
    };
    LandAttack rateLandAttack(const nobBaseMilitary& target) const;
    /// Sichtbare Gebäude, die Soldaten zu Fuß angreifen können
    std::vector<const nobBaseMilitary*> findLandTargets() const;
    /// Steht ein Gebäude des Gegners in Reichweite, zu dem unsere Soldaten laufen können?
    bool hasWalkableLandTarget() const;
    /// Stärke jedes Soldaten, der dieses Ziel angreifen kann, die stärksten zuerst
    std::vector<unsigned> attackerStrengths(const nobBaseMilitary& target) const;

    // ---- Wirtschaftsmodus (AdvancedAIPlayerEconomyMode.cpp, s. EconomyAttack.h) ----
    /// Greift nur an, wenn es dem Sammeln der verlangten Waren hilft
    bool attackForEconomy();
    /// Ob sich die Taktik nach dem Gegner richten soll oder nur aufgebaut wird
    bool allowsAttackTactics() const;
    /// Ob es sich lohnt, Truppen für Angriffe bereitzustellen. Im Wirtschaftsmodus nur mit genug Restzeit
    bool preparesAttacks() const;
    /// Seeangriffe dauern lange und bleiben ohne Nachschub. Im Wirtschaftsmodus nur bei Übermacht
    bool allowsSeaAttacks() const;
    /// Richtet die Wirtschaft auf die gesuchten Waren aus (s. EconomyGoals.h)
    void updateEconomyGoals();
    /// Hält Betriebe an, die gegen Ende gesuchte Waren verbrauchen. Schmiede, Schlosserei und Werft
    /// haben eigene Regeln. Nach der Wertung laufen sie wieder
    void pauseForEconomyGoals();
    /// Werkzeug, das zu sammeln ist
    void addCollectedTools(helpers::EnumArray<int, Tool>& demand) const;
    bool collectsTools() const;
    /// Boote sind zu sammeln, dafür genügt eine Werft ohne Hafen
    bool collectsBoats() const { return economyGoals_.collected[GoodType::Boat]; }
    /// Ermittelt, was ein Angriff auf dieses Ziel bringt und riskiert
    EconomyAttack assessEconomyAttack(const nobBaseMilitary& target, const GoodImportance& importance) const;
    /// Wert eines Soldaten im Kampf. Ein General besiegt im Schnitt sechs Gefreite nacheinander,
    /// die Trefferpunkte (3 bis 7) unterschätzen das. Werte aus den Zweikampf-Regeln in noFighting
    /// berechnet: besiegte Gefreite je Dienstgrad, im Verhältnis zum Gefreiten.
    static unsigned soldierStrength(unsigned rank);
    /// Berücksichtigt auch die Rüstung
    static unsigned soldierStrength(const nofPassiveSoldier& soldier);
    /// Gold-Kette schließen: ein INLAND-Wachturm/-Burg nahe der Münzprägerei wird
    /// zum dedizierten "Beförderungs-Gebäude" – Gold dorthin (sonst aus), und per
    /// Truppenlimit werden Generäle (max. Rang) ausgelagert, damit ständig frische
    /// Rekruten nachrücken und mit Gold befördert werden. Baut bei Bedarf einen
    /// Wachturm in Münznähe, falls kein geeignetes Inland-Gebäude existiert.
    void manageMilitaryGold();
    bool ensureUpgradeBuilding();
    /// Kaserne im Hinterland: Eine Münze befördert je Dienstgrad einen Soldaten. Liegt in einem
    /// Gebäude von jedem Rang einer, bringt sie vier Beförderungen statt einer. Dorthin gehen alle
    /// Münzen, Generäle verlassen das Gebäude und Gefreite rücken nach. Die übrigen Gebäude im
    /// Hinterland behalten je einen Soldaten.
    void managePromotionHub();
    /// Eigene Gebäude an der Grenze oder Küste, von denen aus kein Angriff möglich ist und die auch niemand zu Fuß
    /// angreifen kann. Leer, wenn an der echten Front niemand fehlt
    std::vector<const nobMilitary*> findFalseFronts() const;
    /// Am besten geeignetes Gebäude für die Kaserne oder nullptr, wenn sich keine lohnt.
    const nobMilitary* findPromotionHub() const;
    /// Eignung als Kaserne (mehr ist besser) oder nullopt. isCurrent: Es ist schon eine.
    std::optional<int> rateAsHub(const nobMilitary& mb, bool isCurrent) const;
    /// Weitere Kasernen, wenn sich Münzen und Gefreite vor der ersten stauen
    std::vector<const nobMilitary*> findExtraHubs(const nobMilitary& hub) const;
    bool isPromotionHub(MapPoint pos) const;
    /// Bleibt die Kaserne auch mit wenigen Gefreiten bestehen? S. AIParams::steadyHub
    bool keepsPromotionHub() const;
    /// Woher die Kaserne Soldaten bekommt, solange Münzen auf sie warten
    struct HubSupply
    {
        int storedCoins = 0, storedPrivates = 0, storedGenerals = 0;           ///< in den Lagern
        std::array<bool, NUM_SOLDIER_RANKS> isNeeded{};                        ///< Dienstgrade, die ihr fehlen
        std::array<std::vector<const nobMilitary*>, NUM_SOLDIER_RANKS> donors; ///< geben je einen davon ab
        std::vector<const nobMilitary*> replacedByGeneral; ///< tauschen den letzten Soldaten gegen einen General
    };
    /// hubs: alle Kasernen, die erste zuerst
    HubSupply planHubSupply(const std::vector<const nobMilitary*>& hubs) const;

    // ---- Leder- und Weinwirtschaft (Addons, AdvancedAIPlayerAddons.cpp) ----
    bool usesLeather() const;
    bool usesWine() const;
    bool usesCharburner() const;
    /// So viele Ketten vom Fell bis zur Rüstung
    int wantedLeatherChains() const;
    /// Schweinezuchten für diese Ketten
    int wantedLeatherPigFarms() const;
    int wantedTemples() const;
    int wantedCharburners() const;
    /// Gewünschte Zahl der Betriebe, die es nur für diese Ketten gibt
    int addonCount(BuildingType bt) const;
    /// So viele Betriebe dieser Ketten brauchen Wasser oder Getreide
    int addonWaterConsumers() const;
    int addonGrainConsumers() const;
    void buildAddonWorkplaces();
    /// Freie Felder, auf denen ein Winzer von hier aus pflanzen kann
    int countVineyardSpots(MapPoint vineyardPos) const;
    /// Rüstungen dorthin, wo Soldaten befördert werden oder kämpfen
    void manageArmor();
    /// Hält die Lederkette an, solange genug Rüstungen im Lager liegen
    void limitArmorProduction();
    /// Lässt die Tempel herstellen, was im eigenen Land fehlt (s. Temple.h)
    void manageTemples();
    /// Freie Felder, auf denen ein Köhler von hier aus Meiler errichten kann
    int countCharburnerSpots(MapPoint charburnerPos) const;
    /// Merkt sich, seit wann Bergwerke den Kohlebedarf nicht mehr decken, und hält Köhler ohne Bedarf an
    void manageCharburners();
    /// Leer, wenn sich kein Tempel lohnt
    std::optional<ProductionMode> templeProduction_;
    unsigned templeNeededSinceGF_ = 0;
    /// Leer, solange die Kohle aus Bergwerken reicht
    std::optional<unsigned> coalShortSinceGF_;
    bool hasEnoughArmor_ = false;
    /// Leer, solange der Kürschner genug Wild findet
    std::optional<unsigned> lacksGameSinceGF_;

    // ---- Verbündete (AdvancedAIPlayerTeam.cpp) ----
    struct TeamInboxEntry
    {
        unsigned sender;
        TeamMessage msg;
        std::optional<unsigned> enemy;    ///< im Text genannter Gegner
        std::optional<unsigned> receiver; ///< im Text genannter Verbündeter oder die KI selbst
        unsigned dueGF;
    };
    /// Beantwortet Nachrichten der Verbündeten, bittet um Waren und Hilfe
    void runTeam();
    void onTeamChat(unsigned sender, const std::string& text);
    void handleTeamMessage(const TeamInboxEntry& entry);
    std::optional<unsigned> findEnemyInText(const std::string& text) const;
    std::optional<unsigned> findReceiverInText(const std::string& text) const;
    /// Spieler mit dem längsten im Text genannten Namen, für den der Filter gilt
    template<class T_Filter>
    std::optional<unsigned> findPlayerInText(const std::string& text, T_Filter&& filter) const;
    bool isTeammate(unsigned other) const;
    bool hasTeammate() const;
    bool canTrade() const;
    /// Spricht die KI Angriffe mit Verbündeten ab?
    bool plansAttacksWithTeam() const;
    void sendTeamMessage(const TeamMessage& msg);
    /// Absagen sind nur für Menschen interessant
    void answerHuman(unsigned other, const std::string& german, const std::string& english);
    /// So viel kann die KI von einer Ware abgeben, ohne selbst Mangel zu haben
    int spareGoods(GoodType good) const;
    void requestGoods();
    /// Liefert false, wenn die Ware oder die Esel dafür gerade fehlen und es sich lohnt, es später noch einmal zu
    /// versuchen
    bool sendGoods(unsigned receiver, GoodType good, unsigned count, bool isRetry = false);
    /// Prüft Bitten erneut, die bisher niemand erfüllen konnte
    void retryOpenRequests();
    bool sendSoldiers(unsigned receiver);
    /// Schickt untätige Soldaten zum schwächsten Verbündeten an der Front
    void reinforceTeammate();
    /// Nächstes Lager des Verbündeten, zu dem ein Handelsweg führt
    MapPoint tradeGoal(unsigned other) const;
    void callForHelp();
    bool canAttackOnLand(const nobBaseMilitary& target) const;
    void proposeAttack(const nobBaseMilitary& target, unsigned ratio);
    void announceAttack(const nobBaseMilitary& target);
    void joinAttack(unsigned leader, MapPoint pos, unsigned leaderPercent);
    std::vector<TeamInboxEntry> teamInbox_;
    struct GoodRequest
    {
        unsigned lastGF;     ///< letzte Bitte oder letzte Lieferung danach
        unsigned unanswered; ///< Vergebliche Bitten in Folge
    };
    /// Bitte eines Verbündeten, die noch niemand erfüllt hat
    struct OpenRequest
    {
        unsigned sender;
        GoodType good;
        unsigned count;
        unsigned untilGF;
    };
    std::vector<OpenRequest> openRequests_;
    std::map<GoodType, GoodRequest> goodRequests_;
    unsigned lastRequestGF_ = 0;
    unsigned nextReinforceGF_ = 0;
    bool tradeNeedsDonkeys_ = false; ///< Eine Lieferung ist an fehlenden Eseln gescheitert
    unsigned lastHelpGF_ = 0;
    unsigned lastProposalGF_ = 0;
    MapPoint proposedTarget_ = MapPoint::invalid();
    std::map<unsigned, unsigned> lastAnnouncementGF_; ///< je Gegner
    std::optional<unsigned> focusEnemy_;              ///< Gegner, den das Team gemeinsam angreift
    unsigned focusUntilGF_ = 0;

    // ---- See (AdvancedAIPlayerSea.cpp) ----
    /// Hafen, Werft, Schiffe, Truppen am Hafen, Kolonien und Spähschiffe
    void runSea();
    /// Zusammenhängendes begehbares Land nummerieren (nur Gelände, das ändert sich nicht)
    void calcLandRegions();
    bool onSameLand(MapPoint a, MapPoint b) const;
    /// Kommt man vom eigenen Startplatz mit Schiffen zu diesem Land und sind Seeangriffe erlaubt?
    bool isReachableBySea(MapPoint target) const;
    /// Gibt es Gegner, die nur Schiffe erreichen?
    bool hasEnemyOnlyBySea() const;
    /// Die Armee soll von den Häfen aus angreifen, weil es an Land keinen Gegner oder noch keine Front gibt
    bool fightsFromHarbors() const;
    /// Steht der Gegner so nah an einem eigenen Militärgebäude, dass es zur Front gehört?
    bool hasNearFront() const;
    /// Sucht Gegner, die ihren Startplatz verloren haben, zum Beispiel mit einem letzten Hafen auf einer Insel
    void updateEnemyPositions();
    /// Merkt sich Militärgebäude, die weitab vom eigenen Wegenetz liegen und deshalb keinen Nachschub bekommen
    void updateCutOffGarrisons();
    /// Ob der Hafen den Hafenplatz spot schon überflüssig macht
    bool isNextToHarbor(const nobHarborBuilding& harbor, MapPoint spot) const;
    /// Stehen in der Nähe eigene Militärgebäude ohne Straße zu einem Lager?
    bool hasCutOffGarrisonNearby(MapPoint spot) const;
    /// Alle Hafenplätze an diesem Meer
    std::vector<HarborId> harborsAtSea(SeaId seaId) const;
    /// Hafenplätze am selben Meer, ohne harborId selbst
    std::vector<HarborId> harborsAcrossSea(HarborId harborId) const;
    /// Hafenplätze der eigenen Insel, die noch niemandem gehören. Leer, sobald ein Hafen steht
    /// oder wenn der Gegner auch zu Fuß erreichbar ist.
    std::vector<MapPoint> harborSpotsToClaim() const;
    /// Bringt dieses Militärgebäude genug Land, um an einem Hafenplatz bauen zu können?
    bool claimsHarborSpot(BuildingType bt, MapPoint pt) const;
    /// Räumt Steine und Bäume weg, die auf einem eigenen Hafenplatz den ersten Hafen verhindern
    void clearObstaclesAtHarborSpot();
    /// Bäume fällen, die den Bauplatz eines Militärgebäudes neben dem ersten Hafenplatz versperren
    void clearWayToHarborSpot();
    /// Could a military building stand here once the trees are gone?
    bool isMilitarySiteWithoutTrees(MapPoint pt) const;
    /// Own points far away from the harbor spots, from which a military building would lead towards them
    std::vector<MapPoint> sitesTowardsHarborSpots() const;
    /// Gebiete jenseits des Meeres ohne Gegner, in denen schon genug eigene Militärgebäude stehen
    std::vector<unsigned> landsWithoutNeedForGarrisons() const;
    /// Kürzester Weg von einem eigenen Militärgebäude oder dessen Baustelle zu den Plätzen dieser Entfernungen
    unsigned closestMilitaryTo(const std::vector<unsigned>& distances) const;
    void watchHarborApproach();
    /// So viel näher am Hafenplatz muss ein Militärgebäude stehen, damit es als Schritt dorthin zählt
    unsigned minHarborApproach() const;
    /// Fällt die Bäume auf dem Weg zu dem Platz, vor dem die wenigsten stehen
    bool clearWayToOneOf(const std::vector<MapPoint>& sites, std::vector<MapPoint>* treesOnWay = nullptr);
    /// Bäume, die gefällt werden müssen, damit eine Straße zum freien Hafenplatz passt
    std::vector<MapPoint> treesAroundHarborFlag(MapPoint spot) const;
    /// Reißt einen Holzfäller auf einem Hafenplatz ab, sobald er den Weg dorthin freigeschlagen hat
    void removeHutsOnHarborSpots();
    /// Räumt ein Steinbruch hier bald Granit weg, der den ersten Hafen verhindert?
    bool quarryClearsHarborSpot(MapPoint pt) const;
    /// So viele Hämmer fehlen noch, bis nach allen Baustellen auch ein Schiffsbauer einen bekommt
    int numHammersForShipwright() const;
    /// Würde dieses Gebäude den Bauplatz für einen eigenen Hafen verbauen?
    bool isReservedForHarbor(BuildingType bt, MapPoint pt) const;
    bool yieldsToAdvance(HarborId harborId) const;
    /// Steht dort schon ein eigenes Militärgebäude, ist der Platz für einen Hafen verloren
    bool isGivenUpForAdvance(HarborId harborId) const;
    /// Ob jenseits des Meeres schon so viele Betriebe im Bau sind, wie die Schiffe versorgen können
    bool hasEnoughSitesOverseas() const;
    bool blocksHarborSpot(MapPoint start, const std::vector<Direction>& route) const;
    /// Liegt der Punkt dort, wo ein Hafen auf einem noch freien Hafenplatz stehen würde?
    bool isNeededForHarbor(MapPoint pt) const;
    /// Liegt der Punkt direkt neben der Flagge eines noch freien Hafenplatzes? Eine Flagge dort verhindert den Hafen
    bool isNextToHarborFlag(MapPoint pt) const;
    /// Weg, der freie Hafenplätze umgeht (auch den, den die zugehörige Baustelle gleich belegt)
    bool findRoadAroundHarborSpots(MapPoint start, MapPoint target, std::vector<Direction>& route,
                                   unsigned& length) const;
    /// Weg, der die angegebenen Punkte meidet
    bool findRoadAround(MapPoint start, MapPoint target, const std::vector<MapPoint>& blocked,
                        std::vector<Direction>& route, unsigned& length) const;
    /// Je Feld, ob ein eigener Bauernhof (auch ein geplanter) dort Getreide anbauen kann
    const std::vector<char>& farmland() const;
    /// So viele Punkte des Wegs liegen auf Feldern von Bauernhöfen
    unsigned countFarmland(MapPoint start, const std::vector<Direction>& route) const;
    /// Ersetzt den Weg durch einen um die Felder herum, wenn sich der Umweg lohnt
    void avoidFarmland(MapPoint start, MapPoint target, std::vector<Direction>& route, unsigned& length) const;
    /// Hat ein Gegner einen Hafen, von dem aus er übers Meer angreifen kann?
    bool enemyCanLand() const;
    /// Entscheidet sich der Kampf am Brückenkopf, während das Land daheim auch ohne Soldaten sicher ist?
    bool isFrontOverseas() const;
    /// Steht an diesem Hafenplatz weder ein Hafen noch dessen Baustelle?
    bool isFreeHarborSpot(HarborId harborId) const;
    /// Soll dieser Hafenplatz für einen späteren Hafen frei bleiben?
    bool isSparedForHarbor(HarborId harborId) const;
    /// Whether the home land has neither a harbor nor a site for one while there are harbors elsewhere
    bool isHomeWithoutHarbor() const;
    bool buildOnHarborSpot();
    bool buildShipyardNearHarbor();
    /// Reißt für eine Werft einen Betrieb an einem dieser Häfen ab, von dem es noch andere gibt
    void makeRoomForShipyard(const std::vector<HarborId>& harborIds);
    /// Führt der Hafenplatz über ein noch ungenutztes Meer zu freiem Gold, das uns fehlt?
    bool leadsToNeededGold(HarborId harborId) const;
    /// Führt der Hafenplatz über ein noch ungenutztes Meer zu freiem Land, das kein eigenes Schiff erreicht?
    bool leadsToNewLand(HarborId harborId) const;
    bool hasHarborToNewLand() const;
    void updateHarborsToNewLand();
    /// Führt der Hafenplatz zum Gegner oder zu Gold, aber über ein Meer, auf dem noch kein eigenes Schiff fährt?
    bool needsOwnShipyard(HarborId harborId) const;
    /// Steht oder entsteht schon der Hafen, für den der Platz der Werft freigehalten wird?
    bool hasHarborForShipyardSpot() const;
    bool hasHarborOrSite() const;
    /// Ohne Granit im eigenen Land müssen die Steine vom Anfang für Hafen, Werft und die erste Kolonie reichen
    int stonesForFirstColony() const;
    int productiveQuarries() const;
    bool canGetOreAndCoal() const;
    bool isForFirstWeapons(BuildingType bt) const;
    /// Ohne neue Steine bleiben die letzten für die Gebäude, ohne die es keine Waffen und Soldaten gibt
    int stonesForFirstWeapons() const;
    void saveStonesForFirstWeapons();
    /// Kommt ein Schiff von diesem Hafen zum Land eines Gegners?
    bool leadsToEnemy(HarborId harborId) const;
    /// false, wenn der Gegner nur über See erreichbar ist und noch kein Hafen zu ihm führt
    bool hasHarborToEnemy() const;
    /// Unsere Häfen, die zum Gegner führen. Leer, wenn das für alle oder keinen gilt
    std::vector<HarborId> harborsToEnemyAtSeparateSea() const;
    /// Eigene Schiffe auf den Meeren an diesem Hafenplatz
    unsigned countShipsAtHarbor(HarborId harborId) const;
    /// false, wenn alle eigenen Schiffe auf anderen Meeren fahren und an diesem Hafen nie eins ankommt
    bool canShipsReach(HarborId harborId) const;
    /// Fährt ein eigenes Schiff auf einem Meer, über das es von diesem Hafen in die Nähe des Ziels geht?
    bool hasShipToTarget(HarborId harborId, MapPoint target) const;
    /// Ist der Gegner nur mit Schiffen zu erreichen oder zu Fuß kein einziges Militärgebäude möglich?
    bool needsShipsToExpand() const;
    /// Passt daheim kein weiteres Militärgebäude hin, ist alles jenseits der Grenze nur per Schiff zu haben: Ab dann
    /// gilt das eigene Land als Insel, wenn Schiffe dorthin fahren, von wo es zum Gegner geht
    void separateHomeIfTrapped();
    bool isHomeSeparated_ = false;
    /// Der Schiffsbauer braucht Küste an einem Meer mit Häfen in Laufweite
    bool isShipyardAtHarbor(MapPoint pt) const;
    bool isShipyardAtHarbor(MapPoint pt, HarborId harborId) const;
    /// Findet der Schiffsbauer von dort aus genug freie Plätze am Ufer?
    bool isShoreInReachOfShipyard(MapPoint pt) const;
    /// Hält auf kleinen Inseln den Platz für die erste Werft frei, sonst steht dort bald ein anderer Betrieb
    void reserveShipyardSpot();
    MapPoint shipyardSpot_ = MapPoint::invalid();
    /// Lässt Holzfäller roden, wenn am ersten Hafen nur noch Wald den Platz für die Werft versperrt, und hält den
    /// Platz mit den wenigsten Bäumen frei
    void clearForestForShipyard();
    MapPoint forestShipyardSpot_ = MapPoint::invalid();
    unsigned nextShipyardForestGF_ = 0;
    MapPoint harborHutSpot_ = MapPoint::invalid(); ///< Hafenplatz, auf dem vorerst ein Holzfäller stehen darf
    /// Hier wurde ein Betrieb für die Werft abgerissen, bis zu diesem GF bleibt der Platz für sie frei
    MapPoint clearedShipyardSpot_ = MapPoint::invalid();
    unsigned clearedShipyardSpotUntil_ = 0;
    /// Verschifft Soldaten ohne Aufgabe zu den Häfen in Übersee, sonst nimmt der Gegner die Kolonien fast kampflos ein
    void guardColonies();
    /// Hält Soldaten als Reserve zurück, die weder in Militärgebäude noch in Kolonien gehen.
    /// Liefert den Rang, von dem dort noch welche fehlen
    std::optional<unsigned> missingReserve(const nobBaseWarehouse& wh, unsigned wanted);
    /// Werften auf Schiffe stellen und anhalten, sobald genug Schiffe fahren
    void manageShipyards();
    /// Große Militärgebäude am Hafen: Nur aus ihrem Umkreis fahren Soldaten mit
    bool buildHarborGarrison();
    /// Können Soldaten aus einem Gebäude an diesem Platz mit Schiffen angreifen?
    bool isGarrisonAtHarbor(MapPoint pt) const;
    /// Ob von diesem Militärgebäude Soldaten mit Schiffen angreifen sollen
    bool isNeededAtHarbor(const nobMilitary& building) const;
    /// Für so viele Soldaten fehlt an den Häfen Platz, negativ bei zu viel Platz
    int missingHarborGarrison() const;
    /// Startet Expeditionen, solange sich eine Kolonie lohnt, und bricht vergebliche ab
    void manageExpeditions();
    /// Schickt wartende Expeditionsschiffe zum besten freien Hafenplatz
    void directWaitingShips();
    /// Eigene Militärgebäude am Hafenplatz auf Land, das nur Schiffe erreichen und wo noch ein Gegner steht
    unsigned bridgeheadBuildings(HarborId harborId) const;
    /// Ob die Truppen jenseits des Meers an einem dieser Hafenplätze noch auf einen Hafen für ihren Nachschub warten
    bool needsBridgeheadHarbor(const std::vector<HarborId>& landings) const;
    /// Nutzen einer Kolonie an diesem Hafenplatz, 0 = lohnt nicht
    int colonyValue(HarborId harborId) const;
    struct ColonyTarget
    {
        int value = 0; // 0 = kein lohnender Hafenplatz erreichbar
        ShipDirection firstDir = ShipDirection::North;
    };
    /// Lohnendster freier Hafenplatz, den ein Schiff von hier erreicht, auch über Zwischenstopps
    ColonyTarget bestColony(HarborId start, MapPoint startPos) const;
    /// Untätige Schiffe vor fremden Häfen, die dort die Erkundung verhindern
    unsigned numShipsHidingCoast() const;
    /// Sollen Schiffe als Ziel einer Expedition im Hafen warten, bis keines mehr vor der fremden Küste liegt?
    bool recallsShipsByExpedition() const;
    /// So viele Erkunder fehlen noch, damit ein Schiff den Gegner suchen kann
    int missingScoutsForShip() const;
    /// Erkundungsschiff losschicken: Angreifbar ist nur, was man sieht
    void scoutEnemyCoast();
    /// Ob nur noch Schiffe die Partie gewinnen können
    bool isDecidedAtSea() const;
    /// Gives up spare military buildings when the superior army is spread too thinly for landings
    void gatherSoldiersForLanding();
    bool gathersForLanding() const;
    bool allowsAttackBySea() const;
    /// Remembers if ships can reach these buildings
    void updateSeaTargets(const std::vector<const nobBaseMilitary*>& targets);
    /// Lagert zu wenige Erkunder und Bögen in andere Lager aus, sonst wird keine Erkundungsfahrt vollständig.
    /// Liefert false, wenn der Hafen bereit ist
    bool sendScoutsAway(const nobHarborBuilding& harbor);
    /// Schließt Militärgebäude an den Hafen auf ihrem Land an: Nur so bekommen eroberte Gebäude Nachschub.
    void connectHarborGarrisons();
    /// Eroberte Gebäude hängen oft an einem eigenen Wegenetz, das ihnen selbst den Weg zum Hafen versperrt
    void joinGarrisonNetworks(const nobHarborBuilding& harbor);
    /// Trennt nur Wald eroberte Gebäude vom Hafen, bekommen sie nie Soldaten
    void clearWayToGarrisons(const nobHarborBuilding& harbor);
    /// Move a garrison next to each almost finished harbor which the enemy can reach on foot into that harbor
    void manNewHarbors();
    const nobMilitary* garrisonForNewHarbor(MapPoint pos) const;
    MapPoint mannedHarborPos_ = MapPoint::invalid();
    unsigned mannedHarborGF_ = 0;
    unsigned nextGarrisonNetworksGF_ = 0;
    /// Ob ein eigener Hafen auf Land steht, wo mit Nachschub von zu Hause gekämpft wird
    bool hasBridgeheadHarbor() const;
    /// Ob jenseits des Meeres ein Gebäude am Gegner steht, zu dem ein eigener Hafen Soldaten bringen kann
    bool hasSuppliedFrontOverseas() const;
    bool isFrontOverseasFull() const;
    /// Stärke der Soldaten, die dem Ziel aus anderen Gebäuden zu Hilfe kommen, wenn so viele angreifen
    unsigned aidStrength(const nobBaseMilitary& target, unsigned numAttackers) const;
    /// Reißt eigene Flaggen ab, die einen Hafenplatz blockieren
    void clearHarborSpots();
    /// Reißt ein Militärgebäude ab, das am Brückenkopf den Bau eines Hafens verhindert
    void clearBridgeheadSpot(HarborId harborId);
    /// Baumaterial geht zuerst an den ersten Hafen und die erste Werft, bis ein Schiff da ist
    void prioritizeFirstShip();
    bool prioritizesFirstShip_ = false;
    /// Fand sich zuletzt noch ein Platz für ein Militärgebäude?
    bool hasRoomForMilitary_ = true;
    unsigned lastMilitarySiteGF_ = 0; // zuletzt ein Militärgebäude in Auftrag gegeben
    /// Soldaten, die in Lagern statt in Militärgebäuden sitzen
    unsigned numStoredSoldiers() const;
    /// Ob Angreifer von einem Schiff aus zu diesem Gebäude kommen und nicht im Hafen hängen bleiben
    bool canLandNear(const nobBaseMilitary& target) const;
    bool trySeaAttack();

    bool placeNear(BuildingType bt, const std::vector<MapPoint>& centers, unsigned radius,
                   unsigned minDistToWarehouse = 0);

    // ---- Helfer / Wahrnehmung ----
    int countBuildings(BuildingType bt) const;
    int countSites(BuildingType bt) const;
    int total(BuildingType bt) const { return countBuildings(bt) + countSites(bt) + countPendingSites(bt); }
    /// Beauftragte Baustellen, die es in der Welt noch nicht gibt: Befehle wirken erst
    /// am nächsten Netzwerk-Frame, bis dahin würde alles doppelt gebaut und bezahlt.
    int countPendingSites(BuildingType bt) const;
    /// Lassen die Spielregeln hier ein weiteres Militärgebäude zu? Auch Baustellen und beauftragte Gebäude zählen
    bool isMilitaryAllowedAt(MapPoint pt) const;
    bool isNearPendingSite(MapPoint pt) const;
    void forgetExecutedSites();
    /// Ließ sich dieser Platz für ein Militärgebäude vor Kurzem nicht anbinden?
    bool isKnownUnreachable(MapPoint pt) const;
    int numMilitary() const;
    int numEconomy() const; ///< fertige Wirtschaftsgebäude (ohne Lager und Militär)
    int stock(GoodType g) const;
    int stock(Job j) const;
    int soldiersAvailable() const;
    bool anyMine() const;
    std::vector<MapPoint> warehousePositions() const;
    std::vector<MapPoint> collectPoints(MapPoint center, unsigned radius) const;
    /// Wie collectPoints, sucht aber jedes Mal neu und kommt mit beliebig kleinen Karten zurecht
    std::vector<MapPoint> collectPointsWrapped(MapPoint center, unsigned radius) const;

    // ---- Reaktive Schicht: Ereignis-Queue + Notification-Abos ----
    AIEventManager eventManager_;
    Subscription subBuilding_, subExpedition_, subResource_, subRoad_, subShip_, subLostBuilding_;
    // Pro-Tick gesetzte Reaktionswünsche (durch Ereignisse ausgelöst).
    bool reactEconomy_ = false;
    bool reactExpansion_ = false;

    // ---- Aufgeschobene Anbindungs-Aufträge ----
    struct PendingConnect
    {
        MapPoint flag;
        int cooldown = 0;         // Ticks bis zur nächsten Bearbeitung
        int fails = 0;            // Fehlversuche (-> irgendwann aufgeben/abreißen)
        bool roadIssued = false;  // Straße bereits beauftragt (auf Ausführung warten)
        bool allowDestroy = true; // bei Dauer-Misserfolg Gebäude abreißen? (Geisterbau
                                  // ja; WIEDER-Anbindung bestehender/eroberter Bauten nein)
        unsigned radius = kConnectRadius;
    };
    std::vector<PendingConnect> pendingConnect_;

    // ---- Zustand ----
    bool initialized_ = false;
    bool surrendered_ = false;
    ChatComments chatComments_;
    bool hadHeadquarters_ = false;
    std::vector<bool> defeatedPlayers_; ///< je Spieler, was beim letzten Kommentar schon bekannt war
    unsigned currentGF_ = 0;
    struct PendingSite
    {
        MapPoint pos;
        BuildingType type;
        unsigned orderedGF;
    };
    std::vector<PendingSite> pendingSites_;
    mutable std::vector<char> farmland_;
    mutable std::optional<unsigned> farmlandGF_;                              ///< Stand von farmland_
    mutable unsigned mineableSpotsGF_ = std::numeric_limits<unsigned>::max(); ///< Stand von mineableSpots_
    mutable helpers::EnumArray<int, AIResource> mineableSpots_{};
    std::unordered_map<unsigned, unsigned> unreachableSites_; ///< Kartenpunkt -> GF des letzten Fehlversuchs
    unsigned nextMineBalanceGF_ = 0;
    std::optional<unsigned> unstaffedMineGF_; ///< Seit wann fehlt der Bergmann für Kohle oder Eisen?
    std::vector<MapPoint> jammedFlags_;
    int missingDonkeys_ = 0;
    helpers::EnumArray<bool, BuildingType> hasSurplus_{}; ///< Betriebe, die limitSurplus angehalten hat
    struct ReliefRoad
    {
        MapPoint pos;
        unsigned gf;
    };
    std::vector<ReliefRoad> reliefRoads_; ///< Zuletzt gebaute Entlastungswege
    unsigned nextRelocationGF_ = 0;
    bool needsSoldiersForOre_ = false; // ein leeres Gebäude am fehlenden Erz wartet auf einen Soldaten
    unsigned lastAttackGF_ = 0;
    unsigned nextHarborWayGF_ = 0;
    unsigned closestHarborApproach_ = UINT_MAX; // kürzester Weg von einem Militärgebäude zum Hafenplatz bisher
    unsigned harborApproachGF_ = 0;             // seit wann es dabei geblieben ist
    int lastArmySize_ = 0;
    unsigned lastArmyGrowthGF_ = 0; // zuletzt ein Soldat dazugekommen
    unsigned lastContactGF_ = 0;    // zuletzt ein Angriffsziel in Reichweite eigener Soldaten, auch per Schiff
    TacticSelector tacticSelector_;
    TacticProfile profile_;
    EconomyGoals economyGoals_;
    bool expandsForGoals_ = false;         ///< Zusätzliche Betriebe und Werkzeuge für gesuchte Waren
    std::vector<MapPoint> pausedForGoals_; ///< Betriebe, die deshalb stillstehen
    bool transportSet_ = false;
    std::optional<Distributions> distribution_; // zuletzt eingestellte Verteilung
    std::vector<unsigned> walkDistances_;       ///< je Feld, UINT_MAX = zu Fuß nicht erreichbar
    std::vector<unsigned> landRegions_;         ///< je Feld Nummer des Landes, 0 = nicht begehbar
    std::vector<HarborId> harborsToNewLand_; ///< Hafenplätze an Meeren mit freiem Land, solange keines erreichbar ist
    std::vector<HarborId> usefulHarbors_;    ///< Hafenplätze, von denen Schiffe einen anderen erreichen
    unsigned numLandTargets_ = 0; ///< Angreifbare Gebäude in Reichweite beim letzten Angriffsversuch zu Fuß
    unsigned lastLandTargetGF_ = 0;
    unsigned lastLandContactGF_ = 0;     ///< Seitdem ist an der Front kein Ziel zu Fuß erreichbar
    mutable std::vector<char> roadLand_; ///< je Feld, 1 = eine Straße kann von hier zu einem Lager führen
    mutable unsigned roadLandGF_ = 0;    ///< Stand von roadLand_
    unsigned nextSeaAttackGF_ = 0;
    struct SeaTarget
    {
        MapPoint pos;
        unsigned gf;
    };
    std::vector<SeaTarget> seaTargets_;    ///< Zuletzt über See angegriffene Gebäude
    std::vector<MapPoint> startPositions_; ///< je Spieler, auch nach Verlust des HQ
    std::vector<MapPoint> enemyPositions_; ///< je Spieler: start oder, wenn der verloren ist, übriges Land
    unsigned nextEnemyPositionsGF_ = 0;
    MapPoint frontWarehouse_ = MapPoint::invalid(); // sammelt bis frontStockUntilGF_ Bretter und Steine
    unsigned frontStockUntilGF_ = 0;
    unsigned nextFrontStockGF_ = 0;
    std::vector<MapPoint> cutOffGarrisons_;
    unsigned explorationStartGF_ = 0;
    OpeningPlan openingPlan_;
    helpers::EnumArray<int, BuildingType> openingFails_{}; ///< vergebliche Platzsuchen je Gebäudetyp
    int sawmillsToKeep_ = 0;                               ///< mit weniger Sägewerken geht ein neues vor (0 bis 2)
    bool openingPlaced_ = false; ///< alle Gebäude des Eröffnungsplans gesetzt (oder nicht setzbar)
    int mineBoardReserve_ = 0;   // Bretter für das erste Eisen- und das erste Kohlebergwerk
    int armoryStoneReserve_ = 0; // Steine für die nächste Schmiede, wenn Eisen ungenutzt liegt
    int openingBoardReserve_ = 0, openingStoneReserve_ = 0; ///< Material für noch nicht gesetzte Plangebäude
    // ---- Holz-Ressourcen-Survey (vor dem ersten Bau + jeden Ökonomie-Takt neu) ----
    bool smallMap_ = false;   ///< sehr kleine Karte -> genügsame Holzkette (Wege-Engpass)
    int woodcutterSpots_ = 0; ///< baubare Hütten-Plätze mit Wald (Holzfäller-Kapazität)
    int foresterSpots_ = 0;   ///< baubare Hütten-Plätze mit Pflanzfläche (Förster-Kapazität)
    int woodUnits_ = 1;       ///< unterstützte Holzketten-Einheiten (1 Säge + 2 Holzfäller + 1 Förster)
    /// Aktuelles Beförderungs-Gebäude (Gold-Upgrade). Invalid = keines.
    MapPoint upgradeBldPos_ = MapPoint::invalid();
    /// Kaserne, s. managePromotionHub
    MapPoint promotionHubPos_ = MapPoint::invalid();
    std::vector<MapPoint> extraHubs_; ///< s. findExtraHubs
    unsigned lastHubCoinsGF_ = 0;     ///< zuletzt gab es Münzen
    /// Orte erschöpfter Fischgründe (Fische regenerieren sich nicht!). Hier bzw. in
    /// Arbeitsradius-Nähe wird KEINE neue Fischerhütte mehr gebaut.
    std::vector<MapPoint> depletedFishSpots_;
    struct LostBuilding
    {
        MapPoint pos;
        unsigned gf;
    };
    std::vector<LostBuilding> lostBuildings_;
    struct DepletedWoodcutter
    {
        MapPoint pos;
        unsigned firstGF = 0;
    };
    std::vector<DepletedWoodcutter> depletedWoodcutters_;
    std::map<unsigned, unsigned> lonelyForesters_; ///< Förster ohne Holzfäller: Index des Feldes -> seit wann
    std::map<unsigned, unsigned> idleForesters_;   ///< Förster ohne Platz: Index des Feldes -> seit wann
    /// Holzfäller und Förster nach Bäumen und Pflanzplätzen aussuchen statt nach kurzen Wegen
    bool rankByWood_ = false;
    mutable int reachableWood_ = 0;
    mutable std::optional<unsigned> reachableWoodGF_; ///< Stand von reachableWood_
    struct IdleHunter
    {
        MapPoint pos;
        unsigned firstGF, lastGF; ///< erste und letzte erfolglose Suche seit der letzten Jagd
    };
    std::vector<IdleHunter> idleHunters_;
    /// Sperre (in settingsInterval-Takten) nach dem Bau eines Upgrade-Turms, bis er
    /// fertig ist und das Territorium ihn zum Inland macht – kein Doppelbau.
    int upgradeBuildCd_ = 0;
};

} // namespace advai
