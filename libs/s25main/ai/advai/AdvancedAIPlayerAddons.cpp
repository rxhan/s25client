// AdvancedAIPlayer – Leder- und Weinwirtschaft, Köhler (Addons). Siehe AdvancedAIPlayer.h.
//
// Leder: Fell -> Leder -> Rüstung. Eine Rüstung fängt den ersten Treffer ab. Die Felle stammen von erlegtem Wild,
// solange es genug gibt. Schweine fressen das Getreide für Brot und Bier, das kostet Waffen. Soldaten legen sie wie bei
// der Beförderung im Militärgebäude an und verlieren sie im Kampf.
//
// Wein: Trauben -> Wein -> Tempel, s. Temple.h.
//
// Köhler: Holz und Getreide -> Kohle. Langsam und teuer, nur wenn die Bergwerke nicht mehr genug liefern.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "AIParams.h"
#include "AdvancedAIPlayer.h"
#include "Temple.h"

#include "GlobalGameSettings.h"
#include "addons/const_addons.h"
#include "ai/AIInterface.h"
#include "buildings/noBuildingSite.h"
#include "buildings/nobBaseWarehouse.h"
#include "buildings/nobMilitary.h"
#include "buildings/nobTemple.h"
#include "buildings/nobUsual.h"
#include "figures/nofPassiveSoldier.h"
#include "helpers/EnumRange.h"
#include "world/GameWorldBase.h"
#include "gameTypes/Inventory.h"
#include "gameData/BuildingConsts.h"
#include "gameData/MilitaryConsts.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <iostream>

namespace advai {

namespace {
    /// In der Reihenfolge, in der sie gebaut werden
    constexpr std::array addonBuildings = {
      BuildingType::PigFarm,      BuildingType::Skinner,        BuildingType::Tannery,
      BuildingType::LeatherWorks, BuildingType::Vineyard,       BuildingType::Winery,
      BuildingType::Temple,       BuildingType::Slaughterhouse, BuildingType::Charburner};

