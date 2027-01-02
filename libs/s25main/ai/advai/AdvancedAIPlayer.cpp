// AdvancedAIPlayer â€“ Implementierung. Siehe AdvancedAIPlayer.h und RTTR-KI-KONZEPT.md.
// SPDX-License-Identifier: GPL-2.0-or-later

#include "AdvancedAIPlayer.h"
#include "AIParams.h"
#include "ProductionData.h"

#include "GamePlayer.h"
#include "GlobalGameSettings.h"
#include "RoadSegment.h"
#include "RttrForeachPt.h"
#include "addons/const_addons.h"
#include "ai/AIEvents.h"
#include "ai/AIInterface.h"
#include "buildings/noBuilding.h"
#include "buildings/noBuildingSite.h"
#include "buildings/nobBaseMilitary.h"
#include "buildings/nobBaseWarehouse.h"
#include "buildings/nobHQ.h"
#include "buildings/nobHarborBuilding.h"
#include "buildings/nobMilitary.h"
#include "buildings/nobUsual.h"
#include "figures/nofCarrier.h"
#include "figures/nofFarmhand.h"
#include "figures/nofPassiveSoldier.h"
#include "helpers/EnumRange.h"
#include "notifications/BuildingNote.h"
#include "notifications/ExpeditionNote.h"
#include "notifications/NotificationManager.h"
#include "notifications/ResourceNote.h"
#include "notifications/RoadNote.h"
#include "notifications/ShipNote.h"
#include "pathfinding/FreePathFinder.h"
#include "pathfinding/FreePathFinderImpl.h"
#include "pathfinding/PathConditionReachable.h"
#include "pathfinding/PathConditionRoad.h"
#include "pathfinding/RoadPathFinder.h"
#include "world/GameWorldBase.h"
#include "nodeObjs/noFlag.h"
#include "nodeObjs/noSign.h"
#include "nodeObjs/noTree.h"
#include "gameTypes/BuildingQuality.h"
#include "gameTypes/Direction.h"
#include "gameTypes/Inventory.h"
#include "gameData/BuildingConsts.h"
#include "gameData/BuildingProperties.h"
#include "gameData/GameConsts.h"
#include "gameData/JobConsts.h"
#include "gameData/MilitaryConsts.h"
#include "gameData/SettingTypeConv.h"
#include "gameData/ToolConsts.h"

#include <algorithm>
#include <array>
#include <climits>
#include <clocale>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <iostream>
#include <limits>
#include <map>
#include <memory>
#include <mygettext/LocaleInfo.h>
#include <mygettext/mygettext.h>
#include <numeric>
#include <random>
#include <tuple>
#include <utility>

namespace advai {

namespace {
    // Takte und weitere Schwellen sind Ã¼ber AIParams (RTTR_AI_PARAMS) tunebar.
    constexpr unsigned kSearchRadius = 14; // Suchradius um Lager/MilitÃ¤rgebÃ¤ude
    constexpr unsigned kAttackScanRadius = 12;
    constexpr int kStrongArmy = 10;             // Generäle
    constexpr unsigned kHubInterval = 150;      // Front verschiebt sich: Besatzungen im Hinterland rasch anpassen
    constexpr unsigned kSeaAttackInterval = 50; // ein Spähschiff sieht die fremde Küste nur kurz
    constexpr unsigned kChatInterval = 10;
    constexpr unsigned kMaxGreetings = 3;
    constexpr unsigned kGreetingDistance = 200;
    constexpr unsigned kLatestGreeting = 600;  // GF, danach ist es ein geladenes Spiel
    constexpr unsigned kTacticInterval = 1200; // Lage einmal je Spielminute bewerten
    constexpr std::array kWeaponChain = {BuildingType::Ironsmelter, BuildingType::Armory, BuildingType::Brewery};

    /// Sortiert Paare aus Wertung und Platz, der beste zuerst. std::sort ordnet gleich gute Plätze je nach Compiler
    /// anders an, und die KI spielt dann anders. Hier gewinnt bei Gleichstand immer der zuletzt gefundene
    template<typename T, typename Compare>
    void sortCandidates(std::vector<T>& candidates, Compare isBetter)
    {
        std::reverse(candidates.begin(), candidates.end());
        std::stable_sort(candidates.begin(), candidates.end(),
                         [&](const T& lhs, const T& rhs) { return isBetter(lhs.first, rhs.first); });
    }

    /// Alle Nachrichten gehen fertig übersetzt an alle, es zählt also die Sprache dieses Rechners
    bool isGameInGerman()
    {
        // Leer heißt Systemsprache, LocaleInfo löst das auf
        return mygettext::LocaleInfo(mygettext::setlocale(LC_ALL, nullptr)).getLanguage() == "de";
    }