    int averageProductivity(const std::list<nobUsual*>& buildings)
    {
        if(buildings.empty())
            return 0;
        int sum = 0;
        for(const nobUsual* building : buildings)
            sum += building->getProductivity();
        return sum / static_cast<int>(buildings.size());
    }
} // namespace

unsigned AdvancedAIPlayer::soldierStrength(const nofPassiveSoldier& soldier)
{
    if(!soldier.hasArmor())
        return soldierStrength(soldier.getRank());
    // Berechnet wie die Werte ohne Rüstung, mit einem Treffer mehr
    constexpr std::array<unsigned, NUM_SOLDIER_RANKS> armoredDuelStrength = {16, 34, 57, 85, 119};
    return AIParams::get().duelStrength != 0 ? armoredDuelStrength[soldier.getRank()] :
                                               HITPOINTS[soldier.getRank()] + 1;
}

bool AdvancedAIPlayer::usesLeather() const
{
    return ggs.isEnabled(AddonId::LEATHER) && AIParams::get().playerLeather[playerId] != 0;
}

bool AdvancedAIPlayer::usesWine() const
{
    return ggs.isEnabled(AddonId::WINE) && AIParams::get().playerWine[playerId] != 0;
}

bool AdvancedAIPlayer::usesCharburner() const
{
    return ggs.isEnabled(AddonId::CHARBURNER) && AIParams::get().playerCharburner[playerId] != 0;
}

int AdvancedAIPlayer::wantedLeatherChains() const
{
    // Erst die Waffen: Ohne Soldaten nützt keine Rüstung
    if(!usesLeather() || countBuildings(BuildingType::Armory) == 0 || total(BuildingType::Farm) < 2
       || total(BuildingType::Well) == 0)
        return 0;
    if(AIParams::get().leatherPigs == 0 && countBuildings(BuildingType::Hunter) == 0)
        return 0; // Woher sollten die Felle kommen?
    if(total(BuildingType::Skinner) == 0 && (minersStarving() || numEconomy() < AIParams::get().leatherFromEconomy))
        return 0;
    const int perChain = std::max(1, AIParams::get().armoriesPerLeatherChain);
    return std::max(1, (countBuildings(BuildingType::Armory) + perChain - 1) / perChain);
}

int AdvancedAIPlayer::wantedLeatherPigFarms() const
{
    // Ohne Schweine häutet der Kürschner nur erlegtes Wild
    const AIParams& P = AIParams::get();
    const int chains = wantedLeatherChains();
    if(P.leatherPigs != 2)
        return P.leatherPigs != 0 ? chains : 0;
    if(lacksGameSinceGF_ && currentGF_ - *lacksGameSinceGF_ >= P.leatherPigsWaitGF)
        return chains;
    return std::min(chains, total(BuildingType::PigFarm));
}

int AdvancedAIPlayer::wantedTemples() const
{
    // Anfangs fehlt oft Erz, das bald darauf auf neuem Land liegt
    if(!usesWine() || !templeProduction_ || currentGF_ - templeNeededSinceGF_ < AIParams::get().templeWaitGF)
        return 0;
    // Der Tempel verbraucht Fleisch und Brot, die Ketten dafür müssen schon laufen
    if(countBuildings(BuildingType::Bakery) == 0 || countBuildings(BuildingType::Hunter) == 0
       || numEconomy() < AIParams::get().templeFromEconomy)
        return 0;
    const int existing = total(BuildingType::Temple);
    if(existing == 0)
        return minersStarving() ? 0 : 1;
    constexpr int kBusy = 70;
    const bool isBusy =
      countSites(BuildingType::Temple) == 0 && averageProductivity(aii.getBuildings(BuildingType::Temple)) >= kBusy;
    return std::clamp(existing + (isBusy ? 1 : 0), 1, std::max(1, AIParams::get().maxTemples));
}

int AdvancedAIPlayer::wantedCharburners() const
{
    const AIParams& P = AIParams::get();
    if(!usesCharburner() || !coalShortSinceGF_ || currentGF_ - *coalShortSinceGF_ < P.charburnerWaitGF)
        return 0;
    const int existing = total(BuildingType::Charburner);
    // Sein Holz und Getreide fehlen sonst für Bretter und Brot
    if(isWoodShort() || minersStarving() || countBuildings(BuildingType::Farm) < 2
       || (existing == 0 && numEconomy() < P.charburnerFromEconomy))
        return existing;
    constexpr int kBusy = 50;
    const bool isBusy = countSites(BuildingType::Charburner) == 0
                        && averageProductivity(aii.getBuildings(BuildingType::Charburner)) >= kBusy;
    return std::clamp(existing + (isBusy ? 1 : 0), 1, std::max(1, P.maxCharburners));
}

int AdvancedAIPlayer::addonCount(BuildingType bt) const
{
    // Jede Stufe erst bauen, wenn die vorige begonnen ist. Bretter sind knapp
    const auto after = [this](BuildingType previous, int count) { return std::min(count, total(previous)); };
    switch(bt)
    {
        case BuildingType::PigFarm: return wantedLeatherPigFarms() + addonCount(BuildingType::Slaughterhouse);
        case BuildingType::Slaughterhouse:
        {
            // Jäger liefern selten genug Fleisch für einen Tempel
            constexpr int kFewMeat = 10;
            return usesWine() && countBuildings(BuildingType::Temple) > 0 && stock(GoodType::Meat) < kFewMeat ? 1 : 0;
        }
        case BuildingType::Skinner:
        {
            const int pigs = AIParams::get().leatherPigs;
            const bool needsPigs = pigs == 1 || (pigs == 2 && countBuildings(BuildingType::Hunter) == 0);
            return needsPigs ? after(BuildingType::PigFarm, wantedLeatherChains()) : wantedLeatherChains();
        }
        case BuildingType::Tannery: return after(BuildingType::Skinner, wantedLeatherChains());
        case BuildingType::LeatherWorks: return after(BuildingType::Tannery, wantedLeatherChains());
        case BuildingType::Vineyard: return wantedTemples() * std::max(1, AIParams::get().vineyardsPerTemple);
        case BuildingType::Winery: return after(BuildingType::Vineyard, wantedTemples());
        case BuildingType::Charburner: return wantedCharburners();
        case BuildingType::Temple: return after(BuildingType::Winery, wantedTemples());
        default: return 0;
    }
}

int AdvancedAIPlayer::addonWaterConsumers() const
{
    return addonCount(BuildingType::PigFarm) + addonCount(BuildingType::Vineyard);
}

int AdvancedAIPlayer::addonGrainConsumers() const
{
    // Für das Brot im Tempel braucht es einen weiteren Hof
    return addonCount(BuildingType::PigFarm) + wantedTemples() + wantedCharburners();
}

void AdvancedAIPlayer::buildAddonWorkplaces()
{
    if(!usesLeather() && !usesWine() && !usesCharburner())
        return;
    for(const BuildingType bt : addonBuildings)
    {
        // Höchstens eines je Durchgang, die übrige Wirtschaft braucht das Material auch
        if(total(bt) < desiredCount(bt) && canAfford(bt) && buildBuilding(bt))
            return;
    }
}

int AdvancedAIPlayer::countVineyardSpots(MapPoint vineyardPos) const
{
    constexpr unsigned kWinegrowerRadius = 2;
    int spots = 0;
    for(const MapPoint pt : gwb.getPointsInRadius(vineyardPos, kWinegrowerRadius))
    {
        // Direkt neben Gebäuden wächst kein Wein
        if(gwb.calcDistance(pt, vineyardPos) == kWinegrowerRadius
           && aii.getResourceRating(pt, AIResource::Plantspace) > 0)
            ++spots;
    }
    return spots;
}

int AdvancedAIPlayer::countCharburnerSpots(MapPoint charburnerPos) const
{
    constexpr unsigned kCharburnerRadius = 3; // wie nofFarmhand::getWorkRadius
    int spots = 0;
    for(const MapPoint pt : gwb.getPointsInRadius(charburnerPos, kCharburnerRadius))
    {
        if(gwb.calcDistance(pt, charburnerPos) >= 2 && aii.getResourceRating(pt, AIResource::Plantspace) > 0)
            ++spots;
    }
    return spots;
}

void AdvancedAIPlayer::manageArmor()
{
    if(!usesLeather() && !usesWine() && !usesCharburner())
        return;
    const bool hasHub = promotionHubPos_.isValid();
    if(std::getenv("RTTR_AI_DEBUG"))
    {
        std::cerr << "[addons] p=" << static_cast<int>(playerId) << " min=" << currentGF_ / 1200;
        for(const BuildingType bt : addonBuildings)
            std::cerr << " " << BUILDING_NAMES[bt] << "=" << countBuildings(bt) << "/" << desiredCount(bt) << "("
                      << averageProductivity(aii.getBuildings(bt)) << "%)";
        std::cerr << " skins=" << stock(GoodType::Skins) << " leather=" << stock(GoodType::Leather)
                  << " armor=" << stock(GoodType::Armor) << " wine=" << stock(GoodType::Wine)
                  << " coal=" << stock(GoodType::Coal) << " coalMines=" << total(BuildingType::CoalMine)
                  << " coalSpot=" << hasSpotForMine(BuildingType::CoalMine, AIResource::Coal)
                  << " ore=" << stock(GoodType::IronOre) << " ironMines=" << total(BuildingType::IronMine)
                  << " temple=" << (templeProduction_ ? static_cast<int>(*templeProduction_) : -1) << "\n";
    }
    if(!usesLeather())
        return;
    for(const nobMilitary* mb : aii.getMilitaryBuildings())
    {
        unsigned unarmored = 0;
        for(const nofPassiveSoldier& soldier : mb->getTroops())
            unarmored += soldier.hasArmor() ? 0u : 1u;
        bool wantArmor;
        if(economyGoals_.keepArmor)
            wantArmor = false;
        else if(mb->getPos() == promotionHubPos_ || mb->getFrontierDistance() != FrontierDistance::Far)
            // In der Kaserne bekommt jeder eine, bevor er als General an die Front geht. Dort liegen
            // welche als Ersatz bereit, denn jeder Kampf kostet eine
            wantArmor = true;
        else
            // Sonst horten Gebäude im Hinterland Rüstungen, die niemand mehr anlegen kann
            wantArmor = !hasHub && unarmored > mb->getNumArmor();
        if(mb->isArmorAllowed() != wantArmor)
            aii.SetArmorAllowed(mb->getPos(), wantArmor);
    }
}

void AdvancedAIPlayer::limitArmorProduction()
{
    if(!usesLeather())
        return;
    // Im Wirtschaftsmodus zählt jede gesammelte Ware
    int stored = 0;
    if(ggs.objective != GameObjective::EconomyMode)
    {
        for(const nobBaseWarehouse* wh : aii.getStorehouses())
            stored += static_cast<int>(wh->getNumRealWares(GoodType::Armor));
    }
    // Wo kein Wild lebt oder alles erlegt ist, bleiben nur Schweine
    constexpr int kLowProductivity = 25;
    const auto& skinners = aii.getBuildings(BuildingType::Skinner);
    const bool lacksGame =
      countBuildings(BuildingType::Hunter) == 0
      || (!hasEnoughArmor_ && !skinners.empty() && averageProductivity(skinners) < kLowProductivity);
    if(!lacksGame)
        lacksGameSinceGF_.reset();
    else if(!lacksGameSinceGF_)
        lacksGameSinceGF_ = currentGF_;
    const int limit = AIParams::get().armorLimit;
    // Erst deutlich unter der Grenze weiterarbeiten, sonst gehen die Betriebe ständig an und aus
    hasEnoughArmor_ = limit > 0 && stored > (hasEnoughArmor_ ? limit / 2 : limit);
    for(const BuildingType bt : {BuildingType::Skinner, BuildingType::PigFarm})
    {
        // Schweine werden vielleicht noch als Fleisch gebraucht
        const bool pause = hasEnoughArmor_ && (bt != BuildingType::PigFarm || total(BuildingType::Slaughterhouse) == 0);
        hasSurplus_[bt] = hasEnoughArmor_;
        if(economyGoals_.paused[bt])
            continue; // Darum kümmert sich pauseForEconomyGoals
        for(const nobUsual* building : aii.getBuildings(bt))
        {
            if(building->isProductionDisabled() != pause)
                aii.SetProductionEnabled(building->getPos(), !pause);
        }
    }
}

void AdvancedAIPlayer::manageTemples()
{
    const bool wasNeeded = templeProduction_.has_value();
    templeProduction_.reset();
    if(!usesWine())
        return;
    // Auch mit Bergwerken fehlt etwas, wenn sie nicht genug fördern und kein weiteres Platz hat
    // Laufende Tempel erst mit mehr Vorrat anhalten, sonst gehen sie ständig an und aus
    const int kFewOre = countBuildings(BuildingType::Temple) > 0 ? 40 : 8;
    const auto lacks = [&](BuildingType mine, AIResource ore, GoodType good) {
        return (total(mine) == 0 || stock(good) < kFewOre) && !hasSpotForMine(mine, ore);
    };
    TempleSupply supply;
    supply.coal = stock(GoodType::Coal);
    supply.iron = stock(GoodType::IronOre);
    supply.stones = stock(GoodType::Stones);
    supply.lacksCoal = lacks(BuildingType::CoalMine, AIResource::Coal, GoodType::Coal);
    supply.lacksIron = lacks(BuildingType::IronMine, AIResource::Ironore, GoodType::IronOre);
    supply.lacksGold = ggs.getMaxMilitaryRank() > 0 && lacksOre(BuildingType::GoldMine, AIResource::Gold);
    supply.lacksStones = total(BuildingType::Quarry) == 0 && lacksOre(BuildingType::GraniteMine, AIResource::Granite);
    templeProduction_ = chooseTempleProduction(supply);
    if(templeProduction_ && !wasNeeded)
        templeNeededSinceGF_ = currentGF_;
    // Ohne Bedarf kosten Wein und Tempel nur Holz und Nahrung
    if(ggs.objective != GameObjective::EconomyMode)
    {
        for(const BuildingType bt : {BuildingType::Vineyard, BuildingType::Temple})
        {
            for(const nobUsual* building : aii.getBuildings(bt))
            {
                if(building->isProductionDisabled() == templeProduction_.has_value())
                    aii.SetProductionEnabled(building->getPos(), templeProduction_.has_value());
            }
        }
    }
    if(!templeProduction_)
        return;
    for(const nobUsual* building : aii.getBuildings(BuildingType::Temple))
    {
        if(static_cast<const nobTemple*>(building)->getProductionMode() != *templeProduction_)
            aii.SetTempleProductionMode(building->getPos(), *templeProduction_);
    }
}

void AdvancedAIPlayer::manageCharburners()
{
    if(!usesCharburner())
        return;
    // Laufende Köhler erst mit mehr Vorrat anhalten, sonst gehen sie ständig an und aus
    const int kFewCoal = countBuildings(BuildingType::Charburner) > 0 ? 40 : 10;
    const bool needsCoal = total(BuildingType::IronMine) > 0 || total(BuildingType::GoldMine) > 0
                           || stock(GoodType::IronOre) > 0 || stock(GoodType::Gold) > 0;
    const bool isShort =
      needsCoal && stock(GoodType::Coal) < kFewCoal && !hasSpotForMine(BuildingType::CoalMine, AIResource::Coal);
    if(!isShort)
        coalShortSinceGF_.reset();
    else if(!coalShortSinceGF_)
        coalShortSinceGF_ = currentGF_;
    if(ggs.objective == GameObjective::EconomyMode)
        return;
    for(const nobUsual* building : aii.getBuildings(BuildingType::Charburner))
    {
        if(building->isProductionDisabled() == isShort)
            aii.SetProductionEnabled(building->getPos(), isShort);
    }
}

} // namespace advai