    // --- Ãœbersetzung Engine-Notes -> AIEvents (gespiegelt von AIPlayerJH) ---
    void handleBuildingNote(AIEventManager& mgr, const BuildingNote& note)
    {
        using namespace AIEvent;
        std::unique_ptr<Base> ev;
        switch(note.type)
        {
            case BuildingNote::Constructed:
                ev = std::make_unique<Building>(EventType::BuildingFinished, note.pos, note.bld);
                break;
            case BuildingNote::Destroyed:
                ev = std::make_unique<Building>(EventType::BuildingDestroyed, note.pos, note.bld);
                break;
            case BuildingNote::Captured:
                ev = std::make_unique<Building>(EventType::BuildingConquered, note.pos, note.bld);
                break;
            case BuildingNote::Lost:
                ev = std::make_unique<Building>(EventType::BuildingLost, note.pos, note.bld);
                break;
            case BuildingNote::LostLand:
                ev = std::make_unique<Building>(EventType::LostLand, note.pos, note.bld);
                break;
            case BuildingNote::NoRessources:
                ev = std::make_unique<Building>(EventType::NoMoreResourcesReachable, note.pos, note.bld);
                break;
            default: return; // LuaOrder u.a. ignorieren
        }
        mgr.addAIEvent(std::move(ev));
    }
    void handleExpeditionNote(AIEventManager& mgr, const ExpeditionNote& note)
    {
        using namespace AIEvent;
        if(note.type == ExpeditionNote::Waiting)
            mgr.addAIEvent(std::make_unique<Location>(EventType::ExpeditionWaiting, note.pos));
        else if(note.type == ExpeditionNote::ColonyFounded)
            mgr.addAIEvent(std::make_unique<Location>(EventType::NewColonyFounded, note.pos));
    }
    void handleResourceNote(AIEventManager& mgr, const ResourceNote& note)
    {
        mgr.addAIEvent(std::make_unique<AIEvent::Resource>(AIEvent::EventType::ResourceFound, note.pos, note.res));
    }
    void handleShipNote(AIEventManager& mgr, const ShipNote& note)
    {
        if(note.type == ShipNote::Constructed)
            mgr.addAIEvent(std::make_unique<AIEvent::Location>(AIEvent::EventType::ShipBuilt, note.pos));
    }
} // namespace

unsigned AdvancedAIPlayer::soldierStrength(unsigned rank)
{
    constexpr std::array<unsigned, NUM_SOLDIER_RANKS> duelStrength = {10, 25, 46, 72, 103};
    return AIParams::get().duelStrength != 0 ? duelStrength[rank] : HITPOINTS[rank];
}

AdvancedAIPlayer::AdvancedAIPlayer(unsigned char playerId, const GameWorldBase& gwb, AI::Level level)
    : AIPlayer(playerId, gwb, level),
      // Eigener Zufall: Kommentare sollen Partien mit festem RTTR_AI_SEED nicht verändern
      chatComments_(std::random_device{}(), isGameInGerman())
{
    // Reaktive Schicht: Engine-Notifications abonnieren und (gefiltert nach
    // eigenem Spieler) in die AIEvent-Queue Ã¼bersetzen.
    NotificationManager& notes = gwb.getNotifications();
    subBuilding_ = notes.subscribe<BuildingNote>([this, playerId](const BuildingNote& n) {
        if(n.player == playerId)
            handleBuildingNote(eventManager_, n);
    });
    subExpedition_ = notes.subscribe<ExpeditionNote>([this, playerId](const ExpeditionNote& n) {
        if(n.player == playerId)
            handleExpeditionNote(eventManager_, n);
    });
    subResource_ = notes.subscribe<ResourceNote>([this, playerId](const ResourceNote& n) {
        if(n.player == playerId)
            handleResourceNote(eventManager_, n);
    });
    subShip_ = notes.subscribe<ShipNote>([this, playerId](const ShipNote& n) {
        if(n.player == playerId)
            handleShipNote(eventManager_, n);
    });
    // Von allen Spielern: Auch eigene Eroberungen sind Verluste eines anderen
    subLostBuilding_ = notes.subscribe<BuildingNote>([this](const BuildingNote& n) {
        if(n.type == BuildingNote::Lost)
            onMilitaryBuildingLost(n);
    });
    // RoadNote wird derzeit nur passiv verarbeitet (Polling baut Wege neu).
    subRoad_ = notes.subscribe<RoadNote>([](const RoadNote&) noexcept {});
}

// ===========================================================================
// Herzschlag
// ===========================================================================
void AdvancedAIPlayer::runGF(unsigned gf, bool gfisnwf)
{
    currentGF_ = gf;
    AIParams::current() = playerId;

    if(surrendered_)
        return;

    // Niederlage: Falls keine Basis mehr existiert, aufgeben.
    if(aii.getHeadquarter() == nullptr && aii.getStorehouses().empty() && aii.getMilitaryBuildings().empty())
    {
        if(!surrendered_)
        {
            aii.Surrender();
            surrendered_ = true;
            // In einem geladenen Spiel kann die Niederlage schon lange her sein
            if(initialized_)
            {
                chatComments_.add(ChatEvent::Defeat, gf);
                sendChatComment();
            }
        }
        return;
    }

    if(!initialized_)
    {
        runInit();
        initChatComments();
        initialized_ = true;
    }

    // --- Reaktive Schicht zuerst: auf Ereignisse seit dem letzten GF reagieren ---
    reactEconomy_ = false;
    reactExpansion_ = false;
    forgetExecutedSites();
    drainEvents();

    // --- Deliberative Schicht: amortisiert getaktete Planer ---
    const AIParams& P = AIParams::get();
    const unsigned off = playerId; // pro Spieler versetzt
    bool ranEconomy = false;
    constexpr unsigned kRetakeInterval = 50; // Nachschub ist oft in weniger als einer Minute da
    if(gf % kRetakeInterval == 0)
        retakeLostBuildings();
    if((gf + off) % P.econInterval == 0)
    {
        const int armySize = soldiersAvailable();
        if(armySize > lastArmySize_)
            lastArmyGrowthGF_ = currentGF_;
        lastArmySize_ = armySize;
        runEconomy();
        ranEconomy = true;
    }
    if((gf + off) % P.expandInterval == 0)
        runExpansion();
    if((gf + off) % kTacticInterval == 0)
        updateTactic();
    if((gf + off) % std::max(1u, P.militaryInterval * profile_.attackIntervalPct / 100) == 0)
        runMilitary();
    if((gf + off) % P.scoutInterval == 0)
        runScouting();
    if((gf + off) % P.seaInterval == 0)
        runSea();
    if((gf + off) % kSeaAttackInterval == 0)
    {
        manNewHarbors();
        trySeaAttack();
    }
    if((gf + off) % P.settingsInterval == 0)
        adjustSettings();
    else if((gf + off) % kHubInterval == 0 && P.promotionHub != 0)
        managePromotionHub();
    if((gf + off) % P.roadOptInterval == 0)
    {
        runRoadOptimize();
        upgradeMainRoads();
    }

    // --- Ereignis-getriebene SofortmaÃŸnahmen (hÃ¶chstens einmal pro GF) ---
    if(reactExpansion_)
        placeMilitary();
    if(reactEconomy_ && !ranEconomy)
        runEconomy();

    // --- Aufgeschobene Wegenetz-Anbindung: nur am Netzwerk-Frame, damit die
    //     gebauten StraÃŸen vor der nÃ¤chsten Planung wirksam sind (keine sich
    //     Ã¼berschneidenden Wege durch gleichzeitige AuftrÃ¤ge). ---
    if(gfisnwf)
        runConnect();
    runTeam();

    if(gf % kChatInterval == 0)
        runChatComments();
}

// ===========================================================================
// Kommentare im allgemeinen chat
// ===========================================================================
void AdvancedAIPlayer::onChatMessage(unsigned sendPlayerId, ChatDestination destination, const std::string& msg)
{
    if(destination == ChatDestination::All && sendPlayerId != playerId && !gwb.getPlayer(sendPlayerId).isHuman())
        chatComments_.onOtherAIMessage(msg);
    else if(destination == ChatDestination::Allies)
        onTeamChat(sendPlayerId, msg);
}

void AdvancedAIPlayer::initChatComments()
{
    hadHeadquarters_ = aii.getHeadquarter() != nullptr;
    defeatedPlayers_.clear();
    for(unsigned i = 0; i < gwb.getNumPlayers(); ++i)
        defeatedPlayers_.push_back(gwb.getPlayer(i).isDefeated());
    // Nicht in geladenen Spielen
    if(currentGF_ >= kLatestGreeting)
        return;
    const std::vector<unsigned> speakers = commentingAIs();
    const auto rank = static_cast<unsigned>(std::find(speakers.begin(), speakers.end(), playerId) - speakers.begin());
    // Der Abstand ist länger als ein Netzwerk-Frame bei hoher Geschwindigkeit, damit jede die Grüße der anderen kennt
    if(rank < kMaxGreetings)
        chatComments_.add(ChatEvent::Greeting, currentGF_ + rank * kGreetingDistance);
}

std::vector<unsigned> AdvancedAIPlayer::commentingAIs(const std::optional<unsigned> defeatedEnemy) const
{
    std::vector<unsigned> result;
    for(unsigned i = 0; i < gwb.getNumPlayers(); ++i)
    {
        const GamePlayer& other = gwb.getPlayer(i);
        const bool isAdvancedAI = other.ps == PlayerState::AI && other.aiInfo.type == AI::Type::Advanced;
        if(i == playerId || (isAdvancedAI && !other.isDefeated() && !(defeatedEnemy && other.isAlly(*defeatedEnemy))))
            result.push_back(i);
    }
    return result;
}

void AdvancedAIPlayer::onMilitaryBuildingLost(const BuildingNote& note)
{
    // Beim Abriss oder Brand gehört das Gebäude noch dem alten Besitzer
    const auto* building = gwb.getSpecObj<nobMilitary>(note.pos);
    if(!building || building->getPlayer() == note.player)
        return;
    if(building->getPlayer() == playerId)
        chatComments_.add(ChatEvent::FirstConquest, currentGF_, gwb.getPlayer(note.player).name);
    else if(note.player == playerId)
        chatComments_.add(ChatEvent::FirstLoss, currentGF_, gwb.getPlayer(building->getPlayer()).name);
}

void AdvancedAIPlayer::runChatComments()
{
    if(hadHeadquarters_ && !aii.getHeadquarter())
    {
        hadHeadquarters_ = false;
        chatComments_.add(ChatEvent::HeadquartersLost, currentGF_);
    }

    bool hasEnemy = false;
    std::optional<unsigned> newlyDefeated;
    for(unsigned i = 0; i < gwb.getNumPlayers(); ++i)
    {
        const GamePlayer& other = gwb.getPlayer(i);
        if(i == playerId || !other.isUsed() || player.isAlly(i))
            continue;
        if(!other.isDefeated())
            hasEnemy = true;
        else if(!defeatedPlayers_[i])
        {
            defeatedPlayers_[i] = true;
            newlyDefeated = i;
        }
    }
    // Nachrichten kommen verzögert an. Alle KIs wählen deshalb denselben Sprecher, statt aufeinander zu hören.
    const std::vector<unsigned> speakers = newlyDefeated ? commentingAIs(newlyDefeated) : std::vector<unsigned>{};
    if(newlyDefeated && speakers[*newlyDefeated % speakers.size()] == playerId)
    {
        chatComments_.add(hasEnemy ? ChatEvent::EnemyDefeated : ChatEvent::Victory, currentGF_,
                          gwb.getPlayer(*newlyDefeated).name);
    }
    if(hasEnemy)
        chatComments_.updateStrength(strengthPercent(), currentGF_);
    sendChatComment();
}

void AdvancedAIPlayer::sendChatComment()
{
    const std::optional<std::string> text = chatComments_.poll(currentGF_);
    // Spielt die KI an der Stelle eines Menschen, spricht sie nicht in dessen Namen
    if(text && !player.isHuman())
        aii.chat(*text);
}

// Verarbeitet alle seit dem letzten GF eingegangenen Ereignisse.
void AdvancedAIPlayer::drainEvents()
{
    while(eventManager_.eventAvailable())
    {
        std::unique_ptr<AIEvent::Base> ev = eventManager_.getEvent();
        if(ev)
            handleEvent(*ev);
    }
}

void AdvancedAIPlayer::handleEvent(const AIEvent::Base& ev)
{
    using namespace AIEvent;
    switch(ev.getType())
    {
        case EventType::NoMoreResourcesReachable:
        {
            // ErschÃ¶pfte Mine/Quelle abreiÃŸen -> Bauplatz frei, Ersatz planen.
            const auto& b = static_cast<const Building&>(ev);
            const BuildingType bt = b.getBuildingType();
            if(!aii.isObjectTypeOnNode(b.getPos(), NodalObjectType::Building))
                break;
            if(bt == BuildingType::Woodcutter && !shouldDestroyDepletedWoodcutter(b.getPos()))
            {
                reactEconomy_ = true;
                break;
            }
            // Der Jäger meldet jede erfolglose Suche. Bäume bringen laufend neues Wild hervor.
            if(bt == BuildingType::Hunter && !shouldDestroyIdleHunter(b.getPos()))
                break;
            // Leergefischten Ort MERKEN: Fische regenerieren sich nicht -> hier (und
            // in Arbeitsradius-NÃ¤he) keine neue FischerhÃ¼tte mehr bauen.
            if(bt == BuildingType::Fishery)
                depletedFishSpots_.push_back(b.getPos());
            aii.DestroyBuilding(b.getPos());
            if(bt == BuildingType::Woodcutter)
                forgetDepletedWoodcutter(b.getPos());
            reactEconomy_ = true;
            break;
        }
        case EventType::BuildingLost:
            lostBuildings_.push_back({static_cast<const Building&>(ev).getPos(), currentGF_});
            [[fallthrough]];
        case EventType::BuildingDestroyed:
        case EventType::LostLand:
            if(static_cast<const Building&>(ev).getBuildingType() == BuildingType::Woodcutter)
                forgetDepletedWoodcutter(static_cast<const Building&>(ev).getPos());
            // Verlust an der Grenze / zerstÃ¶rte Kette -> nachbauen & verstÃ¤rken.
            reactExpansion_ = true;
            reactEconomy_ = true;
            break;
        case EventType::BuildingConquered:
        case EventType::ResourceFound:
        case EventType::BuildingFinished:
            // Neue MÃ¶glichkeiten -> Wirtschaft erneut prÃ¼fen.
            reactEconomy_ = true;
            break;
        case EventType::ExpeditionWaiting:
        {
            // Expeditionsschiff wartet an einem KÃ¼stenplatz -> Kolonie grÃ¼nden.
            directWaitingShips();
            break;
        }
        case EventType::ShipBuilt:
            // Neues Schiff -> ggf. sofort Expedition prÃ¼fen.
            manageExpeditions();
            break;
        default:
            // NewColonyFounded -> nÃ¤chster See-Tick baut die Kolonie aus
            // RoadConstruction* -> Polling Ã¼bernimmt
            break;
    }
}

bool AdvancedAIPlayer::shouldKeepDepletedWoodcutter(MapPoint pos) const
{
    constexpr unsigned kWoodcutterKeepRadius = 7;

    bool hasNearbyForester = false;
    for(const nobUsual* forester : aii.getBuildings(BuildingType::Forester))
    {
        if(gwb.calcDistance(pos, forester->getPos()) <= kWoodcutterKeepRadius)
        {
            hasNearbyForester = true;
            break;
        }
    }
    if(AIParams::get().woodPlan != 0)
    {
        const std::vector<MapPoint> area = pointsInReach(pos, nofFarmhand::getWorkRadius(ggs, Job::Woodcutter));
        return std::any_of(area.begin(), area.end(),
                           [&](MapPoint pt) { return isWoodTree(pt) || (hasNearbyForester && canPlantTree(pt)); });
    }
    if(!hasNearbyForester)
        return false;

    for(MapPoint pt : collectPoints(pos, kWoodcutterKeepRadius))
    {
        if(!aii.isOwnTerritory(pt))
            continue;
        if(aii.getSurfaceResource(pt) == AISurfaceResource::Wood
           || aii.getResourceRating(pt, AIResource::Plantspace) > 0)
            return true;
    }
    return false;
}

bool AdvancedAIPlayer::shouldDestroyDepletedWoodcutter(MapPoint pos)
{
    constexpr unsigned kWoodcutterIdleHysteresis = 2000;

    if(shouldKeepDepletedWoodcutter(pos))
    {
        forgetDepletedWoodcutter(pos);
        return false;
    }

    auto it = std::find_if(depletedWoodcutters_.begin(), depletedWoodcutters_.end(),
                           [pos](const DepletedWoodcutter& entry) { return entry.pos == pos; });
    if(it == depletedWoodcutters_.end())
    {
        depletedWoodcutters_.push_back({pos, currentGF_});
        return false;
    }

    return currentGF_ - it->firstGF >= kWoodcutterIdleHysteresis;
}

void AdvancedAIPlayer::forgetDepletedWoodcutter(MapPoint pos)
{
    depletedWoodcutters_.erase(std::remove_if(depletedWoodcutters_.begin(), depletedWoodcutters_.end(),
                                              [pos](const DepletedWoodcutter& entry) { return entry.pos == pos; }),
                               depletedWoodcutters_.end());
}

bool AdvancedAIPlayer::hasForestForGame(MapPoint pos) const
{
    constexpr unsigned kHuntingRadius = 19; // wie nofHunter::TryStartHunting
    const int minTrees = AIParams::get().hunterMinTrees;
    if(minTrees <= 0)
        return true;
    int trees = 0;
    for(const MapPoint pt : collectPoints(pos, kHuntingRadius))
    {
        const auto* tree = gwb.getSpecObj<noTree>(pt);
        if(tree && tree->canProduceAnimals() && ++trees >= minTrees)
            return true;
    }
    return false;
}

bool AdvancedAIPlayer::shouldDestroyIdleHunter(MapPoint pos)
{
    // Solange er nichts findet, sucht er in diesem Takt weiter. Liegt mehr Zeit dazwischen, war er auf der Jagd.
    const unsigned searchInterval = JOB_CONSTS[Job::Hunter].wait1_length;
    const unsigned maxIdleGF = AIParams::get().hunterMaxIdleGF;

    if(AIParams::get().hunterMinTrees <= 0)
        return true;

    auto it = std::find_if(idleHunters_.begin(), idleHunters_.end(),
                           [pos](const IdleHunter& entry) { return entry.pos == pos; });
    if(it == idleHunters_.end())
    {
        idleHunters_.push_back({pos, currentGF_, currentGF_});
        return false;
    }
    if(currentGF_ - it->lastGF > searchInterval + 5)
        it->firstGF = currentGF_;
    it->lastGF = currentGF_;

    if(currentGF_ - it->firstGF < maxIdleGF || hasForestForGame(pos))
        return false;
    idleHunters_.erase(it);
    return true;
}

void AdvancedAIPlayer::runInit()
{
    for(unsigned i = 0; i < gwb.getNumPlayers(); ++i)
        startPositions_.push_back(gwb.getPlayer(i).getHQPos());
    enemyPositions_ = startPositions_;
    calcWalkDistances();

    // Vor dem ersten Bau: prüfen, welche (Holz-)Ressourcen zur Verfügung stehen.
    surveyWoodResources();

    // Eröffnung aus dem Startbestand ableiten (statt fester Bauliste).
    if(AIParams::get().openingPlan != 0)
    {
        OpeningSurroundings surroundings;
        surroundings.smallMap = smallMap_;
        surroundings.minSawmills = AIParams::get().openingSawmills;
        surroundings.earlyHunter = AIParams::get().openingHunter != 0;
        surroundings.earlyForesters = hasTimeForEconomy() ? AIParams::get().farForesters : 0;
        surroundings.trees = 0;
        for(MapPoint center : warehousePositions())
            for(MapPoint pt : collectPoints(center, kSearchRadius))
                if(aii.isOwnTerritory(pt) && aii.getSurfaceResource(pt) == AISurfaceResource::Wood)
                    ++surroundings.trees;
        openingPlan_ = computeOpeningPlan(aii.getInventory(), surroundings);
    } else
        openingPlaced_ = true;

    calcLandRegions();
    updateTactic();
    adjustSettings();
}

void AdvancedAIPlayer::calcWalkDistances()
{
    walkDistances_.assign(static_cast<std::size_t>(gwb.getWidth()) * gwb.getHeight(), UINT_MAX);
    MapPoint start = startPositions_[playerId];
    if(!start.isValid())
    {
        // Geladenes Spiel, in dem das HQ schon verloren ist
        if(!aii.getStorehouses().empty())
            start = aii.getStorehouses().front()->getPos();
        else if(!aii.getMilitaryBuildings().empty())
            start = aii.getMilitaryBuildings().front()->getPos();
        else
            return;
        startPositions_[playerId] = start;
    }
    walkDistances_ = walkDistancesFrom({start});
}

std::vector<unsigned> AdvancedAIPlayer::walkDistancesFrom(std::vector<MapPoint> queue) const
{
    std::vector<unsigned> distances(static_cast<std::size_t>(gwb.getWidth()) * gwb.getHeight(), UINT_MAX);
    for(const MapPoint pt : queue)
        distances[gwb.getIdx(pt)] = 0;
    const PathConditionReachable condition(gwb);
    for(std::size_t i = 0; i < queue.size(); ++i)
    {
        const MapPoint pt = queue[i];
        const unsigned distance = distances[gwb.getIdx(pt)] + 1;
        for(const Direction dir : helpers::enumRange<Direction>())
        {
            const MapPoint next = gwb.getNeighbour(pt, dir);
            unsigned& nextDistance = distances[gwb.getIdx(next)];
            if(nextDistance != UINT_MAX || !condition.isNodeOk(next) || !condition.isEdgeOk(pt, dir))
                continue;
            nextDistance = distance;
            queue.push_back(next);
        }
    }
    return distances;
}

std::vector<unsigned> AdvancedAIPlayer::walkDistancesToEnemy() const
{
    const auto isEnemy = [&](unsigned player) {
        return player != playerId && gwb.getPlayer(player).isUsed() && !gwb.getPlayer(player).isDefeated()
               && aii.isPlayerAttackable(player);
    };
    // Hinter Wasser oder Felsen kann der Weg von der Grenze bis zum Gebäude für einen Angriff zu weit sein
    if(isFrontBlocked_)
    {
        std::vector<MapPoint> flags;
        for(const nobBaseMilitary* target : findLandTargets())
            flags.push_back(target->getFlagPos());
        if(!flags.empty())
            return walkDistancesFrom(std::move(flags));
    }
    std::vector<MapPoint> sources;
    // Nur was der Spieler gesehen hat: im Nebel der zuletzt bekannte Besitzer
    RTTR_FOREACH_PT(MapPoint, gwb.getSize())
    {
        const MapNode& node = gwb.getNode(pt);
        const unsigned owner = aii.isVisible(pt) ? node.owner : node.fow[playerId].owner;
        if(owner != 0 && isEnemy(owner - 1))
            sources.push_back(pt);
    }
    if(sources.empty())
    {
        // Ist sein Hauptquartier zerstört, steht der Rest oft weit davon entfernt
        const auto& positions = AIParams::get().seekLastLand != 0 ? enemyPositions_ : startPositions_;
        for(unsigned i = 0; i < gwb.getNumPlayers(); ++i)
            if(isEnemy(i) && positions[i].isValid())
                sources.push_back(positions[i]);
    }
    return walkDistancesFrom(std::move(sources));
}

std::vector<unsigned> AdvancedAIPlayer::walkDistancesToFreeOre(const AIResource ore) const
{
    std::vector<MapPoint> sources;
    RTTR_FOREACH_PT(MapPoint, gwb.getSize())
    {
        if(gwb.getNode(pt).owner == 0 && aii.getResourceRating(pt, ore) > 0)
            sources.push_back(pt);
    }
    return walkDistancesFrom(std::move(sources));
}

bool AdvancedAIPlayer::isCutOff(MapPoint flagPos) const
{
    if(AIParams::get().joinCutOffLand == 0)
        return false;
    if(roadLandGF_ != currentGF_ || roadLand_.empty())
        updateRoadLand();
    if(roadLand_[gwb.getIdx(flagPos)])
        return false;
    // Auf der Grenze selbst darf eine Straße beginnen
    for(const Direction dir : helpers::enumRange<Direction>())
        if(roadLand_[gwb.getIdx(gwb.getNeighbour(flagPos, dir))])
            return false;
    return true;
}

void AdvancedAIPlayer::updateRoadLand() const
{
    roadLandGF_ = currentGF_;
    roadLand_.assign(static_cast<std::size_t>(gwb.getWidth()) * gwb.getHeight(), 0);
    std::vector<MapPoint> queue;
    for(const noRoadNode* node : connectedNodes({}))
    {
        roadLand_[gwb.getIdx(node->getPos())] = 1;
        queue.push_back(node->getPos());
    }
    const PathConditionReachable condition(gwb);
    const bool blockedByTrees = AIParams::get().joinCutOffLand > 1;
    for(std::size_t i = 0; i < queue.size(); ++i)
    {
        const MapPoint pt = queue[i];
        for(const Direction dir : helpers::enumRange<Direction>())
        {
            const MapPoint next = gwb.getNeighbour(pt, dir);
            if(blockedByTrees && gwb.getNO(next)->getType() == NodalObjectType::Tree)
                continue;
            // Über Grenzsteine führt keine Straße
            if(roadLand_[gwb.getIdx(next)] || !aii.isOwnTerritory(next)
               || gwb.getNode(next).boundary_stones[BorderStonePos::OnPoint] || !condition.isNodeOk(next)
               || !condition.isEdgeOk(pt, dir))
                continue;
            roadLand_[gwb.getIdx(next)] = 1;
            queue.push_back(next);
        }
    }
}

std::optional<unsigned> AdvancedAIPlayer::strengthPercent() const
{
    // Nur vergleichen, was auch ein Mensch in der Statistik sehen könnte
    if(ggs.getSelection(AddonId::STATISTICS_VISIBILITY) != 0)
        return std::nullopt;
    unsigned strongestEnemy = 0;
    for(unsigned i = 0; i < gwb.getNumPlayers(); ++i)
    {
        const GamePlayer& other = gwb.getPlayer(i);
        if(i != playerId && other.isUsed() && !other.isDefeated() && aii.isPlayerAttackable(i))
            strongestEnemy = std::max(strongestEnemy, other.getStatisticCurrentValue(StatisticType::Military));
    }
    const unsigned strength = player.getStatisticCurrentValue(StatisticType::Military);
    if(strongestEnemy == 0 && strength == 0)
        return std::nullopt; // Noch nicht erfasst
    return strength * 100 / std::max(1u, strongestEnemy);
}

bool AdvancedAIPlayer::hasTimeForEconomy() const
{
    const int minDistance = AIParams::get().farEnemyDistance;
    if(minDistance <= 0 || smallMap_ || ggs.startWares >= StartWares::Normal)
        return false;
    unsigned nearest = UINT_MAX;
    for(unsigned i = 0; i < gwb.getNumPlayers(); ++i)
    {
        const GamePlayer& other = gwb.getPlayer(i);
        if(i != playerId && other.isUsed() && !other.isDefeated() && startPositions_[i].isValid()
           && aii.isPlayerAttackable(i))
            nearest = std::min(nearest, walkDistances_[gwb.getIdx(startPositions_[i])]);
    }
    return nearest != UINT_MAX && nearest >= static_cast<unsigned>(minDistance);
}

Situation AdvancedAIPlayer::assessSituation() const
{
    const AIParams& P = AIParams::get();
    constexpr unsigned kOreDistance = 50; // weiter entfernte Vorkommen nützen lange nichts

    Situation s;
    s.startWares = ggs.startWares;
    s.maxRank = ggs.getMaxMilitaryRank();
    s.attacksUseful = !ggs.isEnabled(AddonId::PEACEFULMODE) && allowsAttackTactics();
    s.minutes = currentGF_ / 1200;

    std::vector<MapPoint> rivals;
    for(unsigned i = 0; i < gwb.getNumPlayers(); ++i)
    {
        const GamePlayer& other = gwb.getPlayer(i);
        if(i == playerId || !other.isUsed() || other.isDefeated() || !startPositions_[i].isValid())
            continue;
        rivals.push_back(startPositions_[i]);
        const unsigned distance = walkDistances_[gwb.getIdx(startPositions_[i])];
        if(!aii.isPlayerAttackable(i))
            continue;
        if(distance != UINT_MAX)
            s.enemyDistance = std::min(distance, s.enemyDistance.value_or(UINT_MAX));
        else if(isReachableBySea(startPositions_[i]))
            s.enemyBySea = true;
    }
    // Von einer Kolonie aus geht es womöglich zu Fuß weiter, auch wenn die Heimat selbst abgeschnitten ist
    if(s.attacksUseful && !s.enemyDistance && !s.enemyBySea && P.attackFromColonies != 0 && hasWalkableLandTarget())
        s.enemyDistance = BASE_ATTACKING_DISTANCE;
    s.strengthPercent = strengthPercent();

    RTTR_FOREACH_PT(MapPoint, gwb.getSize())
    {
        const unsigned walkDistance = walkDistances_[gwb.getIdx(pt)];
        const unsigned owner = gwb.getNode(pt).owner;
        if(walkDistance == UINT_MAX || (owner != 0 && !aii.isOwnTerritory(pt)))
            continue;
        const unsigned ownDistance = gwb.calcDistance(pt, startPositions_[playerId]);
        if(std::any_of(rivals.begin(), rivals.end(),
                       [&](const MapPoint rival) { return gwb.calcDistance(pt, rival) < ownDistance; }))
            continue;
        if(owner == 0 && aii.getBuildingQualityAnyOwner(pt) != BuildingQuality::Nothing)
            ++s.openLand;
        if(walkDistance > kOreDistance)
            continue;
        const AISubSurfaceResource resource = aii.getSubsurfaceResource(pt);
        if(resource == AISubSurfaceResource::Coal || resource == AISubSurfaceResource::Ironore)
            ++s.coalAndIron;
        else if(resource == AISubSurfaceResource::Gold)
            ++s.gold;
    }
    return s;
}

void AdvancedAIPlayer::updateTactic()
{
    const int wanted = AIParams::get().playerTactic[playerId];
    if(wanted < 0)
        return;
    const std::optional<Tactic> previous = tacticSelector_.current();
    if(wanted > 0)
    {
        if(previous)
            return;
        tacticSelector_.force(Tactic(std::min(wanted - 1, static_cast<int>(helpers::MaxEnumValue_v<Tactic>))));
    } else
    {
        const Situation situation = assessSituation();
        const bool changed = tacticSelector_.update(situation);
        if(std::getenv("RTTR_AI_DEBUG") && (changed || situation.minutes % 15 == 0))
        {
            const TacticScores scores = rateTactics(situation);
            std::cerr << "[tactic] p=" << static_cast<int>(playerId) << " min=" << situation.minutes
                      << " enemy=" << (situation.enemyDistance ? static_cast<int>(*situation.enemyDistance) : -1)
                      << " open=" << situation.openLand << " ore=" << situation.coalAndIron
                      << " gold=" << situation.gold
                      << " strength=" << (situation.strengthPercent ? static_cast<int>(*situation.strengthPercent) : -1)
                      << " scores=" << scores[Tactic::Pressure] << "/" << scores[Tactic::LandElite] << "/"
                      << scores[Tactic::SafeBuildup] << " -> " << toString(*tacticSelector_.current()) << "\n";
        }
        if(!changed)
            return;
    }
    profile_ = getProfile(*tacticSelector_.current());
    applyProfileOverrides(profile_, AIParams::get().profileOverrides);
    // Bei der ersten Wahl stellt runInit die Regler ein
    if(previous)
        adjustSettings();
}

// Erfasst die verfügbare Waldfläche im eigenen Territorium und leitet daraus die
// karten-skalierte Holzketten-Größe ab. Bewusst günstig (flaches seen-Array statt
// O(n²)-Dedup), da pro Ökonomie-Takt einmal über die Lager-/Militär-Umkreise läuft.
void AdvancedAIPlayer::surveyWoodResources()
{
    const AIParams& P = AIParams::get();
    const MapExtent mapSize = gwb.getSize();
    const std::size_t area = static_cast<std::size_t>(mapSize.x) * mapSize.y;
    smallMap_ = area < static_cast<std::size_t>(std::max(0, P.smallMapArea));

    std::vector<char> seen(area, 0);
    auto toIdx = [&](MapPoint p) { return static_cast<std::size_t>(p.x) + static_cast<std::size_t>(p.y) * mapSize.x; };

    std::vector<MapPoint> centers = warehousePositions();
    for(const nobMilitary* mb : aii.getMilitaryBuildings())
        centers.push_back(mb->getPos());

    int woodSpots = 0;  // Plätze mit fällbaren Bäumen (Holzfäller)
    int plantSpots = 0; // Plätze mit Pflanzfläche (Förster)
    for(MapPoint center : centers)
    {
        for(MapPoint pt : collectPoints(center, kSearchRadius))
        {
            const std::size_t i = toIdx(pt);
            if(seen[i])
                continue;
            seen[i] = 1;
            if(!aii.isOwnTerritory(pt))
                continue;
            if(!canUseBq(aii.getBuildingQuality(pt), BuildingQuality::Hut))
                continue;
            if(aii.getResourceRating(pt, AIResource::Wood) > 0)
                ++woodSpots;
            if(aii.getResourceRating(pt, AIResource::Plantspace) > 0)
                ++plantSpots;
        }
    }
    woodcutterSpots_ = woodSpots;
    foresterSpots_ = plantSpots;
    // Kapazität aus der PFLANZFLÄCHE: Förster pflanzen Bäume nach, also bestimmt die
    // verfügbare Pflanzfläche (nicht die schon stehenden Bäume – die liegen NIE auf
    // einem baubaren Feld, daher wäre woodSpots am Bauplatz stets 0) nachhaltig, wie
    // viele Holzketten-Einheiten (je 2 Holzfäller / 1 Förster / 1 Säge) der Wald
    // trägt. Skaliert mit dem Wald (Nutzer-Vorgabe), gedeckelt durch maxUnits;
    // sehr kleine Karten bleiben bei genau 1 Einheit.
    constexpr int kPlantSpotsPerUnit = 12;
    const int byCapacity = plantSpots / kPlantSpotsPerUnit;
    const int maxUnitsFewWares = hasTimeForEconomy() ? P.farWoodMaxUnits : P.woodMaxUnitsFewWares;
    const int maxUnits = ggs.startWares < StartWares::Normal ? maxUnitsFewWares : P.woodMaxUnits;
    // Auch bei wenig freier Fläche: Mit nur zwei Holzfällern fehlen bald Bretter für weiteres Land
    woodUnits_ = smallMap_ ? 1 : std::max(1, std::min(std::max(byCapacity, P.woodMinUnits), maxUnits));
    if(std::getenv("RTTR_AI_DEBUG"))
    {
        static int dn = 0;
        if(dn < 60)
        {
            ++dn;
            std::cerr << "[survey] p=" << static_cast<int>(playerId) << " area=" << area << " small=" << smallMap_
                      << " woodSpots=" << woodSpots << " plantSpots=" << plantSpots << " byCap=" << byCapacity
                      << " woodUnits=" << woodUnits_ << "\n";
        }
    }
}

// ===========================================================================
// Schicht: Ã–konomie (Bedarfsgetriebenes Bauen + Deadlock-Schutz)
// ===========================================================================
void AdvancedAIPlayer::runEconomy()
{
    reserveShipyardSpot();
    // "Erneut prüfen": verfügbare Holz-Ressourcen vor jeder Bau-Planung neu erfassen
    // (Territorium wächst -> mehr Wald -> die Holzkette darf weiter wachsen).
    surveyWoodResources();
    updateEconomyGoals();
    manageWoodSupply();

    if(runOpening())
        return;

    // PrioritÃ¤tsreihenfolge: Grundversorgung -> Nahrung -> Metall/Werkzeuge ->
    // MilitÃ¤rgÃ¼ter. Der Deadlock-Schutz steckt in den Bedingungen von
    // desiredCount() (Werkzeug/Nahrung/Bretter werden bei Mangel hochgezogen).
    static const BuildingType order[] = {
      BuildingType::Woodcutter, BuildingType::Forester, BuildingType::Sawmill,     BuildingType::Quarry,
      BuildingType::Well,       BuildingType::Farm,     BuildingType::Mill,        BuildingType::Bakery,
      BuildingType::Fishery,    BuildingType::Hunter,   BuildingType::Ironsmelter, BuildingType::Metalworks,
      BuildingType::CoalMine,   BuildingType::IronMine, BuildingType::GraniteMine, BuildingType::Brewery,
      BuildingType::Armory,     BuildingType::GoldMine, BuildingType::Mint,        BuildingType::DonkeyBreeder,
      BuildingType::Storehouse,
    };

    // Entstehen nur für gesuchte Waren
    static const BuildingType goalOrder[] = {BuildingType::Shipyard, BuildingType::PigFarm,
                                             BuildingType::Slaughterhouse};
    for(const BuildingType bt : goalOrder)
    {
        if(economyGoals_.extra[bt] > 0 && total(bt) < desiredCount(bt) && canAfford(bt))
            buildBuilding(bt);
    }

    balanceMines();

    if(needsFirstForester() && canAfford(BuildingType::Forester))
        buildBuilding(BuildingType::Forester);

    // Alle Betriebe zusammen brauchen anfangs mehr Bretter, als da sind: Ohne Vorrang wartet das erste Eisen lange
    mineBoardReserve_ = 0;
    if(AIParams::get().firstMinesFirst != 0)
    {
        for(const BuildingType bt : {BuildingType::IronMine, BuildingType::CoalMine})
        {
            if(total(bt) == 0 && desiredCount(bt) > 0 && !(canAfford(bt) && buildBuilding(bt)))
                mineBoardReserve_ += BUILDING_COSTS[bt].boards;
        }
    }

    buildFirstBrewery();
    buildFirstMint();
    buildFirstArmory();
    saveStonesForFirstWeapons();
    reserveStonesForArmory();

    // Bis zu mehreren Bauvorhaben pro Tick (Wirtschaft schneller hochfahren).
    int built = 0;
    const bool landFirst = needsLandBeforeFarms();
    if(landFirst)
    {
        // Sie brauchen kaum Bretter und Platz und ernähren die ersten Bergleute
        for(const BuildingType bt : {BuildingType::Hunter, BuildingType::Fishery})
            if(total(bt) < desiredCount(bt) && canAfford(bt))
                buildBuilding(bt);
    }
    for(BuildingType bt : order)
    {
        if(landFirst
           && (bt == BuildingType::Well || bt == BuildingType::Farm || bt == BuildingType::Mill
               || bt == BuildingType::Bakery || bt == BuildingType::Brewery || bt == BuildingType::DonkeyBreeder))
            continue;
        if(total(bt) < desiredCount(bt) && canAfford(bt) && buildBuilding(bt))
        {
            if(++built >= 5)
                break;
        }
    }
    buildAddonWorkplaces();
    giveUpNeedlessWell();
    clearWorkplaceSites();
}

/// Ab so viel liegt Kohle oder Erz ungenutzt herum, weil das andere fehlt
constexpr int kUnusedOreStock = 30;

void AdvancedAIPlayer::reserveStonesForArmory()
{
    constexpr BuildingType bt = BuildingType::Armory;
    armoryStoneReserve_ = 0;
    if(armoriesForUnusedIron() == 0 || total(bt) >= desiredCount(bt))
        return;
    // Fehlt nur der Bauplatz, sollen andere Gebäude nicht warten
    if(canAfford(bt))
        buildBuilding(bt);
    else
        armoryStoneReserve_ = BUILDING_COSTS[bt].stones;
}

bool AdvancedAIPlayer::needsLandBeforeFarms() const
{
    // Danach ist etwas schiefgegangen, und ohne Bauernhöfe gibt es weder Brot noch Bier
    constexpr unsigned kLatestGF = 30000;
    const AIParams& P = AIParams::get();
    if(ggs.startWares >= StartWares::Normal || currentGF_ >= kLatestGF || totalMilitary() >= P.militaryBeforeFood)
        return false;
    int houseSpots = 0;
    RTTR_FOREACH_PT(MapPoint, gwb.getSize())
    {
        if(aii.isOwnTerritory(pt) && canUseBq(aii.getBuildingQuality(pt), BuildingQuality::House)
           && ++houseSpots >= P.scarceHouseSpots)
            return false;
    }
    return true;
}

bool AdvancedAIPlayer::goldYieldsToCoal() const
{
    const int ore = stock(GoodType::IronOre);
    return AIParams::get().goldYieldsToCoal != 0 && ore >= kUnusedOreStock && stock(GoodType::Coal) < ore / 2
           && hasEnemyOnlyBySea();
}

const nobUsual* AdvancedAIPlayer::findMineForUnstaffedOne(const bool lacksCoal, const bool lacksOre)
{
    const auto isUnstaffed = [&](BuildingType bt) {
        const auto& mines = aii.getBuildings(bt);
        return !mines.empty() && !helpers::containsIf(mines, [](const nobUsual* mine) { return mine->hasWorker(); });
    };
    if(AIParams::get().staffFirstMines == 0
       || !((lacksCoal && isUnstaffed(BuildingType::CoalMine)) || (lacksOre && isUnstaffed(BuildingType::IronMine))))
    {
        unstaffedMineGF_.reset();
        return nullptr;
    }
    // Vielleicht ist der Bergmann nur noch unterwegs
    constexpr unsigned kMaxWaitGF = 3000;
    if(!unstaffedMineGF_)
        unstaffedMineGF_ = currentGF_;
    if(currentGF_ - *unstaffedMineGF_ < kMaxWaitGF)
        return nullptr;
    const nobUsual* best = nullptr;
    // Bergwerke ohne Bergmann helfen nicht weiter. Das einzige für Kohle oder Eisen bleibt stehen
    for(const BuildingType bt :
        {BuildingType::GraniteMine, BuildingType::GoldMine, BuildingType::CoalMine, BuildingType::IronMine})
    {
        std::vector<const nobUsual*> staffed;
        for(const nobUsual* mine : aii.getBuildings(bt))
        {
            if(mine->hasWorker())
                staffed.push_back(mine);
        }
        const std::size_t numKept = bt == BuildingType::GraniteMine ? 0 : 1;
        if(staffed.size() > numKept)
            return *std::min_element(staffed.begin(), staffed.end(), [](const nobUsual* a, const nobUsual* b) {
                return a->getProductivity() < b->getProductivity();
            });
        if(!best && bt == BuildingType::GoldMine && !staffed.empty())
            best = staffed.front();
    }
    return best;
}

void AdvancedAIPlayer::balanceMines()
{
    if(AIParams::get().mineBalance == 0 || currentGF_ < nextMineBalanceGF_)
        return;
    constexpr unsigned kWaitGF = 3000; // bis der Bergmann zurück ist und das neue Bergwerk steht
    // Steine helfen nicht weiter, wenn der Bergmann für die ersten Waffen fehlt
    const auto needsMiner = [&](BuildingType bt) { return isFirstMineMissing(bt) && staffableCount(bt) <= 0; };
    if(countBuildings(BuildingType::GraniteMine) > 0
       && (needsMiner(BuildingType::CoalMine) || needsMiner(BuildingType::IronMine)))
    {
        aii.DestroyBuilding(aii.getBuildings(BuildingType::GraniteMine).front()->getPos());
        nextMineBalanceGF_ = currentGF_ + kWaitGF;
        return;
    }
    // Gold wird ohne Kohle nicht zu Münzen, und ohne Kohle oder Eisen gibt es auch keine Werkzeuge für mehr Bergleute
    if(AIParams::get().firstMinesBeforeGold != 0 && countBuildings(BuildingType::GoldMine) > 0
       && (needsMiner(BuildingType::CoalMine) || needsMiner(BuildingType::IronMine)))
    {
        aii.DestroyBuilding(aii.getBuildings(BuildingType::GoldMine).front()->getPos());
        nextMineBalanceGF_ = currentGF_ + kWaitGF;
        return;
    }
    // So wenig ist da, während das andere ungenutzt herumliegt
    constexpr int kMissing = 8;
    const int coal = usableCoal();
    const int ore = stock(GoodType::IronOre);
    if(const nobUsual* mine = findMineForUnstaffedOne(coal < kMissing, ore < kMissing))
    {
        aii.DestroyBuilding(mine->getPos());
        nextMineBalanceGF_ = currentGF_ + kWaitGF;
        return;
    }
    BuildingType surplus, missing;
    if(coal >= kUnusedOreStock && ore < kMissing)
    {
        surplus = BuildingType::CoalMine;
        missing = BuildingType::IronMine;
    } else if(ore >= kUnusedOreStock && coal < ore / 2)
    {
        surplus = countBuildings(BuildingType::GoldMine) > 1 && goldYieldsToCoal() ? BuildingType::GoldMine :
                                                                                     BuildingType::IronMine;
        missing = BuildingType::CoalMine;
    } else if(coal >= kUnusedOreStock && missesFirstGoldMine())
    {
        surplus = BuildingType::CoalMine;
        missing = BuildingType::GoldMine;
    } else
        return;
    // Nur, wenn es allein an Bergleuten liegt
    if(countSites(missing) + countPendingSites(missing) > 0 || wantedCount(missing) <= total(missing)
       || staffableCount(missing) > total(missing) || countBuildings(surplus) < 2)
        return;
    const auto& mines = aii.getBuildings(surplus);
    const nobUsual* worst = *std::min_element(mines.begin(), mines.end(), [](const nobUsual* a, const nobUsual* b) {
        return a->getProductivity() < b->getProductivity();
    });
    aii.DestroyBuilding(worst->getPos());
    nextMineBalanceGF_ = currentGF_ + kWaitGF;
}

bool AdvancedAIPlayer::runOpening()
{
    if(openingPlaced_)
        return false;

    helpers::EnumArray<int, BuildingType> planned{};
    openingBoardReserve_ = openingStoneReserve_ = 0;
    constexpr int kMaxOpeningFails = 8;
    bool waitingForMaterial = false;
    bool missingSite = false;
    int totalMilitary = 0;
    for(const BuildingType bt :
        {BuildingType::Barracks, BuildingType::Guardhouse, BuildingType::Watchtower, BuildingType::Fortress})
        totalMilitary += total(bt);
    for(const BuildingType bt : openingPlan_.order)
    {
        const bool isMilitary = BuildingProperties::isMilitary(bt);
        if((isMilitary ? totalMilitary : total(bt)) >= ++planned[bt])
            continue;
        if(openingFails_[bt] >= kMaxOpeningFails)
            continue; // hier gibt es keinen Bauplatz -> nichts dafür zurücklegen
        // Reihenfolge einhalten: Fehlt Material für ein wichtigeres Gebäude, wird
        // auch für alle folgenden nur zurückgelegt.
        if(!waitingForMaterial && canAfford(bt, true))
        {
            if(isMilitary ? placeMilitary(true) : buildBuilding(bt))
            {
                if(isMilitary)
                    ++totalMilitary;
                continue;
            }
            ++openingFails_[bt];
            missingSite = true;
        } else
            waitingForMaterial = true;
        openingBoardReserve_ += BUILDING_COSTS[bt].boards;
        openingStoneReserve_ += BUILDING_COSTS[bt].stones;
    }
    openingPlaced_ = !waitingForMaterial && !missingSite;
    return waitingForMaterial;
}

bool AdvancedAIPlayer::canAfford(BuildingType bt, bool isOpeningBuilding) const
{
    const AIParams& P = AIParams::get();
    if(economyGoals_.stopBuilding)
        return false;
    if(P.openingPlan == 0)
        return true;

    // Auch mit viel Material nicht alles gleichzeitig beginnen: Baustoffe und
    // Planierer kommen nur nacheinander über die Fahne des HQ, sonst werden alle
    // Baustellen spät fertig, auch die Sägewerke.
    const bool isNextSawmill = bt == BuildingType::Sawmill && needsNewSawmill();
    if(P.maxOpenSites > 0 && !isNextSawmill)
    {
        const int openSites = static_cast<int>(aii.getBuildingSites().size() + pendingSites_.size());
        const int finished = numMilitary() + numEconomy();
        if(openSites >= P.maxOpenSites + finished / std::max(1, P.buildingsPerExtraSite))
            return false;
    }

    auto [boards, stones] = uncommittedMaterial();
    // Laufende Produktion darf verplant werden: das Material kommt an, bis der
    // Bauplatz angebunden und planiert ist.
    const int sawmills = countSuppliedSawmills();
    const bool steadyProduction = openingPlaced_ && sawmills >= 2;
    int boardsAhead = sawmills * (steadyProduction ? P.boardsAheadAfterOpening : P.boardsAheadPerSawmill);
    const bool givesWood =
      bt == BuildingType::Woodcutter || bt == BuildingType::Forester || bt == BuildingType::Sawmill;
    if(P.woodPlan != 0 && !isOpeningBuilding)
    {
        if(!givesWood && canMakeBoards()
           && boardOutlook() - static_cast<int>(BUILDING_COSTS[bt].boards) < P.woodReserve)
            return false;
        // Mehr Bretter, als noch Holz da ist, kommen nicht nach
        boardsAhead = std::min(boardsAhead, stock(GoodType::Wood) + reachableWood());
    }
    boards += boardsAhead;
    stones += productiveQuarries() * P.stonesAheadPerQuarry;
    if(!isOpeningBuilding)
    {
        boards -= openingBoardReserve_;
        stones -= openingStoneReserve_;
    }
    // Ohne neues Holz kommen auch die Bretter für die Bergwerke nie zusammen
    const bool isBeforeMines =
      isNextSawmill || (givesWood && isWoodShort()) || (bt == BuildingType::Forester && needsFirstForester());
    if(bt != BuildingType::IronMine && bt != BuildingType::CoalMine && !isBeforeMines)
        boards -= mineBoardReserve_;
    if(bt != BuildingType::HarborBuilding && bt != BuildingType::Shipyard && !isOpeningBuilding)
    {
        stones -= stonesForFirstColony();
        if(bt != BuildingType::Armory)
            stones -= armoryStoneReserve_;
    }
    if(!isOpeningBuilding && !isForFirstWeapons(bt))
        stones -= stonesForFirstWeapons();
    if(!isNextSawmill && needsNewSawmill())
    {
        boards -= BUILDING_COSTS[BuildingType::Sawmill].boards;
        stones -= BUILDING_COSTS[BuildingType::Sawmill].stones;
    }
    const BuildingCost& cost = BUILDING_COSTS[bt];
    return boards >= cost.boards && (cost.stones == 0 || stones >= cost.stones);
}

int AdvancedAIPlayer::productiveQuarries() const
{
    // Ist der Granit ringsum abgebaut, kommt trotz des Steinbruchs nichts mehr
    constexpr unsigned kMinProductivity = 20;
    const auto& quarries = aii.getBuildings(BuildingType::Quarry);
    return static_cast<int>(std::count_if(quarries.begin(), quarries.end(), [&](const nobUsual* quarry) {
        return quarry->hasWorker() && quarry->getProductivity() >= kMinProductivity;
    }));
}

bool AdvancedAIPlayer::isForFirstWeapons(BuildingType bt) const
{
    return total(bt) == 0 && helpers::contains(kWeaponChain, bt);
}

bool AdvancedAIPlayer::canGetOreAndCoal() const
{
    return (total(BuildingType::IronMine) > 0 || mineableSpots(AIResource::Ironore) > 0)
           && (total(BuildingType::CoalMine) > 0 || mineableSpots(AIResource::Coal) > 0);
}

int AdvancedAIPlayer::stonesForFirstWeapons() const
{
    int stones = 0;
    for(const BuildingType bt : kWeaponChain)
        if(total(bt) == 0)
            stones += BUILDING_COSTS[bt].stones;
    return stones > 0 && canGetOreAndCoal() ? stones : 0;
}

void AdvancedAIPlayer::saveStonesForFirstWeapons()
{
    if(!helpers::containsIf(kWeaponChain, [this](BuildingType bt) { return countBuildings(bt) == 0; })
       || productiveQuarries() > 0 || !canGetOreAndCoal())
        return;
    int stones = uncommittedMaterial().stones - stonesForFirstWeapons();
    for(const noBuildingSite* site : aii.getBuildingSites())
    {
        if(stones >= 0)
            return;
        const BuildingType bt = site->getBuildingType();
        const int cost = static_cast<int>(BUILDING_COSTS[bt].stones);
        // Was schon auf der Baustelle liegt, ginge verloren
        if(cost == 0 || helpers::contains(kWeaponChain, bt) || bt == BuildingType::HarborBuilding
           || bt == BuildingType::Shipyard || bt == BuildingType::Sawmill
           || site->getBoards() + site->getUsedBoards() + site->getStones() > 0)
            continue;
        aii.DestroyBuilding(site->getPos());
        stones += cost;
    }
}

AdvancedAIPlayer::Material AdvancedAIPlayer::uncommittedMaterial() const
{
    int boards = stock(GoodType::Boards);
    int stones = stock(GoodType::Stones);
    for(const noBuildingSite* site : aii.getBuildingSites())
    {
        const BuildingCost& cost = BUILDING_COSTS[site->getBuildingType()];
        boards -= cost.boards - site->getBoards() - site->getUsedBoards();
        stones -= cost.stones - site->getStones() - site->getUsedStones();
    }
    for(const PendingSite& site : pendingSites_)
    {
        boards -= BUILDING_COSTS[site.type].boards;
        stones -= BUILDING_COSTS[site.type].stones;
    }
    return {boards, stones};
}

unsigned AdvancedAIPlayer::militarySpacing() const
{
    const AIParams& P = AIParams::get();
    if(P.openingPlan == 0 || uncommittedMaterial().boards - openingBoardReserve_ < P.surplusBoards
       || soldiersAvailable() < P.surplusSoldiersPerMil * (numMilitary() + 1))
        return P.milSpacing;
    return std::min(P.milSpacing, P.milSpacingSurplus);
}

int AdvancedAIPlayer::openWorkplaces(const Job job) const
{
    int numOpen = 0, numStaffed = 0;
    for(const BuildingType bt : helpers::enumRange<BuildingType>())
    {
        if(BLD_WORK_DESC[bt].job != job || !BuildingProperties::isUsual(bt))
            continue;
        numOpen += countSites(bt);
        for(const nobUsual* bld : aii.getBuildings(bt))
            ++(bld->getWorker() ? numStaffed : numOpen);
    }
    return std::max(0, numOpen - (stock(job) - numStaffed));
}

bool AdvancedAIPlayer::lacksWorker(const BuildingType bt) const
{
    return AIParams::get().toolsPerJob != 0 && countBuildings(bt) > 0 && openWorkplaces(*BLD_WORK_DESC[bt].job) > 0;
}

int AdvancedAIPlayer::staffableCount(BuildingType bt) const
{
    const auto& job = BLD_WORK_DESC[bt].job;
    if(!job || BuildingProperties::isMilitary(bt))
        return INT_MAX;
    int n = maxWorkers(aii.getInventory(), *job);
    // Andere Gebäude mit demselben Beruf (Bergwerke) teilen sich die Arbeiter.
    for(const BuildingType other : helpers::enumRange<BuildingType>())
        if(other != bt && BLD_WORK_DESC[other].job == job && *job != Job::Helper)
            n -= total(other);
    // Sie brauchen dasselbe Werkzeug. Ohne Erkunder findet kein Schiff den Gegner
    if(bt == BuildingType::Hunter)
        n -= missingScoutsForShip();
    return std::max(0, n);
}

bool AdvancedAIPlayer::isFirstMineMissing(BuildingType bt) const
{
    return AIParams::get().weaponsBeforeGranite != 0 && total(bt) == 0 && wantedCount(bt) > 0;
}

bool AdvancedAIPlayer::hasIronInReach(const bool onlyFree) const
{
    RTTR_FOREACH_PT(MapPoint, gwb.getSize())
    {
        const unsigned char owner = gwb.getNode(pt).owner;
        if((owner == 0 || (!onlyFree && owner == playerId + 1)) && aii.getResourceRating(pt, AIResource::Ironore) > 0
           && aii.getBuildingQualityAnyOwner(pt) == BuildingQuality::Mine && onSameLand(pt, startPositions_[playerId]))
            return true;
    }
    return false;
}

bool AdvancedAIPlayer::keepsMinerForIron() const
{
    return AIParams::get().keepMinerForIron != 0 && total(BuildingType::IronMine) == 0 && hasIronInReach(false);
}

bool AdvancedAIPlayer::missesFirstGoldMine() const
{
    // So viele Bergleute versorgen Kohle, Eisen und Gold zugleich
    constexpr int kEnoughMiners = 5;
    return AIParams::get().earlyGoldMine != 0 && total(BuildingType::GoldMine) == 0
           && wantedCount(BuildingType::GoldMine) > 0 && maxWorkers(aii.getInventory(), Job::Miner) >= kEnoughMiners
           && !goldYieldsToCoal();
}

bool AdvancedAIPlayer::keepsMinerForGold() const
{
    const int minMiners = AIParams::get().minersForNextGold;
    if(total(BuildingType::GoldMine) == 0 || minMiners <= 0)
        return missesFirstGoldMine();
    // Kohle und Eisen stehen in der Bauliste vorn und bekämen sonst jeden neuen Bergmann
    return maxWorkers(aii.getInventory(), Job::Miner) >= minMiners
           && total(BuildingType::GoldMine) < wantedCount(BuildingType::GoldMine) && !goldYieldsToCoal();
}

int AdvancedAIPlayer::desiredCount(BuildingType bt) const
{
    if(hasSurplus_[bt])
        return 0;
    if(bt == BuildingType::Woodcutter && currentGF_ < axesForFrontUntilGF_)
        return std::min(total(bt), wantedCount(bt));
    if(AIParams::get().openingPlan == 0)
        return wantedCount(bt);
    const int wanted = std::max(wantedCount(bt), openingPlan_.target[bt]);
    // Ohne Arbeiter und Werkzeug verbraucht ein Gebäude nur Bretter.
    int staffable = staffableCount(bt);
    if(bt == BuildingType::CoalMine && staffable <= wanted)
    {
        const int miners = maxWorkers(aii.getInventory(), Job::Miner);
        int ironMines = miners >= 2 && keepsMinerForIron() ? 1 : 0;
        // Wenige Bergleute: Kohle steht in der Bauliste vorn und bekäme alle, ohne
        // Eisenerz nützt sie aber nichts. Bis zur Hälfte für Eisen freihalten.
        if(staffable < wanted)
            ironMines = std::max(ironMines, std::min(wantedCount(BuildingType::IronMine), miners / 2));
        const bool keepsForGold = staffable < wanted && keepsMinerForGold();
        staffable -= std::max(0, ironMines - total(BuildingType::IronMine));
        if(keepsForGold)
            --staffable;
    } else if(bt == BuildingType::IronMine && total(bt) > 0 && keepsMinerForGold())
        --staffable;
    else if(bt == BuildingType::Mint)
    {
        // Ohne Eisenschmelze gibt es auch keine neuen Schmelztiegel mehr. Bei sehr wenigen Schmelztiegeln muss einer
        // für Eisen reichen, sonst wartet das Gold zu lange auf die erste Münzprägerei
        const auto keepForIron = [&](int num) { return staffable - std::max(0, num - stock(Job::IronFounder)); };
        int numForIron = AIParams::get().cruciblesForIron;
        // Schmilzt schon jemand Eisen, bringt der nächste Schmelztiegel bei ungenutztem Gold mehr
        const bool missesMint = total(bt) > 0 && total(BuildingType::GoldMine) > total(bt);
        if(AIParams::get().mintPerGoldMine != 0 && missesMint && stock(Job::IronFounder) > 0)
            numForIron = std::min(1, numForIron);
        staffable = std::max(keepForIron(numForIron), std::min(1, keepForIron(std::min(1, numForIron))));
    } else if(bt == BuildingType::GraniteMine)
        staffable -= isFirstMineMissing(BuildingType::CoalMine)
                     + (isFirstMineMissing(BuildingType::IronMine) || keepsMinerForIron());
    else if(bt == BuildingType::GoldMine)
    {
        // Ohne Waffen nützt Gold nichts: je ein Bergmann bleibt für Kohle und Eisen frei
        staffable -= std::max(0, 1 - total(BuildingType::CoalMine)) + std::max(0, 1 - total(BuildingType::IronMine));
        if(goldYieldsToCoal() && wantedCount(BuildingType::CoalMine) > total(BuildingType::CoalMine))
            staffable = std::min(staffable, std::max(1, total(bt)));
    }
    return std::min(wanted, staffable);
}

helpers::EnumArray<int, Tool> AdvancedAIPlayer::calculateToolDemand() const
{
    helpers::EnumArray<int, Tool> demand{};
    for(const Tool t : helpers::enumRange<Tool>())
    {
        const GoodType good = TOOL_TO_GOOD[t];
        int openWorkplaces = 0;
        int availableWorkers = 0;
        const int availableTools = stock(good);

        for(const Job job : helpers::enumRange<Job>())
        {
            const auto& tool = JOB_CONSTS[job].tool;
            if(!tool || *tool != good)
                continue;

            int jobOpenWorkplaces = 0;
            for(const BuildingType bt : helpers::enumRange<BuildingType>())
            {
                if(BLD_WORK_DESC[bt].job != job)
                    continue;
                for(const noBuildingSite* site : aii.getBuildingSites())
                    if(site->getBuildingType() == bt)
                        ++jobOpenWorkplaces;
                for(const nobUsual* bld : aii.getBuildings(bt))
                {
                    if(!bld->getWorker())
                        ++jobOpenWorkplaces;
                    else if(AIParams::get().openingPlan != 0)
                        --availableWorkers; // Bestand zählt auch Beschäftigte
                }
            }

            if(AIParams::get().toolsPerJob != 0)
            {
                // Ein freier Schreiner kann nicht gerben, obwohl beide eine Säge brauchen
                openWorkplaces += std::max(0, jobOpenWorkplaces - availableWorkers - stock(job));
                availableWorkers = 0;
                continue;
            }
            openWorkplaces += jobOpenWorkplaces;
            availableWorkers += stock(job);
        }

        demand[t] = std::max(0, openWorkplaces - availableWorkers - availableTools);
    }

    if(stock(GoodType::Saw) + stock(Job::Carpenter) < 2)
        demand[Tool::Saw] = std::max(demand[Tool::Saw], 2 - stock(GoodType::Saw) - stock(Job::Carpenter));
    if(stock(GoodType::Axe) + stock(Job::Woodcutter) < 2)
        demand[Tool::Axe] = std::max(demand[Tool::Axe], 2 - stock(GoodType::Axe) - stock(Job::Woodcutter));
    if(stock(GoodType::PickAxe) + stock(Job::Stonemason) < 2)
        demand[Tool::PickAxe] = std::max(demand[Tool::PickAxe], 2 - stock(GoodType::PickAxe) - stock(Job::Stonemason));

    int constructionSites = static_cast<int>(aii.getBuildingSites().size());
    // Bauarbeiter ziehen von Baustelle zu Baustelle, Planierer sind je Baustelle nur kurz beschäftigt.
    // Ein Werkzeug für jede Baustelle kostet das Eisen, das für Spitzhacken und Waffen fehlt.
    const bool toolPlan = AIParams::get().toolPlan != 0;
    int sitesPerPlaner = 1;
    if(toolPlan)
    {
        constexpr int kSitesPerPlaner = 4;
        sitesPerPlaner = kSitesPerPlaner;
        constructionSites = std::min(constructionSites, stock(Job::Builder) + 1);
    }
    demand[Tool::Hammer] =
      std::max(demand[Tool::Hammer], constructionSites - stock(Job::Builder) - stock(GoodType::Hammer));
    demand[Tool::Shovel] =
      std::max(demand[Tool::Shovel], constructionSites / sitesPerPlaner - stock(Job::Planer) - stock(GoodType::Shovel));

    if(stock(GoodType::Hammer) == 0)
        demand[Tool::Hammer] = std::max(demand[Tool::Hammer], 1);
    if(stock(GoodType::Shovel) == 0)
        demand[Tool::Shovel] = std::max(demand[Tool::Shovel], 1);
    if(stock(GoodType::Tongs) == 0 && anyMine())
        demand[Tool::Tongs] = std::max(demand[Tool::Tongs], 1);

    if(AIParams::get().openingPlan != 0)
    {
        // Gebäude, die mangels Werkzeug gar nicht erst gebaut werden (desiredCount),
        // tauchen oben nicht als offene Arbeitsplätze auf -> hier nachtragen.
        constexpr int kMaxMissingPerType = 2;
        // (Ohne Schlosserei: deren Bedarf hängt selbst vom Werkzeugbedarf ab.)
        for(const BuildingType bt :
            {BuildingType::Woodcutter, BuildingType::Sawmill,   BuildingType::Forester,       BuildingType::Quarry,
             BuildingType::Fishery,    BuildingType::Hunter,    BuildingType::Farm,           BuildingType::Bakery,
             BuildingType::CoalMine,   BuildingType::IronMine,  BuildingType::GoldMine,       BuildingType::Ironsmelter,
             BuildingType::Armory,     BuildingType::Mint,      BuildingType::Slaughterhouse, BuildingType::Shipyard,
             BuildingType::Skinner,    BuildingType::Tannery,   BuildingType::LeatherWorks,   BuildingType::Vineyard,
             BuildingType::Temple,     BuildingType::Charburner})
        {
            const auto& tool = JOB_CONSTS[*BLD_WORK_DESC[bt].job].tool;
            const int missing = std::min(kMaxMissingPerType, wantedCount(bt) - staffableCount(bt));
            if(missing <= 0)
                continue;
            for(const Tool t : helpers::enumRange<Tool>())
                if(TOOL_TO_GOOD[t] == *tool)
                    demand[t] = std::max(demand[t], missing);
        }
        // Das erste Eisen ist knapp: Solange kein zweites Sägewerk besetzbar ist,
        // nur Sägen und Äxte herstellen, sonst geht es für Hämmer und Schaufeln drauf.
        if(!smallMap_ && staffableCount(BuildingType::Sawmill) < 2)
        {
            for(const Tool t : helpers::enumRange<Tool>())
                if(t != Tool::Saw && t != Tool::Axe)
                    demand[t] = 0;
        }
    }
    return demand;
}

int AdvancedAIPlayer::totalToolPressure() const
{
    const auto demand = calculateToolDemand();
    int pressure = 0;
    for(const Tool t : helpers::enumRange<Tool>())
    {
        int queued = 0;
        if(ggs.isEnabled(AddonId::TOOL_ORDERING))
            queued = static_cast<int>(player.getToolsOrdered(t));
        pressure += std::max(demand[t], queued);
    }
    return pressure;
}

constexpr int kMinOre = 8; // Weniger Erz lohnt kein Bergwerk

int AdvancedAIPlayer::mineableSpots(AIResource res) const
{
    // Wird je Planungslauf dutzendfach gefragt: alle Erze in einem Durchgang zählen
    // und das Ergebnis für diesen Spielschritt behalten.
    if(mineableSpotsGF_ != currentGF_)
    {
        mineableSpotsGF_ = currentGF_;
        mineableSpots_ = {};
        std::vector<char> seen(static_cast<std::size_t>(gwb.getWidth()) * gwb.getHeight(), 0);
        std::vector<MapPoint> centers = warehousePositions();
        for(const nobMilitary* mb : aii.getMilitaryBuildings())
            centers.push_back(mb->getPos());
        for(MapPoint center : centers)
        {
            for(MapPoint pt : collectPoints(center, kSearchRadius + 8))
            {
                char& alreadySeen = seen[gwb.getIdx(pt)];
                if(alreadySeen)
                    continue;
                alreadySeen = 1;
                if(!aii.isOwnTerritory(pt) || !canUseBq(aii.getBuildingQuality(pt), BuildingQuality::Mine))
                    continue;
                for(const AIResource r : {AIResource::Coal, AIResource::Ironore, AIResource::Gold, AIResource::Granite})
                    if(aii.getResourceRating(pt, r) > 0)
                        ++mineableSpots_[r];
            }
        }
        // Ein Bergwerk gräbt auch ringsum. Liegt auf dem Gold selbst kein Bauplatz, reicht für das erste einer daneben
        if(mineableSpots_[AIResource::Gold] == 0 && mayMineBesideGold(BuildingType::GoldMine)
           && hasSpotBesideOre(BuildingType::GoldMine))
            mineableSpots_[AIResource::Gold] = 1;
    }
    return mineableSpots_[res];
}

bool AdvancedAIPlayer::mayMineBesideGold(const BuildingType mine) const
{
    return AIParams::get().mineBesideGold != 0 && mine == BuildingType::GoldMine && total(mine) == 0;
}

bool AdvancedAIPlayer::hasSpotBesideOre(const BuildingType mine) const
{
    RTTR_FOREACH_PT(MapPoint, gwb.getSize())
    {
        if(aii.isOwnTerritory(pt) && canUseBq(aii.getBuildingQuality(pt), BuildingQuality::Mine)
           && minableOre(mine, pt) >= kMinOre)
            return true;
    }
    return false;
}

int AdvancedAIPlayer::goldMinesForPrivates() const
{
    // Viele Gefreite auf Lager (viele Startwaren): Generäle entscheiden die ersten Kämpfe
    const AIParams& P = AIParams::get();
    if(P.promotionHub == 0 || P.privatesPerGoldMine <= 0 || ggs.getMaxMilitaryRank() == 0)
        return 0;
    return std::min(2, stock(Job::Private) / P.privatesPerGoldMine);
}

int AdvancedAIPlayer::armoriesForUnusedIron() const
{
    const int ironPerArmory = AIParams::get().ironPerExtraArmory;
    if(ironPerArmory <= 0 || countBuildings(BuildingType::Armory) == 0 || economyGoals_.paused[BuildingType::Armory])
        return 0;
    // Fehlt die Kohle, stehen schon die vorhandenen Schmieden still
    constexpr int kMaxExtra = 3;
    return std::min(kMaxExtra, std::min(stock(GoodType::Iron), stock(GoodType::Coal)) / ironPerArmory);
}

int AdvancedAIPlayer::wantedCount(BuildingType bt) const
{
    const int extra = economyGoals_.extra[bt];
    if(extra == 0)
        return basicCount(bt);
    // Was die übrigen Ketten brauchen, richtet sich auch nach dem Bestand
    int wanted = std::max(basicCount(bt), 0) + extra;
    switch(bt)
    {
        case BuildingType::CoalMine: wanted = std::min(wanted, total(bt) + mineableSpots(AIResource::Coal)); break;
        case BuildingType::IronMine: wanted = std::min(wanted, total(bt) + mineableSpots(AIResource::Ironore)); break;
        case BuildingType::GoldMine: wanted = std::min(wanted, total(bt) + mineableSpots(AIResource::Gold)); break;
        case BuildingType::Mint:
            wanted = std::min(wanted, std::max(basicCount(bt), total(BuildingType::GoldMine)));
            break;
        case BuildingType::Slaughterhouse: wanted = std::min(wanted, total(BuildingType::PigFarm)); break;
        case BuildingType::PigFarm:
        case BuildingType::Brewery:
            if(countBuildings(BuildingType::Farm) == 0 || countBuildings(BuildingType::Well) == 0)
                return 0;
            break;
        default: break;
    }
    return wanted;
}

int AdvancedAIPlayer::basicCount(BuildingType bt) const
{
    const int mil = numMilitary();
    // Betriebe für gesuchte Waren sollen nicht noch mehr Abnehmer nach sich ziehen
    const auto withoutExtra = [&](BuildingType type) { return std::max(0, total(type) - economyGoals_.extra[type]); };
    int wc = withoutExtra(BuildingType::Woodcutter);
    // Wer nur Bauplätze freiräumt, braucht weder Förster noch Sägewerk
    if((bt == BuildingType::Forester || bt == BuildingType::Sawmill) && !workplaceClearings_.empty())
        wc = std::min(wc, basicCount(BuildingType::Woodcutter));
    const bool mines = anyMine();
    const int foodStock = stock(GoodType::Fish) + stock(GoodType::Meat) + stock(GoodType::Bread);
    auto productivePct = [&](BuildingType prodBt) {
        int pct = 0;
        for(const nobUsual* b : aii.getBuildings(prodBt))
            pct += b->getProductivity();
        return pct;
    };
    const bool isFar = hasTimeForEconomy();
    const bool tooEarly =
      growsEconomyFirst(isFar ? AIParams::get().farWeaponsEconomy : AIParams::get().weaponsFromEconomy);
    const int earlyMetalworks = isFar && tooEarly ? AIParams::get().farMetalworks : 0;
    if(tooEarly && (bt == BuildingType::Armory || bt == BuildingType::Brewery || bt == BuildingType::DonkeyBreeder))
        return withoutExtra(bt);
    // Ohne Platz für Schmelze oder Prägerei braucht niemand Kohle und Erz. Die Bretter bringen im Militär neues Land.
    // Gold darf sich ansammeln: Es wird zu Münzen, sobald die Prägerei steht
    if(AIParams::get().minesNeedUsers != 0 && (bt == BuildingType::CoalMine || bt == BuildingType::IronMine)
       && total(BuildingType::Ironsmelter) + total(BuildingType::Mint) == 0 && !hasFreeHouseSpot())
        return 0;
    // Schwerter ohne Bier werden nicht zu Soldaten
    auto breweriesForSwords = [&]() {
        const AIParams& P = AIParams::get();
        if(P.swordsPerBrewery <= 0)
            return 0;
        constexpr int kMaxExtraBreweries = 3;
        const int withoutBeer = stock(GoodType::Sword) - stock(GoodType::Beer);
        return std::clamp(withoutBeer / P.swordsPerBrewery, 0, kMaxExtraBreweries);
    };
    auto breweriesForArmories = [&]() {
        return productivePct(BuildingType::Armory) / std::max(1, AIParams::get().armoryPctPerBrewery)
               + breweriesForSwords();
    };
    auto plannedBreweries = [&]() {
        if(total(BuildingType::Armory) == 0 || tooEarly)
            return 0;
        return std::max(1, breweriesForArmories());
    };
    auto plannedDonkeyBreeders = [&]() {
        int n = total(BuildingType::DonkeyBreeder);
        // Ohne freien Esel kann ein Verbündeter nichts bekommen. Alle anderen tragen auf den Straßen
        if(tradeNeedsDonkeys_)
            n = std::max(n, 1);
        if(total(BuildingType::Mill) == 0 || total(BuildingType::Bakery) == 0 || tooEarly)
            return n;
        if(ggs.isEnabled(AddonId::MANUAL_ROAD_ENLARGEMENT))
            n = std::max(n, mil >= 16 ? 2 : 1);
        else if(stock(GoodType::Grain) >= 25)
            n = std::max(n, 1);
        return std::max(n, wantedDonkeyBreeders());
    };

    switch(bt)
    {
        // ====== HOLZ-KETTE (Treiber: HolzfÃ¤ller; Brettbedarf wÃ¤chst mit mil) ======
        // VerhÃ¤ltnis FÃ¶rster:HolzfÃ¤ller:SÃ¤ge = 1:1:~Â½ (Wald nachhaltig, SÃ¤ge schnell).
        // Kalibriert an Engine-Arbeitszeiten (JOB_CONSTS): FÃ¶rster-Zyklus ~370,
        // HolzfÃ¤ller ~937 -> 1 FÃ¶rster versorgt ~2 HolzfÃ¤ller. SÃ¤ge (Zimmermann)
        // ~575 -> ~1 SÃ¤ge je 2 HolzfÃ¤ller.
        // Holzfäller = Treiber. Auf normalen Karten zusätzlich KARTEN-SKALIERT: bis
        // woodUnits_ Einheiten (je 2 Holzfäller) hochziehen, begrenzt durch die real
        // verfügbare Waldfläche (surveyWoodResources). Der Militär-Term (2+mil/2)
        // bleibt die Untergrenze (Brettbedarf des Bauens). Sehr kleine Karten bleiben
        // genügsam (Wege-Durchsatz ist dort der Engpass, s. ITERATION-BEFUNDE).
        // woodChainScaling=0 -> altes Verhalten (für A/B-Messung der Karten-Skalierung).
        case BuildingType::Woodcutter:
            if(AIParams::get().woodChainScaling == 0 || smallMap_)
                return 2 + mil / 2;
            return std::max(2 + mil / 2, 2 * woodUnits_);
        // 1 Förster je 2 bis 3 Holzfäller (Nutzer-Vorgabe, s. auch hasEnoughWoodcutters).
        // Durch die verfügbare Pflanzfläche begrenzt.
        case BuildingType::Forester:
            if(wc <= 0 || lacksSpotForFirstSawmill())
                return 0;
            if(AIParams::get().woodChainScaling == 0 || smallMap_)
                return std::max(1, (wc + 2) / 3);
            return std::min(foresterSpots_, static_cast<int>(helpers::divCeil(
                                              wc, std::max(1, AIParams::get().woodcuttersPerForester))));
        case BuildingType::Sawmill: return std::max(1, (wc + 1) / 2); // 1 SÃ¤ge : 2 HolzfÃ¤ller

        case BuildingType::Quarry: // Steine (Platzierung an Steinvorkommen gebunden)
        {
            const int wanted = 2 + mil / 3;
            // Steinmetz und Bergmann brauchen beide eine Spitzhacke: Fehlen Bergleute, gehen neue
            // Spitzhacken in den Bergbau, solange genug Steinbrüche laufen.
            const int enough = AIParams::get().quarriesBeforeMines;
            if(enough > 0 && mines && total(bt) >= enough
               && staffableCount(BuildingType::CoalMine) < wantedCount(BuildingType::CoalMine))
                return std::min(wanted, withoutExtra(bt));
            return wanted;
        }

        // ====== NAHRUNG / GETREIDE (Wurzel: Farm) ======
        case BuildingType::Farm:
            return 1 + mil / 3 + plannedBreweries() + plannedDonkeyBreeders() + profile_.extraFarms
                   + addonGrainConsumers();
        case BuildingType::Mill:
            return std::max(total(BuildingType::Farm) > 0 ? 1 : 0, withoutExtra(BuildingType::Farm) / 2);
        case BuildingType::Bakery:
            return withoutExtra(BuildingType::Mill); // 1 BÃ¤cker je MÃ¼hle
        // Brauerei: Bierbedarf wÃ¤chst mit MilitÃ¤r (Soldaten); Getreide-Angebot
        // (HÃ¶fe = 1+mil/3) skaliert ebenfalls mit mil -> konsistent.
        case BuildingType::Brewery:
        {
            // Breweries compete directly with bread for grain. Beer demand comes
            // from soldier production, so cap breweries by actually productive
            // armories (armoryPctPerBrewery). The first
            // armory gets one brewery as soon as farm + well exist, avoiding a
            // beer deadlock before the armory can recruit soldiers.
            // Der Brunnen kommt danach, direkt neben die Brauerei
            if(total(BuildingType::Armory) == 0 || total(BuildingType::Farm) == 0
               || (total(BuildingType::Well) == 0 && AIParams::get().wellsAtConsumers == 0))
                return 0;
            const int farmProductivity = productivePct(BuildingType::Farm);
            int grainLimited = farmProductivity / std::max(1, AIParams::get().farmPctPerBrewery);
            // Ein Soldat mehr ist mehr wert als das Brot aus demselben Getreide
            if(AIParams::get().beerForSwords != 0)
                grainLimited = std::max(grainLimited, 1 + breweriesForSwords());
            return std::max(1, std::min(grainLimited, breweriesForArmories()));
        }
        case BuildingType::Well:
        {
            const int waterConsumers = withoutExtra(BuildingType::Bakery)
                                       + std::max(total(BuildingType::Brewery), plannedBreweries())
                                       + plannedDonkeyBreeders() + addonWaterConsumers();
            // Schon vor dem ersten Abnehmer: Wartet der Brunnen auf die Bäckerei, bleibt die KI anfangs zurück
            if(AIParams::get().wellsAtConsumers != 0)
                return total(BuildingType::Farm) > 0 || mines || countWaterConsumers() > 0 ?
                         wantedWells(waterConsumers) :
                         0;
            return (total(BuildingType::Farm) > 0 || mines) ?
                     std::max(1, AIParams::get().wellPlan != 0 ? waterConsumers : (waterConsumers + 1) / 2) :
                     0;
        }
        case BuildingType::Fishery: return 1 + mil / 5 + (mines ? 1 : 0) + ((mines && foodStock == 0) ? 1 : 0);
        case BuildingType::Hunter:
            return 1 + AIParams::get().extraHunters + mil / std::max(1, AIParams::get().hunterMilDiv); // Basis-Nahrung

        // ====== METALL-KETTE: ALLES an den Zulieferer koppeln, NICHT an mil! ======
        // (FrÃ¼her skalierten Schlosserei/Schmiede mit mil -> 10 Schmieden bei 2
        // Schmelzen. Jetzt: Verbraucher ~ Anzahl Schmelzen = Eisenbarren-Angebot.)
        // Minen skalieren mit dem BEDARF (Territorium/MilitÃ¤r) â€“ begrenzt durch die
        // gefundenen Erzvorkommen (Platzierung + AufklÃ¤rung) und die Nahrung (mehr
        // Nahrung -> mehr Bergarbeiter). Nicht mehr fest bei 2!
        case BuildingType::CoalMine:
        case BuildingType::IronMine:
        case BuildingType::GoldMine:
        {
            if(AIParams::get().miningPlan != 0)
            {
                // Schmelze, Schmiede und Münzprägerei brauchen je eine Kohle: Für jedes
                // Eisenbergwerk sind also zwei Kohlebergwerke nötig, je Goldbergwerk eins.
                // mineableSpots zählt nur freie Plätze, die bestehenden kommen dazu.
                // Liegt genug Kohle auf Lager, zählt nur noch das Erz.
                constexpr int kEnoughCoal = 40;
                int coalReserve = kEnoughCoal;
                // Bis neues Land mit Kohle erobert ist und dort ein Bergwerk fördert, vergeht viel Zeit
                if(hasEnemyOnlyBySea())
                {
                    const int coalUsers = total(BuildingType::Ironsmelter) + total(BuildingType::Armory);
                    coalReserve = std::max(coalReserve, AIParams::get().coalPerUser * coalUsers);
                }
                const bool enoughCoal = usableCoal() >= coalReserve;
                const int ironWanted = 1 + mil / 6 + profile_.extraOreMines;
                if(bt == BuildingType::CoalMine)
                {
                    if(enoughCoal)
                        return withoutExtra(bt);
                    // Ohne Eisenerz bindet jede weitere Kohle nur Bergleute und Nahrung
                    int ironMines = ironWanted;
                    if(AIParams::get().coalForReachableIron != 0)
                        ironMines =
                          std::min(ironWanted, total(BuildingType::IronMine) + mineableSpots(AIResource::Ironore));
                    constexpr int kMinCoalMines = 2;
                    return std::min(std::max(kMinCoalMines, 2 * ironMines + total(BuildingType::GoldMine)),
                                    total(bt) + mineableSpots(AIResource::Coal));
                }
                if(bt == BuildingType::IronMine)
                {
                    const int coalLimited =
                      enoughCoal ? ironWanted : std::max(1, (total(BuildingType::CoalMine) + 1) / 2);
                    return std::min({ironWanted, coalLimited, total(bt) + mineableSpots(AIResource::Ironore)});
                }
                // Ohne Münzprägerei läge das Gold nur herum, die Bretter fehlten aber den Militärgebäuden
                if(AIParams::get().nextGoldAfterMint != 0 && total(BuildingType::Mint) == 0)
                    return std::min(1, total(bt) + mineableSpots(AIResource::Gold));
                return std::min(1 + mil / 15 + profile_.extraGoldMines + goldMinesForPrivates(),
                                total(bt) + mineableSpots(AIResource::Gold));
            }
            if(bt == BuildingType::CoalMine)
                return std::min(2 + mil / 4 + profile_.extraOreMines, mineableSpots(AIResource::Coal));
            if(bt == BuildingType::IronMine)
                // Eisen NICHT Ã¼ber die Kohle hinaus: Eisenerz ist ohne Kohle zum
                // Schmelzen nutzlos, und Kohle versorgt zusÃ¤tzlich die Schmiede.
                return std::min({2 + mil / 4 + profile_.extraOreMines, total(BuildingType::CoalMine),
                                 mineableSpots(AIResource::Ironore)});
            return std::min(1 + mil / 12 + profile_.extraGoldMines, mineableSpots(AIResource::Gold));
        }
        case BuildingType::GraniteMine:
        {
            constexpr int kEnoughStones = 40;
            if(AIParams::get().graniteMines == 0 || stock(GoodType::Stones) >= kEnoughStones
               || total(BuildingType::CoalMine) == 0 || total(BuildingType::Quarry) >= 1 + mil / 6)
                return total(bt);
            return std::min(1 + mil / 15, total(bt) + mineableSpots(AIResource::Granite));
        }
        // Schmelze braucht Eisenerz UND Kohle -> durch das knappere begrenzt
        // (Mind. 1, solange Eisen da ist: lÃ¤uft notfalls auf HQ-Kohlevorrat).
        case BuildingType::Ironsmelter:
        {
            constexpr int kStoredOre = 10;
            // Bleiben Erz und Kohle liegen, schmelzen zu wenige daran
            const bool hasUnusedOre = std::min(stock(GoodType::IronOre), usableCoal()) >= kUnusedOreStock;
            const int forUnusedOre = hasUnusedOre && countSites(bt) == 0 ? countBuildings(bt) + 1 : 0;
            if(total(BuildingType::IronMine) > 0)
                return std::max({1, std::min(total(BuildingType::IronMine), total(BuildingType::CoalMine)),
                                 std::min(forUnusedOre, total(BuildingType::IronMine) + 1)});
            // Das Erz aus dem Hauptquartier reicht für die ersten Waffen
            return countBuildings(BuildingType::Temple) > 0
                   || (stock(GoodType::IronOre) >= kStoredOre && total(BuildingType::CoalMine) > 0);
        }
        // Eisenbarren-Verbraucher an die SCHMELZEN koppeln (nicht an mil!), aber
        // beide Linien (Werkzeug + Waffen) mit je mind. 1 vertreten, sobald Eisen
        // flieÃŸt. So bleibt es im VerhÃ¤ltnis (~1 Verbraucher je Schmelze) statt
        // 10 Schmieden bei 2 Schmelzen.
        case BuildingType::Metalworks: // Schlosserei (Werkzeug)
        {
            const int pressure = totalToolPressure() + (collectsTools() ? 1 : 0);
            const int smelters = total(BuildingType::Ironsmelter);
            if(pressure <= 0 || (smelters == 0 && stock(GoodType::Iron) < 8))
                return 0;
            int ironLimited = smelters > 0 ? std::max(1, (smelters + 1) / 2) : 1;
            // Solange es keine Schmieden gibt, geht alles Eisen in Werkzeuge
            if(earlyMetalworks > 0)
                ironLimited = std::clamp(smelters, 1, earlyMetalworks);
            int queueLimited = pressure >= 8 ? 1 + (pressure - 8) / 8 : 1;
            if(AIParams::get().toolPlan != 0)
                queueLimited = pressure >= 4 ? std::max(AIParams::get().maxMetalworks, earlyMetalworks) : 1;
            return std::min(ironLimited, queueLimited);
        }
        case BuildingType::Armory: // Waffenschmiede
        {
            const int smelters = total(BuildingType::Ironsmelter);
            if(smelters == 0)
                return 0;
            int wanted = std::max(1, smelters * static_cast<int>(profile_.armoriesPer100Smelters) / 100);
            // Mit halben Kosten macht eine Schmiede aus einem Eisen Schwert und Schild, für
            // dieselbe Menge Eisen braucht es doppelt so viele.
            if(AIParams::get().armoryIronPlan != 0 && ggs.isEnabled(AddonId::HALF_COST_MIL_EQUIP))
                wanted = std::max(wanted, smelters * 2 * static_cast<int>(profile_.armoriesPer100Smelters) / 100);
            // Bleibt Eisen liegen, schmieden zu wenige daran.
            constexpr int kUnusedIron = 20;
            if(AIParams::get().miningPlan != 0 && stock(GoodType::Iron) >= kUnusedIron && countSites(bt) == 0)
                wanted = std::max(wanted, std::min(smelters, countBuildings(bt) + 1));
            return std::max(wanted, countBuildings(bt) + armoriesForUnusedIron());
        }
        case BuildingType::Mint:
        {
            const int goldMines = total(BuildingType::GoldMine);
            if(goldMines == 0 && countBuildings(BuildingType::Temple) > 0)
                return stock(GoodType::Gold) > 0 ? 1 : withoutExtra(bt);
            if(AIParams::get().miningPlan == 0)
                return std::min(1, goldMines);
            // Ein gut versorgtes Goldbergwerk lastet eine Münzprägerei aus, mehr als Bergwerke gibt es nie.
            const AIParams& P = AIParams::get();
            const int wanted = P.mintPerGoldMine != 0 ? goldMines : (goldMines + 1) / 2;
            // Sind die vorhandenen nicht ausgelastet, fehlt Kohle. Eine weitere kostet nur einen Schmelztiegel.
            constexpr int kMinMints = 2;
            int productivity = 0;
            for(const nobUsual* mint : aii.getBuildings(bt))
                productivity += mint->getProductivity();
            if(countBuildings(bt) >= kMinMints && productivity < countBuildings(bt) * P.mintMinPct)
                return std::min(wanted, countBuildings(bt));
            return wanted;
        }
        // Eselzucht: Esel beschleunigen den Warentransport auf stark genutzten
        // Wegen (EselstraÃŸen). In der Regel genÃ¼gt EINE; bei groÃŸem Reich (viel
        // FlÃ¤che ~ viele MilitÃ¤rgebÃ¤ude) sind ZWEI ok. Erst wenn die Nahrungskette
        // steht (genug Getreide-HÃ¶fe + MÃ¼hle + BÃ¤cker), sonst hungert die Nahrung.
        case BuildingType::DonkeyBreeder:
        {
            // Esel beschleunigen den Transport, VERBRAUCHEN aber Getreide. Erst,
            // wenn die Nahrungskette steht (MÃ¼hle+BÃ¤cker).
            if(total(BuildingType::Mill) == 0 || total(BuildingType::Bakery) == 0)
                return 0;
            // Hat der Spieler das Addon "Wege manuell aufwerten" gewÃ¤hlt, will er die
            // ESEL-STRATEGIE (EselstraÃŸen) -> Eselzucht bauen. 1 reicht meist; bei
            // groÃŸem Reich (viel FlÃ¤che ~ viele MilitÃ¤rgebÃ¤ude) 2.
            if(ggs.isEnabled(AddonId::MANUAL_ROAD_ENLARGEMENT))
                return std::max(mil >= 16 ? 2 : 1, wantedDonkeyBreeders());
            // Sonst nur bei echtem Getreide-ÃœBERSCHUSS (sonst nimmt der Esel der
            // Nahrung -> Soldaten das Getreide weg; im Self-play klar schlechter).
            return std::max(stock(GoodType::Grain) >= 25 ? 1 : 0, wantedDonkeyBreeders());
        }
        // Vorgeschobene LagerhÃ¤user als zusÃ¤tzliche Netz-Knoten: verkÃ¼rzen die
        // Wege zu entfernten BauplÃ¤tzen und entlasten das Ã¼berlastete HQ-Netz
        // (Tipp: "LagerhÃ¤user in bestimmtem Abstand gegen Wege-EngpÃ¤sse").
        case BuildingType::Storehouse:
        {
            const int stores = static_cast<int>(aii.getStorehouses().size());
            const int blds = mil + numEconomy();
            if(stores < 2 && ((mil >= 10 && blds >= 26) || mil >= 14))
                return 1;
            if(stores < 3 && ((mil >= 18 && blds >= 42) || mil >= 24))
                return 1;
            if(stores < 4 && ((mil >= 28 && blds >= 62) || mil >= 36))
                return 1;
            const int perStorehouse = AIParams::get().buildingsPerStorehouse;
            if(perStorehouse > 0 && stores < blds / perStorehouse + 1)
                return 1;
            return 0;
        }
        default: return addonCount(bt);
    }
}

// ===========================================================================
// Platzierung & Wegenetz
// ===========================================================================
bool AdvancedAIPlayer::buildBuilding(BuildingType bt)
{
    // Vorgeschobenes Lagerhaus: bewusst WEIT weg vom bestehenden Netz (nahe
    // einem Grenz-MilitÃ¤rgebÃ¤ude) als neuer Knoten. Nur MilitÃ¤rzentren, und der
    // Platz muss deutlich von vorhandenen Lagern entfernt liegen.
    if(bt == BuildingType::Storehouse)
    {
        std::vector<MapPoint> centers;
        for(const nobMilitary* mb : aii.getMilitaryBuildings())
            centers.push_back(mb->getPos());
        for(const BuildingType bldType : helpers::enumRange<BuildingType>())
        {
            if(!BuildingProperties::isUsual(bldType))
                continue;
            for(const nobUsual* bld : aii.getBuildings(bldType))
                centers.push_back(bld->getPos());
        }
        for(const noBuildingSite* site : aii.getBuildingSites())
        {
            const BuildingType siteType = site->getBuildingType();
            if(siteType != BuildingType::Storehouse && siteType != BuildingType::HarborBuilding)
                centers.push_back(site->getPos());
        }
        if(centers.empty())
            return false;
        return placeNear(bt, centers, 18);
    }

    // RÃ„UMLICHE NÃ„HE: nachgelagerte GebÃ¤ude bevorzugt NAHE ihrer Vorstufe bauen
    // (SÃ¤ge an HolzfÃ¤ller, Schmelze an Erz-/Kohlemine, Schlosserei/Schmiede an
    // Schmelze, MÃ¼hle an Farm, BÃ¤cker an MÃ¼hle ...). Das hÃ¤lt die Wege der
    // direkt aufeinanderfolgenden Linien kurz.
    std::vector<MapPoint> centers;
    const bool givesTrees = bt == BuildingType::Woodcutter || bt == BuildingType::Forester;
    // Bei knappem Holz zählt nur noch, wo Bäume stehen oder Platz zum Pflanzen ist, auch fern der alten Hütten.
    // Sonst sind die kurzen Wege der alten Platzwahl mehr wert
    const bool searchForWood = AIParams::get().woodPlan != 0 && givesTrees && isWoodScarce();
    if(!searchForWood)
    {
        for(BuildingType sup : supplierTypes(bt))
            for(const nobUsual* u : aii.getBuildings(sup))
                centers.push_back(u->getPos());
        if(bt == BuildingType::Well && AIParams::get().wellsAtConsumers != 0)
            centers = wellCenters();
    }

    // Keine Vorstufe vorhanden (oder GebÃ¤ude ohne Vorstufe) -> um Lager und
    // MilitÃ¤rgebÃ¤ude herum suchen (deren Territorium reicht zu Wald/Bergen).
    if(centers.empty())
    {
        centers = warehousePositions();
        for(const nobMilitary* mb : aii.getMilitaryBuildings())
            centers.push_back(mb->getPos());
    }
    rankByWood_ = searchForWood;
    bool placed = placeNear(bt, centers, kSearchRadius);
    if(!placed && !searchForWood && givesTrees && AIParams::get().woodPlan != 0)
    {
        centers = warehousePositions();
        for(const nobMilitary* mb : aii.getMilitaryBuildings())
            centers.push_back(mb->getPos());
        rankByWood_ = true;
        placed = placeNear(bt, centers, kSearchRadius);
    }
    rankByWood_ = false;
    // Ohne das erste seiner Art steht alles still, dann sind lange Wege besser als gar keines
    if(!placed && !givesTrees && total(bt) == 0 && !supplierTypes(bt).empty())
    {
        centers = warehousePositions();
        for(const nobMilitary* mb : aii.getMilitaryBuildings())
            centers.push_back(mb->getPos());
        placed = placeNear(bt, centers, kSearchRadius);
    }
    if(!placed && chainOf(bt).size == BuildingQuality::House)
        missingHouseSpotGF_ = currentGF_;
    if(!placed && bt == BuildingType::Farm)
        missingFarmSpotGF_ = currentGF_;
    if(!placed && bt == BuildingType::Sawmill)
        missingSawmillSpotGF_ = currentGF_;
    return placed;
}

// Zulieferer-Typen (Vorstufe) je ProduktionsgebÃ¤ude â€“ fÃ¼r rÃ¤umliche NÃ¤he.
std::vector<BuildingType> AdvancedAIPlayer::supplierTypes(BuildingType bt) const
{
    using B = BuildingType;
    switch(bt)
    {
        // HolzfÃ¤ller in NÃ„CHSTE NÃ„HE der FÃ¶rster (nur dort werden BÃ¤ume nachgepflanzt
        // -> nachhaltig). 2-3 HolzfÃ¤ller scharen sich so um jeden FÃ¶rster.
        case B::Woodcutter: return {B::Forester};
        case B::Sawmill:  // Bretter <- Holz
        case B::Forester: // pflanzt, wo gefÃ¤llt wird
            return {B::Woodcutter};
        case B::Ironsmelter: return {B::IronMine, B::CoalMine}; // Barren <- Erz + Kohle
        case B::Metalworks:                                     // Werkzeug <- Barren
        case B::Armory:                                         // Waffen  <- Barren
            return {B::Ironsmelter};
        case B::Mill:          // Mehl   <- Getreide
        case B::Brewery:       // Bier   <- Getreide
        case B::PigFarm:       // Schwein<- Getreide
        case B::DonkeyBreeder: // Esel   <- Getreide
            return {B::Farm};
        case B::Bakery: return {B::Mill};                // Brot   <- Mehl
        case B::Mint: return {B::GoldMine};              // MÃ¼nzen <- Gold
        case B::Slaughterhouse: return {B::PigFarm};     // Fleisch<- Schwein
        case B::Skinner: return {B::PigFarm, B::Hunter}; // Felle <- Schwein, erlegtes Wild
        case B::Tannery: return {B::Skinner};
        case B::LeatherWorks: return {B::Tannery};
        case B::Winery: return {B::Vineyard};
        case B::Temple: return {B::Winery};
        default: return {}; // Quelle/keine Vorstufe
    }
}

// Sucht in 'centers' (jeweils bis 'radius') den besten Bauplatz fÃ¼r 'bt'.
bool AdvancedAIPlayer::placeNear(BuildingType bt, const std::vector<MapPoint>& centers, unsigned radius,
                                 unsigned minDistToWarehouse)
{
    if(!aii.canBuildBuildingtype(bt))
        return false;

    const ChainInfo& ci = chainOf(bt);
    // Auch Katapulte dienen dem Angriff
    const bool isMilitary = BuildingProperties::isMilitary(bt) || bt == BuildingType::Catapult;
    const bool canSupplyOverseas = isMilitary || !hasEnoughSitesOverseas();
    if(!isMilitary && !ci.isMine)
        reserveMilitarySpots();
    const bool mayUseMilitarySpot =
      (bt == BuildingType::Mint && isFirstMintUrgent()) || (bt == BuildingType::Brewery && isFirstBreweryUrgent());

    // Alle geeigneten BauplÃ¤tze sammeln (nicht nur den besten), nach Score
    // sortieren und der Reihe nach versuchen, bis die StraÃŸenanbindung klappt.
    // (Der beste Platz ist oft nicht anbindbar -> sonst scheitert die Platzierung.)
    std::vector<std::pair<int, MapPoint>> cands;
    // Die Suchgebiete überlappen stark. Jeden Platz nur einmal bewerten, und zwar vom
    // nächsten Zentrum aus (das ergibt immer die beste Wertung).
    struct Spot
    {
        MapPoint pt, center;
        unsigned dist;
    };
    std::vector<Spot> spots;
    std::vector<int> spotIdx(static_cast<std::size_t>(gwb.getWidth()) * gwb.getHeight(), -1);
    for(MapPoint center : centers)
    {
        for(MapPoint pt : collectPoints(center, radius))
        {
            if(!aii.isOwnTerritory(pt))
                continue;
            const unsigned dist = gwb.calcDistance(pt, center);
            int& idx = spotIdx[gwb.getIdx(pt)];
            if(idx < 0)
            {
                idx = static_cast<int>(spots.size());
                spots.push_back({pt, center, dist});
            } else if(dist < spots[idx].dist)
            {
                spots[idx].center = center;
                spots[idx].dist = dist;
            }
        }
    }
    for(const Spot& spot : spots)
    {
        const MapPoint pt = spot.pt;
        if(!canUseBq(aii.getBuildingQuality(pt), ci.size) || isCutOff(gwb.getNeighbour(pt, Direction::SouthEast)))
            continue;
        if(!canSupplyOverseas && !onSameLand(pt, startPositions_[playerId]))
            continue;
        if(isNearPendingSite(pt) || isReservedForHarbor(bt, pt) || !placementAllowed(bt, pt)
           || (!isMilitary
               && (isVacatedForMilitary(pt) || (!ci.isMine && !mayUseMilitarySpot && isReservedForMilitary(pt))))
           || (bt == BuildingType::Forester && (isNearClearing(pt) || isNearBlockingTree(pt) || isNearWayClearer(pt))))
            continue; // typ-spezifischer Freiraum/Abstand (z.B. Bauernhof)
        if(minDistToWarehouse > 0)
        {
            unsigned dWh = UINT_MAX;
            for(const nobBaseWarehouse* wh : aii.getStorehouses())
                dWh = std::min(dWh, gwb.calcDistance(pt, wh->getPos()));
            if(dWh < minDistToWarehouse)
                continue; // zu nah am bestehenden Netz -> kein neuer Knoten
        }
        const int score = scorePlacement(bt, pt, spot.center);
        if(score == INT_MIN)
            continue; // Ressource fehlt (nur Minen)
        cands.emplace_back(score, pt);
    }
    if(std::getenv("RTTR_AI_DEBUG"))
    {
        static int dn = 0;
        if(dn < 100)
        {
            ++dn;
            std::cerr << "[placeNear] bt=" << static_cast<int>(bt) << " centers=" << centers.size()
                      << " cands=" << cands.size() << "\n";
        }
    }
    if(cands.empty())
        return false;
    sortCandidates(cands, std::greater<>());
    int tries = 0;
    for(const auto& c : cands)
    {
        if(placeAt(bt, c.second))
            return true;
        if(++tries >= 15) // genÃ¼gend Versuche, aber begrenzt
            break;
    }
    return false;
}

int AdvancedAIPlayer::scorePlacement(BuildingType bt, MapPoint pt, MapPoint center) const
{
    if(bt == BuildingType::Storehouse)
        return scoreStorehousePlacement(pt);

    const ChainInfo& ci = chainOf(bt);
    const int dist = static_cast<int>(gwb.calcDistance(pt, center));

    const AIParams& P = AIParams::get();
    if(P.woodPlan != 0 && (bt == BuildingType::Woodcutter || bt == BuildingType::Forester))
    {
        // Ein Baum mehr ist zwei Schritte Weg wert
        constexpr int kMinWoodValue = 2;
        constexpr int kEnoughWood = 50;
        const int value = bt == BuildingType::Woodcutter ? woodcutterValue(pt) : foresterValue(pt);
        if(value < kMinWoodValue)
            return INT_MIN;
        if(rankByWood_)
            return 2 * std::min(value, kEnoughWood) + (P.placeDistanceBase - dist);
    }
    if(ci.hasResource)
    {
        // OberflÃ¤chen-Rohstoffe (Steine, Fisch) liegen NEBEN dem Bauplatz, nicht
        // darauf -> Umkreis-Summe (calcResourceValue) statt Wert am Bauplatz.
        // Minen brauchen das Erz GENAU am Platz (senkrecht abbauen) -> Wert am Platz.
        if(ci.isMine && P.miningPlan != 0)
        {
            const int ore = minableOre(bt, pt);
            // Ohne Bergwerk ist auch ein Rest besser als eine Schmiede ohne Eisen
            const int minOre = total(bt) == 0 && P.minOreWithoutMine > 0 ? P.minOreWithoutMine : kMinOre;
            return ore < minOre ? INT_MIN : 2 * ore + (P.placeDistanceBase - dist);
        }
        const bool surfaceDeposit = (ci.resource == AIResource::Stones || ci.resource == AIResource::Fish);
        // Plantspace per Umkreis fÃ¼r den BAUERNHOF (misst echte FeldflÃ¤che ringsum).
        const bool areaResource = surfaceDeposit || (ci.resource == AIResource::Plantspace && bt == BuildingType::Farm);
        int rating = areaResource ? aii.calcResourceValue(pt, ci.resource) : aii.getResourceRating(pt, ci.resource);
        if(bt == BuildingType::Farm && P.farmsBesideRoads != 0)
        {
            for(const MapPoint field : collectPoints(pt, nofFarmhand::getWorkRadius(ggs, Job::Farmer)))
                if(gwb.isOnRoad(field))
                    rating -= std::max(0, aii.getResourceRating(field, ci.resource));
        }
        if((ci.isMine || surfaceDeposit) && rating <= 0)
            return INT_MIN;
        if(bt == BuildingType::Farm && rating < 12)
            return INT_MIN; // zu wenig PflanzflÃ¤che im Arbeitsradius -> unproduktiv
        const bool helpsForester = bt == BuildingType::Woodcutter && isNearLonelyForester(pt);
        const bool clearsHarborSpot =
          bt == BuildingType::Quarry && P.quarryAtHarborSpot != 0 && quarryClearsHarborSpot(pt);
        constexpr int kHarborSpotBonus = 100000; // mehr als jedes Steinvorkommen
        return rating * P.placeResourceWeight + (P.placeDistanceBase - dist) + (clearsHarborSpot ? kHarborSpotBonus : 0)
               + (helpsForester ? P.woodcutterAtForester : 0);
    }
    // sonst: mÃ¶glichst nah am Lager (kurze Wege, weniger TrÃ¤ger)
    return P.placeDistanceBase - dist;
}

int AdvancedAIPlayer::minableOre(BuildingType bt, MapPoint pt) const
{
    std::vector<MapPoint> neighbours; // Bergwerke, deren Abbaugebiet sich überschneidet
    const auto addNeighbour = [&](MapPoint pos) {
        if(gwb.calcDistance(pt, pos) <= 2 * MINER_RADIUS)
            neighbours.push_back(pos);
    };
    for(const nobUsual* mine : aii.getBuildings(bt))
        addNeighbour(mine->getPos());
    for(const noBuildingSite* site : aii.getBuildingSites())
        if(site->getBuildingType() == bt)
            addNeighbour(site->getPos());

    const AIResource res = chainOf(bt).resource;
    double ore = 0;
    for(const MapPoint cur : collectPoints(pt, MINER_RADIUS))
    {
        if(aii.getResourceRating(cur, res) <= 0)
            continue;
        const auto sharing = std::count_if(neighbours.begin(), neighbours.end(),
                                           [&](MapPoint pos) { return gwb.calcDistance(cur, pos) <= MINER_RADIUS; });
        ore += static_cast<double>(gwb.getNode(cur).resources.getAmount()) / (1 + sharing);
    }
    return static_cast<int>(ore);
}

int AdvancedAIPlayer::countNearbyBuildings(MapPoint pt, unsigned radius) const
{
    int n = 0;
    for(const BuildingType bt : helpers::enumRange<BuildingType>())
    {
        if(!BuildingProperties::isUsual(bt))
            continue;
        for(const nobUsual* bld : aii.getBuildings(bt))
            if(gwb.calcDistance(pt, bld->getPos()) <= radius)
                ++n;
    }
    for(const nobMilitary* mb : aii.getMilitaryBuildings())
        if(gwb.calcDistance(pt, mb->getPos()) <= radius)
            ++n;
    for(const noBuildingSite* site : aii.getBuildingSites())
    {
        const BuildingType bt = site->getBuildingType();
        if(bt == BuildingType::Storehouse || bt == BuildingType::HarborBuilding)
            continue;
        if(gwb.calcDistance(pt, site->getPos()) <= radius)
            ++n;
    }
    return n;
}

int AdvancedAIPlayer::countNearbyOwnTerritory(MapPoint pt, unsigned radius) const
{
    int n = 0;
    for(MapPoint p : collectPoints(pt, radius))
        if(aii.isOwnTerritory(p))
            ++n;
    return n;
}

unsigned AdvancedAIPlayer::estimateWarehouseRoadDistance(MapPoint bldPos) const
{
    const MapPoint bldFlag = gwb.getNeighbour(bldPos, Direction::SouthEast);
    std::vector<Direction> route;
    MapPoint target = MapPoint::invalid();
    bool junction = false;
    if(!planConnection(bldFlag, route, &target, &junction) || !target.isValid())
        return std::numeric_limits<unsigned>::max();

    auto nearestWarehouseFlagDistance = [&](const noFlag& fromFlag) {
        unsigned best = std::numeric_limits<unsigned>::max();
        for(const nobBaseWarehouse* wh : aii.getStorehouses())
        {
            const auto* whFlag = gwb.getSpecObj<noFlag>(gwb.getNeighbour(wh->getPos(), Direction::SouthEast));
            if(!whFlag)
                continue;
            unsigned dist = 0;
            if(&fromFlag == whFlag)
                dist = 0;
            else if(!aii.findPathOnRoads(fromFlag, *whFlag, &dist))
                continue;
            best = std::min(best, dist);
        }
        return best;
    };

    unsigned rest = std::numeric_limits<unsigned>::max();
    if(const auto* targetFlag = gwb.getSpecObj<noFlag>(target))
    {
        if(targetFlag->getPlayer() == playerId)
            rest = nearestWarehouseFlagDistance(*targetFlag);
    } else if(junction)
    {
        for(MapPoint pt : collectPoints(target, 10))
        {
            const auto* flag = gwb.getSpecObj<noFlag>(pt);
            if(!flag || flag->getPlayer() != playerId)
                continue;
            const unsigned flagRest = nearestWarehouseFlagDistance(*flag);
            if(flagRest == std::numeric_limits<unsigned>::max())
                continue;
            rest = std::min(rest, flagRest + gwb.calcDistance(target, pt));
        }
    }

    if(rest == std::numeric_limits<unsigned>::max())
        return rest;
    return static_cast<unsigned>(route.size()) + rest;
}

int AdvancedAIPlayer::scoreStorehousePlacement(MapPoint pt) const
{
    constexpr unsigned kMinWarehouseRoadDistance = 30;
    constexpr unsigned kMaxClusterWarehouseRoadDistance = 55;
    constexpr unsigned kMaxGapWarehouseRoadDistance = 85;
    constexpr int kIdealWarehouseRoadDistance = 42;

    const int nearBuildings = countNearbyBuildings(pt, 10);
    const int widerBuildings = countNearbyBuildings(pt, 16);
    unsigned nearestAir = std::numeric_limits<unsigned>::max();
    for(const nobBaseWarehouse* wh : aii.getStorehouses())
        nearestAir = std::min(nearestAir, gwb.calcDistance(pt, wh->getPos()));
    // Mitten im Stau entlastet auch ein Lager, das näher an den anderen liegt
    constexpr int kMinJammedFlags = 4;
    const int jammedFlags = AIParams::get().buildingsPerStorehouse > 0 ? countJammedFlags(pt, 10) : 0;
    const bool isJammed = jammedFlags >= kMinJammedFlags;
    if(nearestAir < (isJammed ? 12u : 20u))
        return INT_MIN;

    const unsigned roadDist = estimateWarehouseRoadDistance(pt);
    if(roadDist == std::numeric_limits<unsigned>::max()
       || roadDist < (isJammed ? kMinWarehouseRoadDistance / 2 : kMinWarehouseRoadDistance))
        return INT_MIN;
    if(isJammed)
        return 1000 + jammedFlags * 150 + nearBuildings * 50;

    const int dist = static_cast<int>(roadDist);
    const bool denseCluster =
      nearBuildings >= 5 && widerBuildings >= 10 && roadDist <= kMaxClusterWarehouseRoadDistance;
    const int territory = countNearbyOwnTerritory(pt, 18);
    const bool serviceGap = nearBuildings >= 2 && widerBuildings >= 4 && territory >= 150 && nearestAir >= 28
                            && roadDist <= kMaxGapWarehouseRoadDistance;
    if(!denseCluster && !serviceGap)
        return INT_MIN;

    if(serviceGap && !denseCluster)
    {
        const int gapScore =
          std::min(dist, static_cast<int>(kMaxGapWarehouseRoadDistance)) * 5 - std::max(0, dist - 65) * 8;
        return gapScore + territory * 3 + nearBuildings * 80 + widerBuildings * 18;
    }

    const int distanceScore = 260 - std::abs(dist - kIdealWarehouseRoadDistance) * 9;
    return distanceScore + nearBuildings * 115 + widerBuildings * 22;
}

int AdvancedAIPlayer::countForesterPlantSpots(MapPoint foresterPos, MapPoint blockedBuildingPos) const
{
    constexpr unsigned kForesterPlantRadius = 7;

    const bool hasBlockedBuilding = blockedBuildingPos.isValid();
    const MapPoint blockedFlag =
      hasBlockedBuilding ? gwb.getNeighbour(blockedBuildingPos, Direction::SouthEast) : MapPoint::invalid();

    int spots = 0;
    for(MapPoint pt : collectPoints(foresterPos, kForesterPlantRadius))
    {
        if(!aii.isOwnTerritory(pt))
            continue;
        if(hasBlockedBuilding && (pt == blockedBuildingPos || pt == blockedFlag))
            continue;
        if(aii.getResourceRating(pt, AIResource::Plantspace) > 0)
            ++spots;
    }
    return spots;
}

bool AdvancedAIPlayer::preservesForesterPlantReserve(MapPoint pt) const
{
    constexpr unsigned kForesterPlantRadius = 7;
    if(AIParams::get().woodPlan != 0)
    {
        // Das Haus, seine Nachbarn und die Flagge fallen als Pflanzplätze weg
        std::vector<MapPoint> lost = collectPoints(pt, 1);
        helpers::eraseIf(lost, [&](MapPoint n) { return !canPlantTree(n); });
        if(lost.empty())
            return true;
        const std::vector<MapPoint> foresters = positionsOf(BuildingType::Forester);
        return std::none_of(foresters.begin(), foresters.end(), [&](MapPoint forester) {
            if(gwb.calcDistance(pt, forester) > kForesterPlantRadius)
                return false;
            const int capacity = woodAreaOfForester(forester).capacity();
            return capacity >= AIParams::get().foresterMinCapacity
                   && capacity - static_cast<int>(lost.size()) < AIParams::get().foresterKeepCapacity;
        });
    }
    // Förstern wird mehr Platz zugestanden (Default 14 statt fix 10) -> nachhaltiger
    // Wald, weniger Leerlauf. Über AIParams::foresterPlantReserve tunebar.
    const int kMinForesterPlantSpots = std::max(1, AIParams::get().foresterPlantReserve);

    for(const nobUsual* forester : aii.getBuildings(BuildingType::Forester))
    {
        if(gwb.calcDistance(pt, forester->getPos()) <= kForesterPlantRadius
           && countForesterPlantSpots(forester->getPos(), pt) < kMinForesterPlantSpots)
            return false;
    }
    for(const noBuildingSite* site : aii.getBuildingSites())
    {
        if(site->getBuildingType() == BuildingType::Forester
           && gwb.calcDistance(pt, site->getPos()) <= kForesterPlantRadius
           && countForesterPlantSpots(site->getPos(), pt) < kMinForesterPlantSpots)
            return false;
    }
    return true;
}

bool AdvancedAIPlayer::placementAllowed(BuildingType bt, MapPoint pt) const
{
    // Ist ein GebÃ¤ude vom Typ t (fertig ODER Baustelle) im Radius rad?
    auto nearType = [&](BuildingType t, unsigned rad) {
        for(const nobUsual* u : aii.getBuildings(t))
            if(gwb.calcDistance(pt, u->getPos()) <= rad)
                return true;
        for(const noBuildingSite* bs : aii.getBuildingSites())
            if(bs->getBuildingType() == t && gwb.calcDistance(pt, bs->getPos()) <= rad)
                return true;
        return false;
    };

    // FELD-SCHUTZ: kein anderes GebÃ¤ude in den Arbeitsradius (2) eines Hofs setzen,
    // sonst werden die Felder zugebaut und der Hof unproduktiv.
    if(bt != BuildingType::Farm && nearType(BuildingType::Farm, 2))
        return false;
    if(nearType(BuildingType::Vineyard, 2))
        return false;
    // Der Holzfäller schafft dem Förster selbst wieder Platz
    if((AIParams::get().woodPlan == 0 || bt != BuildingType::Woodcutter) && !preservesForesterPlantReserve(pt))
        return false;

    switch(bt)
    {
        case BuildingType::Charburner:
        {
            constexpr int kMinSpots = 6;
            return !nearType(BuildingType::Forester, 6) && !nearType(BuildingType::Farm, 5)
                   && !nearType(BuildingType::Charburner, 6) && countCharburnerSpots(pt) >= kMinSpots;
        }
        case BuildingType::Vineyard:
        {
            // Reben stehen nie nebeneinander, von 12 Feldern ringsum ist also höchstens jedes zweite nutzbar
            constexpr int kMinSpots = 9;
            return !nearType(BuildingType::Forester, 6) && !nearType(BuildingType::Farm, 4)
                   && !nearType(BuildingType::Vineyard, 4) && countVineyardSpots(pt) >= kMinSpots;
        }
        case BuildingType::Farm:
        {
            // BauernhÃ¶fe bewirtschaften Felder im Radius 2 -> Abstand zu FÃ¶rstern
            // und anderen HÃ¶fen (Felder Ã¼berlappen sonst). Die FELDMENGE bewertet
            // scorePlacement Ã¼ber die Plantspace-Umkreissumme + Mindestschwelle.
            if(nearType(BuildingType::Forester, 6) || nearType(BuildingType::Farm, 5))
                return false;
            // NICHT in der NÃ¤he von HQ/LÃ¤gern: dort herrscht hoher Warenumschlag und
            // es wird Platz fÃ¼r Wege gebraucht; ein groÃŸer Hof wÃ¼rde das zubauen.
            // HÃ¶fe gehÃ¶ren ins freie Hinterland mit dauerhaft viel FeldflÃ¤che.
            for(const nobBaseWarehouse* wh : aii.getStorehouses())
                if(gwb.calcDistance(pt, wh->getPos()) <= 8)
                    return false;
            return true;
        }
        case BuildingType::Forester:
            // FÃ¶rster nicht direkt an BauernhÃ¶fe (Feld-/Baum-Konflikt) und nur mit
            // genug freier PflanzflÃ¤che ringsum (mehr Platz: foresterPlantReserve).
            if(AIParams::get().woodPlan != 0)
                return !nearType(BuildingType::Farm, 6) && hasEnoughWoodcutters(pt)
                       && woodAreaOfForester(pt).plantSpots >= AIParams::get().foresterMinSpots;
            return !nearType(BuildingType::Farm, 6)
                   && countForesterPlantSpots(pt, pt) >= std::max(1, AIParams::get().foresterPlantReserve);
        case BuildingType::Fishery:
        {
            // Fische regenerieren sich NICHT: keine neue FischerhÃ¼tte in NÃ¤he eines
            // bereits LEERGEFISCHTEN Ortes (bei ErschÃ¶pfung gemerkt). Bei aktivem
            // Addon "unerschÃ¶pfliche Fische" entfÃ¤llt die Sperre.
            // (KEINE generelle Fischerei-Abstandsregel: das wÃ¼rde auf fischreichen
            //  KÃ¼sten zu wenige HÃ¼tten bauen -> Nahrungsmangel; gemessen klar
            //  schlechter. Wo zu wenig Fisch ist, sperrt ohnehin scorePlacement.)
            constexpr unsigned kFisherR = 7; // = nofFarmhand::getWorkRadius(Fisher)
            if(gwb.getGGS().isEnabled(AddonId::INEXHAUSTIBLE_FISH))
                return true;
            for(const MapPoint& dp : depletedFishSpots_)
                if(gwb.calcDistance(pt, dp) <= kFisherR)
                    return false;
            return true;
        }
        case BuildingType::Hunter:
            // Ohne Wald kommt kein Wild nach
            return hasForestForGame(pt);
        case BuildingType::Shipyard:
            return !isKnownUnreachable(pt)
                   && (collectsBoats() || (isShipyardAtHarbor(pt) && isShoreInReachOfShipyard(pt)));
        default: return true;
    }
}

bool AdvancedAIPlayer::placeAt(BuildingType bt, MapPoint pt, bool immediate, unsigned roadRadius)
{
    // Ein verbauter Hafenplatz ist nicht zu ersetzen
    if(isReservedForHarbor(bt, pt))
        return false;
    constexpr unsigned kPassageRadius = 2;
    if(!BuildingProperties::isMilitary(bt) && helpers::containsIf(ownPassages_, [&](const MapPoint passage) {
           return gwb.calcDistance(pt, passage) <= kPassageRadius;
       }))
        return false;

    const MapPoint bldFlag = gwb.getNeighbour(pt, Direction::SouthEast);

    // 1) MACHBARKEIT prÃ¼fen: existiert Ã¼berhaupt eine sinnvolle Anbindung ans
    //    Netz? (Auswahl guter, anbindbarer PlÃ¤tze.)
    std::vector<Direction> probe;
    const BuildingType* newBuilding = AIParams::get().roadsAroundSites != 0 ? &bt : nullptr;
    constexpr unsigned kMaxWaitGF = 1000; // Meist findet sich bis dahin ein besserer Platz
    const bool roadOk =
      planConnection(bldFlag, probe, nullptr, nullptr, roadRadius, newBuilding)
      || (currentGF_ >= kMaxWaitGF
          && (needsSlowRoad(bldFlag) || (bt == BuildingType::CoalMine && needsSlowRoadToCoal()))
          && planConnection(bldFlag, probe, nullptr, nullptr, roadRadius, newBuilding, true))
      || (claimsHarborSpot(bt, pt)
          && planConnectionOverShipyardSpot(bldFlag, probe, nullptr, nullptr, roadRadius, newBuilding));
    // Eine Fahne an einer eigenen Straße braucht keinen neuen Weg, in engem Gelände wäre für einen zweiten kein Platz
    const bool isFirstGoldMine = bt == BuildingType::GoldMine && total(bt) == 0;
    const bool mayUseFlag = (AIParams::get().useConnectedFlags != 0 && wasHemmedIn_)
                            || (AIParams::get().goldMineAtOwnFlag != 0 && isFirstGoldMine);
    if(!roadOk && (!mayUseFlag || !isFlagConnected(bldFlag)))
        return false; // nicht anbindbar -> Aufrufer probiert nÃ¤chsten Kandidaten

    if(!aii.SetBuildingSite(pt, bt))
        return false;
    if(AIParams::get().openingPlan != 0)
        pendingSites_.push_back({pt, bt, currentGF_});

    // 2a) MilitÃ¤r an der Front: StraÃŸe SOFORT (rasche Besetzung). Keine
    //     Zwischenfahnen (kurze FrontstraÃŸen, kein Geisterfahnen-Risiko).
    //     Trotzdem zur Reparatur einreihen, falls die StraÃŸe doch scheitert.
    if(immediate && !probe.empty())
        buildRoad(bldFlag, probe);
    // 2b) Sonst aufgeschoben: StraÃŸe/Fahnen baut runConnect, sobald die Fahne
    //     real existiert und gegen den AKTUELLEN Zustand geplant werden kann
    //     -> keine Geisterfahnen / unverbundenen HÃ¤user / Wege-Konflikte.
    enqueueConnect(bldFlag, true, roadRadius);
    return true;
}

// Reiht eine (kÃ¼nftige) Fahne zur spÃ¤teren Anbindung ein (Doppelte vermeiden).
void AdvancedAIPlayer::enqueueConnect(MapPoint flagPos, bool allowDestroy, unsigned radius)
{
    for(const auto& e : pendingConnect_)
        if(e.flag == flagPos)
            return;
    PendingConnect e;
    e.flag = flagPos;
    e.cooldown = 1; // 1 NWF warten, bis SetBuildingSite ausgefÃ¼hrt ist (Fahne da)
    e.allowDestroy = allowDestroy;
    e.radius = radius;
    pendingConnect_.push_back(e);
}

// Ist die Fahne bereits ans Lager-Netz angebunden (Weg Ã¼ber StraÃŸen vorhanden)?
bool AdvancedAIPlayer::needsSlowRoad(const MapPoint bldFlag) const
{
    if(AIParams::get().roadsWithoutFlags == 0)
        return false;
    // Ist im dichten Wald kein Platz für Zwischenfahnen, kommt sonst nichts aus dem Lager heraus
    const MapPoint whFlagPos = nearestWarehouseFlag(bldFlag);
    const auto* whFlag = whFlagPos.isValid() ? gwb.getSpecObj<noFlag>(whFlagPos) : nullptr;
    // Eine Straße führt immer zum Lager selbst
    return whFlag
           && helpers::countIf(whFlag->getRoutes(), [](const RoadSegment* road) { return road != nullptr; }) <= 1;
}

bool AdvancedAIPlayer::needsSlowRoadToCoal() const
{
    return AIParams::get().slowRoadsToCoal != 0 && hasEnemyOnlyBySea()
           && total(BuildingType::CoalMine) <= total(BuildingType::Ironsmelter);
}

bool AdvancedAIPlayer::isFlagConnected(MapPoint flagPos) const
{
    const auto* f = gwb.getSpecObj<noFlag>(flagPos);
    if(!f)
        return false;
    for(const nobBaseWarehouse* wh : aii.getStorehouses())
    {
        const auto* whF = gwb.getSpecObj<noFlag>(gwb.getNeighbour(wh->getPos(), Direction::SouthEast));
        if(whF && (whF == f || aii.findPathOnRoads(*f, *whF)))
            return true;
    }
    return false;
}

// Aufgeschobene Anbindung: baut StraÃŸen erst, wenn die Fahne existiert und gegen
// den aktuellen Weltzustand geplant werden kann. Pro Tick nur wenige StraÃŸen
// (verhindert sich Ã¼berschneidende Wege aus gleichzeitiger Platzierung).
void AdvancedAIPlayer::runConnect()
{
    if(pendingConnect_.empty())
        return;
    std::vector<PendingConnect> keep;
    keep.reserve(pendingConnect_.size());
    int issued = 0;
    for(PendingConnect e : pendingConnect_)
    {
        if(e.cooldown > 0)
        {
            --e.cooldown;
            keep.push_back(e);
            continue;
        }
        const auto* f = gwb.getSpecObj<noFlag>(e.flag);
        if(!f)
        {
            // Fahne noch nicht in der Welt (Bau-Befehl noch nicht ausgefÃ¼hrt)
            // oder GebÃ¤ude wurde wieder entfernt -> begrenzt weiter warten.
            if(++e.fails > 12)
                continue; // aufgeben
            e.cooldown = 1;
            keep.push_back(e);
            continue;
        }
        if(isFlagConnected(e.flag))
            continue; // erfolgreich angebunden -> aus der Queue entfernen
        if(e.roadIssued)
        {
            // StraÃŸe war beauftragt, hat aber nicht verbunden -> erneut planen.
            e.roadIssued = false;
            if(++e.fails > 15)
            {
                // dauerhaft nicht anbindbar. Geisterbau (frisch platziert) aufrÃ¤umen;
                // ein BESTEHENDES/erobertes GebÃ¤ude NICHT abreiÃŸen, nur aufgeben (es
                // wird beim nÃ¤chsten Wegenetz-Lauf erneut versucht, falls sich das
                // Territorium Ã¤ndert).
                if(e.allowDestroy)
                    giveUpSite(gwb.getNeighbour(e.flag, Direction::NorthWest));
                continue;
            }
        }
        if(issued >= 16)
        {
            e.cooldown = 1; // diesen NWF nicht mehr bauen (Durchsatz begrenzen)
            keep.push_back(e);
            continue;
        }
        std::vector<Direction> route;
        MapPoint target = MapPoint::invalid();
        bool junction = false;
        // Eroberte Gebäude liegen oft weit weg vom eigenen Netz
        const bool tryFar = !e.allowDestroy && e.fails == 1;
        const unsigned radius = tryFar ? kLongConnectRadius : e.radius;
        constexpr int kFailsBeforeSlowRoad = 3;
        // Am Ufer ist oft kein Platz für Fahnen. Ohne Straße zum Hafen bekommen eroberte Gebäude aber nie Soldaten
        const bool isGarrisonOverseas =
          AIParams::get().slowRoadsOverseas != 0
          && gwb.isMilitaryBuildingOnNode(gwb.getNeighbour(e.flag, Direction::NorthWest), false)
          && !onSameLand(e.flag, startPositions_[playerId]);
        const auto* site = gwb.getSpecObj<noBuildingSite>(gwb.getNeighbour(e.flag, Direction::NorthWest));
        // Neben der neuen Baustelle fehlt manchmal der Platz für die Fahne, mit der die Straße geplant war. Ohne die
        // Ausnahme verschwände die Baustelle immer wieder, und die KI käme nie zum Hafenplatz
        const bool leadsToFirstHarbor = AIParams::get().slowRoadsToHarbor != 0 && site
                                        && BuildingProperties::isMilitary(site->getBuildingType()) && !hasHarborOrSite()
                                        && hasEnemyOnlyBySea();
        const bool mayLackFlags =
          issued == 0 && e.fails >= kFailsBeforeSlowRoad
          && (isGarrisonOverseas || leadsToFirstHarbor || needsSlowRoad(e.flag)
              || (aii.isBuildingOnNode(gwb.getNeighbour(e.flag, Direction::NorthWest), BuildingType::CoalMine)
                  && needsSlowRoadToCoal()));
        if((planConnection(e.flag, route, &target, &junction, radius)
            || (mayLackFlags && planConnection(e.flag, route, &target, &junction, radius, nullptr, true))
            || (site && claimsHarborSpot(site->getBuildingType(), site->getPos())
                && planConnectionOverShipyardSpot(e.flag, route, &target, &junction, radius, nullptr)))
           && !route.empty())
        {
            // Kreuzungsfahne (Steiner-Punkt) auf der bestehenden StraÃŸe zuerst
            // setzen, dann die neue StraÃŸe daran anschlieÃŸen.
            if(junction && target.isValid())
                aii.SetFlag(target);
            buildRoad(e.flag, route);
            setFlagsAlongRoad(e.flag, route);
            e.roadIssued = true;
            e.cooldown = 2; // auf AusfÃ¼hrung der StraÃŸe warten, dann prÃ¼fen
            ++issued;
            keep.push_back(e);
        } else
        {
            if(++e.fails > 15)
            {
                // Geisterbau aufrÃ¤umen; bestehendes/erobertes GebÃ¤ude nur aufgeben.
                if(e.allowDestroy)
                    giveUpSite(gwb.getNeighbour(e.flag, Direction::NorthWest));
                continue;
            }
            e.cooldown = 3;
            keep.push_back(e);
        }
    }
    pendingConnect_ = std::move(keep);
}

void AdvancedAIPlayer::giveUpSite(MapPoint pt)
{
    // Am Hafen gibt es nur wenige Plätze: Die Werft sonst immer wieder am selben zu versuchen kostet Zeit
    const auto* site = gwb.getSpecObj<noBuildingSite>(pt);
    if(aii.isBuildingOnNode(pt, BuildingType::Shipyard)
       || (site && BuildingProperties::isMilitary(site->getBuildingType())))
        unreachableSites_[gwb.getIdx(pt)] = currentGF_;
    aii.DestroyBuilding(pt);
}

// Bindet eigene GebÃ¤ude wieder an, deren Fahne KEINEN Weg mehr zum Lager hat â€“
// typisch nach Eroberung (GebÃ¤ude neu in unserem Besitz, ohne Anschluss) oder nach
// Gebietsverlust (die verbindende StraÃŸe wurde mit dem Land zerstÃ¶rt). Die
// eigentliche StraÃŸe baut runConnect; hier wird nur erkannt + eingereiht. WICHTIG:
// allowDestroy=false -> ein vorÃ¼bergehend unerreichbares GebÃ¤ude wird NICHT
// abgerissen (nÃ¤chster Lauf versucht es erneut, falls sich das Territorium Ã¤ndert).
void AdvancedAIPlayer::reconnectOrphanedBuildings()
{
    auto consider = [&](MapPoint bldPos, const bool allowDestroy = false) {
        const MapPoint flagPos = gwb.getNeighbour(bldPos, Direction::SouthEast);
        const auto* f = gwb.getSpecObj<noFlag>(flagPos);
        if(!f || f->getPlayer() != playerId)
            return;
        if(isFlagConnected(flagPos))
            return; // bereits am Netz
        enqueueConnect(flagPos, allowDestroy);
    };
    // Auch eroberte Gebäude an der Front: Ohne Weg kommt dort kein Nachschub an, und der Angriff bleibt stecken.
    const bool connectFront = AIParams::get().connectFront != 0;
    for(const nobMilitary* mb : aii.getMilitaryBuildings())
        if(connectFront || mb->getFrontierDistance() == FrontierDistance::Far
           || (needsSoldiersForOre_ && mb->getNumTroops() > 1)) // Ohne Weg zum Lager zieht dort niemand ab
            consider(mb->getPos());
    // WirtschaftsgebÃ¤ude (Produktion) immer â€“ ein abgetrenntes SÃ¤gewerk/Bergwerk
    // soll wieder ans Netz (genau der gemeldete Fall).
    for(const BuildingType b : helpers::enumRange<BuildingType>())
    {
        if(!BuildingProperties::isUsual(b))
            continue;
        for(const nobUsual* u : aii.getBuildings(b))
            consider(u->getPos());
    }
    // Eine Baustelle ohne Anschluss wird nie fertig, zählt aber als geplantes Gebäude und verhindert so
    // Ersatz an anderer Stelle. Häfen baut notfalls eine Expedition ganz ohne Weg.
    if(AIParams::get().reconnectSites != 0)
    {
        for(const noBuildingSite* site : aii.getBuildingSites())
            if(site->getBuildingType() != BuildingType::HarborBuilding)
                consider(site->getPos(), true);
    }
}

// Periodische Wegenetz-Optimierung: Stau-Erkennung + Querverbindungen.
// Das Netz wÃ¤chst sonst als BAUM zum Lager -> Waren zwischen zwei Zweigen mÃ¼ssen
// einen langen Umweg Ã¼ber die Wurzel nehmen (Umweg + Stau). Hier werden volle
// Fahnen (Stau) priorisiert und lohnende AbkÃ¼rzungen zwischen Zweigen gebaut.
void AdvancedAIPlayer::runRoadOptimize()
{
    // 0) NUTZLOSE FAHNEN aufrÃ¤umen: eigene Fahnen OHNE jede StraÃŸe und OHNE
    // GebÃ¤ude (NW) bringen nichts (entstehen z.B., wenn ein StraÃŸenbefehl bei
    // AusfÃ¼hrung scheitert, die Zwischenfahne aber gesetzt wurde). Da StraÃŸen
    // binnen weniger NWF gebaut werden, ist eine Fahne ohne StraÃŸe zum Zeitpunkt
    // dieses (seltenen) Laufs eine echte Waise -> abreiÃŸen.
    {
        const MapExtent sz = gwb.getSize();
        for(unsigned y = 0; y < static_cast<unsigned>(sz.y); ++y)
            for(unsigned x = 0; x < static_cast<unsigned>(sz.x); ++x)
            {
                const MapPoint fp(x, y);
                const auto* f = gwb.getSpecObj<noFlag>(fp);
                if(!f || f->getPlayer() != playerId)
                    continue;
                bool hasRoad = false;
                for(const auto* r : f->getRoutes())
                    if(r)
                    {
                        hasRoad = true;
                        break;
                    }
                if(hasRoad)
                    continue;
                // Keine StraÃŸe. HÃ¤ngt ein GebÃ¤ude (NW) dran? Dann ist es eine
                // GebÃ¤udefahne (Ã¼bernimmt runConnect) -> nicht anfassen.
                const MapPoint nw = gwb.getNeighbour(fp, Direction::NorthWest);
                if(gwb.getSpecObj<noBuilding>(nw) || gwb.getSpecObj<noBuildingSite>(nw))
                    continue;
                aii.DestroyFlag(f); // reine Waisenflagge -> entfernen
            }
    }

    // 0b) ABGETRENNTE eigene GebÃ¤ude wieder anbinden (erobert oder durch
    // Gebietsverlust vom Netz getrennt).
    {
        bool pruned = false;
        const MapExtent sz = gwb.getSize();
        for(unsigned y = 0; y < static_cast<unsigned>(sz.y) && !pruned; ++y)
            for(unsigned x = 0; x < static_cast<unsigned>(sz.x) && !pruned; ++x)
            {
                const auto* f = gwb.getSpecObj<noFlag>(MapPoint(x, y));
                if(!f || f->getPlayer() != playerId)
                    continue;
                pruned = pruneDeadRoadBranch(*f, Direction::NorthWest, false);
            }
    }

    reconnectOrphanedBuildings();
    joinRoadNetworks();

    // Alle eigenen GebÃ¤ude-Fahnen einsammeln (Netzknoten).
    std::vector<const noFlag*> flags;
    auto addFlag = [&](MapPoint bldPos) {
        if(const auto* f = gwb.getSpecObj<noFlag>(gwb.getNeighbour(bldPos, Direction::SouthEast)))
            flags.push_back(f);
    };
    for(const nobBaseWarehouse* wh : aii.getStorehouses())
        addFlag(wh->getPos());
    for(const nobMilitary* mb : aii.getMilitaryBuildings())
        addFlag(mb->getPos());
    for(const BuildingType b : helpers::enumRange<BuildingType>())
    {
        if(!BuildingProperties::isUsual(b))
            continue;
        for(const nobUsual* u : aii.getBuildings(b))
            addFlag(u->getPos());
    }
    if(flags.empty())
        return;

    surveyTraffic();
    relieveJams();

    // Nach STAU (wartende Waren an der Fahne) absteigend sortieren -> zuerst die
    // EngpÃ¤sse entlasten.
    std::vector<std::pair<unsigned, const noFlag*>> flagsByJam;
    flagsByJam.reserve(flags.size());
    for(const noFlag* flag : flags)
        flagsByJam.emplace_back(flag->getNumWares(), flag);
    sortCandidates(flagsByJam, std::greater<>());
    std::transform(flagsByJam.begin(), flagsByJam.end(), flags.begin(), [](const auto& entry) { return entry.second; });

    // Nur die obersten Kandidaten betrachten, wenige AbkÃ¼rzungen pro Lauf bauen
    // (Konflikte/TrÃ¤ger-Flut vermeiden).
    int built = 0;
    const std::size_t limit = std::min<std::size_t>(flags.size(), 14);
    for(std::size_t i = 0; i < limit && built < 3; ++i)
        if(buildShortcutFrom(flags[i]->getPos()))
            ++built;
    if(built > 0 && std::getenv("RTTR_AI_DEBUG"))
        std::cerr << "[roadOpt] shortcuts=" << built << " topWares=" << flags.front()->getNumWares() << "\n";
    if(built == 0)
        pruneLongUnusedRoadDetour();

    // --- Stark frequentierte, langsame Wege zu ESELSTRASSEN aufwerten ---
    // Nur mit Addon MANUAL_ROAD_ENLARGEMENT (sonst werten sich Wege automatisch auf)
    // und nur, wenn eine Eselzucht existiert (sonst kein Esel fÃ¼r die StraÃŸe). Ein
    // verstopfter NORMALER Wegabschnitt (viele dort wartende Waren) IST der langsame,
    // hoch frequentierte Weg -> genau der lohnt die Aufwertung.
    if(ggs.isEnabled(AddonId::MANUAL_ROAD_ENLARGEMENT) && total(BuildingType::DonkeyBreeder) > 0)
    {
        int upgraded = 0;
        for(std::size_t i = 0; i < limit && upgraded < 3; ++i)
        {
            const noFlag* f = flags[i];
            for(const Direction d : helpers::enumRange<Direction>())
            {
                const RoadSegment* rs = f->getRoute(d);
                if(!rs || rs->getRoadType() != RoadType::Normal)
                    continue; // kein Weg, oder schon Esel-/WasserstraÃŸe
                if(f->getNumWaresForRoad(d) < 4)
                    continue; // nicht hoch frequentiert genug
                aii.UpgradeRoad(f->getPos(), d);
                if(++upgraded >= 3)
                    break;
            }
        }
    }
}

// Baut von 'fromFlag' eine AbkÃ¼rzung zu einer nahen, ans Lager angebundenen
// Fahne, falls der bestehende On-Road-Weg deutlich lÃ¤nger ist als die neue
// StraÃŸe (Faktor 4). Route muss fahnbar sein (<=2 nicht-fahnbare Felder).
bool AdvancedAIPlayer::pruneDeadRoadBranch(const noFlag& startFlag, Direction excludeDir, bool hasExclude)
{
    if(startFlag.getPlayer() != playerId)
        return false;
    if(startFlag.getNumWares() > 0 || helpers::contains(fordFlags_, startFlag.getPos()))
        return false;

    const MapPoint attached = gwb.getNeighbour(startFlag.getPos(), Direction::NorthWest);
    if(gwb.getSpecObj<noBuilding>(attached) || gwb.getSpecObj<noBuildingSite>(attached))
        return false;

    const RoadSegment* foundRoad = nullptr;
    unsigned roads = 0;
    for(const Direction dir : helpers::enumRange<Direction>())
    {
        if(hasExclude && dir == excludeDir)
            continue;
        const RoadSegment* rs = startFlag.getRoute(dir);
        if(!rs)
            continue;
        if(rs->getRoadType() == RoadType::Water)
            return false;
        if(++roads > 1)
            return false;
        foundRoad = rs;
    }

    if(!foundRoad)
        return false;

    const noRoadNode* otherNode = foundRoad->getF1() == &startFlag ? foundRoad->getF2() : foundRoad->getF1();
    const auto* otherFlag = dynamic_cast<const noFlag*>(otherNode);
    if(!otherFlag)
        return false;
    const Direction reverseDir = foundRoad->getOtherFlagDir(startFlag) + 3u;
    aii.DestroyFlag(&startFlag);
    pruneDeadRoadBranch(*otherFlag, reverseDir, true);
    return true;
}

bool AdvancedAIPlayer::pruneLongUnusedRoadDetour()
{
    auto carrierBusy = [](const nofCarrier* carrier) {
        if(!carrier)
            return false;
        switch(carrier->getCarrierState())
        {
            case CarrierState::WaitForWare:
            case CarrierState::GotoMiddleOfRoad: return false;
            default: return true;
        }
    };

    const MapExtent sz = gwb.getSize();
    for(unsigned y = 0; y < static_cast<unsigned>(sz.y); ++y)
        for(unsigned x = 0; x < static_cast<unsigned>(sz.x); ++x)
        {
            const auto* start = gwb.getSpecObj<noFlag>(MapPoint(x, y));
            if(!start || start->getPlayer() != playerId)
                continue;

            for(const Direction dir : helpers::enumRange<Direction>())
            {
                const RoadSegment* rs = start->getRoute(dir);
                if(!rs || rs->getRoadType() != RoadType::Normal)
                    continue;
                if(rs->getLength() < 8)
                    continue;

                const auto* f1 = dynamic_cast<const noFlag*>(rs->getF1());
                const auto* f2 = dynamic_cast<const noFlag*>(rs->getF2());
                if(!f1 || !f2 || f1->getPlayer() != playerId || f2->getPlayer() != playerId)
                    continue;

                const Direction f1Dir = rs->getRoute(0);
                const Direction f2Dir = rs->getRoute(rs->getLength() - 1) + 3u;
                if(f1->getNumWaresForRoad(f1Dir) > 0 || f2->getNumWaresForRoad(f2Dir) > 0)
                    continue;
                if(carrierBusy(rs->getCarrier(0)) || carrierBusy(rs->getCarrier(1)))
                    continue;

                unsigned altLen = 0;
                if(!gwb.getRoadPathFinder().findPath(*f1, *f2, false, std::numeric_limits<unsigned>::max(), rs,
                                                     &altLen))
                    continue;
                if(altLen + 4 >= rs->getLength())
                    continue;
                if(altLen * 3 > rs->getLength() * 2)
                    continue;

                aii.DestroyRoad(start->getPos(), dir);
                if(std::getenv("RTTR_AI_DEBUG"))
                    std::cerr << "[roadOpt] pruneDetour len=" << rs->getLength() << " alt=" << altLen << "\n";
                return true;
            }
        }
    return false;
}

bool AdvancedAIPlayer::buildShortcutFrom(MapPoint fromFlag)
{
    const auto* from = gwb.getSpecObj<noFlag>(fromFlag);
    if(!from)
        return false;
    constexpr unsigned R = 10;
    for(MapPoint pt : collectPoints(fromFlag, R))
    {
        if(pt == fromFlag)
            continue;
        const auto* cand = gwb.getSpecObj<noFlag>(pt);
        if(!cand || cand->getPlayer() != playerId)
            continue;
        // Keine MilitÃ¤rgebÃ¤ude-Fahne als Ziel.
        if(gwb.isMilitaryBuildingOnNode(gwb.getNeighbour(pt, Direction::NorthWest), true))
            continue;
        std::vector<Direction> route;
        unsigned newLen = 0;
        if(!aii.findFreePathForNewRoad(fromFlag, pt, &route, &newLen))
            continue;
        if(blocksHarborSpot(fromFlag, route) && !findRoadAroundHarborSpots(fromFlag, pt, route, newLen))
            continue;
        avoidFarmland(fromFlag, pt, route, newLen);
        if(newLen < 2)
            continue; // schon (quasi) benachbart
        // Fahnbarkeit der neuen StraÃŸe prÃ¼fen (max. 2 nicht-fahnbare in Folge).
        unsigned maxNon = 0, cur = 0;
        MapPoint tp = fromFlag;
        for(Direction d : route)
        {
            tp = gwb.getNeighbour(tp, d);
            if(aii.getBuildingQuality(tp) == BuildingQuality::Nothing)
            {
                ++cur;
                maxNon = std::max(maxNon, cur);
            } else
                cur = 0;
        }
        if(maxNon > 2)
            continue;
        // Bestehender Weg Ã¼ber das Netz?
        unsigned oldLen = 0;
        if(!aii.findPathOnRoads(*from, *cand, &oldLen))
            continue; // nicht verbunden -> macht runConnect, nicht hier
        // Lohnt sich die AbkÃ¼rzung? (Umweg >= 4x neue LÃ¤nge)
        if(newLen * 4u >= oldLen)
            continue;
        buildRoad(fromFlag, route);
        setFlagsAlongRoad(fromFlag, route);
        return true;
    }
    return false;
}

// Beste Anbindung der (kÃ¼nftigen) Fahne bldFlag ans Wegenetz.
//
// MATHEMATISCHE SICHT: Wir verbinden bldFlag mit dem nÃ¤chstgelegenen Punkt des
// Wegenetz-GRAPHEN. Der Graph besteht nicht nur aus Fahnen (Knoten), sondern
// auch aus StraÃŸen (Kanten). Daher sind Ziele:
//   (a) bestehende, ans Lager angebundene Fahnen, ODER
//   (b) ein Punkt MITTEN auf einer eigenen StraÃŸe -> dort wird eine
//       Kreuzungsfahne gesetzt (Steiner-Punkt). Das verkÃ¼rzt die neue StraÃŸe
//       drastisch, wenn der nÃ¤chste Netzpunkt keine Fahne, sondern eine StraÃŸe
//       ist (hÃ¤ufigste Ursache "unnÃ¶tig langer" Wege).
// Kostenfunktion (MST-artig): minimiere primÃ¤r die NEUE StraÃŸenlÃ¤nge; ist man
// erst am Netz, routet das Netz selbst zum Lager.
//   kosten = 10*neue_LÃ¤nge + Restweg_zum_Lager/4 + 10*nicht_fahnbare_Folge
// Routen mit >2 nicht-fahnbaren Feldern werden verworfen (nicht unterteilbar).
void AdvancedAIPlayer::joinRoadNetworks()
{
    const auto& warehouses = aii.getStorehouses();
    if(AIParams::get().joinRoadNetworks == 0 || warehouses.size() < 2)
        return;
    const nobBaseWarehouse* main = aii.getHeadquarter();
    if(!main)
        main = warehouses.front();
    // Jenseits des Meers kommt der Nachschub über einen Hafen
    std::vector<const nobBaseWarehouse*> suppliers{main};
    for(const nobHarborBuilding* harbor : aii.getHarbors())
        if(!onSameLand(harbor->getPos(), main->getPos()))
            suppliers.push_back(harbor);
    std::vector<const noRoadNode*> supplierFlags;
    supplierFlags.reserve(suppliers.size());
    for(const nobBaseWarehouse* supplier : suppliers)
        supplierFlags.push_back(supplier->getFlag());
    const std::set<const noRoadNode*> suppliedNetwork = connectedNodes(supplierFlags, {});
    for(const nobBaseWarehouse* wh : warehouses)
    {
        if(suppliedNetwork.count(wh->getFlag()) != 0
           || std::none_of(suppliers.begin(), suppliers.end(), [&](const nobBaseWarehouse* supplier) {
                  return onSameLand(wh->getPos(), supplier->getPos());
              }))
            continue;
        if(joinRoadNetworks(connectedNodes({wh->getFlag()}, {}), suppliedNetwork))
            return;
    }
}

bool AdvancedAIPlayer::joinRoadNetworks(const std::set<const noRoadNode*>& network,
                                        const std::set<const noRoadNode*>& otherNetwork)
{
    constexpr unsigned kMaxDistance = 25;
    constexpr std::size_t kMaxTries = 15;
    std::vector<std::tuple<unsigned, MapPoint, MapPoint>> gaps;
    for(const noRoadNode* from : network)
        for(const noRoadNode* to : otherNetwork)
        {
            const unsigned distance = gwb.calcDistance(from->getPos(), to->getPos());
            if(distance <= kMaxDistance)
                gaps.emplace_back(distance, from->getPos(), to->getPos());
        }
    std::sort(gaps.begin(), gaps.end(), [this](const auto& a, const auto& b) {
        const auto key = [this](const auto& gap) {
            return std::make_tuple(std::get<0>(gap), gwb.getIdx(std::get<1>(gap)), gwb.getIdx(std::get<2>(gap)));
        };
        return key(a) < key(b);
    });
    for(std::size_t i = 0; i < std::min(gaps.size(), kMaxTries); ++i)
    {
        const MapPoint from = std::get<1>(gaps[i]);
        std::vector<Direction> route;
        if(aii.findFreePathForNewRoad(from, std::get<2>(gaps[i]), &route) && !route.empty()
           && !blocksHarborSpot(from, route))
        {
            buildRoad(from, route);
            setFlagsAlongRoad(from, route);
            return true;
        }
    }
    return false;
}

bool AdvancedAIPlayer::planConnection(MapPoint bldFlag, std::vector<Direction>& outRoute, MapPoint* outTarget,
                                      bool* outJunction, unsigned radius, const BuildingType* newBuilding,
                                      const bool mayLackFlags) const
{
    const MapPoint whFlagPos = nearestWarehouseFlag(bldFlag);
    if(!whFlagPos.isValid())
        return false; // Kein Lager mehr (Hauptquartier verloren)
    if(isCutOff(bldFlag))
        return false; // Alle Wegsuchen wären vergeblich
    const auto* whFlag = gwb.getSpecObj<noFlag>(whFlagPos);
    if(!whFlag)
        return false;

    // Ein Hafen hat nur diesen einen Platz und auch seine Werft kaum andere. Dort reicht notfalls ein kurzer Weg ohne
    // Platz für eine weitere Fahne
    const MapPoint buildingPos = gwb.getNeighbour(bldFlag, Direction::NorthWest);
    const bool isHarbor = gwb.getNode(buildingPos).harborId.isValid();
    const auto maxShortRoad = static_cast<unsigned>(
      std::max(0, isHarbor ? AIParams::get().shortRoadToHarbor : AIParams::get().shortHarborRoads));
    const bool isHarborOrShipyard = isHarbor
                                    || (maxShortRoad > 0
                                        && (newBuilding ? *newBuilding == BuildingType::Shipyard :
                                                          aii.isBuildingOnNode(buildingPos, BuildingType::Shipyard)));

    // Ein Hafen an der Küste ist oft nur über die Fahne eines Militärgebäudes erreichbar, ebenso auf schmalen
    // Landbrücken alles jenseits des letzten Außenpostens. Dann muss es weitergehen, wenn eine Armee wartet oder
    // die KI schon nach wenigen Militärgebäuden nirgends mehr Platz für eines findet
    constexpr int kFewMilitary = 8;
    const auto* site = gwb.getSpecObj<noBuildingSite>(buildingPos);
    const bool leadsToHarborSpot = newBuilding ? claimsHarborSpot(*newBuilding, buildingPos) :
                                                 site && claimsHarborSpot(site->getBuildingType(), buildingPos);
    // Ein Spähturm steht immer nahe am Militärgebäude, dem er die Ziele zeigt
    const bool isLookoutTower = newBuilding ? *newBuilding == BuildingType::LookoutTower :
                                              aii.isBuildingOnNode(buildingPos, BuildingType::LookoutTower);
    const bool mayUseMilitaryFlag = isHarborOrShipyard || isLookoutTower
                                    || (AIParams::get().roadOverShipyardSpot != 0 && leadsToHarborSpot)
                                    || (AIParams::get().roadsViaOutposts != 0
                                        && (hasIdleArmy() || (!hasRoomForMilitary_ && totalMilitary() < kFewMilitary)));

    unsigned bestCost = UINT_MAX;
    bool bestIsMilitary = false;
    std::vector<Direction> route;

    // PrÃ¼ft Route auf Fahnbarkeit (max. 2 nicht-fahnbare Felder in Folge).
    auto routeFlaggable = [&](const std::vector<Direction>& r) {
        unsigned maxNon = 0, cur = 0;
        MapPoint tp = bldFlag;
        for(Direction d : r)
        {
            tp = gwb.getNeighbour(tp, d);
            if(aii.getBuildingQuality(tp) == BuildingQuality::Nothing)
            {
                ++cur;
                maxNon = std::max(maxNon, cur);
            } else
                cur = 0;
        }
        return maxNon;
    };
    // Ist pt ein Punkt auf einer eigenen StraÃŸe (fÃ¼r eine Kreuzungsfahne)?
    auto isOwnRoadPoint = [&](MapPoint pt) {
        if(!aii.isOwnTerritory(pt))
            return false;
        for(unsigned d = 0; d < 6; ++d)
            if(gwb.getPointRoad(pt, Direction(d)) != PointRoad::None)
                return true;
        return false;
    };

    std::vector<MapPoint> newBuildingPts;
    if(newBuilding)
    {
        const MapPoint bldPos = gwb.getNeighbour(bldFlag, Direction::NorthWest);
        newBuildingPts.push_back(bldPos);
        if(BUILDING_SIZE[*newBuilding] == BuildingQuality::Castle
           || BUILDING_SIZE[*newBuilding] == BuildingQuality::Harbor)
        {
            for(const Direction dir : {Direction::West, Direction::NorthWest, Direction::NorthEast})
                newBuildingPts.push_back(gwb.getNeighbour(bldPos, dir));
        }
    }
    const auto crossesNewBuilding = [&](const std::vector<Direction>& r) {
        MapPoint cur = bldFlag;
        return !newBuildingPts.empty() && helpers::containsIf(r, [&](const Direction dir) {
            cur = gwb.getNeighbour(cur, dir);
            return helpers::contains(newBuildingPts, cur);
        });
    };

    for(MapPoint pt : collectPoints(bldFlag, radius))
    {
        if(pt == bldFlag)
            continue;
        // Über größere Entfernung zählt nur, dass es überhaupt einen Weg gibt
        if(bestCost != UINT_MAX && gwb.calcDistance(bldFlag, pt) > kConnectRadius)
            break;

        bool junction = false;
        bool isMilitaryFlag = false;
        unsigned distance = 0;
        const auto* cand = gwb.getSpecObj<noFlag>(pt);
        if(cand)
        {
            if(cand->getPlayer() != playerId)
                continue;
            // Keine Fahne direkt an einem MilitÃ¤rgebÃ¤ude als Ziel verwenden.
            // Weit draußen enden die Straßen aber oft an einem, und jede Verbindung ist besser als keine.
            if(gwb.calcDistance(bldFlag, pt) <= kConnectRadius
               && gwb.isMilitaryBuildingOnNode(gwb.getNeighbour(pt, Direction::NorthWest), true))
            {
                if(!mayUseMilitaryFlag)
                    continue;
                isMilitaryFlag = true; // Nur, wenn es keinen anderen Anschluss gibt
            }
            // Fahne muss selbst ans Lager angebunden sein (sonst nutzlos).
            if(cand != whFlag && !aii.findPathOnRoads(*cand, *whFlag, &distance))
                continue;
        } else if(isOwnRoadPoint(pt) && !gwb.isFlagAround(pt) && !isNextToHarborFlag(pt))
        {
            // (b) Kreuzungsfahne mitten auf einer StraÃŸe -> Steiner-Punkt.
            // Die StraÃŸe ist Teil des Netzes (Restweg unbekannt -> 0, was kurze
            // AnschlÃ¼sse zusÃ¤tzlich begÃ¼nstigt).
            junction = true;
        } else
            continue;

        if(isMilitaryFlag && bestCost != UINT_MAX && !bestIsMilitary)
            continue;

        route.clear();
        unsigned length = 0;
        bool isShortRoad = false;
        if(!aii.findFreePathForNewRoad(bldFlag, pt, &route, &length))
        {
            constexpr unsigned kMaxLength = 20;
            // Zum Spähturm werden nur einmal Baustoffe getragen, da genügt ein einzelner Träger
            constexpr unsigned kMaxLengthToLookout = 12;
            const unsigned maxLengthOther = isLookoutTower ? kMaxLengthToLookout : maxShortRoad;
            const unsigned maxLength = mayLackFlags ? kMaxLength : maxLengthOther;
            isShortRoad = (mayLackFlags || isHarborOrShipyard || isLookoutTower)
                          && gwb.calcDistance(bldFlag, pt) <= maxLength
                          && gwb.getFreePathFinder().findPath(bldFlag, pt, false, maxLength, &route, &length, nullptr,
                                                              makePathConditionRoad(gwb, false));
            if(!isShortRoad)
                continue;
        }
        if(crossesNewBuilding(route) && !findRoadAround(bldFlag, pt, newBuildingPts, route, length))
            continue;
        if(blocksHarborSpot(bldFlag, route) && !findRoadAroundHarborSpots(bldFlag, pt, route, length))
            continue;
        // Der Weg um die Äcker darf nicht wieder über den Bauplatz führen
        const std::vector<Direction> routeOverFarmland = route;
        const unsigned lengthOverFarmland = length;
        avoidFarmland(bldFlag, pt, route, length);
        if(crossesNewBuilding(route))
        {
            route = routeOverFarmland;
            length = lengthOverFarmland;
        }
        const unsigned maxNon = routeFlaggable(route);
        if(maxNon > 2 && !isShortRoad)
            continue;
        const auto farmlandCost = static_cast<unsigned>(std::max(0, AIParams::get().farmlandRoadCost));
        const unsigned cost =
          10u * (length + farmlandCost * countFarmland(bldFlag, route)) + distance / 4u + 10u * maxNon;
        if(cost < bestCost || (bestIsMilitary && !isMilitaryFlag))
        {
            bestCost = cost;
            bestIsMilitary = isMilitaryFlag;
            outRoute = route;
            if(outTarget)
                *outTarget = pt;
            if(outJunction)
                *outJunction = junction;
        }
    }
    return bestCost != UINT_MAX;
}

bool AdvancedAIPlayer::planConnectionOverShipyardSpot(MapPoint bldFlag, std::vector<Direction>& outRoute,
                                                      MapPoint* outTarget, bool* outJunction, unsigned radius,
                                                      const BuildingType* newBuilding)
{
    if(AIParams::get().roadOverShipyardSpot == 0 || !shipyardSpot_.isValid() || hasHarborOrSite())
        return false;
    // Ohne Hafen nützt auch der Platz für die Werft nichts. Der nächste Durchlauf sucht einen neuen
    const MapPoint reservedSpot = std::exchange(shipyardSpot_, MapPoint::invalid());
    if(planConnection(bldFlag, outRoute, outTarget, outJunction, radius, newBuilding))
        return true;
    shipyardSpot_ = reservedSpot;
    return false;
}

bool AdvancedAIPlayer::buildRoad(MapPoint startFlag, const std::vector<Direction>& route)
{
    // Zwischen zwei Fahnen muss mindestens ein Punkt liegen
    return route.size() >= 2 && aii.BuildRoad(startFlag, false, route);
}

void AdvancedAIPlayer::setFlagsAlongRoad(MapPoint startFlag, const std::vector<Direction>& route)
{
    // Fahnen entlang der StraÃŸe setzen (erste Ã¼berspringen, letzte 2 auslassen).
    // Die Engine lehnt zu nahe Fahnen ab -> es bleiben ~2er-AbstÃ¤nde.
    if(route.size() < 3)
        return;
    MapPoint cur = gwb.getNeighbour(startFlag, route[0]); // erste Ã¼berspringen
    for(unsigned i = 1; i + 2 < route.size(); ++i)
    {
        cur = gwb.getNeighbour(cur, route[i]);
        if(!isNextToHarborFlag(cur))
            aii.SetFlag(cur);
    }
}

bool AdvancedAIPlayer::connectToNetwork(MapPoint bldPos)
{
    const MapPoint bldFlag = gwb.getNeighbour(bldPos, Direction::SouthEast);
    const MapPoint target = nearestWarehouseFlag(bldFlag);
    std::vector<Direction> route;
    unsigned len = 0;
    if(target.isValid() && aii.findFreePathForNewRoad(bldFlag, target, &route, &len) && !route.empty())
        return buildRoad(bldFlag, route);
    return false;
}

MapPoint AdvancedAIPlayer::nearestWarehouseFlag(MapPoint from) const
{
    MapPoint best = MapPoint::invalid();
    unsigned bestDist = UINT_MAX;
    for(const nobBaseWarehouse* wh : aii.getStorehouses())
    {
        const MapPoint flag = gwb.getNeighbour(wh->getPos(), Direction::SouthEast);
        // Ein Lager auf einer anderen Insel ist näher, aber über Wege nicht zu erreichen
        const unsigned d =
          gwb.calcDistance(from, flag) + (onSameLand(from, flag) ? 0 : gwb.getWidth() + gwb.getHeight());
        if(d < bestDist)
        {
            bestDist = d;
            best = flag;
        }
    }
    return best;
}

// ===========================================================================
// Schicht: Expansion (militÃ¤rische Landnahme)
// ===========================================================================
void AdvancedAIPlayer::runExpansion()
{
    updateEnemyPositions();
    updateFrontAccess();
    reserveShipyardSpot();
    retireSafeInlandMilitary();
    relocateSoldiers();
    concentrateSoldiers();
    giveUpNeedlessLookoutTower();
    giveUpLookoutTowerHidingCoast();
    giveUpStrandedGarrison();
    buildLookoutTower();
    manageCatapults();
    openBlockedPassage();
    openWayToOwnLand();
    buildSiegeCatapults();

    // Bis zu N MilitÃ¤rgebÃ¤ude pro Tick (Territorium schneller ausdehnen) â€“ tunebar.
    const int per = AIParams::get().expandPerTick + profile_.expandPerTickBonus;
    int numPlaced = 0;
    while(numPlaced < per && placeMilitary())
        ++numPlaced;
    // Ein freier, aber unerreichbarer Platz zählt zwischendurch wieder als Platz für ein Militärgebäude
    constexpr int kEnoughMilitary = 4;
    wasHemmedIn_ = isHemmedIn() || (wasHemmedIn_ && totalMilitary() < kEnoughMilitary);
    clearForestAhead(numPlaced > 0);
    clearMilitarySites(numPlaced > 0);
    clearSiteAtIron();
    clearWayToCoal();
}

std::vector<unsigned> AdvancedAIPlayer::walkDistancesToCutOff() const
{
    std::vector<MapPoint> flags;
    for(const nobMilitary* mb : aii.getMilitaryBuildings())
        if(isCutOff(mb->getFlagPos()))
            flags.push_back(mb->getFlagPos());
    return flags.empty() ? std::vector<unsigned>() : walkDistancesFrom(std::move(flags));
}

bool AdvancedAIPlayer::isNearClearing(MapPoint pt) const
{
    constexpr unsigned kMinDistance = 12; // Arbeitsradius von Förster und Holzfäller zusammen
    return AIParams::get().noForestersAtClearing != 0
           && std::any_of(clearings_.begin(), clearings_.end(),
                          [&](MapPoint clearing) { return gwb.calcDistance(pt, clearing) <= kMinDistance; });
}

void AdvancedAIPlayer::clearForestAhead(bool foundMilitarySite)
{
    clearings_.clear();
    const int maxWoodcutters = AIParams::get().clearingWoodcutters;
    if(maxWoodcutters <= 0 || !openingPlaced_ || !isSuperior() || !aii.canBuildBuildingtype(BuildingType::Woodcutter))
    {
        cutOffSinceGF_ = currentGF_;
        return;
    }
    std::vector<unsigned> distances = walkDistancesToCutOff();
    const bool joinLand = !distances.empty();
    if(!joinLand)
        cutOffSinceGF_ = currentGF_;
    // Meist schließt sich die Lücke bald auch so. Bis dahin lohnt es sich nur, wenn Soldaten darauf warten
    constexpr unsigned kLongCutOffGF = 12000;
    const bool isLongCutOff = currentGF_ - cutOffSinceGF_ >= kLongCutOffGF;
    if((!joinLand && foundMilitarySite) || (!isLongCutOff && !hasIdleArmy()))
        return;
    if(!joinLand)
        distances = walkDistancesToEnemy();
    constexpr unsigned kWorkRadius = 6;
    // Wartet eine Armee schon lange, versperren auch einzelne Bäume den Weg
    const int minBoards = AIParams::get().moveAxesToFront;
    const bool mayMoveAxe = isLongCutOff && minBoards > 0 && hasIdleArmy() && uncommittedMaterial().boards >= minBoards;
    const unsigned minTrees = mayMoveAxe ? 2 : 8;
    constexpr unsigned kMinSpacing = 4;
    constexpr unsigned kFrontDepth = 15;
    constexpr int kMaxTries = 15;

    std::vector<std::pair<unsigned, MapPoint>> spots;
    unsigned closest = UINT_MAX - kFrontDepth;
    RTTR_FOREACH_PT(MapPoint, gwb.getSize())
    {
        const unsigned distance = distances[gwb.getIdx(pt)];
        if(distance == UINT_MAX || !aii.isOwnTerritory(pt) || isCutOff(gwb.getNeighbour(pt, Direction::SouthEast)))
            continue;
        closest = std::min(closest, distance);
        spots.emplace_back(distance, pt);
    }
    const auto numTrees = [&](MapPoint pt) {
        const auto points = collectPoints(pt, kWorkRadius);
        return static_cast<unsigned>(std::count_if(
          points.begin(), points.end(), [&](MapPoint n) { return gwb.getNO(n)->getType() == NodalObjectType::Tree; }));
    };
    // Holzfäller, die dort schon roden
    std::vector<MapPoint> woodcutters;
    for(const nobUsual* bld : aii.getBuildings(BuildingType::Woodcutter))
        woodcutters.push_back(bld->getPos());
    for(const noBuildingSite* site : aii.getBuildingSites())
        if(site->getBuildingType() == BuildingType::Woodcutter)
            woodcutters.push_back(site->getPos());
    std::copy_if(woodcutters.begin(), woodcutters.end(), std::back_inserter(clearings_), [&](MapPoint pt) {
        return distances[gwb.getIdx(pt)] <= closest + kFrontDepth && numTrees(pt) >= minTrees;
    });
    const auto numClearing = static_cast<int>(clearings_.size());
    // Sonst wächst der Wald so schnell nach, wie er gerodet wird. Bis dahin zählt das Holz mehr
    if(!isLongCutOff)
        clearings_.clear();
    for(const nobUsual* forester : aii.getBuildings(BuildingType::Forester))
        if(isNearClearing(forester->getPos()))
            aii.DestroyBuilding(forester->getPos());
    if(numClearing >= maxWoodcutters || !canAfford(BuildingType::Woodcutter))
        return;
    // Ohne Axt rodet dort niemand
    const bool lacksAxe =
      AIParams::get().clearNeedsAxe != 0 && total(BuildingType::Woodcutter) >= staffableCount(BuildingType::Woodcutter);
    if(lacksAxe && !mayMoveAxe)
        return;

    helpers::eraseIf(spots, [&](const auto& spot) {
        const MapPoint pt = spot.second;
        return spot.first > closest + kFrontDepth || !canUseBq(aii.getBuildingQuality(pt), BuildingQuality::Hut)
               || isKnownUnreachable(pt) || isNearPendingSite(pt)
               || std::any_of(woodcutters.begin(), woodcutters.end(),
                              [&](MapPoint other) { return gwb.calcDistance(pt, other) < kMinSpacing; })
               || numTrees(pt) < minTrees;
    });
    if(lacksAxe)
    {
        if(!spots.empty())
            moveAxeToFront(distances, closest + 2 * kFrontDepth);
        return;
    }
    std::stable_sort(spots.begin(), spots.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    int tries = 0;
    for(const auto& spot : spots)
    {
        if(placeAt(BuildingType::Woodcutter, spot.second, false, kLongConnectRadius))
            return;
        // Sonst gehen alle Versuche für dieselben Plätze drauf
        unreachableSites_[gwb.getIdx(spot.second)] = currentGF_;
        if(++tries >= kMaxTries)
            return;
    }
}

void AdvancedAIPlayer::moveAxeToFront(const std::vector<unsigned>& distances, const unsigned minDistance)
{
    std::vector<const nobUsual*> huts;
    for(const nobUsual* hut : aii.getBuildings(BuildingType::Woodcutter))
    {
        if(distances[gwb.getIdx(hut->getPos())] > minDistance)
            huts.push_back(hut);
    }
    freeAxeOfWorst(huts);
}

void AdvancedAIPlayer::freeAxeOfWorst(const std::vector<const nobUsual*>& huts)
{
    constexpr unsigned kInterval = 3000; // bis der Holzfäller im Lager ist und die neue Hütte steht
    constexpr std::size_t kMinWoodcutters = 5;
    if(currentGF_ < axesForFrontUntilGF_ || huts.empty()
       || aii.getBuildings(BuildingType::Woodcutter).size() <= kMinWoodcutters)
        return;
    const nobUsual* worst = *std::min_element(huts.begin(), huts.end(), [](const nobUsual* lhs, const nobUsual* rhs) {
        return lhs->getProductivity() < rhs->getProductivity();
    });
    axesForFrontUntilGF_ = currentGF_ + kInterval;
    aii.DestroyBuilding(worst->getPos());
}

void AdvancedAIPlayer::retireSafeInlandMilitary()
{
    if(numMilitary() < 8)
        return;

    for(const nobMilitary* mb : aii.getMilitaryBuildings())
    {
        if((upgradeBldPos_.isValid() && mb->getPos() == upgradeBldPos_) || isPromotionHub(mb->getPos()))
            continue;
        if(!mb->isUseless())
            continue;
        if(!mb->isDemolitionAllowed())
            continue;
        // Von hier aus fahren die Soldaten übers Meer
        if(isNeededAtHarbor(*mb))
            continue;

        aii.DestroyBuilding(mb->getPos());
        return;
    }
}

int AdvancedAIPlayer::missingOreBonus(MapPoint pt) const
{
    // Ohne beide Erze keine Waffen, ohne Waffen kein weiteres Land
    const int bonus = AIParams::get().oreLandWeight;
    int value = 0;
    if(total(BuildingType::CoalMine) < 2 && aii.getResourceRating(pt, AIResource::Coal) > 0)
        value += bonus;
    if(total(BuildingType::IronMine) < 1 && aii.getResourceRating(pt, AIResource::Ironore) > 0)
        value += bonus;
    return value;
}

int AdvancedAIPlayer::neutralLandValue(MapPoint pt, unsigned radius) const
{
    int value = 0;
    for(MapPoint n : collectPoints(pt, radius))
    {
        if(gwb.getNode(n).owner != 0 || aii.getBuildingQualityAnyOwner(n) == BuildingQuality::Nothing)
            continue;
        value += 1 + missingOreBonus(n);
    }
    return value;
}

std::optional<int> AdvancedAIPlayer::landLostWithout(const nobMilitary& building, const int buildingCost) const
{
    const auto keepsLand = [&](const nobBaseMilitary& other, MapPoint pt) {
        if(&other == &building || other.getPlayer() != playerId)
            return false;
        if(BuildingProperties::isMilitary(other.getBuildingType())
           && static_cast<const nobMilitary&>(other).isNewBuilt())
            return false;
        return gwb.calcDistance(other.getPos(), pt) <= other.getMilitaryRadius();
    };
    const auto neighbours = gwb.lookForMilitaryBuildings(building.getPos(), 3);
    int value = 0;
    // Auch an der neuen Grenze bleiben weder Gebäude noch Wege stehen
    std::set<unsigned> unusable;
    std::set<const noBase*> lostBuildings;
    for(MapPoint pt : collectPoints(building.getPos(), building.getMilitaryRadius()))
    {
        if(!aii.isOwnTerritory(pt)
           || std::any_of(neighbours.begin(), neighbours.end(),
                          [&](const nobBaseMilitary* other) { return keepsLand(*other, pt); }))
            continue;
        for(MapPoint n : collectPoints(pt, 1))
        {
            const noBase* obj = gwb.getNO(n);
            if(obj->getType() == NodalObjectType::Flag)
                obj = gwb.getNO(gwb.getNeighbour(n, Direction::NorthWest));
            if(obj != &building
               && (obj->getType() == NodalObjectType::Building || obj->getType() == NodalObjectType::Buildingsite))
            {
                const BuildingType type = static_cast<const noBaseBuilding*>(obj)->getBuildingType();
                if(buildingCost <= 0 || !BuildingProperties::isUsual(type))
                    return std::nullopt;
                if(lostBuildings.insert(obj).second)
                    value += buildingCost;
            }
            unusable.insert(gwb.getIdx(n));
        }
        value += 1 + missingOreBonus(pt);
    }
    if(!unusable.empty())
    {
        // Kein anderes Gebäude darf den Anschluss an ein Lager verlieren
        const auto losesBuilding = [&](const std::set<const noRoadNode*>& before,
                                       const std::set<const noRoadNode*>& after) {
            return std::any_of(before.begin(), before.end(), [&](const noRoadNode* node) {
                const noBase* obj = gwb.getNO(gwb.getNeighbour(node->getPos(), Direction::NorthWest));
                return obj != &building
                       && (obj->getType() == NodalObjectType::Building
                           || obj->getType() == NodalObjectType::Buildingsite)
                       && after.count(node) == 0 && lostBuildings.count(obj) == 0;
            });
        };
        if(AIParams::get().keepNetworkWhole != 0)
        {
            // Auch die Lager müssen verbunden bleiben, sonst liegen Nahrung und Bretter im falschen Teil
            for(const nobBaseWarehouse* wh : aii.getStorehouses())
                if(losesBuilding(connectedNodes({wh->getFlag()}, {}), connectedNodes({wh->getFlag()}, unusable)))
                    return std::nullopt;
        } else if(losesBuilding(connectedNodes({}), connectedNodes(unusable)))
            return std::nullopt;
    }
    return value;
}

std::set<const noRoadNode*> AdvancedAIPlayer::connectedNodes(const std::set<unsigned>& unusable) const
{
    std::vector<const noRoadNode*> warehouseFlags;
    for(const nobBaseWarehouse* wh : aii.getStorehouses())
        warehouseFlags.push_back(wh->getFlag());
    return connectedNodes(warehouseFlags, unusable);
}

std::set<const noRoadNode*> AdvancedAIPlayer::connectedNodes(const std::vector<const noRoadNode*>& starts,
                                                             const std::set<unsigned>& unusable) const
{
    std::set<const noRoadNode*> connected;
    std::vector<const noRoadNode*> open;
    const auto visit = [&](const noRoadNode* node) {
        if(node && connected.insert(node).second)
            open.push_back(node);
    };
    for(const noRoadNode* start : starts)
        visit(start);
    while(!open.empty())
    {
        const noRoadNode* node = open.back();
        open.pop_back();
        for(const Direction dir : helpers::EnumRange<Direction>{})
        {
            const RoadSegment* road = node->getRoute(dir);
            // Der Weg zum Gebäude selbst führt nirgendwo weiter hin
            if(!road || road->getF1()->getType() != NodalObjectType::Flag
               || road->getF2()->getType() != NodalObjectType::Flag)
                continue;
            bool usable = true;
            MapPoint pt = road->getF1()->getPos();
            for(unsigned i = 0; usable && i <= road->getLength(); ++i)
            {
                usable = unusable.count(gwb.getIdx(pt)) == 0;
                if(i < road->getLength())
                    pt = gwb.getNeighbour(pt, road->getRoute(i));
            }
            if(usable)
                visit(road->getF1() == node ? road->getF2() : road->getF1());
        }
    }
    return connected;
}

int AdvancedAIPlayer::idleSoldiers() const
{
    // Mit Kaserne warten dort die Gefreiten auf ihre Beförderung
    const unsigned firstRank = promotionHubPos_.isValid() ? 1 : 0;
    int idle = 0;
    for(const nobBaseWarehouse* wh : aii.getStorehouses())
        for(unsigned rank = firstRank; rank < NUM_SOLDIER_RANKS; ++rank)
            idle += static_cast<int>(wh->getNumRealFigures(SOLDIER_JOBS[rank]));
    return idle;
}

bool AdvancedAIPlayer::isSuperior() const
{
    if(!preparesAttacks() || !openingPlaced_)
        return false;
    if(const std::optional<unsigned> strength = strengthPercent())
        return *strength >= static_cast<unsigned>(AIParams::get().advanceStrengthPct);
    // Ohne Statistik zählt nur, was die eigene Armee hergibt
    return stock(Job::General) >= kStrongArmy;
}

void AdvancedAIPlayer::concentrateSoldiers()
{
    // Sitzt an der Front überall nur einer, kann trotz Übermacht niemand angreifen. Wo Gebäude dicht
    // stehen, ist eines entbehrlich, und sein Soldat verstärkt ein anderes.
    constexpr unsigned kMaxCalmGF = 2400;
    constexpr unsigned kWaitGF = 400;
    constexpr int kMaxLoss = 40;
    // Weit hinter der Front ist ein Gebäude auch während der Angriffe entbehrlich, es sei denn, der Gegner
    // kann dort mit Schiffen landen
    // Mit erdrückender Übermacht entscheidet nur noch der Angriff, dafür dürfen auch Betriebe wegfallen
    const AIParams& P = AIParams::get();
    const std::optional<unsigned> strength = strengthPercent();
    const bool frontOverseas = isFrontOverseas();
    const bool isDominant =
      P.dominantHinterland > 0
      && (frontOverseas
          || (P.dominantStrengthPct > 0 && strength && static_cast<int>(*strength) >= P.dominantStrengthPct));
    const bool superior = isSuperior();
    // An einer dünn besetzten Front fällt ein Gebäude nach dem anderen, während im Hinterland Soldaten allein sitzen
    const bool isThin = P.thinHinterland > 0 && !superior && !frontOverseas && soldiersScarce() && hasNearFront();
    const int ownLimit = isThin ? P.thinHinterland : P.freeHinterland;
    const int maxHinterlandLoss = enemyCanLand() ? 0 : (isDominant ? P.dominantHinterland : ownLimit);
    const bool isCalm = currentGF_ - lastAttackGF_ >= kMaxCalmGF;
    const bool freeHinterland = maxHinterlandLoss > 0;
    if(AIParams::get().concentrateSoldiers == 0 || currentGF_ < nextConcentrationGF_ || (!isCalm && !freeHinterland)
       || (hasEnemyOnlyBySea() && !frontOverseas) || (!superior && !isThin) || hasIdleArmy())
        return;
    nextConcentrationGF_ = currentGF_ + kWaitGF;
    const nobMilitary* cheapest = nullptr;
    int lowestLoss = std::max(kMaxLoss, maxHinterlandLoss) + 1;
    for(const nobMilitary* mb : aii.getMilitaryBuildings())
    {
        const bool isHinterland = mb->getFrontierDistance() == FrontierDistance::Far;
        if(mb->isNewBuilt() || !(isHinterland ? freeHinterland : isCalm) || mb->getNumTroops() != 1
           || mb->getPos() == upgradeBldPos_ || isPromotionHub(mb->getPos()) || mb->isUnderAttack()
           || !mb->isDemolitionAllowed() || !isFlagConnected(mb->getFlag()->getPos())
           || (frontOverseas && !onSameLand(mb->getPos(), startPositions_[playerId])))
            continue;
        // Nach einem Seeangriff sind sie fast leer, füllen sich aber wieder
        if(P.keepHarborGarrison != 0 && !frontOverseas && isNeededAtHarbor(*mb))
            continue;
        const std::optional<int> loss = landLostWithout(*mb, isHinterland && isDominant ? P.relocateForOre : 0);
        if(loss && *loss < lowestLoss && *loss <= (isHinterland ? maxHinterlandLoss : kMaxLoss))
        {
            cheapest = mb;
            lowestLoss = *loss;
        }
    }
    if(cheapest)
        aii.DestroyBuilding(cheapest->getPos());
}

bool AdvancedAIPlayer::hasIdleArmy() const
{
    const AIParams& P = AIParams::get();
    // Ist der Gegner nur per Schiff zu erreichen, bringen Gebäude und Besatzungen daheim die Armee nicht näher heran
    return P.idleSoldiers > 0 && idleSoldiers() >= P.idleSoldiers && isSuperior() && !hasEnemyOnlyBySea();
}

bool AdvancedAIPlayer::isArmyStuck() const
{
    const AIParams& P = AIParams::get();
    return P.stuckArmyGF > 0 && currentGF_ >= static_cast<unsigned>(P.stuckArmyFromGF)
           && currentGF_ >= lastAttackGF_ + static_cast<unsigned>(P.stuckArmyGF) && !hasEnemyOnlyBySea() && isSuperior()
           && strengthPercent().value_or(0) >= static_cast<unsigned>(P.stuckArmyStrengthPct);
}

void AdvancedAIPlayer::adjustMidGarrisons()
{
    if(AIParams::get().fillMidGarrisons == 0)
        return;
    // Schrittweise, sonst pendeln die Soldaten zwischen Lager und Front
    if(hasIdleArmy())
        extraMidGarrison_ = std::min<int>(extraMidGarrison_ + 2, MILITARY_SETTINGS_SCALE[5]);
    else if(extraMidGarrison_ > 0 && idleSoldiers() == 0)
        --extraMidGarrison_;
}

void AdvancedAIPlayer::giveUpNeedlessLookoutTower()
{
    const auto& towers = aii.getBuildings(BuildingType::LookoutTower);
    const int numStaffed = static_cast<int>(
      std::count_if(towers.begin(), towers.end(), [](const nobUsual* tower) { return tower->hasWorker(); }));
    // Ein weiterer Späher ist sonst schon auf dem Weg
    if(AIParams::get().lookoutTowers == 0 || numStaffed == countBuildings(BuildingType::LookoutTower)
       || stock(GoodType::Bow) > 0 || stock(Job::Scout) > numStaffed)
        return;
    for(const nobUsual* tower : towers)
    {
        const auto targets = gwb.lookForMilitaryBuildings(tower->getPos(), 3);
        if(tower->hasWorker() && std::none_of(targets.begin(), targets.end(), [&](const nobBaseMilitary* target) {
               return aii.isPlayerAttackable(target->getPlayer())
                      && gwb.calcDistance(tower->getPos(), target->getPos()) < VISUALRANGE_LOOKOUTTOWER;
           }))
        {
            aii.DestroyBuilding(tower->getPos());
            return;
        }
    }
}

void AdvancedAIPlayer::buildLookoutTower()
{
    constexpr int kMaxSites = 3;
    if(AIParams::get().lookoutTowers == 0 || (hasEnemyOnlyBySea() && !hasBridgeheadHarbor()) || !openingPlaced_
       || !preparesAttacks() || !aii.canBuildBuildingtype(BuildingType::LookoutTower)
       || countSites(BuildingType::LookoutTower) + countPendingSites(BuildingType::LookoutTower) >= kMaxSites
       || !canAfford(BuildingType::LookoutTower))
        return;
    std::vector<MapPoint> towers;
    for(const nobUsual* tower : aii.getBuildings(BuildingType::LookoutTower))
        towers.push_back(tower->getPos());
    for(const noBuildingSite* site : aii.getBuildingSites())
        if(site->getBuildingType() == BuildingType::LookoutTower)
            towers.push_back(site->getPos());
    for(const PendingSite& site : pendingSites_)
        if(site.type == BuildingType::LookoutTower)
            towers.push_back(site.pos);
    const auto isInSight = [&](MapPoint tower, MapPoint target) {
        return gwb.calcDistance(tower, target) < VISUALRANGE_LOOKOUTTOWER;
    };

    // Ziele, zu denen Soldaten losziehen könnten, wenn sie zu sehen wären
    std::vector<std::pair<unsigned, MapPoint>> spots;
    for(const nobMilitary* mb : aii.getMilitaryBuildings())
    {
        // Ist sonst nichts anzugreifen, lohnt es sich auch für einen einzigen Angreifer
        if(mb->getNumTroops() < (numLandTargets_ == 0 ? 2u : 3u) || mb->getFrontierDistance() == FrontierDistance::Far)
            continue;
        std::vector<MapPoint> hidden;
        bool hasTarget = false;
        for(const nobBaseMilitary* target : gwb.lookForMilitaryBuildings(mb->getPos(), 2))
        {
            if(target->getPlayer() == playerId || !aii.isPlayerAttackable(target->getPlayer())
               || gwb.calcDistance(mb->getPos(), target->getPos()) >= BASE_ATTACKING_DISTANCE)
                continue;
            if(!aii.isVisible(target->getPos()))
                hidden.push_back(target->getPos());
            else if(target->isAttackable(playerId) && mb->getNumSoldiersForAttack(target->getPos()) > 0)
                hasTarget = true;
        }
        if(hasTarget)
            continue;
        for(const MapPoint target : hidden)
        {
            if(std::any_of(towers.begin(), towers.end(), [&](MapPoint tower) { return isInSight(tower, target); }))
                continue;
            for(const MapPoint pt : collectPoints(mb->getPos(), 8))
                if(isInSight(pt, target) && aii.isOwnTerritory(pt)
                   && canUseBq(aii.getBuildingQuality(pt), BuildingQuality::Hut) && !isKnownUnreachable(pt)
                   && !isNearPendingSite(pt) && !isReservedForHarbor(BuildingType::LookoutTower, pt))
                    spots.emplace_back(gwb.calcDistance(pt, target), pt);
        }
    }
    sortCandidates(spots, std::less<>());
    constexpr std::size_t kMaxTries = 15;
    for(std::size_t i = 0; i < std::min(spots.size(), kMaxTries); ++i)
    {
        if(placeAt(BuildingType::LookoutTower, spots[i].second))
            break;
        unreachableSites_[gwb.getIdx(spots[i].second)] = currentGF_;
    }
}

void AdvancedAIPlayer::buildSiegeCatapults()
{
    // Verbaut der Gegner den einzigen Zugang mit einem Gebäude, kann ihn niemand mehr zu Fuß angreifen. Steht es nicht
    // mehr, ist der Weg wieder frei
    constexpr unsigned kNoContactGF = 12000;
    // Ist das Gebäude bekannt, das im Weg steht, gibt es nichts abzuwarten
    const bool isBlocked = blockedPassage_.isValid();
    const int maxSites = isBlocked ? 3 : 1;
    const int maxCatapults = isBlocked ? 2 * AIParams::get().siegeCatapults : AIParams::get().siegeCatapults;
    if(maxCatapults <= 0 || (!isBlocked && currentGF_ < std::max(lastContactGF_, lastAttackGF_) + kNoContactGF)
       || !isSuperior() || !aii.canBuildBuildingtype(BuildingType::Catapult) || !aii.canBuildCatapult()
       || !canAfford(BuildingType::Catapult)
       || countSites(BuildingType::Catapult) + countPendingSites(BuildingType::Catapult) >= maxSites)
        return;
    std::vector<MapPoint> targets;
    if(isBlocked)
        targets.push_back(blockedPassage_);
    else
    {
        for(const nobBaseMilitary* target : findLandTargets())
        {
            if(BuildingProperties::isMilitary(target->getBuildingType()))
                targets.push_back(target->getPos());
        }
    }
    const auto& catapults = aii.getBuildings(BuildingType::Catapult);
    const auto numInRange = std::count_if(catapults.begin(), catapults.end(), [&](const nobUsual* catapult) {
        return helpers::containsIf(targets, [&](const MapPoint target) {
            return gwb.calcDistance(catapult->getPos(), target) <= CATAPULT_MAX_TARGET_RANGE;
        });
    });
    if(!targets.empty() && numInRange < maxCatapults)
        placeNear(BuildingType::Catapult, targets, CATAPULT_MAX_TARGET_RANGE);
}

bool AdvancedAIPlayer::replaceUnmannedBuilding()
{
    // Erst wenn die unbesetzten Gebäude jedes weitere verhindern
    if(!aii.canBuildBuildingtype(BuildingType::Barracks) || !canAfford(BuildingType::Barracks)
       || totalMilitary() < soldiersAvailable() + kUnmannedReserve || countSites(BuildingType::Barracks) > 0
       || countSites(BuildingType::Guardhouse) > 0 || countSites(BuildingType::Watchtower) > 0
       || countSites(BuildingType::Fortress) > 0)
        return false;
    const nobMilitary* worst = nullptr;
    int lowestGain = 0;
    for(const nobMilitary* mb : aii.getMilitaryBuildings())
    {
        if(!mb->isNewBuilt() || mb->getNumTroops() > 0 || !mb->isDemolitionAllowed())
            continue;
        const int gain = neutralLandValue(mb->getPos(), mb->getMilitaryRadius());
        if(!worst || gain < lowestGain)
        {
            worst = mb;
            lowestGain = gain;
        }
    }
    if(!worst)
        return false;
    constexpr int kMinProfit = 20;
    constexpr int kMaxTries = 15;
    std::vector<std::pair<int, MapPoint>> spots;
    RTTR_FOREACH_PT(MapPoint, gwb.getSize())
    {
        if(!aii.isOwnTerritory(pt) || !canUseBq(aii.getBuildingQuality(pt), BuildingQuality::Hut)
           || isKnownUnreachable(pt) || !isMilitaryAllowedAt(pt)
           || isCutOff(gwb.getNeighbour(pt, Direction::SouthEast)))
            continue;
        const int gain = neutralLandValue(pt, MILITARY_RADIUS[0]);
        if(gain >= lowestGain + kMinProfit)
            spots.emplace_back(gain, pt);
    }
    std::stable_sort(spots.begin(), spots.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    if(spots.size() > kMaxTries)
        spots.resize(kMaxTries);
    for(const auto& spot : spots)
    {
        if(!placeAt(BuildingType::Barracks, spot.second))
        {
            unreachableSites_[gwb.getIdx(spot.second)] = currentGF_;
            continue;
        }
        aii.DestroyBuilding(worst->getPos());
        constexpr unsigned kWaitGF = 5000;
        nextRelocationGF_ = currentGF_ + kWaitGF;
        return true;
    }
    return false;
}

bool AdvancedAIPlayer::lacksOre(const BuildingType mine, const AIResource ore) const
{
    return total(mine) == 0 && !hasSpotForMine(mine, ore);
}

bool AdvancedAIPlayer::hasSpotForMine(const BuildingType mine, const AIResource ore) const
{
    if(mineableSpots(ore) == 0)
        return false;
    if(AIParams::get().ignorePoorOre == 0 || AIParams::get().miningPlan == 0)
        return true;
    if(mayMineBesideGold(mine))
        return hasSpotBesideOre(mine);
    // An Plätzen mit zu wenig Erz entsteht nie ein Bergwerk
    RTTR_FOREACH_PT(MapPoint, gwb.getSize())
    {
        if(aii.isOwnTerritory(pt) && aii.getResourceRating(pt, ore) > 0
           && canUseBq(aii.getBuildingQuality(pt), BuildingQuality::Mine) && minableOre(mine, pt) >= kMinOre)
            return true;
    }
    return false;
}

std::vector<MapPoint> AdvancedAIPlayer::lackingOreFields() const
{
    const bool lacksCoal = lacksOre(BuildingType::CoalMine, AIResource::Coal);
    const bool lacksIron = lacksOre(BuildingType::IronMine, AIResource::Ironore);
    std::vector<MapPoint> fields;
    if(!lacksCoal && !lacksIron)
        return fields;
    RTTR_FOREACH_PT(MapPoint, gwb.getSize())
    {
        if(gwb.getNode(pt).owner == 0 && aii.getBuildingQualityAnyOwner(pt) == BuildingQuality::Mine
           && ((lacksCoal && aii.getResourceRating(pt, AIResource::Coal) > 0)
               || (lacksIron && aii.getResourceRating(pt, AIResource::Ironore) > 0)))
            fields.push_back(pt);
    }
    return fields;
}

void AdvancedAIPlayer::relocateSoldiers()
{
    if(AIParams::get().relocateSoldiers == 0 || currentGF_ < nextRelocationGF_)
        return;
    // Mit beiden Erzen kommen neue Soldaten, dann soll jedes Gebäude stehen bleiben
    if(!soldiersScarce() || (total(BuildingType::CoalMine) > 0 && total(BuildingType::IronMine) > 0))
    {
        needsSoldiersForOre_ = false;
        return;
    }

    if(AIParams::get().replaceUnmanned != 0 && replaceUnmannedBuilding())
        return;

    // Bestes fertiges Gebäude, für das kein Soldat mehr da ist
    int gain = 0;
    int stationed = 0;
    // Wie weit fehlt es von den besetzten und von den leeren Gebäuden noch bis zum nächsten Erz?
    const int buildingCost = AIParams::get().relocateForOre;
    const std::vector<MapPoint> oreFields = buildingCost > 0 ? lackingOreFields() : std::vector<MapPoint>{};
    int mannedOreDistance = INT_MAX;
    int unmannedOreDistance = INT_MAX;
    for(const nobMilitary* mb : aii.getMilitaryBuildings())
    {
        const bool isUnmanned = mb->isNewBuilt() && mb->getNumTroops() == 0;
        for(const MapPoint pt : oreFields)
        {
            const int distance =
              static_cast<int>(gwb.calcDistance(mb->getPos(), pt)) - static_cast<int>(mb->getMilitaryRadius());
            int& closest = isUnmanned ? unmannedOreDistance : mannedOreDistance;
            closest = std::min(closest, distance);
        }
        stationed += static_cast<int>(mb->getNumTroops());
        if(isUnmanned)
            gain = std::max(gain, neutralLandValue(mb->getPos(), mb->getMilitaryRadius()));
    }
    // Ohne Erz kommt nie wieder ein Soldat hinzu, dann ist der Weg dorthin auch ein paar Betriebe wert
    const bool leadsToOre = unmannedOreDistance < mannedOreDistance;
    needsSoldiersForOre_ = leadsToOre && AIParams::get().spareTroopsForOre != 0;
    // Die Reserve der Lager rückt nicht aus
    for(const nobBaseWarehouse* wh : aii.getStorehouses())
        for(unsigned rank = 0; rank < NUM_SOLDIER_RANKS; ++rank)
            stationed += static_cast<int>(*wh->getReserveAvailablePointer(rank));
    // Ist noch jemand im Lager oder unterwegs, erst abwarten, wohin er geht
    if(gain == 0 || soldiersAvailable() > stationed)
        return;

    // Auf Inseln gilt fast jedes Gebäude als Küste, im Hinterland liegt dann keines
    const int relocateAtCoast = AIParams::get().relocateAtCoast;
    const bool mayLeaveCoast = relocateAtCoast >= (leadsToOre ? 1 : 2) && hasEnemyOnlyBySea();
    const nobMilitary* cheapest = nullptr;
    int lowestLoss = 0;
    for(const nobMilitary* mb : aii.getMilitaryBuildings())
    {
        const FrontierDistance frontier = mb->getFrontierDistance();
        const bool isHinterland =
          frontier == FrontierDistance::Far || (mayLeaveCoast && frontier == FrontierDistance::Harbor);
        if(mb->isNewBuilt() || !isHinterland || !mb->isDemolitionAllowed() || mb->isUnderAttack()
           || mb->getPos() == upgradeBldPos_ || isPromotionHub(mb->getPos()))
            continue;
        const std::optional<int> loss = landLostWithout(*mb, leadsToOre ? buildingCost : 0);
        if(loss && (!cheapest || *loss < lowestLoss))
        {
            cheapest = mb;
            lowestLoss = *loss;
        }
    }
    // Der Umzug kostet ein Gebäude, er muss sich deutlich lohnen
    constexpr int kMinProfit = 20;
    if(!cheapest || (!leadsToOre && gain < lowestLoss + kMinProfit))
        return;
    aii.DestroyBuilding(cheapest->getPos());
    constexpr unsigned kWaitGF = 1000;
    nextRelocationGF_ = currentGF_ + kWaitGF;
}

bool AdvancedAIPlayer::growsEconomyFirst(int numWorkplaces) const
{
    if(!profile_.economyFirst || numEconomy() >= numWorkplaces
       || currentGF_ >= static_cast<unsigned>(AIParams::get().economyFirstUntilGF))
        return false;
    const std::optional<unsigned> strength = strengthPercent();
    if(strength && static_cast<int>(*strength) < AIParams::get().economyFirstStrength)
        return false;
    // Mit einem Gegner in Reichweite zählen Waffen mehr als der Ausbau
    constexpr unsigned kContactGF = 6000;
    return lastContactGF_ == 0 || currentGF_ - lastContactGF_ >= kContactGF;
}

bool AdvancedAIPlayer::spreadsSoldiersTooThin() const
{
    const AIParams& P = AIParams::get();
    const int numBuildings = totalMilitary();
    // Mit einem Gegner in Reichweite fallen schwach besetzte Gebäude schnell
    const bool isEnemyNear = lastContactGF_ > 0 && currentGF_ - lastContactGF_ <= static_cast<unsigned>(P.idleArmyGF);
    const int denseFrom = isEnemyNear ? P.denseFromNearEnemy : P.denseFrom;
    const int denseSoldiers = isEnemyNear ? P.denseSoldiersNearEnemy : P.denseSoldiers;
    if(denseFrom == 0 || numBuildings < denseFrom
       || soldiersAvailable() >= denseFrom + denseSoldiers * (numBuildings - denseFrom))
        return false;
    // Reicht kein Gebäude an den Gegner heran, braucht auch die stärkste Armee erst neue Gebäude
    const bool isIdle = P.idleArmyGF > 0 && currentGF_ - lastContactGF_ > static_cast<unsigned>(P.idleArmyGF);
    // Ohne neue Waffen käme die Freigabe durch mehr Soldaten nie. Nur mehr Land bringt dann noch Erz und Kohle
    if(isIdle && P.stalledArmyGF > 0 && currentGF_ - lastArmyGrowthGF_ > static_cast<unsigned>(P.stalledArmyGF)
       && 2 * soldiersAvailable() >= 3 * numBuildings)
        return false;
    return !isIdle || stock(Job::General) * 100 < P.idleGeneralsPct * numBuildings;
}

std::vector<MapPoint> AdvancedAIPlayer::coalFieldsToClaim() const
{
    std::vector<MapPoint> fields;
    if(AIParams::get().coalLandWeight <= 0 || total(BuildingType::Ironsmelter) == 0)
        return fields;
    // Geht die Kohle im eigenen Land zu Ende, entsteht auch mit starker Armee keine Waffe mehr
    const bool isExhausted = AIParams::get().replaceUsedUpCoal != 0
                             && total(BuildingType::CoalMine) < total(BuildingType::Ironsmelter)
                             && !hasSpotForMine(BuildingType::CoalMine, AIResource::Coal);
    if(!isExhausted
       && (total(BuildingType::CoalMine) + mineableSpots(AIResource::Coal) >= AIParams::get().coalSpotsWanted
           || !hasEnemyOnlyBySea()))
        return fields;
    RTTR_FOREACH_PT(MapPoint, gwb.getSize())
    {
        if(gwb.getNode(pt).owner == 0 && onSameLand(pt, startPositions_[playerId])
           && aii.getBuildingQualityAnyOwner(pt) == BuildingQuality::Mine
           && aii.getResourceRating(pt, AIResource::Coal) > 0)
            fields.push_back(pt);
    }
    return fields;
}

bool AdvancedAIPlayer::lacksCoalOverseas() const
{
    const AIParams& P = AIParams::get();
    return P.colonyCoal > 0 && total(BuildingType::Ironsmelter) > 0 && hasEnemyOnlyBySea()
           && total(BuildingType::CoalMine) + mineableSpots(AIResource::Coal) < total(BuildingType::Ironsmelter);
}

bool AdvancedAIPlayer::isFreeCoal(const MapPoint pt) const
{
    return gwb.getNode(pt).owner == 0 && aii.getResourceRating(pt, AIResource::Coal) > 0
           && aii.getBuildingQualityAnyOwner(pt) == BuildingQuality::Mine;
}

/// So weit beansprucht ein Militärgebäude Land
static unsigned milClaimRadius(const BuildingType bt)
{
    switch(bt)
    {
        case BuildingType::Barracks: return MILITARY_RADIUS[0];
        case BuildingType::Guardhouse: return MILITARY_RADIUS[1];
        case BuildingType::Watchtower: return MILITARY_RADIUS[2];
        case BuildingType::Fortress: return MILITARY_RADIUS[3];
        default: return MILITARY_RADIUS[1];
    }
}

bool AdvancedAIPlayer::claimsHarborSpot(BuildingType bt, MapPoint pt) const
{
    return BuildingProperties::isMilitary(bt) && helpers::containsIf(harborSpotsToClaim(), [&](const MapPoint spot) {
               return gwb.calcDistance(pt, spot) + 1 < milClaimRadius(bt);
           });
}

bool AdvancedAIPlayer::placeMilitary(bool isOpeningBuilding)
{
    // GebÃ¤udewahl nach verfÃ¼gbarem Stein: stark bauen, aber auf kleinere
    // Frontposten zurÃ¼ckfallen. Sonst blockiert ein fehlender Haus-/Turmplatz die
    // gesamte Expansion, obwohl eine Baracke oder Wachstube noch Land nehmen kann.
    std::vector<BuildingType> buildTypes;
    // Ein unbesetztes Militärgebäude nimmt kein Land. Sind die Soldaten knapp, muss
    // jeder möglichst viel Land bringen, sonst steht die Expansion ohne Waffen still.
    const bool scarce = !isOpeningBuilding && soldiersScarce();
    if(scarce && totalMilitary() >= soldiersAvailable() + kUnmannedReserve)
        return false;
    // Warten Soldaten im Lager, fehlt es nur an Gebäuden in Reichweite des Gegners
    const bool advance = !isOpeningBuilding && AIParams::get().advanceToEnemy != 0 && (hasIdleArmy() || isArmyStuck());
    // Reicht am Brückenkopf kein Angriff mehr bis zum Gegner, geht es nur mit neuen Militärgebäuden weiter
    const bool advanceOverseas =
      !isOpeningBuilding && AIParams::get().bridgeheadHarbor != 0 && numLandTargets_ == 0 && hasBridgeheadHarbor();
    // Sind die Soldaten verbraucht, bevor Eisen im eigenen Land liegt, bleibt alles stehen. Das geht dem Gold vor
    const bool claimsFirstIron = scarce && AIParams::get().claimFirstIron != 0
                                 && lacksOre(BuildingType::IronMine, AIResource::Ironore) && hasIronInReach(true);
    // Jedes neue Gebäude nähme einen Soldaten auf, der an den Häfen für die Landung fehlt
    if(scarce && AIParams::get().gatherBeforeExpanding > (claimsFirstIron ? 1 : 0) && gathersForLanding())
        return false;
    const bool denseEnough = !isOpeningBuilding && spreadsSoldiersTooThin()
                             && (!claimsFirstIron || AIParams::get().ironDespiteFewSoldiers == 0);
    // Neue Gebäude daheim binden Soldaten, die auf der anderen Insel fehlen
    const bool onlyOverseas = !isOpeningBuilding && isFrontOverseas();
    // Kommt der Gegner nur per Schiff, braucht das eigene Land weniger Wachen als die Waffenschmieden Kohle
    const std::vector<MapPoint> freeCoal = isOpeningBuilding ? std::vector<MapPoint>{} : coalFieldsToClaim();
    const bool wantsColonyCoal = !isOpeningBuilding && lacksCoalOverseas();
    if(denseEnough && !advance && !advanceOverseas && freeCoal.empty() && !wantsColonyCoal)
        return false;
    const bool anyLandForCoal = !freeCoal.empty() && hasEnemyOnlyBySea();
    const std::vector<unsigned> enemyDistances = advance ? walkDistancesToEnemy() : std::vector<unsigned>();
    // Eroberte Gebäude ohne Landverbindung bekommen keine Soldaten: Die Lücke mit einem Militärgebäude schließen
    const std::vector<unsigned> cutOffDistances =
      advance && AIParams::get().joinCutOffLand != 0 ? walkDistancesToCutOff() : std::vector<unsigned>();
    const bool joinLand = !cutOffDistances.empty();
    // Nur an der Spitze weiterbauen, nicht überall im Land
    const auto maxSpearheadDistance = [&](const std::vector<unsigned>& distances) {
        constexpr unsigned kFrontDepth = 15;
        unsigned closest = UINT_MAX - kFrontDepth;
        for(const nobMilitary* mb : aii.getMilitaryBuildings())
            if(!isCutOff(mb->getFlagPos()))
                closest = std::min(closest, distances[gwb.getIdx(mb->getFlagPos())]);
        return closest + kFrontDepth;
    };
    const unsigned maxEnemyDistance = advance ? maxSpearheadDistance(enemyDistances) : 0;
    const unsigned maxCutOffDistance = joinLand ? maxSpearheadDistance(cutOffDistances) : 0;
    const bool longRoadToEnemy = advance && AIParams::get().longRoadsToEnemy != 0;
    constexpr int kSpearheadScore = 10000;
    const auto isNearGap = [&](MapPoint pt) {
        const unsigned distance = joinLand ? cutOffDistances[gwb.getIdx(pt)] : UINT_MAX;
        return distance != UINT_MAX && distance <= maxCutOffDistance;
    };
    const bool wantBarracks =
      total(BuildingType::Barracks) == 0 || total(BuildingType::Barracks) * 4 < std::max(4, numMilitary());
    const int stones = stock(GoodType::Stones);
    if(wantBarracks && (!scarce || stones < 3))
        buildTypes = {BuildingType::Barracks, BuildingType::Guardhouse, BuildingType::Watchtower,
                      BuildingType::Fortress};
    else if(!scarce && stones >= 10 && numMilitary() >= 6 - profile_.bigMilitaryEarlier)
        buildTypes = {BuildingType::Fortress, BuildingType::Watchtower, BuildingType::Guardhouse,
                      BuildingType::Barracks};
    else if(stones >= 7 && (scarce || numMilitary() >= 4 - profile_.bigMilitaryEarlier))
        buildTypes = {BuildingType::Watchtower, BuildingType::Guardhouse, BuildingType::Barracks};
    else if(stones >= 3)
        buildTypes = {BuildingType::Guardhouse, BuildingType::Barracks};
    else
        buildTypes = {BuildingType::Barracks};

    // Bestehende MilitÃ¤rpositionen (fÃ¼r AbstandsprÃ¼fung) sammeln.
    const unsigned milSpacing = militarySpacing();
    std::vector<MapPoint> milPos;
    for(const nobMilitary* mb : aii.getMilitaryBuildings())
        milPos.push_back(mb->getPos());
    MapPoint hqPos = MapPoint::invalid();
    if(const nobHQ* hq = aii.getHeadquarter())
    {
        hqPos = hq->getPos();
        milPos.push_back(hqPos);
    }
    // Häfen auf anderen Inseln: Kolonien breiten sich von dort aus
    std::vector<MapPoint> colonies;
    for(const nobHarborBuilding* harbor : aii.getHarbors())
    {
        if(walkDistances_[gwb.getIdx(harbor->getPos())] == UINT_MAX)
            colonies.push_back(harbor->getPos());
    }
    // In Kolonien gilt neben fertigen Militärgebäuden nur der Mindestabstand der Spielregeln, auch
    // zu Baustellen und zum Hafen: Ihr erstes Land ist zu klein für mehr
    std::vector<MapPoint> centers = milPos;
    centers.insert(centers.end(), colonies.begin(), colonies.end());
    const std::vector<unsigned> fullLands = colonies.empty() ? std::vector<unsigned>() : landsWithoutNeedForGarrisons();
    const std::vector<MapPoint> wantedHarborSpots = harborSpotsToClaim();
    // Liegt der Hafenplatz weiter weg, führen erst mehrere Gebäude nacheinander dorthin. Das lohnt sich nur, wenn
    // der Gegner bloß per Schiff erreichbar ist: Sonst fehlen diese Gebäude im Krieg an Land
    const bool approachHarborSpots = !wantedHarborSpots.empty() && hasEnemyOnlyBySea();
    // Um Buchten und Berge herum zählt der Weg, die Luftlinie endet in einer Sackgasse
    const std::vector<unsigned> harborSpotDistances =
      approachHarborSpots ? walkDistancesFrom(wantedHarborSpots) : std::vector<unsigned>();
    const auto distanceToHarborSpot = [&](MapPoint pt) { return harborSpotDistances[gwb.getIdx(pt)]; };
    const unsigned minApproach = minHarborApproach();
    unsigned closestToHarborSpot = UINT_MAX;
    if(approachHarborSpots)
    {
        for(const MapPoint pt : milPos)
            closestToHarborSpot = std::min(closestToHarborSpot, distanceToHarborSpot(pt));
        for(const noBuildingSite* site : aii.getBuildingSites())
            if(BuildingProperties::isMilitary(site->getBuildingType()))
                closestToHarborSpot = std::min(closestToHarborSpot, distanceToHarborSpot(site->getPos()));
    }

    // Frontier-Bewertung: alle Felder im kleinen Hex-Radius betrachten. Die alte
    // Strahlenprobe in nur 6 Richtungen uebersah Grenzfelder zwischen den Achsen
    // und liess dadurch gute Frontplaetze auf manchen Karten ungenutzt.
    auto frontierScore = [&](MapPoint p) {
        int cnt = 0;
        for(MapPoint n : collectPoints(p, 2))
            if(!aii.isOwnTerritory(n))
                ++cnt;
        return cnt;
    };
    // AKZEPTANZ (getrennt vom Score!): Platz gilt als Front, wenn fremdes Land in
    // MilitÃ¤rradius-NÃ¤he (4 Schritte) liegt â€“ also auch EIN PAAR FELDER INNERHALB
    // der Grenze. Wichtig, weil GebÃ¤ude an der Ost-/SÃ¼dkante ihre Fahne (SO) oft
    // auÃŸerhalb hÃ¤tten (-> unbaubar); ein Platz knapp innen ist baubar und sein
    // MilitÃ¤rradius schiebt die Grenze trotzdem nach auÃŸen. Der Score nutzt
    // weiterhin die enge 2-Schritt-Front (kein Ãœber-Compounding).
    // Die Suchgebiete der Militärgebäude überlappen stark: Ergebnis je Punkt merken.
    constexpr unsigned unknownDistance = UINT_MAX;
    std::vector<unsigned> frontierDistances(static_cast<std::size_t>(gwb.getWidth()) * gwb.getHeight(),
                                            unknownDistance);
    auto frontierDistance = [&](MapPoint p) {
        unsigned& distance = frontierDistances[gwb.getIdx(p)];
        if(distance == unknownDistance)
        {
            distance = 0;
            // Punkte sind nach Abstand sortiert, der erste Treffer ist der nächste
            for(MapPoint n : collectPoints(p, 4))
            {
                if(!aii.isOwnTerritory(n))
                {
                    distance = std::max(1u, gwb.calcDistance(p, n));
                    break;
                }
            }
        }
        return distance;
    };
    // Zählt im Radius die NUTZBAREN, noch nicht eigenen Landfelder: nicht eigenes
    // Territorium UND bebaubares Terrain (getBuildingQualityAnyOwner != Nothing ->
    // schließt Wasser und unbebaubare Felsspitzen aus; Minenberge/Feindland zählen
    // als nutzbarer Gewinn). So wird "echter Landgewinn" gemessen statt nur "Grenze".
    auto usableLandGain = [&](MapPoint p, unsigned radius) {
        int gain = 0;
        for(MapPoint n : collectPoints(p, radius))
            if(!aii.isOwnTerritory(n) && aii.getBuildingQualityAnyOwner(n) != BuildingQuality::Nothing)
                ++gain;
        return gain;
    };

    // Ohne Goldbergwerk keine Generäle: Liegt noch kein Gold im eigenen Land, dorthin ausbreiten.
    const bool missesGoldLand =
      ggs.getMaxMilitaryRank() > 0 && total(BuildingType::GoldMine) == 0 && mineableSpots(AIResource::Gold) == 0;
    // Bis die ersten Münzen fertig sind, vergeht viel Zeit, deshalb nicht erst auf Waffen warten
    const AIResource firstOre = claimsFirstIron ? AIResource::Ironore : AIResource::Gold;
    // Direkt an der Grenze passt kein Bergwerk hin
    const unsigned borderWidth = claimsFirstIron ? 2 : 0;
    const bool claimsFirstOre = claimsFirstIron
                                || (missesGoldLand && !isOpeningBuilding && AIParams::get().claimFirstGold != 0
                                    && (AIParams::get().claimFirstGold >= 3 || total(BuildingType::CoalMine) > 0)
                                    && (AIParams::get().claimFirstGold >= 2 || total(BuildingType::IronMine) > 0));
    const int goldWeight =
      claimsFirstOre || (missesGoldLand && goldMinesForPrivates() > 0) ? AIParams::get().goldLandWeight : 0;
    // Auch die reichste Kolonie nützt nichts, wenn die Kohle knapp außerhalb ihrer Grenze liegt
    const auto numFreeCoal = [&](MapPoint p, unsigned radius) {
        const auto points = collectPoints(p, radius);
        return static_cast<int>(
          std::count_if(points.begin(), points.end(), [&](const MapPoint pt) { return isFreeCoal(pt); }));
    };
    auto numCoalFields = [&](MapPoint p, unsigned radius) {
        return static_cast<int>(std::count_if(freeCoal.begin(), freeCoal.end(),
                                              [&](MapPoint coal) { return gwb.calcDistance(p, coal) <= radius; }));
    };
    // Ein Gebäude am Gold genügt, danach zählt wieder das übrige Land
    std::vector<std::pair<MapPoint, unsigned>> futureLand;
    if(claimsFirstOre)
    {
        for(const nobMilitary* mb : aii.getMilitaryBuildings())
            if(mb->isNewBuilt())
                futureLand.emplace_back(mb->getPos(), mb->getMilitaryRadius());
        for(const noBuildingSite* site : aii.getBuildingSites())
            if(BuildingProperties::isMilitary(site->getBuildingType()))
                futureLand.emplace_back(site->getPos(), milClaimRadius(site->getBuildingType()));
        for(const PendingSite& site : pendingSites_)
            if(BuildingProperties::isMilitary(site.type))
                futureLand.emplace_back(site.pos, milClaimRadius(site.type));
    }
    const bool isGoldClaimed = std::any_of(futureLand.begin(), futureLand.end(), [&](const auto& land) {
        return helpers::containsIf(collectPoints(land.first, land.second - borderWidth), [&](MapPoint pt) {
            return gwb.getNode(pt).owner == 0 && aii.getResourceRating(pt, firstOre) > 0;
        });
    });
    auto goldValue = [&](MapPoint p, unsigned radius) {
        if(isGoldClaimed)
            return 0;
        int fields = 0;
        for(MapPoint n : collectPoints(p, radius - borderWidth))
            if(gwb.getNode(n).owner == 0 && aii.getResourceRating(n, firstOre) > 0)
                ++fields;
        return fields * goldWeight;
    };

    // Reicht noch kein Platz bis zum Gold, ihm mit jedem Militärgebäude näher kommen
    std::vector<unsigned> goldDistances;
    unsigned closestToGold = 0;
    if(claimsFirstOre && !isGoldClaimed && AIParams::get().goldApproachWeight > 0)
    {
        goldDistances = walkDistancesToFreeOre(firstOre);
        closestToGold = hqPos.isValid() ? goldDistances[gwb.getIdx(hqPos)] : UINT_MAX;
        for(const auto& land : futureLand)
            closestToGold = std::min(closestToGold, goldDistances[gwb.getIdx(land.first)]);
        for(const nobMilitary* mb : aii.getMilitaryBuildings())
            closestToGold = std::min(closestToGold, goldDistances[gwb.getIdx(mb->getPos())]);
        // Kein Gold zu Fuß erreichbar
        if(closestToGold == UINT_MAX)
            goldDistances.clear();
    }
    const auto goldApproach = [&](MapPoint pt) {
        constexpr unsigned kMinGoldApproach = 5;
        const unsigned distance = goldDistances.empty() ? UINT_MAX : goldDistances[gwb.getIdx(pt)];
        return distance < closestToGold && closestToGold - distance >= kMinGoldApproach ?
                 static_cast<int>(closestToGold - distance) :
                 0;
    };

    // RICHTUNGS-BALANCE: Ohne GegenmaÃŸnahme verstÃ¤rkt sich eine zufÃ¤llige
    // Anfangsrichtung (Expansion folgt bestehenden MilitÃ¤rgebÃ¤uden) -> Wachstum
    // nur in EINE Richtung (z.B. links/oben). Wir teilen die Umgebung des HQ in
    // 8 Sektoren und bevorzugen Sektoren mit WENIGEN eigenen MilitÃ¤rgebÃ¤uden.
    const MapExtent msize = gwb.getSize();
    auto sectorOf = [&](MapPoint p) {
        int dx = static_cast<int>(p.x) - static_cast<int>(hqPos.x);
        int dy = static_cast<int>(p.y) - static_cast<int>(hqPos.y);
        const int w = static_cast<int>(msize.x), h = static_cast<int>(msize.y);
        if(dx > w / 2)
            dx -= w;
        else if(dx < -w / 2)
            dx += w;
        if(dy > h / 2)
            dy -= h;
        else if(dy < -h / 2)
            dy += h;
        if(dx == 0 && dy == 0)
            return 0;
        // Ohne Winkelfunktionen, denn die runden nicht überall gleich
        if(dy < 0)
            return dx < 0 ? (dy > dx ? 0 : 1) : (dx < -dy ? 2 : 3);
        return dx > 0 ? (dy < dx ? 4 : 5) : (-dx < dy ? 6 : 7);
    };
    int sectorMil[8] = {0, 0, 0, 0, 0, 0, 0, 0};
    if(hqPos.isValid())
        for(const nobMilitary* mb : aii.getMilitaryBuildings())
            ++sectorMil[sectorOf(mb->getPos())];

    constexpr int kAdvanceBonus = 100;
    constexpr int kHarborApproachWeight = 8;
    const auto bordersEnemy = [&](MapPoint p, unsigned radius) {
        const std::vector<MapPoint> pts = collectPoints(p, radius);
        return std::any_of(pts.begin(), pts.end(), [&](MapPoint n) {
            const unsigned char owner = gwb.getNode(n).owner;
            return owner != 0 && owner != playerId + 1 && aii.isPlayerAttackable(owner - 1);
        });
    };

    const bool waitsForSites =
      uncommittedMaterial().boards
      < (approachHarborSpots ? AIParams::get().boardsForMoreFrontsSea : AIParams::get().boardsForMoreFronts);
    bool placed = false;
    std::size_t numCands = 0;
    bool canPayAny = false;
    std::vector<std::tuple<int, MapPoint, BuildingType>> unreachable;

    // Am Wasser gewinnt eine Burg kaum mehr Land als eine Baracke. In Reichweite des Gegners zählen die Soldaten
    const auto smallestFor = [&](const BuildingType bt, const MapPoint pt) {
        const int minGainPct = AIParams::get().smallMilitaryPct;
        constexpr unsigned kEnemyRadius = 16;
        if(minGainPct <= 0 || bordersEnemy(pt, kEnemyRadius) || total(bt) < AIParams::get().bigMilitaryFirst)
            return bt;
        const int gain = usableLandGain(pt, milClaimRadius(bt));
        for(const BuildingType smaller : {BuildingType::Barracks, BuildingType::Guardhouse, BuildingType::Watchtower})
        {
            if(milClaimRadius(smaller) < milClaimRadius(bt) && aii.canBuildBuildingtype(smaller)
               && usableLandGain(pt, milClaimRadius(smaller)) * 100 >= gain * minGainPct)
                return smaller;
        }
        return bt;
    };

    for(BuildingType bt : buildTypes)
    {
        if(!aii.canBuildBuildingtype(bt) || !canAfford(bt, isOpeningBuilding))
            continue;
        canPayAny = true;
        const ChainInfo& ci = chainOf(bt);
        const unsigned claimR = milClaimRadius(bt);
        const int minLandGain = AIParams::get().minExpansionLandGain;

        // Kandidaten sammeln, nach Score sortieren, der Reihe nach versuchen, bis
        // die Anbindung klappt (analog placeNear).
        std::vector<std::pair<int, MapPoint>> cands;
        // Die Suchgebiete überlappen: Jeden Platz nur einmal eintragen, sonst gehen alle
        // Versuche unten für dieselben, womöglich nicht anbindbaren Plätze drauf.
        std::vector<char> seen(frontierDistances.size(), 0);
        for(MapPoint center : centers)
        {
            for(MapPoint pt : collectPoints(center, kSearchRadius))
            {
                char& alreadySeen = seen[gwb.getIdx(pt)];
                if(alreadySeen)
                    continue;
                alreadySeen = 1;
                if(!aii.isOwnTerritory(pt) || isKnownUnreachable(pt))
                    continue;
                if(!canUseBq(aii.getBuildingQuality(pt), ci.size)
                   || isCutOff(gwb.getNeighbour(pt, Direction::SouthEast)))
                    continue;
                if(isNearPendingSite(pt) || isReservedForHarbor(bt, pt))
                    continue;
                const unsigned frontDist = frontierDistance(pt);
                const bool claimsHarborSpot =
                  std::any_of(wantedHarborSpots.begin(), wantedHarborSpots.end(),
                              [&](MapPoint spot) { return gwb.calcDistance(pt, spot) + 1 < claimR; });
                // Etwas zu weit weg verhindert es nur durch den Mindestabstand das Gebäude, auf das es ankommt
                constexpr unsigned kHarborSpotMargin = 4;
                if(!claimsHarborSpot && AIParams::get().clearHarborRoad != 0 && !hasHarborOrSite()
                   && wantedHarborSpots.size() == 1 && aii.isOwnTerritory(wantedHarborSpots.front())
                   && gwb.calcDistance(pt, wantedHarborSpots.front()) + 1 < claimR + kHarborSpotMargin)
                    continue;
                constexpr unsigned kMaxHarborApproach = 16;
                const unsigned harborSpotDistance = approachHarborSpots ? distanceToHarborSpot(pt) : UINT_MAX;
                const unsigned harborApproach =
                  harborSpotDistance < closestToHarborSpot ?
                    std::min(closestToHarborSpot - harborSpotDistance, kMaxHarborApproach) :
                    0;
                const bool approachesHarborSpot = harborApproach >= minApproach;
                const bool inColony = !colonies.empty() && walkDistances_[gwb.getIdx(pt)] == UINT_MAX;
                const int coalFields = inColony ? 0 : numCoalFields(pt, claimR);
                const int colonyCoal = inColony && wantsColonyCoal ? numFreeCoal(pt, claimR) : 0;
                if(inColony && colonyCoal == 0 && helpers::contains(fullLands, landRegions_[gwb.getIdx(pt)]))
                    continue;
                // Neben Bergen ist oft nur an wenigen Stellen Platz: Dann genügt der Mindestabstand der Spielregeln
                const int goldLandValue = goldWeight > 0 ? goldValue(pt, claimR) : 0;
                const int goldProgress = inColony ? 0 : goldApproach(pt);
                const bool claimsScarceSpot = claimsHarborSpot || approachesHarborSpot || coalFields > 0
                                              || goldProgress > 0 || (claimsFirstOre && !inColony && goldLandValue > 0);
                // In die Lücke passt oft kein Gebäude, dann zählt auch ein Platz weiter hinten
                const bool closesGap = !inColony && isNearGap(pt) && (frontDist != 0 || usableLandGain(pt, claimR) > 0);
                if(frontDist == 0 && !claimsScarceSpot && !closesGap)
                    continue;
                const unsigned wantedSpacing = frontDist <= 2 ? milSpacing : milSpacing + 3;
                unsigned minD = UINT_MAX;
                for(MapPoint mp : milPos)
                    minD = std::min(minD, gwb.calcDistance(pt, mp));
                const unsigned enemyDistance = advance ? enemyDistances[gwb.getIdx(pt)] : UINT_MAX;
                const bool atSpearhead = advance && !inColony && (enemyDistance <= maxEnemyDistance || closesGap);
                if(denseEnough && !atSpearhead
                   && !(inColony ? advanceOverseas || colonyCoal > 0 : anyLandForCoal || coalFields > 0))
                    continue;
                if(onlyOverseas && !inColony && !claimsScarceSpot)
                    continue;
                const bool onlyRuleSpacing = inColony || claimsScarceSpot || atSpearhead;
                if(minD < wantedSpacing && !claimsScarceSpot && !atSpearhead)
                    continue;
                // Neben einer Baustelle ist der Platz nur vorerst gesperrt, neben einem fertigen Gebäude für immer
                if((!waitsForSites || inColony || claimsScarceSpot || minD <= kMinMilitarySpacing)
                   && !isMilitaryAllowedAt(pt))
                    continue;
                // LANDGEWINN-Gate: kein Expansions-Militärgebäude, wenn sein Radius
                // kaum NUTZBARES neues Land abdeckt (z.B. am Wasser-/Gebirgsrand,
                // wo nur Wasser/Felsspitzen "erobert" würden). minLandGain=0 -> aus.
                if(minLandGain > 0 && !claimsScarceSpot && !atSpearhead && usableLandGain(pt, claimR) < minLandGain)
                    continue;
                const int frontier = frontierScore(pt);
                // In einer Kolonie zählt der Abstand zu ihrem Hafen, die Himmelsrichtung ist egal
                int dist = 0;
                if(inColony)
                {
                    dist = INT_MAX;
                    for(const MapPoint colony : colonies)
                        dist = std::min(dist, static_cast<int>(gwb.calcDistance(pt, colony)));
                } else if(hqPos.isValid())
                    dist = static_cast<int>(gwb.calcDistance(pt, hqPos));
                // Sektoren mit weniger eigenem MilitÃ¤r bevorzugen (gleichmÃ¤ÃŸig in
                // ALLE Richtungen expandieren statt sich in eine zu verbeiÃŸen).
                const int sectorPenalty = hqPos.isValid() && !onlyRuleSpacing ? sectorMil[sectorOf(pt)] * 15 : 0;
                const int indirectPenalty = frontDist > 2 && !claimsScarceSpot ? 18 : 0;
                const int landValue =
                  (scarce ? neutralLandValue(pt, claimR) : 0) + goldLandValue
                  + goldProgress * AIParams::get().goldApproachWeight + coalFields * AIParams::get().coalLandWeight
                  + (claimsHarborSpot ? AIParams::get().harborSpotWeight : 0)
                  + (approachesHarborSpot ? static_cast<int>(harborApproach) * kHarborApproachWeight : 0)
                  + (inColony ? AIParams::get().colonyWeight : 0) + colonyCoal * AIParams::get().colonyCoal
                  + (advanceOverseas && inColony && bordersEnemy(pt, claimR) ? kAdvanceBonus : 0);
                int score = frontier * 8 - dist - sectorPenalty - indirectPenalty + landValue;
                // Eine geschlossene Lücke bringt Soldaten in alle Gebäude dahinter, das geht vor
                if(closesGap)
                    score = 20000 - 8 * static_cast<int>(cutOffDistances[gwb.getIdx(pt)]);
                else if(atSpearhead)
                    score = kSpearheadScore + landValue - 8 * static_cast<int>(enemyDistance);
                cands.emplace_back(score, pt);
            }
        }
        numCands += cands.size();
        if(!cands.empty())
            hasRoomForMilitary_ = true;
        sortCandidates(cands, std::greater<>());
        int tries = 0;
        for(const auto& c : cands)
        {
            // Erst die Baustelle neben dem besten Platz fertig bauen, statt das knappe Material zu verteilen
            if(waitsForSites && !isMilitaryAllowedAt(c.second))
                return false;
            // Der Platz an der Lücke zählt, auch wenn die Straße dorthin lang wird
            // aufgeschobene Anbindung (korrekt, ohne Konflikte)
            const BuildingType smallest = smallestFor(bt, c.second);
            const bool isLongRoadWorthwhile = isNearGap(c.second) || (c.first >= kSpearheadScore && longRoadToEnemy);
            if(placeAt(smallest, c.second, false, isLongRoadWorthwhile ? kLongConnectRadius : kConnectRadius))
            {
                placed = true;
                lastMilitarySiteGF_ = currentGF_;
                break;
            }
            unreachableSites_[gwb.getIdx(c.second)] = currentGF_;
            unreachable.emplace_back(c.first, c.second, bt);
            if(++tries >= 15)
                break;
        }
        if(placed)
            break;
    }
    // Mit jedem fertigen Militärgebäude wächst das Land, erst danach steht fest, dass kein Platz mehr ist
    if(canPayAny && numCands == 0 && !isOpeningBuilding && !denseEnough
       && totalMilitary() == static_cast<int>(numMilitary()))
        hasRoomForMilitary_ = false;
    if(!placed && numCands == 0 && !isOpeningBuilding && !scarce && !denseEnough && !waitsForSites)
        placed = placeMilitaryInSecondRow(buildTypes);
    // Ohne Erz im eigenen Land gibt es keine Waffen, dann lohnt sich auch eine lange Straße zu neuem Land
    const bool longRoadForLand =
      AIParams::get().longRoadsForLand != 0
      && (lacksOre(BuildingType::IronMine, AIResource::Ironore) || lacksOre(BuildingType::CoalMine, AIResource::Coal));
    if(!placed && longRoadForLand && soldiersAvailable() > totalMilitary())
    {
        constexpr std::size_t kMaxTries = 5;
        std::stable_sort(unreachable.begin(), unreachable.end(),
                         [](const auto& a, const auto& b) { return std::get<0>(a) > std::get<0>(b); });
        if(unreachable.size() > kMaxTries)
            unreachable.resize(kMaxTries);
        placed = std::any_of(unreachable.begin(), unreachable.end(), [&](const auto& spot) {
            return placeAt(std::get<2>(spot), std::get<1>(spot), false, kLongConnectRadius);
        });
    }

    if(std::getenv("RTTR_AI_DEBUG"))
    {
        // Stall-Diagnose: nur Mittel-/SpÃ¤tspiel (genug GebÃ¤ude), gestichprobt.
        static int dbgm = 0;
        if(milPos.size() >= 6 && dbgm < 120)
        {
            ++dbgm;
            std::cerr << "[placeMil] milPos=" << milPos.size() << " cands=" << numCands << " placed=" << placed << "\n";
        }
    }
    return placed;
}

bool AdvancedAIPlayer::placeMilitaryInSecondRow(const std::vector<BuildingType>& buildTypes)
{
    const int minGain = AIParams::get().secondRowMinGain;
    if(minGain <= 0)
        return false;
    // Wartet eine Armee, zählt der Weg zum Gegner mehr als viel Land
    constexpr int kEnemyDistanceWeight = 2;
    const std::vector<unsigned> enemyDistances =
      AIParams::get().advanceToEnemy != 0 && hasIdleArmy() ? walkDistancesToEnemy() : std::vector<unsigned>();
    const auto distancePenalty = [&](MapPoint pt) {
        const unsigned distance = enemyDistances.empty() ? 0 : enemyDistances[gwb.getIdx(pt)];
        return distance == UINT_MAX ? 1000 : kEnemyDistanceWeight * static_cast<int>(distance);
    };
    const std::vector<unsigned> fullLands = landsWithoutNeedForGarrisons();
    using Spot = std::tuple<int, MapPoint, BuildingType>;
    std::vector<Spot> cands;
    std::vector<Spot> unreachable;
    const auto placeBest = [&]() {
        std::stable_sort(cands.begin(), cands.end(),
                         [](const Spot& a, const Spot& b) { return std::get<0>(a) > std::get<0>(b); });
        constexpr std::size_t kMaxTries = 15;
        if(cands.size() > kMaxTries)
            cands.resize(kMaxTries);
        for(const Spot& spot : cands)
        {
            if(placeAt(std::get<2>(spot), std::get<1>(spot), false, kConnectRadius))
                return true;
            unreachableSites_[gwb.getIdx(std::get<1>(spot))] = currentGF_;
            unreachable.push_back(spot);
        }
        cands.clear();
        return false;
    };
    for(const BuildingType bt : buildTypes)
    {
        if(!aii.canBuildBuildingtype(bt) || !canAfford(bt))
            continue;
        const BuildingQuality size = chainOf(bt).size;
        const unsigned radius = milClaimRadius(bt);
        RTTR_FOREACH_PT(MapPoint, gwb.getSize())
        {
            if(!aii.isOwnTerritory(pt) || !canUseBq(aii.getBuildingQuality(pt), size) || isKnownUnreachable(pt)
               || isNearPendingSite(pt) || isReservedForHarbor(bt, pt) || !isMilitaryAllowedAt(pt)
               || isCutOff(gwb.getNeighbour(pt, Direction::SouthEast))
               || helpers::contains(fullLands, landRegions_[gwb.getIdx(pt)]))
                continue;
            const int gain = neutralLandValue(pt, radius);
            if(gain >= minGain)
                cands.emplace_back(gain - distancePenalty(pt), pt, bt);
        }
        // Mit wartender Armee entscheidet der Platz, nicht die Gebäudeart
        if(enemyDistances.empty() && placeBest())
            return true;
    }
    if(placeBest())
        return true;
    // Sonst bleibt die Ausbreitung trotz vieler übriger Bretter stehen
    constexpr std::size_t kMaxLongRoadTries = 5;
    std::stable_sort(unreachable.begin(), unreachable.end(),
                     [](const Spot& a, const Spot& b) { return std::get<0>(a) > std::get<0>(b); });
    if(unreachable.size() > kMaxLongRoadTries)
        unreachable.resize(kMaxLongRoadTries);
    return std::any_of(unreachable.begin(), unreachable.end(), [&](const auto& spot) {
        return placeAt(std::get<2>(spot), std::get<1>(spot), false, kLongConnectRadius);
    });
}

// ===========================================================================
// Schicht: MilitÃ¤r (opportunistische Angriffe)
// ===========================================================================
void AdvancedAIPlayer::runMilitary()
{
    if(ggs.objective == GameObjective::EconomyMode && AIParams::get().playerEconomyAttack[playerId] <= 0)
        attackForEconomy();
    else
        tryAttack();
}

bool AdvancedAIPlayer::tryAttack()
{
    const AIParams& P = AIParams::get();
    if(!profile_.attack
       || soldiersAvailable() < P.attackMinSoldiers * static_cast<int>(profile_.attackMinSoldiersPct) / 100)
        return false;
    if(P.attackPlan != 0)
        return attackBestTarget();

    for(const nobMilitary* mb : aii.getMilitaryBuildings())
    {
        for(MapPoint pt : collectPoints(mb->getPos(), kAttackScanRadius))
        {
            if(!aii.isVisible(pt))
                continue;
            const auto* enemy = gwb.getSpecObj<nobMilitary>(pt);
            if(!enemy)
                continue;
            const unsigned char owner = enemy->getPlayer();
            if(owner == playerId || !aii.isPlayerAttackable(owner))
                continue;

            const int frac = std::max(1, soldiersAvailable() * P.attackFractionPct / 100
                                           * static_cast<int>(profile_.attackFractionPct) / 100);
            const auto n = static_cast<unsigned>(frac);
            if(n == 0)
                return false;
            // Mit starken Soldaten angreifen.
            if(aii.Attack(pt, n, true))
                return true;
        }
    }
    return false;
}

std::vector<const nobBaseMilitary*> AdvancedAIPlayer::findLandTargets() const
{
    std::vector<const nobBaseMilitary*> targets;
    for(const nobMilitary* mb : aii.getMilitaryBuildings())
    {
        if(mb->getFrontierDistance() == FrontierDistance::Far)
            continue;
        for(const nobBaseMilitary* target : gwb.lookForMilitaryBuildings(mb->getPos(), 2))
        {
            if(target->getPlayer() != playerId && aii.isPlayerAttackable(target->getPlayer())
               && target->isAttackable(playerId) && aii.isVisible(target->getPos())
               && gwb.calcDistance(mb->getPos(), target->getPos()) < BASE_ATTACKING_DISTANCE
               && std::find(targets.begin(), targets.end(), target) == targets.end())
                targets.push_back(target);
        }
    }
    return targets;
}

bool AdvancedAIPlayer::hasWalkableLandTarget() const
{
    return helpers::containsIf(findLandTargets(), [&](const nobBaseMilitary* target) {
        return helpers::containsIf(aii.getMilitaryBuildings(), [&](const nobMilitary* own) {
            return gwb.calcDistance(own->getPos(), target->getPos()) < BASE_ATTACKING_DISTANCE
                   && gwb.findHumanPath(own->getFlagPos(), target->getFlagPos(), MAX_ATTACKING_RUN_DISTANCE);
        });
    });
}

std::vector<unsigned> AdvancedAIPlayer::attackerStrengths(const nobBaseMilitary& target) const
{
    std::vector<unsigned> strengths;
    for(const nobBaseMilitary* own : gwb.lookForMilitaryBuildings(target.getPos(), 2))
    {
        if(own->getPlayer() != playerId || !BuildingProperties::isMilitary(own->getBuildingType())
           || own->isUnderAttack())
            continue;
        const auto* ownMilitary = static_cast<const nobMilitary*>(own);
        // Ohne Nachschub fiele das eroberte Gebäude gleich wieder, die nächsten kommen besser per Schiff
        if(AIParams::get().holdBridgehead != 0 && numSeaTargets_ > 0 && isSuperior()
           && ownMilitary->getMaxTroopsCt() <= 3 && !onSameLand(own->getPos(), startPositions_[playerId])
           && !isFlagConnected(own->getFlagPos()))
            continue;
        for(const nofPassiveSoldier* soldier : ownMilitary->getSoldiersForAttack(target.getPos()))
            strengths.push_back(soldierStrength(*soldier));
    }
    std::sort(strengths.begin(), strengths.end(), std::greater<>());
    return strengths;
}

AdvancedAIPlayer::LandAttack AdvancedAIPlayer::rateLandAttack(const nobBaseMilitary& target) const
{
    const AIParams& P = AIParams::get();
    const unsigned limit = static_cast<unsigned>(std::max(1, soldiersAvailable() * P.attackFractionPct / 100
                                                               * static_cast<int>(profile_.attackFractionPct) / 100));
    const std::vector<unsigned> strengths = attackerStrengths(target);
    if(strengths.empty())
        return {};
    // Es ziehen die stärksten los, aber höchstens so viele, wie der Angriff umfassen darf
    const unsigned attackers = std::min<unsigned>(strengths.size(), limit);
    const unsigned strength = std::accumulate(strengths.begin(), strengths.begin() + attackers, 0u);
    // Hauptquartier und Hafen: Besatzung ist nicht sichtbar, nur ob jemand verteidigt.
    unsigned defence = 1;
    if(BuildingProperties::isMilitary(target.getBuildingType()))
    {
        unsigned garrison = 0;
        for(const nofPassiveSoldier& soldier : static_cast<const nobMilitary&>(target).getTroops())
            garrison += soldierStrength(soldier);
        defence = std::max(1u, garrison);
    } else if(target.defendersAvailable())
        defence = std::max(1u, strength / 2);
    return {strength * 100 / defence, attackers};
}

void AdvancedAIPlayer::retakeLostBuildings()
{
    const int minRatio = AIParams::get().retakePct;
    if(minRatio <= 0 || !profile_.attack)
    {
        lostBuildings_.clear();
        return;
    }
    constexpr unsigned kMaxGF = 1500; // danach ist es meist wieder voll besetzt
    helpers::eraseIf(lostBuildings_, [&](const LostBuilding& lost) {
        const auto* target = gwb.getSpecObj<nobMilitary>(lost.pos);
        if(currentGF_ - lost.gf > kMaxGF || !target || target->getPlayer() == playerId)
            return true;
        if(target->isBeingCaptured() || !target->isAttackable(playerId) || !aii.isVisible(lost.pos))
            return false;
        const LandAttack attack = rateLandAttack(*target);
        if(attack.attackers == 0 || attack.ratio < static_cast<unsigned>(minRatio))
            return false;
        if(aii.Attack(lost.pos, attack.attackers, true))
            lastAttackGF_ = currentGF_;
        return true;
    });
}

bool AdvancedAIPlayer::attackBestTarget()
{
    const AIParams& P = AIParams::get();
    const std::vector<const nobBaseMilitary*> targets = findLandTargets();

    numLandTargets_ = targets.size();
    if(!targets.empty())
        lastLandTargetGF_ = currentGF_;
    const nobBaseMilitary* best = nullptr;
    unsigned bestScore = 0;
    unsigned bestAttackers = 0;
    // Bestes Ziel, für das die eigenen Soldaten allein nicht reichen
    const nobBaseMilitary* shared = nullptr;
    unsigned sharedRatio = 0;
    // Bei großer Übermacht lohnt sich auch ein ausgeglichener Kampf
    const bool isDominant =
      P.dominantStrengthPct > 0 && strengthPercent().value_or(0) >= static_cast<unsigned>(P.dominantStrengthPct);
    const unsigned minRatio = static_cast<unsigned>(
      std::max(0, isDominant ? std::min(P.attackStrengthPct, P.dominantAttackPct) : P.attackStrengthPct));
    const unsigned minSharedRatio = static_cast<unsigned>(std::max(0, P.attackStrengthPct * P.teamProposePct / 100));
    const bool hasFocus = focusEnemy_ && currentGF_ < focusUntilGF_;
    for(const nobBaseMilitary* target : targets)
    {
        const LandAttack attack = rateLandAttack(*target);
        if(attack.attackers == 0)
            continue;
        lastContactGF_ = currentGF_;
        lastLandContactGF_ = currentGF_;
        const unsigned score = hasFocus && target->getPlayer() == *focusEnemy_ ?
                                 attack.ratio * static_cast<unsigned>(std::max(0, P.teamFocusPct)) / 100 :
                                 attack.ratio;
        if(attack.ratio >= minRatio && score > bestScore)
        {
            best = target;
            bestScore = score;
            bestAttackers = attack.attackers;
        } else if(attack.ratio < minRatio && attack.ratio >= minSharedRatio && attack.ratio > sharedRatio)
        {
            shared = target;
            sharedRatio = attack.ratio;
        }
    }
    if(!best)
    {
        if(shared)
            proposeAttack(*shared, sharedRatio);
        return false;
    }
    if(!aii.Attack(best->getPos(), bestAttackers, true))
        return false;
    announceAttack(*best);
    lastAttackGF_ = currentGF_;
    return true;
}

// ===========================================================================
// Schicht: AufklÃ¤rung (Geologen zur Erzsuche)
// ===========================================================================
void AdvancedAIPlayer::runScouting()
{
    // Weiter prospektieren, solange wir MEHR Minen wollen, als wir haben (skaliert
    // mit der Nahrung), und Geologen verfÃ¼gbar sind. FrÃ¼her war hier hart bei 2
    // Minen Schluss -> es wurde nie nach weiterem Erz gesucht, also nie mehr als
    // ~2 Minen gebaut, selbst bei reichlich Nahrung/Bergfeldern.
    const int wantMines = desiredCount(BuildingType::CoalMine) + desiredCount(BuildingType::IronMine)
                          + desiredCount(BuildingType::GoldMine);
    const int haveMines = total(BuildingType::CoalMine) + total(BuildingType::IronMine) + total(BuildingType::GoldMine);
    if(haveMines >= wantMines || stock(Job::Geologist) == 0)
        return;

    // Geologen von Lager- UND MilitÃ¤rgebÃ¤ude-Flaggen losschicken (MilitÃ¤rgebÃ¤ude
    // liegen am Territoriumsrand, nÃ¤her an Bergen). NUR, wenn ein UNERFORSCHTES
    // Bergwerksfeld in Reichweite ist: ein Bergplatz (Mine-BQ) OHNE Geologen-Schild.
    // Schon vermessene Berge (mit Schild) erneut anzusteuern ist sinnlos (der Geologe
    // meidet beschilderte Felder ohnehin und liefe nur herum) -> das war das
    // "unsinnig oft". FrÃ¼he/schnelle Erzsuche bleibt aber wichtig (Eisen fÃ¼r Waffen),
    // daher KEINE kÃ¼nstliche Bremse: sind noch unerforschte Berge da, wird gesucht;
    // sind alle vermessen, hÃ¶rt es von selbst auf.
    std::vector<MapPoint> origins;
    for(const nobBaseWarehouse* wh : aii.getStorehouses())
        origins.push_back(wh->getPos());
    for(const nobMilitary* mb : aii.getMilitaryBuildings())
        origins.push_back(mb->getPos());

    int maxDispatched = 4;
    if(AIParams::get().keepHammers > 0 && !usefulHarbors_.empty() && stock(Job::Shipwright) == 0)
    {
        // Sind alle unterwegs, macht das Lager aus jedem Hammer einen neuen. Fehlt der letzte dem Schiffsbauer und gibt
        // es keine Kohle, kommt nie ein Schiff
        int available = std::max(0, stock(GoodType::Hammer) - AIParams::get().keepHammers);
        for(const nobBaseWarehouse* wh : aii.getStorehouses())
            available += static_cast<int>(wh->getNumRealFigures(Job::Geologist));
        maxDispatched = std::min(maxDispatched, available);
    }
    if(maxDispatched <= 0)
        return;
    int dispatched = 0;
    for(MapPoint o : origins)
    {
        bool unsurveyedMountain = false;
        for(MapPoint pt : collectPoints(o, kSearchRadius + 6))
        {
            if(canUseBq(aii.getBuildingQuality(pt), BuildingQuality::Mine)
               && !gwb.getSpecObj<noSign>(pt)) // Mine-BQ ohne Schild = noch nicht vermessen
            {
                unsurveyedMountain = true;
                break;
            }
        }
        if(!unsurveyedMountain)
            continue;
        aii.CallSpecialist(gwb.getNeighbour(o, Direction::SouthEast), Job::Geologist);
        if(++dispatched >= maxDispatched)
            break;
    }
}

// ===========================================================================
// Schicht: Einstellungen (MilitÃ¤r- und Werkzeugregler)
// ===========================================================================
void AdvancedAIPlayer::adjustSettings()
{
    updateEconomyGoals();
    pauseForEconomyGoals();
    adjustMilitarySettings();
    // Warenverteilung nur bei Nahrung und Eisen ändern. Bei Kohle passt die Voreinstellung:
    // Die Münzprägerei hat dort schon den höchsten Anteil.
    adjustDistribution();
    adjustTransport();

    // --- Werkzeugproduktion: BEDARFSGERECHT (nicht mehr fix) ---
    adjustToolProduction();
    limitSurplus();
    limitArmorProduction();
    manageTemples();
    manageCharburners();
    manageRecruitWarehouse();

    // --- Gold-Kette: BefÃ¶rderung von Soldaten sicherstellen ---
    ensureUpgradeBuilding();
    manageMilitaryGold();
    manageArmor();
}

void AdvancedAIPlayer::adjustMilitarySettings()
{
    if(!hasNearFront())
        lastLandContactGF_ = currentGF_;
    adjustMidGarrisons();
    // --- MilitÃ¤reinstellungen (8 Schieberegler, vgl. SettingsTypes.h) ---
    // Tendenz: Grenze voll besetzen, Inland leeren, moderat rekrutieren.
    // Hinweis: Die Skala ist enginedefiniert; die Engine begrenzt die Werte.
    // Werte aus AIParams (tunebar): 0=Rekrut, 1=VerteidigerstÃ¤rke, 2=aktive
    // Verteidiger, 3=AngriffsstÃ¤rke, 4..7=Besatzung Inland/Mittel/Hafen/Grenze.
    const AIParams& P = AIParams::get();
    MilitarySettings ms{};
    for(unsigned i = 0; i < 8; ++i)
        ms[i] = static_cast<uint8_t>(
          std::clamp<int>(P.milSettings[i] + profile_.milSettingsBonus[i], 0, MILITARY_SETTINGS_SCALE[i]));
    // Soldaten im Hinterland fehlen als Reserve für die Front. Mit Kaserne begrenzt
    // managePromotionHub die übrigen Gebäude, der Regler muss dafür ganz offen sein.
    if(P.promotionHub != 0 && promotionHubPos_.isValid())
        ms[4] = MILITARY_SETTINGS_SCALE[4];
    else if(soldiersScarce())
        ms[4] = 0;
    else if(P.inlandReserve >= 0)
        ms[4] = static_cast<uint8_t>(std::min<int>(P.inlandReserve, MILITARY_SETTINGS_SCALE[4]));
    // Wird jenseits des Meers mit Nachschub gekämpft, fehlen dort die Soldaten, die sonst an den Häfen warten
    constexpr unsigned kEnoughStoredSoldiers = 10;
    // Gefreite bleiben sonst im Lager, bis die Kaserne sie befördert
    if(P.maxHarborGarrison > 0 && numStoredSoldiers() >= 2 * kEnoughStoredSoldiers && fightsFromHarbors())
        ms[6] = MILITARY_SETTINGS_SCALE[6];
    if(gathersForLanding())
        ms[6] = MILITARY_SETTINGS_SCALE[6];
    // Gibt es dort gerade nichts anzugreifen, gehen sie besser wieder von den Häfen aus an andere Küsten
    constexpr unsigned kLandFrontGF = 5000;
    if(P.bridgeheadHarbor != 0 && currentGF_ < lastLandTargetGF_ + kLandFrontGF && hasBridgeheadHarbor())
    {
        ms[5] = MILITARY_SETTINGS_SCALE[5];
        if(numStoredSoldiers() < kEnoughStoredSoldiers)
            ms[6] = 0;
    }
    // Der letzte Gegner ist oft näher, als die schwach besetzten Gebäude sehen. Ohne Ziele an anderen Küsten sitzen die
    // Soldaten an den Häfen nur herum
    if(P.fillFrontOverseas != 0 && currentGF_ >= nextSeaAttackGF_ + kLandFrontGF && hasSuppliedFrontOverseas())
    {
        // Kommt sie von dieser Front aus nicht weiter, geht es nur mit einer Landung weiter
        const bool attacksByLanding = numSeaTargets_ > 0 && currentGF_ >= lastAttackGF_ + 2 * kLandFrontGF;
        ms[5] = MILITARY_SETTINGS_SCALE[5];
        // Ist die Front voll, sitzt der Rest sonst stundenlang im Lager und ist für keine Landung bereit
        constexpr unsigned kSpareGF = 12000;
        if(P.spareForHarbors > 0 && numStoredSoldiers() >= static_cast<unsigned>(P.spareForHarbors)
           && isFrontOverseasFull())
            spareSoldiersUntil_ = currentGF_ + kSpareGF;
        ms[6] = attacksByLanding || currentGF_ < spareSoldiersUntil_ ? MILITARY_SETTINGS_SCALE[6] : 0;
    }
    // Besatzung nach Frontentfernung (mil4=Inland .. mil7=Grenze) kommt jetzt aus
    // AIParams und ist damit OPTIMIERBAR. Default {â€¦,4,6,8,8}: Inland klein, Front
    // voll -> die Engine schiebt Ã¼berzÃ¤hlige Inland-Soldaten fortlaufend an die
    // Grenze (sicher, da die FrontnÃ¤he jeden Tick neu bewertet wird; ein per-
    // GebÃ¤ude-Limit hÃ¤tte eine ~1000-GF-LÃ¼cke -> GebÃ¤udeverluste). Das +1-
    // Grundlevel hÃ¤lt Inland-Bauten besetzt, das BefÃ¶rderungs-GebÃ¤ude behÃ¤lt genug.
    ms[5] = static_cast<uint8_t>(std::min<int>(ms[5] + extraMidGarrison_, MILITARY_SETTINGS_SCALE[5]));
    // Liegt die Kaserne in der zweiten Reihe, braucht sie trotzdem von jedem Dienstgrad einen
    constexpr uint8_t kMidHubGarrison = 5;
    const auto* hub = promotionHubPos_.isValid() ? gwb.getSpecObj<nobMilitary>(promotionHubPos_) : nullptr;
    if(hub && keepsPromotionHub() && hub->getFrontierDistance() == FrontierDistance::Mid)
        ms[5] = std::max(ms[5], kMidHubGarrison);
    aii.ChangeMilitary(ms);
}

void AdvancedAIPlayer::manageRecruitWarehouse()
{
    const auto& warehouses = aii.getStorehouses();
    if(warehouses.size() < 2)
        return;
    if(aii.getBuildings(BuildingType::Brewery).empty() || aii.getBuildings(BuildingType::Armory).empty())
        return;

    auto nearestProductionDistance = [&](MapPoint whPos, BuildingType bt) {
        unsigned best = UINT_MAX;
        for(const nobUsual* bld : aii.getBuildings(bt))
            best = std::min(best, gwb.calcDistance(whPos, bld->getPos()));
        return best;
    };

    const nobBaseWarehouse* target = nullptr;
    unsigned bestScore = UINT_MAX;
    for(const nobBaseWarehouse* wh : warehouses)
    {
        const unsigned beerDist = nearestProductionDistance(wh->getPos(), BuildingType::Brewery);
        const unsigned armoryDist = nearestProductionDistance(wh->getPos(), BuildingType::Armory);
        if(beerDist == UINT_MAX || armoryDist == UINT_MAX)
            continue;
        const unsigned score = beerDist + armoryDist;
        if(score < bestScore)
        {
            bestScore = score;
            target = wh;
        }
    }
    if(!target)
        return;

    const GoodType recruitGoods[] = {GoodType::Beer, GoodType::Sword, GoodType::ShieldRomans};
    for(const nobBaseWarehouse* wh : warehouses)
    {
        const bool isTarget = wh->getPos() == target->getPos();
        const InventorySetting desired(isTarget ? EInventorySetting::Collect : EInventorySetting::Send);
        for(const GoodType good : recruitGoods)
            if(wh->getInventorySetting(good) != desired)
                aii.SetInventorySetting(wh->getPos(), good, desired);
    }
}

bool AdvancedAIPlayer::minersStarving() const
{
    const int minProductivity = AIParams::get().minMineProductivity;
    int mines = 0, productivity = 0;
    for(const BuildingType bt : {BuildingType::CoalMine, BuildingType::IronMine, BuildingType::GoldMine})
    {
        for(const nobUsual* mine : aii.getBuildings(bt))
        {
            if(!mine->hasWorker())
                continue;
            ++mines;
            productivity += mine->getProductivity();
        }
    }
    constexpr int kMinMines = 5; // vorher schwankt der Wert zu stark
    if(mines < kMinMines || productivity >= mines * minProductivity)
        return false;
    // Neue Bergwerke arbeiten anfangs nur wenig, ohne dass Nahrung fehlt
    const int foodStock = stock(GoodType::Fish) + stock(GoodType::Meat) + stock(GoodType::Bread);
    return foodStock < 4 * mines;
}

void AdvancedAIPlayer::adjustTransport()
{
    if(transportSet_ || AIParams::get().toolTransport == 0)
        return;
    TransportOrders order = getOrderingFromTransportPrio(STD_TRANSPORT_PRIO);
    // Nur Münzen und Waffen gehen vor
    // NOLINTNEXTLINE(readability-qualified-auto)
    const auto itTools = order.begin() + getTransportPrioFromOrdering(order, GoodType::PickAxe);
    // NOLINTNEXTLINE(readability-qualified-auto)
    const auto itTarget = order.begin() + getTransportPrioFromOrdering(order, GoodType::Sword) + 1;
    std::rotate(itTarget, itTools, itTools + 1);
    transportSet_ = aii.ChangeTransport(order);
}

void AdvancedAIPlayer::adjustDistribution()
{
    const AIParams& P = AIParams::get();
    if(P.foodPlan == 0 && P.toolIronShare <= 0)
        return;
    // Voreingestellt bekommt Gold die meiste Nahrung und Kohle die wenigste. Schmelze, Schmiede und
    // Prägerei brauchen aber je eine Kohle, sonst bleiben Eisenerz und Gold liegen.
    constexpr int kMaxShare = 10;
    constexpr int kUnusedOre = 8;
    constexpr int kTanneryBoards = 4;
    constexpr int kMillShareForBeer = 2;
    const int coalMines = std::max(1, countBuildings(BuildingType::CoalMine));
    // Liegt weit mehr Kohle als Erz herum, bringt das Essen in den anderen Bergwerken mehr
    const int unusedCoal = stock(GoodType::Coal) - 3 * (stock(GoodType::IronOre) + stock(GoodType::Gold));
    const bool hasCoalGlut = P.coalGlut > 0 && unusedCoal >= P.coalGlut;
    const auto share = [&](const BuildingType mine, const GoodType ore) {
        if(stock(ore) >= kUnusedOre && stock(ore) > stock(GoodType::Coal))
            return 1;
        if(hasCoalGlut)
            return kMaxShare;
        return std::clamp(countBuildings(mine) * kMaxShare / coalMines, 1, kMaxShare);
    };
    const bool lacksBeer = P.grainForBeer > 0 && stock(GoodType::Sword) - stock(GoodType::Beer) >= P.grainForBeer;
    Distributions distribution;
    bool changed = false;
    for(unsigned i = 0; i < distribution.size(); ++i)
    {
        const auto& [good, building, standard] = distributionMap[i];
        int value = standard;
        if(good == GoodType::Fish && P.foodPlan != 0)
        {
            if(building == BuildingType::CoalMine)
                value = hasCoalGlut ? 1 : kMaxShare;
            else if(building == BuildingType::IronMine)
                value = share(building, GoodType::IronOre);
            else if(building == BuildingType::GoldMine)
            {
                value = share(building, GoodType::Gold);
                // Die ersten Münzen entscheiden frühe Kämpfe, und bei wenig Essen geht das Goldbergwerk sonst leer aus
                if(stock(GoodType::Gold) < kUnusedOre)
                    value = std::max(value, P.goldFoodShare);
            }
        } else if(good == GoodType::Iron && building == BuildingType::Metalworks && P.toolIronShare > 0)
            value = std::min(P.toolIronShare, kMaxShare); // sonst kommen Sensen, Bögen und Angeln zu spät
        else if(good == GoodType::Coal && P.oreForCoalShare > 0 && stock(GoodType::IronOre) >= P.oreForCoalShare
                && stock(GoodType::IronOre) > stock(GoodType::Gold) && stock(GoodType::Coins) >= P.coinsForCoalShare)
        {
            // Münzen befördern nur, wer schon Waffen hat
            if(building == BuildingType::Ironsmelter)
                value = kMaxShare;
            else if(building == BuildingType::Mint)
                value = P.mintCoalShare;
        } else if(good == GoodType::Ham && building == BuildingType::Skinner && usesLeather())
            value = kMaxShare;
        else if(good == GoodType::Boards && building == BuildingType::Shipyard && aii.getNumShips() > 0
                && countBuildings(BuildingType::Sawmill) == 0)
            value = 0; // die letzten Bretter braucht die erste Kolonie
        else if(good == GoodType::Boards && building == BuildingType::Tannery && usesLeather())
            value = kTanneryBoards;
        else if(good == GoodType::Grain && lacksBeer)
        {
            // Schwerter ohne Bier werden nicht zu Soldaten
            if(building == BuildingType::Brewery)
                value = kMaxShare;
            else if(building == BuildingType::Mill)
                value = kMillShareForBeer;
            else
                value = 1;
        }
        distribution[i] = static_cast<uint8_t>(value);
        changed |= !distribution_ || (*distribution_)[i] != distribution[i];
    }
    if(changed && aii.ChangeDistribution(distribution))
        distribution_ = distribution;
}

bool AdvancedAIPlayer::needsIronForSoldiers() const
{
    const AIParams& P = AIParams::get();
    if(P.boardsForSoldiers <= 0 || !soldiersScarce() || countBuildings(BuildingType::Armory) == 0
       || stock(GoodType::Beer) < P.beerForSoldiers || uncommittedMaterial().boards < P.boardsForSoldiers)
        return false;
    // Bleibt trotzdem Eisen liegen, fehlen eher Hämmer für weitere Schmieden
    if(armoriesForUnusedIron() > 0)
        return false;
    // Ein paar Lagerwaren mehr bringen kein Land, solange niemand neue Militärgebäude besetzen kann
    return stock(GoodType::Fish) + stock(GoodType::Meat) + stock(GoodType::Bread) >= P.foodForSoldiers;
}

bool AdvancedAIPlayer::mintNeedsCrucible() const
{
    if(AIParams::get().mintBeforeWeapons == 0 || total(BuildingType::GoldMine) == 0
       || stock(GoodType::Crucible) + stock(Job::Minter) > 0)
        return false;
    // Der Tiegel braucht Zeit, deshalb schon bestellen, wenn das Goldbergwerk fertig ist
    return countBuildings(BuildingType::GoldMine) > 0 || total(BuildingType::Mint) > 0;
}

bool AdvancedAIPlayer::armoryNeedsHammer() const
{
    return armoriesForUnusedIron() > 0 && staffableCount(BuildingType::Armory) < wantedCount(BuildingType::Armory);
}

bool AdvancedAIPlayer::smelterNeedsCrucible() const
{
    const int minUnused = AIParams::get().crucibleForUnusedOre;
    return minUnused > 0 && stock(GoodType::IronOre) >= minUnused && stock(GoodType::Coal) >= minUnused
           && staffableCount(BuildingType::Ironsmelter) < wantedCount(BuildingType::Ironsmelter);
}

void AdvancedAIPlayer::limitToolDemand(helpers::EnumArray<int, Tool>& demand) const
{
    if(!ggs.isEnabled(AddonId::TOOL_ORDERING))
        return;
    // Die Schlosserei wählt unter allen Bestellungen zufällig: Nur das Dringendste bestellen, sonst
    // kommen Spitzhacken erst nach Bögen und Angeln. Holz und Bretter zuerst, dann der Bergbau.
    std::array<Tool, helpers::NumEnumValues_v<Tool>> urgency = {
      Tool::Saw,        Tool::Axe,    Tool::PickAxe,    Tool::Crucible, Tool::Tongs,  Tool::Scythe,
      Tool::Rollingpin, Tool::Hammer, Tool::RodAndLine, Tool::Bow,      Tool::Shovel, Tool::Cleaver};
    if(AIParams::get().bowsFirst != 0)
    {
        // NOLINTNEXTLINE(readability-qualified-auto)
        const auto itBow = std::find(urgency.begin(), urgency.end(), Tool::Bow);
        // NOLINTNEXTLINE(readability-qualified-auto)
        const auto itPickAxe = std::find(urgency.begin(), urgency.end(), Tool::PickAxe);
        std::rotate(itPickAxe + 1, itBow, itBow + 1);
    }
    // Liegen Bretter auf Lager, hat die Holzkette Zeit
    if(uncommittedMaterial().boards >= AIParams::get().surplusBoards)
        std::rotate(urgency.begin(), urgency.begin() + 2, urgency.end());
    // Hungern die Bergleute, bringen Bauern, Jäger und Fischer mehr als weitere Bergwerke
    if(minersStarving())
    {
        std::stable_partition(urgency.begin(), urgency.end(), [](const Tool t) {
            return t == Tool::Scythe || t == Tool::Bow || t == Tool::RodAndLine || t == Tool::Rollingpin;
        });
        demand[Tool::PickAxe] = 0;
    }
    // Ohne Kürschner gibt es keine Rüstungen, und das Beil kommt sonst zuletzt
    if(wantedCount(BuildingType::Skinner) > 0 && staffableCount(BuildingType::Skinner) == 0)
    {
        // NOLINTNEXTLINE(readability-qualified-auto)
        const auto itPickAxe = std::find(urgency.begin(), urgency.end(), Tool::PickAxe);
        // NOLINTNEXTLINE(readability-qualified-auto)
        const auto itCleaver = std::find(urgency.begin(), urgency.end(), Tool::Cleaver);
        if(itPickAxe < itCleaver)
            std::rotate(itPickAxe + 1, itCleaver, itCleaver + 1);
    }
    // Bleibt Erz liegen, bringt eine weitere Schmelze sofort mehr Eisen
    constexpr int kUnusedOre = 6;
    if(mintNeedsCrucible() || (stock(GoodType::IronOre) >= kUnusedOre && stock(GoodType::Coal) >= kUnusedOre))
    {
        // NOLINTNEXTLINE(readability-qualified-auto)
        const auto it = std::find(urgency.begin(), urgency.end(), Tool::Crucible);
        std::rotate(urgency.begin(), it, it + 1);
    }
    // Ohne Schiffsbauer steht die Werft still, und der Hafen nützt nichts
    if(numHammersForShipwright() > 0 || armoryNeedsHammer())
    {
        // NOLINTNEXTLINE(readability-qualified-auto)
        const auto it = std::find(urgency.begin(), urgency.end(), Tool::Hammer);
        std::rotate(urgency.begin(), it, it + 1);
    }
    // Ohne Förster geht der Holzkette bald der Wald aus. Mit mehr Startwaren liegen genug Schaufeln bereit
    if(AIParams::get().shovelForForester != 0 && ggs.startWares < StartWares::Normal
       && staffableCount(BuildingType::Forester) < wantedCount(BuildingType::Forester))
    {
        // NOLINTNEXTLINE(readability-qualified-auto)
        const auto itShovel = std::find(urgency.begin(), urgency.end(), Tool::Shovel);
        // NOLINTNEXTLINE(readability-qualified-auto)
        const auto itAxe = std::find(urgency.begin(), urgency.end(), Tool::Axe);
        if(itAxe < itShovel)
            std::rotate(itAxe + 1, itShovel, itShovel + 1);
    }
    // Ein einziges Werkzeug bringt die fertige Kette in Gang
    for(const auto& [bt, tool] :
        {std::make_pair(BuildingType::Tannery, Tool::Saw), std::make_pair(BuildingType::Skinner, Tool::Cleaver),
         std::make_pair(BuildingType::LeatherWorks, Tool::Tongs)})
    {
        if(lacksWorker(bt))
        {
            // NOLINTNEXTLINE(readability-qualified-auto)
            const auto it = std::find(urgency.begin(), urgency.end(), tool);
            std::rotate(urgency.begin(), it, it + 1);
        }
    }
    int free = AIParams::get().ordersPerMetalworks * std::max(1, countBuildings(BuildingType::Metalworks));
    // Erst von jedem Werkzeug eines, damit kein Bedarf auf Dauer leer ausgeht
    helpers::EnumArray<int, Tool> limited{};
    for(int count = 1; free > 0 && count <= 2; ++count)
    {
        for(const Tool t : urgency)
        {
            if(free > 0 && demand[t] >= count)
            {
                ++limited[t];
                --free;
            }
        }
    }
    demand = limited;
}

int AdvancedAIPlayer::usableCoal() const
{
    if(AIParams::get().onlyStoredCoal == 0)
        return stock(GoodType::Coal);
    // Auf überfüllten oder abgerissenen Straßen kann Kohle lange festhängen
    int coal = 0;
    for(const nobBaseWarehouse* wh : aii.getStorehouses())
        coal += static_cast<int>(wh->getNumRealWares(GoodType::Coal));
    return coal;
}

bool AdvancedAIPlayer::isIronOreScarce() const
{
    const int limit = AIParams::get().scarceIronOre;
    if(limit <= 0 || total(BuildingType::IronMine) == 0)
        return false;
    int amount = 0;
    RTTR_FOREACH_PT(MapPoint, gwb.getSize())
    {
        const Resource resource = gwb.getNode(pt).resources;
        if(aii.isOwnTerritory(pt) && resource.getType() == ResourceType::Iron)
            amount += resource.getAmount();
        if(amount >= limit)
            return false;
    }
    return true;
}

void AdvancedAIPlayer::adjustToolProduction()
{
    // Die WIRTSCHAFTLICH ESSENZIELLEN Werkzeuge (fÃ¼r Holz/Bretter/Stein/Nahrung/Bau).
    // Nur diese â€“ die seltenen wÃ¼rden den EINEN Schlosser verzetteln.
    ToolSettings ts{};
    helpers::EnumArray<int8_t, Tool> orderDelta{};
    bool anyOrder = false;

    const AIParams& P = AIParams::get();
    auto demand = calculateToolDemand();
    const int staffableMiners = maxWorkers(aii.getInventory(), Job::Miner);
    const bool crucibleFirst = P.toolPlan != 0 && mintNeedsCrucible();
    if(crucibleFirst)
        demand[Tool::Crucible] = std::max(demand[Tool::Crucible], 1);
    // Vorhandene Bauarbeiter verdecken diesen Bedarf
    const int shipwrightHammers = numHammersForShipwright();
    const bool shipwrightFirst = shipwrightHammers > 0;
    if(numShipsHidingCoast() > 0)
    {
        const int missingScouts =
          static_cast<int>(ggs.getNumScoutsExpedition() * aii.getNumShips()) - stock(Job::Scout) - stock(GoodType::Bow);
        demand[Tool::Bow] = std::max(demand[Tool::Bow], missingScouts);
    }
    if(needsIronForSoldiers())
    {
        for(const Tool t : {Tool::Saw, Tool::Axe, Tool::Scythe, Tool::Rollingpin, Tool::Hammer, Tool::RodAndLine,
                            Tool::Bow, Tool::Shovel, Tool::Cleaver})
            demand[t] = 0;
        // Eine fertige Gerberei ohne Gerber hält alle Rüstungen auf
        if(lacksWorker(BuildingType::Tannery))
            demand[Tool::Saw] = 1;
        if(lacksWorker(BuildingType::Skinner))
            demand[Tool::Cleaver] = 1;
    }
    if(P.toolPlan != 0)
        limitToolDemand(demand);
    demand[Tool::Bow] = std::max(demand[Tool::Bow], missingScoutsForShip() - stock(GoodType::Bow));
    // Auch wenn das Eisen sonst den Soldaten gehört: Ohne Schiffsbauer nützt der Hafen nichts
    demand[Tool::Hammer] = std::max(demand[Tool::Hammer], shipwrightHammers);
    int toolPressure = 0;
    int basicToolPressure = 0;
    for(const Tool t : helpers::enumRange<Tool>())
    {
        int queued = 0;
        if(ggs.isEnabled(AddonId::TOOL_ORDERING))
            queued = static_cast<int>(player.getToolsOrdered(t));
        const int pressure = std::max(demand[t], queued);
        toolPressure += pressure;
        if(t == Tool::Saw || t == Tool::Axe || t == Tool::PickAxe || t == Tool::Hammer || t == Tool::Shovel
           || t == Tool::Tongs)
            basicToolPressure += pressure;
    }

    const bool canProduceToolsSoon = total(BuildingType::Metalworks) > 0 || desiredCount(BuildingType::Metalworks) > 0;
    const bool toolsBeforeWeapons =
      P.toolPlan != 0 ?
        crucibleFirst || (demand[Tool::PickAxe] > 0 && staffableMiners < P.minersBeforeWeapons && !isIronOreScarce())
          || (toolPressure > 0 && growsEconomyFirst(P.economyBeforeWeapons)) :
        toolPressure >= 8 && basicToolPressure >= 4;
    // Gesuchte Werkzeuge haben keinen Vorrang vor Waffen
    addCollectedTools(demand);
    const bool pauseArmories = economyGoals_.paused[BuildingType::Armory]
                               || (canProduceToolsSoon && toolsBeforeWeapons && stock(GoodType::Iron) < 8);
    for(const nobUsual* armory : aii.getBuildings(BuildingType::Armory))
    {
        const bool disabled = armory->isProductionDisabled();
        if(disabled == pauseArmories)
            continue;
        aii.SetProductionEnabled(armory->getPos(), !pauseArmories);
    }

    if(P.toolPlan != 0)
    {
        // Ohne Bestellung und mit allen Reglern auf 0 stellt die Schlosserei je nach Addon
        // beliebige Werkzeuge her -> ohne Bedarf abschalten, dann bleibt das Eisen für Waffen.
        const bool needTools = !economyGoals_.paused[BuildingType::Metalworks]
                               && std::any_of(demand.begin(), demand.end(), [](int count) { return count > 0; });
        for(const nobUsual* metalworks : aii.getBuildings(BuildingType::Metalworks))
            if(metalworks->isProductionDisabled() == needTools)
                aii.SetProductionEnabled(metalworks->getPos(), needTools);
    }

    if(ggs.isEnabled(AddonId::TOOL_ORDERING))
    {
        // MIT Addon: BEDARFSGERECHTE DIREKT-BESTELLUNG. Es wird nur der Fehlbedarf
        // eines kleinen Puffers bestellt; die laufende Produktion (Slider) bleibt
        // AUS. Ist nichts offen, steht die Schlosserei -> kein Eisenverbrauch, das
        // Eisen steht der Schmiede (Waffen) zur VerfÃ¼gung â€“ genau das gewÃ¼nschte
        // Verhalten (gezielter Werkzeug-Nachschub statt Dauerproduktion).
        for(const Tool t : helpers::enumRange<Tool>())
        {
            int d = demand[t] - static_cast<int>(player.getToolsOrdered(t));
            d = std::max(-100, std::min(100, d));
            if(d != 0)
            {
                orderDelta[t] = static_cast<int8_t>(d);
                anyOrder = true;
            }
        }
        // ts bleibt 0 -> reine Bestellsteuerung. Der Regler gewichtet auch die Bestellungen:
        // Spitzhacken zuerst.
        if(P.toolPlan != 0 && demand[Tool::PickAxe] > 0)
            ts[Tool::PickAxe] = 5;
        if(crucibleFirst || smelterNeedsCrucible())
            ts[Tool::Crucible] = 10;
        if(shipwrightFirst || armoryNeedsHammer())
            ts[Tool::Hammer] = 10;
    } else
    {
        // OHNE Addon: bewÃ¤hrte STETIGE Grundwerkzeug-Produktion. Wichtiger Befund
        // aus ausfÃ¼hrlichem Self-play: das Drosseln/Stoppen der Werkzeugproduktion
        // (um Eisen zu sparen) verschlechtert die Wirtschaft DEUTLICH (weniger
        // Werkzeug -> langsamere Arbeiterstellung -> Einbruch; der Eisen-Vorteil fÃ¼r
        // die Schmiede wiegt das nicht auf, ~-15 parity auf ALASKA). Daher hier die
        // robuste Dauerproduktion; das Spar-Verhalten gibt es bewusst nur mit Addon.
        for(const Tool t : helpers::enumRange<Tool>())
            ts[t] = static_cast<uint8_t>(std::min(10, demand[t] > 0 ? 2 + demand[t] * 2 : 0));
        // Fehlen Bergleute, geht das Eisen vor allem in Spitzhacken statt in Bauwerkzeug
        if(profile_.pickaxesFirst && demand[Tool::PickAxe] > 0)
        {
            constexpr uint8_t kOtherTools = 3;
            for(const Tool t : helpers::enumRange<Tool>())
                ts[t] = t == Tool::PickAxe ? 10 : std::min(ts[t], kOtherTools);
        }
        if(crucibleFirst || smelterNeedsCrucible())
            ts[Tool::Crucible] = 10;
        if(shipwrightFirst || armoryNeedsHammer())
            ts[Tool::Hammer] = 10;
    }

    // Nur senden, wenn sich Einstellungen ODER Bestellungen Ã¤ndern (kein GC-Spam).
    bool settingsChanged = false;
    for(const Tool t : helpers::enumRange<Tool>())
        if(ts[t] != player.getToolPriority(t))
        {
            settingsChanged = true;
            break;
        }
    if(settingsChanged || anyOrder)
        aii.ChangeTools(ts, anyOrder ? orderDelta.data() : nullptr);
}

// Sorgt dafÃ¼r, dass es ein Inland-Wachturm/-Burg als BefÃ¶rderungs-GebÃ¤ude in
// MÃ¼nznÃ¤he gibt. Nur relevant, wenn Ã¼berhaupt MÃ¼nzen produziert werden (Mint).
bool AdvancedAIPlayer::ensureUpgradeBuilding()
{
    if(aii.getBuildings(BuildingType::Mint).empty())
        return false; // keine MÃ¼nzproduktion -> kein Bedarf

    // Existiert bereits ein geeignetes Inland-Wachturm/-Burg-GebÃ¤ude?
    for(const nobMilitary* mb : aii.getMilitaryBuildings())
    {
        const BuildingType bt = mb->getBuildingType();
        if((bt == BuildingType::Watchtower || bt == BuildingType::Fortress)
           && mb->getFrontierDistance() == FrontierDistance::Far)
            return false; // schon vorhanden
    }

    // Nach einem Bau erst abwarten (Bau + Territoriumswachstum), bevor erneut.
    if(upgradeBuildCd_ > 0)
    {
        --upgradeBuildCd_;
        return false;
    }

    // Bauzentren: zuerst die MÃ¼nzprÃ¤gerei (kurze Goldwege), dann die Lager/HQ
    // (dort ist sicher Platz fÃ¼r einen Turm, ebenfalls Inland & geschÃ¼tzt).
    std::vector<MapPoint> centers;
    for(const nobUsual* m : aii.getBuildings(BuildingType::Mint))
        centers.push_back(m->getPos());
    for(const nobBaseWarehouse* wh : aii.getStorehouses())
        centers.push_back(wh->getPos());
    if(centers.empty())
        return false;

    // Steht schon ein groÃŸer MilitÃ¤rbau nahe einem Zentrum? Dann abwarten, bis er
    // zum Inland reift, statt einen zweiten danebenzusetzen.
    for(const nobMilitary* mb : aii.getMilitaryBuildings())
    {
        const BuildingType bt = mb->getBuildingType();
        if(bt != BuildingType::Watchtower && bt != BuildingType::Fortress)
            continue;
        for(MapPoint c : centers)
            if(gwb.calcDistance(mb->getPos(), c) <= 10)
                return false;
    }

    // Turm bauen â€“ Wachturm bevorzugt, sonst Wachstube (kleinere BQ, leichter
    // platzierbar). Beide in/nahe dem geschÃ¼tzten Inland.
    for(BuildingType want : {BuildingType::Watchtower, BuildingType::Guardhouse})
    {
        if(!aii.canBuildBuildingtype(want))
            continue;
        if(placeNear(want, centers, 12))
        {
            upgradeBuildCd_ = 15; // ~15 Settings-Takte warten
            return true;
        }
    }
    return false;
}

void AdvancedAIPlayer::manageMilitaryGold()
{
    const auto& milBlds = aii.getMilitaryBuildings();
    if(milBlds.empty())
        return;

    const unsigned maxRank = gwb.getGGS().getMaxMilitaryRank();

    if(AIParams::get().promotionHub != 0)
    {
        managePromotionHub();
        return;
    }
    if(AIParams::get().goldSpread != 0)
    {
        // Jede Münze befördert je Dienstgrad einen Soldaten. In einem einzigen Gebäude
        // bleiben die meisten Münzen liegen, während an der Front Gefreite kämpfen.
        for(const nobMilitary* mb : milBlds)
            if(mb->isGoldDisabled())
                aii.SetCoinsAllowed(mb, true);
        return;
    }

    // LÃ¤uft die Gold-Kette (MÃ¼nzen im Bestand ODER produzierende MÃ¼nzprÃ¤gerei)?
    // Nur dann lohnt sich ein dediziertes BefÃ¶rderungs-GebÃ¤ude.
    MapPoint mintPos = MapPoint::invalid();
    bool goldChainActive = stock(GoodType::Coins) > 0;
    for(const nobUsual* m : aii.getBuildings(BuildingType::Mint))
    {
        if(!mintPos.isValid())
            mintPos = m->getPos();
        if(m->getProductivity() > 0)
            goldChainActive = true;
    }

    // BefÃ¶rderungs-GebÃ¤ude wÃ¤hlen (nur bei aktiver Gold-Kette): INLAND (Far),
    // angebundener Wachturm/Burg, mÃ¶glichst nah an der MÃ¼nzprÃ¤gerei.
    const nobMilitary* upgrade = nullptr;
    if(goldChainActive)
    {
        unsigned bestFar = std::numeric_limits<unsigned>::max();
        for(const nobMilitary* mb : milBlds)
        {
            const BuildingType bt = mb->getBuildingType();
            if(bt != BuildingType::Watchtower && bt != BuildingType::Fortress)
                continue;
            if(mb->getFrontierDistance() != FrontierDistance::Far)
                continue; // sicher im Inland
            if(!isFlagConnected(mb->getFlag()->getPos()))
                continue; // ohne Anbindung kommt kein Gold an
            const unsigned d = mintPos.isValid() ? gwb.calcDistance(mb->getPos(), mintPos) : 0;
            if(d < bestFar)
            {
                bestFar = d;
                upgrade = mb;
            }
        }
    }
    // Wechselt/verschwindet das BefÃ¶rderungs-GebÃ¤ude, das alte auf volle Besatzung
    // zurÃ¼cksetzen (sonst bliebe es mit GenerÃ¤le=0 dauerhaft unterbesetzt).
    if(upgradeBldPos_.isValid() && (!upgrade || upgrade->getPos() != upgradeBldPos_))
    {
        for(const nobMilitary* mb : milBlds)
            if(mb->getPos() == upgradeBldPos_)
            {
                for(unsigned r = 0; r <= maxRank; ++r)
                    aii.SetTroopLimit(mb->getPos(), r, mb->getMaxTroopsCt());
                break;
            }
    }
    upgradeBldPos_ = upgrade ? upgrade->getPos() : MapPoint::invalid();

    if(!upgrade)
        return; // keine aktive Gold-Kette / kein Inland-Bau -> nur die Regler wirken

    // Inlandâ†’Front-Verschiebung macht der Schieberegler (oben). HIER nur die
    // Gold-Konzentration + das BefÃ¶rderungs-GebÃ¤ude:
    for(const nobMilitary* mb : milBlds)
    {
        if(mb == upgrade)
        {
            if(mb->isGoldDisabled())
                aii.SetCoinsAllowed(mb, true); // Gold AN
            // Viele Rekruten (Rang 0), je 1 Mittelrang, KEINE GenerÃ¤le (max.Rang=0)
            // -> GenerÃ¤le werden ausgelagert (an die Front), Rekruten rÃ¼cken nach
            // und werden mit dem konzentrierten Gold befÃ¶rdert.
            aii.SetTroopLimit(mb->getPos(), 0, mb->getMaxTroopsCt());
            for(unsigned r = 1; r < maxRank; ++r)
                aii.SetTroopLimit(mb->getPos(), r, 1);
            aii.SetTroopLimit(mb->getPos(), maxRank, 0);
        } else if(!mb->isGoldDisabled())
        {
            aii.SetCoinsAllowed(mb, false); // Gold woanders aus -> konzentrieren
        }
    }
}

namespace {
    /// Ab so vielen Münzen bekommen nicht mehr nur die Gefreiten in der Kaserne welche
    constexpr int kSpareCoins = 10;
    /// So viele Gefreite sollen dort auf die nächsten Münzen warten
    constexpr int kHubPrivates = 3;
} // namespace

const nobMilitary* AdvancedAIPlayer::findPromotionHub() const
{
    const unsigned maxRank = ggs.getMaxMilitaryRank();
    if(maxRank == 0)
        return nullptr;
    const bool isSteady = keepsPromotionHub();
    const bool hasHub = promotionHubPos_.isValid();
    const bool hasCoins =
      stock(GoodType::Coins) > 0 || (!aii.getBuildings(BuildingType::Mint).empty() && stock(GoodType::Gold) > 0);
    if(isSteady)
    {
        // Jede Auflösung schickt halb ausgebildete Soldaten fort. Deshalb bleibt die Kaserne, solange es
        // jemanden zu befördern gibt, auch wenn kurz das Gold ausgeht.
        constexpr int kMinToStart = 5;
        constexpr unsigned kMaxGFWithoutCoins = 6000;
        int promotable = 0;
        for(unsigned rank = 0; rank < maxRank; ++rank)
            promotable += stock(SOLDIER_JOBS[rank]);
        if(promotable < (hasHub ? 1 : kMinToStart))
            return nullptr;
        if(!hasCoins && (!hasHub || currentGF_ - lastHubCoinsGF_ >= kMaxGFWithoutCoins))
            return nullptr;
    } else if(stock(Job::Private) < AIParams::get().hubMinPrivates || !hasCoins)
        return nullptr;

    const nobMilitary* best = nullptr;
    int bestScore = INT_MIN;
    for(const nobMilitary* mb : aii.getMilitaryBuildings())
    {
        const std::optional<int> score = rateAsHub(*mb, mb->getPos() == promotionHubPos_);
        if(score && *score > bestScore)
        {
            bestScore = *score;
            best = mb;
        }
    }
    return best;
}

std::optional<int> AdvancedAIPlayer::rateAsHub(const nobMilitary& mb, const bool isCurrent) const
{
    const bool isSteady = keepsPromotionHub();
    const BuildingType bt = mb.getBuildingType();
    if((bt != BuildingType::Watchtower && bt != BuildingType::Fortress) || mb.isNewBuilt()
       || !isFlagConnected(mb.getFlag()->getPos()))
        return std::nullopt;
    // Notfalls auch in der zweiten Reihe
    const bool isFar = mb.getFrontierDistance() == FrontierDistance::Far;
    if(!isFar
       && (!isSteady || mb.getFrontierDistance() != FrontierDistance::Mid || mb.isUnderAttack()
           || mb.isBeingCaptured()))
        return std::nullopt;
    unsigned distance = UINT_MAX;
    for(const nobBaseWarehouse* wh : aii.getStorehouses())
        distance = std::min(distance, gwb.calcDistance(mb.getPos(), wh->getPos()));
    if(distance == UINT_MAX)
        return std::nullopt;
    // Kurze Wege für Münzen und Soldaten. Ein Wechsel kostet Zeit und Münzen im alten Gebäude.
    int score = (isCurrent ? 30 : 0) - static_cast<int>(distance);
    if(isSteady)
    {
        // In einer Burg warten mehr Gefreite auf die nächste Münze
        constexpr int kFortressBonus = 8;
        constexpr int kMidPenalty = 20;
        score += (bt == BuildingType::Fortress ? kFortressBonus : 0) - (isFar ? 0 : kMidPenalty);
    }
    return score;
}

std::vector<const nobMilitary*> AdvancedAIPlayer::findExtraHubs(const nobMilitary& hub) const
{
    const AIParams& P = AIParams::get();
    if(P.extraHubs <= 0 || P.extraHubFrom <= 0 || !keepsPromotionHub())
        return {};
    // Eine Kaserne befördert immer nur einen Gefreiten auf einmal. Einmal eröffnet, bleibt eine weitere, bis der
    // Stau weitgehend abgebaut ist.
    const int waiting = std::min(stock(GoodType::Coins), stock(Job::Private));
    const int fewest = waiting / P.extraHubFrom;
    const int most = waiting / std::max(1, P.extraHubFrom / 2);
    const int wanted = std::min(P.extraHubs, std::clamp(static_cast<int>(extraHubs_.size()), fewest, most));
    if(wanted <= 0)
        return {};
    std::vector<std::pair<int, const nobMilitary*>> candidates;
    for(const nobMilitary* mb : aii.getMilitaryBuildings())
    {
        if(mb == &hub || mb->getFrontierDistance() != FrontierDistance::Far)
            continue;
        if(const std::optional<int> score = rateAsHub(*mb, helpers::contains(extraHubs_, mb->getPos())))
            candidates.emplace_back(*score, mb);
    }
    std::stable_sort(candidates.begin(), candidates.end(),
                     [](const auto& lhs, const auto& rhs) { return lhs.first > rhs.first; });
    std::vector<const nobMilitary*> result;
    for(const auto& candidate : candidates)
    {
        if(static_cast<int>(result.size()) >= wanted)
            break;
        result.push_back(candidate.second);
    }
    return result;
}

bool AdvancedAIPlayer::isPromotionHub(const MapPoint pos) const
{
    return (promotionHubPos_.isValid() && pos == promotionHubPos_) || helpers::contains(extraHubs_, pos);
}

bool AdvancedAIPlayer::keepsPromotionHub() const
{
    return AIParams::get().playerSteadyHub[playerId] != 0;
}

AdvancedAIPlayer::HubSupply AdvancedAIPlayer::planHubSupply(const std::vector<const nobMilitary*>& hubs) const
{
    const nobMilitary& hub = *hubs.front();
    HubSupply supply;
    int storedCoins = 0;
    std::array<int, NUM_SOLDIER_RANKS> stored{};
    // Soldaten auf dem Weg ins Lager: Für sie muss niemand sonst gehen
    std::array<int, NUM_SOLDIER_RANKS> returning{};
    for(unsigned rank = 0; rank < NUM_SOLDIER_RANKS; ++rank)
        returning[rank] = stock(SOLDIER_JOBS[rank]);
    for(const nobBaseWarehouse* wh : aii.getStorehouses())
    {
        storedCoins += static_cast<int>(wh->getNumRealWares(GoodType::Coins));
        for(unsigned rank = 0; rank < NUM_SOLDIER_RANKS; ++rank)
        {
            const int numStored = static_cast<int>(wh->getNumRealFigures(SOLDIER_JOBS[rank]));
            stored[rank] += numStored;
            returning[rank] -= numStored + static_cast<int>(*wh->getReserveAvailablePointer(rank));
        }
    }
    std::vector<const nobMilitary*> others;
    for(const nobMilitary* mb : aii.getMilitaryBuildings())
    {
        const auto soldiers = mb->getTotalSoldiersByRank();
        for(unsigned rank = 0; rank < NUM_SOLDIER_RANKS; ++rank)
            returning[rank] -= static_cast<int>(soldiers[rank]);
        if(!helpers::contains(hubs, mb) && !mb->isNewBuilt() && !mb->isUnderAttack() && !mb->isBeingCaptured())
            others.push_back(mb);
    }
    const unsigned maxRank = ggs.getMaxMilitaryRank();
    supply.storedCoins = storedCoins;
    supply.storedPrivates = stored[0];
    supply.storedGenerals = stored[maxRank];
    int numPrivates = 0, numMissing = 0, hubCoins = 0;
    for(const nobMilitary* mb : hubs)
    {
        const int privates = static_cast<int>(mb->getTotalSoldiersByRank()[0]);
        numPrivates += privates;
        numMissing += std::max(0, kHubPrivates - privates);
        hubCoins += static_cast<int>(mb->getNumCoins());
    }
    if(AIParams::get().hubSupply == 0 || storedCoins + hubCoins == 0)
        return supply;

    std::sort(others.begin(), others.end(), [&](const nobMilitary* lhs, const nobMilitary* rhs) {
        const unsigned distanceL = gwb.calcDistance(lhs->getPos(), hub.getPos());
        const unsigned distanceR = gwb.calcDistance(rhs->getPos(), hub.getPos());
        return std::make_pair(distanceL, lhs->getObjId()) < std::make_pair(distanceR, rhs->getObjId());
    });
    int idleGenerals = supply.storedGenerals;
    const auto request = [&](unsigned rank, int count) {
        // Wo ein General das Land halten kann, wird zuerst ein einfacher Soldat frei
        for(const nobMilitary* mb : others)
        {
            if(count <= 0 || idleGenerals <= 0)
                break;
            const auto soldiers = mb->getTotalSoldiersByRank();
            if(mb->getFrontierDistance() != FrontierDistance::Far || mb->getNumTroops() != 1 || soldiers[rank] != 1
               || soldiers[maxRank] != 0 || !isFlagConnected(mb->getFlag()->getPos()))
                continue;
            supply.replacedByGeneral.push_back(mb);
            --idleGenerals;
            --count;
        }
        for(const nobMilitary* mb : others)
        {
            if(count <= 0)
                break;
            if(mb->getFrontierDistance() == FrontierDistance::Far || mb->getNumTroops() <= 1
               || mb->getTotalSoldiersByRank()[rank] == 0)
                continue;
            supply.donors[rank].push_back(mb);
            --count;
        }
    };

    const auto inHub = hub.getTotalSoldiersByRank();
    if(numMissing == 0)
        return supply;
    supply.isNeeded[0] = true;
    const int numComing = stored[0] + std::max(0, returning[0]);
    request(0, numMissing - numComing);
    if(storedCoins < kSpareCoins || numPrivates + numComing > 0 || !supply.donors[0].empty()
       || !supply.replacedByGeneral.empty())
        return supply;
    // Kommen trotz vieler Münzen keine Gefreiten nach, werden wenigstens die höheren Dienstgrade zu Generälen
    for(unsigned rank = 1; rank < maxRank; ++rank)
    {
        if(inHub[rank] > 0)
            continue;
        supply.isNeeded[rank] = true;
        request(rank, 1 - stored[rank] - std::max(0, returning[rank]));
    }
    return supply;
}

void AdvancedAIPlayer::managePromotionHub()
{
    const unsigned maxRank = ggs.getMaxMilitaryRank();
    if(stock(GoodType::Coins) > 0)
        lastHubCoinsGF_ = currentGF_;
    const nobMilitary* hub = findPromotionHub();
    const MapPoint oldHubPos = promotionHubPos_;
    promotionHubPos_ = hub ? hub->getPos() : MapPoint::invalid();
    const bool isSteady = keepsPromotionHub();
    std::vector<const nobMilitary*> hubs;
    if(hub)
    {
        hubs = findExtraHubs(*hub);
        hubs.insert(hubs.begin(), hub);
    }
    extraHubs_.clear();
    for(unsigned i = 1; i < hubs.size(); ++i)
        extraHubs_.push_back(hubs[i]->getPos());
    const HubSupply supply = isSteady && hub ? planHubSupply(hubs) : HubSupply();

    const auto setLimits = [&](const nobMilitary& mb, auto&& limitOfRank) {
        for(unsigned rank = 0; rank < NUM_SOLDIER_RANKS; ++rank)
        {
            const unsigned limit = limitOfRank(rank);
            if(mb.getTroopLimit(rank) != limit)
                aii.SetTroopLimit(mb.getPos(), rank, limit);
        }
    };

    // Bleiben Münzen liegen, bekommen auch die übrigen Gebäude welche.
    const bool spareCoins = hub && (isSteady ? supply.storedCoins : stock(GoodType::Coins)) >= kSpareCoins;
    // Neue Soldaten gehen immer zuerst an die Front. Solange Münzen ohne Gefreite in der Kaserne
    // liegen, nimmt die Front deshalb keine weiteren an und bekommt später die Generäle.
    const bool hubNeedsPrivates = AIParams::get().hubSupply != 0 && hub && stock(GoodType::Coins) > 0
                                  && static_cast<int>(hub->getTotalSoldiersByRank()[0]) < kHubPrivates;
    const auto frontLimit = [&](const nobMilitary& mb, unsigned rank) {
        const unsigned capacity = mb.getMaxTroopsCt();
        if(mb.isNewBuilt() || mb.isUnderAttack() || mb.isBeingCaptured())
            return capacity;
        if(isSteady)
        {
            if(!supply.isNeeded[rank])
                return capacity;
            const unsigned soldiers = mb.getTotalSoldiersByRank()[rank];
            return soldiers - (helpers::contains(supply.donors[rank], &mb) ? 1u : 0u);
        }
        if(rank != 0 || !hubNeedsPrivates)
            return capacity;
        const unsigned privates = mb.getTotalSoldiersByRank()[0];
        const bool canSpare = mb.getNumTroops() > 1;
        return privates - (canSpare && privates > 0 ? 1u : 0u);
    };
    // Ein General hält das Land, solange er nirgends fehlt, und überlässt der Kaserne den einfachen Soldaten
    const auto isHeldByGeneral = [&](const nobMilitary& mb) {
        if(!isSteady)
            return false;
        if(helpers::contains(supply.replacedByGeneral, &mb))
            return true;
        const bool canSwapBack = !supply.isNeeded[0] && supply.storedPrivates > 0 && supply.storedGenerals == 0;
        return mb.getTotalSoldiersByRank()[maxRank] > 0 && !canSwapBack;
    };
    const std::vector<const nobMilitary*> falseFronts = findFalseFronts();
    for(const nobMilitary* mb : aii.getMilitaryBuildings())
    {
        const unsigned capacity = mb->getMaxTroopsCt();
        const bool isHub = helpers::contains(hubs, mb);
        if(isHub)
        {
            // Wer dort keine Münze zu erwarten hat, wird an der Front gebraucht
            const auto waiting = static_cast<unsigned>(kHubPrivates + supply.storedCoins);
            const unsigned maxPrivates =
              isSteady ? std::min(capacity, std::max(waiting, mb->getTotalSoldiersByRank()[0])) : capacity;
            setLimits(*mb, [&](unsigned rank) { return rank == 0 ? maxPrivates : (rank < maxRank ? 1u : 0u); });
        } else if(hub && mb->getFrontierDistance() == FrontierDistance::Far && !mb->isNewBuilt())
        {
            const unsigned guardRank = isHeldByGeneral(*mb) ? maxRank : 0u;
            setLimits(*mb, [&](unsigned rank) { return rank == guardRank ? 1u : 0u; });
        } else if((needsSoldiersForOre_ && !mb->isNewBuilt() && !mb->isUnderAttack() && !mb->isBeingCaptured())
                  || helpers::contains(falseFronts, mb))
        {
            // Einer hält das Land, die übrigen besetzen das leere Gebäude am Erz oder verstärken die echte Front
            setLimits(*mb, [](unsigned rank) { return rank == 0 ? 1u : 0u; });
        } else
            setLimits(*mb, [&](unsigned rank) { return frontLimit(*mb, rank); });

        bool wantCoins = !economyGoals_.keepCoins
                         && (!hub || isHub || (spareCoins && mb->getFrontierDistance() != FrontierDistance::Far));
        if(isSteady && wantCoins)
        {
            // Mehr Münzen als Soldaten, die sie noch brauchen, lägen dort nutzlos herum
            const auto soldiers = mb->getTotalSoldiersByRank();
            const unsigned promotable = std::accumulate(soldiers.begin(), soldiers.begin() + maxRank, 0u);
            // Mit einem Gefreiten bringt jede Münze in der Kaserne vier Beförderungen, ohne ihn immer weniger.
            // Rückt keiner nach, warten die höheren Dienstgrade dort auf den nächsten.
            const bool waitsForPrivates = isHub && !spareCoins;
            wantCoins = mb->getNumCoins() < (waitsForPrivates ? soldiers[0] : promotable);
        }
        if(mb->isGoldDisabled() == wantCoins)
            aii.SetCoinsAllowed(mb, wantCoins);
    }
    if(oldHubPos != promotionHubPos_ && (isSteady || oldHubPos.isValid() != promotionHubPos_.isValid()))
        adjustMilitarySettings();
}

// ===========================================================================
// Helfer / Wahrnehmung
// ===========================================================================
int AdvancedAIPlayer::countBuildings(BuildingType bt) const
{
    // MilitÃ¤rgebÃ¤ude liegen in einer eigenen Liste.
    switch(bt)
    {
        case BuildingType::Barracks:
        case BuildingType::Guardhouse:
        case BuildingType::Watchtower:
        case BuildingType::Fortress:
        {
            int n = 0;
            for(const nobMilitary* mb : aii.getMilitaryBuildings())
                if(mb->getBuildingType() == bt)
                    ++n;
            return n;
        }
        // Diese sind keine nobUsual-GebÃ¤ude -> nicht Ã¼ber getBuildings() abfragbar.
        // Fertige Exemplare werden andernorts (getStorehouses/getHeadquarter) erfasst.
        case BuildingType::Headquarters:
        case BuildingType::Storehouse:
        case BuildingType::HarborBuilding:
        case BuildingType::Catapult: return 0;
        default: return static_cast<int>(aii.getBuildings(bt).size());
    }
}

int AdvancedAIPlayer::countSites(BuildingType bt) const
{
    int n = 0;
    for(const noBuildingSite* bs : aii.getBuildingSites())
        if(bs->getBuildingType() == bt)
            ++n;
    return n;
}

int AdvancedAIPlayer::countPendingSites(BuildingType bt) const
{
    return static_cast<int>(std::count_if(pendingSites_.begin(), pendingSites_.end(),
                                          [bt](const PendingSite& site) { return site.type == bt; }));
}

bool AdvancedAIPlayer::isKnownUnreachable(MapPoint pt) const
{
    constexpr unsigned kRetryAfter = 6000; // bis dahin kann das Wegenetz näher gerückt sein
    const auto it = unreachableSites_.find(gwb.getIdx(pt));
    return it != unreachableSites_.end() && currentGF_ - it->second < kRetryAfter;
}

bool AdvancedAIPlayer::isMilitaryAllowedAt(MapPoint pt) const
{
    return !gwb.isMilitaryBuildingNearNode(pt, playerId) && !blocksSiteAtIron(pt)
           && std::none_of(pendingSites_.begin(), pendingSites_.end(), [&](const PendingSite& site) {
                  return BuildingProperties::isMilitary(site.type)
                         && gwb.calcDistance(pt, site.pos) <= kMinMilitarySpacing;
              });
}

bool AdvancedAIPlayer::isNearPendingSite(MapPoint pt) const
{
    return std::any_of(pendingSites_.begin(), pendingSites_.end(),
                       [&](const PendingSite& site) { return gwb.calcDistance(pt, site.pos) <= 2; });
}

void AdvancedAIPlayer::forgetExecutedSites()
{
    constexpr unsigned kMaxCommandDelay = 100; // danach gilt der Bau als abgelehnt
    pendingSites_.erase(std::remove_if(pendingSites_.begin(), pendingSites_.end(),
                                       [&](const PendingSite& site) {
                                           return currentGF_ - site.orderedGF > kMaxCommandDelay
                                                  || gwb.getSpecObj<noBuildingSite>(site.pos);
                                       }),
                        pendingSites_.end());
}

int AdvancedAIPlayer::numMilitary() const
{
    return static_cast<int>(aii.getMilitaryBuildings().size());
}

int AdvancedAIPlayer::totalMilitary() const
{
    int n = 0;
    for(const BuildingType bt : BuildingProperties::militaryBldTypes)
        n += total(bt);
    return n;
}

bool AdvancedAIPlayer::soldiersScarce() const
{
    return AIParams::get().soldierBudget != 0 && soldiersAvailable() < 2 * totalMilitary();
}

int AdvancedAIPlayer::numEconomy() const
{
    int n = 0;
    for(const BuildingType bt : helpers::enumRange<BuildingType>())
    {
        if(BuildingProperties::isUsual(bt))
            n += static_cast<int>(aii.getBuildings(bt).size());
    }
    return n;
}

int AdvancedAIPlayer::stock(GoodType g) const
{
    return static_cast<int>(aii.getInventory()[g]);
}

int AdvancedAIPlayer::stock(Job j) const
{
    return static_cast<int>(aii.getInventory()[j]);
}

int AdvancedAIPlayer::soldiersAvailable() const
{
    const Inventory& inv = aii.getInventory();
    return static_cast<int>(inv[Job::Private] + inv[Job::PrivateFirstClass] + inv[Job::Sergeant] + inv[Job::Officer]
                            + inv[Job::General]);
}

bool AdvancedAIPlayer::anyMine() const
{
    return total(BuildingType::CoalMine) + total(BuildingType::IronMine) + total(BuildingType::GoldMine)
             + total(BuildingType::GraniteMine)
           > 0;
}

std::vector<MapPoint> AdvancedAIPlayer::warehousePositions() const
{
    std::vector<MapPoint> result;
    for(const nobBaseWarehouse* wh : aii.getStorehouses())
        result.push_back(wh->getPos());
    return result;
}

// Sammelt alle Knotenpunkte bis 'radius' um 'center' (BFS Ã¼ber die 6 Hexrichtungen).
std::vector<MapPoint> AdvancedAIPlayer::collectPoints(MapPoint center, unsigned radius) const
{
    const int width = gwb.getWidth(), height = gwb.getHeight();
    const int diameter = 2 * static_cast<int>(radius) + 1;
    if(diameter > width || diameter > height || height % 2 != 0)
        return collectPointsWrapped(center, radius); // Umkreis überlappt sich über den Kartenrand

    // Solange sich der Umkreis nicht selbst überlappt, hängen die Punkte und ihre
    // Reihenfolge nur davon ab, ob die Zeile gerade ist: einmal suchen, dann verschieben.
    thread_local std::map<unsigned, std::array<std::vector<Position>, 2>> offsetsPerRadius;
    std::vector<Position>& offsets = offsetsPerRadius[radius][center.y % 2];
    if(offsets.empty())
    {
        for(const MapPoint pt : collectPointsWrapped(center, radius))
        {
            Position offset = Position(pt) - Position(center);
            if(offset.x > static_cast<int>(radius))
                offset.x -= width;
            else if(offset.x < -static_cast<int>(radius))
                offset.x += width;
            if(offset.y > static_cast<int>(radius))
                offset.y -= height;
            else if(offset.y < -static_cast<int>(radius))
                offset.y += height;
            offsets.push_back(offset);
        }
    }

    std::vector<MapPoint> result;
    result.reserve(offsets.size());
    for(const Position& offset : offsets)
    {
        int x = center.x + offset.x;
        int y = center.y + offset.y;
        if(x < 0)
            x += width;
        else if(x >= width)
            x -= width;
        if(y < 0)
            y += height;
        else if(y >= height)
            y -= height;
        result.emplace_back(static_cast<MapCoord>(x), static_cast<MapCoord>(y));
    }
    return result;
}

std::vector<MapPoint> AdvancedAIPlayer::collectPointsWrapped(MapPoint center, unsigned radius) const
{
    // Statt je Aufruf ein Feld in Kartengröße zu löschen, merkt sich jeder Punkt
    // den letzten Aufruf.
    thread_local std::vector<unsigned> lastVisit;
    thread_local unsigned visit = 0;
    const std::size_t numNodes = static_cast<std::size_t>(gwb.getWidth()) * gwb.getHeight();
    if(lastVisit.size() != numNodes || ++visit == 0)
    {
        lastVisit.assign(numNodes, 0);
        visit = 1;
    }

    std::vector<MapPoint> result;
    result.reserve(1 + 3 * static_cast<std::size_t>(radius) * (radius + 1));
    lastVisit[gwb.getIdx(center)] = visit;
    result.push_back(center);

    // Das Ergebnis ist zugleich die Warteschlange: [begin, end) ist der aktuelle Ring
    std::size_t begin = 0;
    for(unsigned d = 0; d < radius; ++d)
    {
        const std::size_t end = result.size();
        for(; begin < end; ++begin)
        {
            const MapPoint p = result[begin];
            for(unsigned di = 0; di < 6; ++di)
            {
                const MapPoint n = gwb.getNeighbour(p, Direction(di));
                unsigned& last = lastVisit[gwb.getIdx(n)];
                if(last != visit)
                {
                    last = visit;
                    result.push_back(n);
                }
            }
        }
    }
    return result;
}

} // namespace advai
