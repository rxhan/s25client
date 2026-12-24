// Angriffe im Wirtschaftsmodus – siehe EconomyAttack.h.
// SPDX-License-Identifier: GPL-2.0-or-later

#include "EconomyAttack.h"
#include "ProductionData.h"
#include "helpers/EnumRange.h"
#include "gameData/ToolConsts.h"
#include <algorithm>

namespace advai {

namespace {
    constexpr unsigned kCollected = 6;
    constexpr unsigned kIngredient = 3;
    constexpr unsigned kIngredientOfIngredient = 1;

    /// Ab dieser Restzeit wirkt der Verlust eines Betriebs voll
    constexpr int kFullEffectMinutes = 60;
    /// So lange dauert es, bis ein Bergwerk auf erobertem Land etwas liefert
    constexpr int kMineMinutes = 20;
    /// Danach kann der Gegner nicht mehr zurückschlagen
    constexpr unsigned kNoRevengeMinutes = 8;
    /// Kleinere Vorteile sind die Unruhe an der Grenze nicht wert
    constexpr int kMinBenefit = 10;

    void raise(unsigned& value, unsigned newValue) { value = std::max(value, newValue); }

    bool isTool(GoodType good)
    {
        for(const Tool tool : helpers::enumRange<Tool>())
            if(TOOL_TO_GOOD[tool] == good)
                return true;
        return false;
    }

    /// Wertet die Rohstoffe aller Waren mit der Wichtigkeit of auf
    void rateIngredients(GoodImportance& importance, unsigned of, unsigned value)
    {
        const GoodImportance previous = importance;
        for(const BuildingType type : helpers::enumRange<BuildingType>())
        {
            if(rateWorkplace(type, previous) != of)
                continue;
            for(const GoodType input : chainOf(type).inputs)
                raise(importance[input], value);
        }
    }
} // namespace

GoodImportance rateGoods(const std::vector<GoodType>& goodsToCollect)
{
    GoodImportance importance{};
    for(const GoodType good : goodsToCollect)
        importance[good] = kCollected;
    rateIngredients(importance, kCollected, kIngredient);
    rateIngredients(importance, kIngredient, kIngredientOfIngredient);
    return importance;
}

unsigned rateWorkplace(BuildingType type, const GoodImportance& importance)
{
    if(type == BuildingType::Metalworks)
    {
        unsigned best = 0;
        for(const GoodType good : helpers::enumRange<GoodType>())
            if(isTool(good))
                raise(best, importance[good]);
        return best;
    }
    const ChainInfo& chain = chainOf(type);
    return chain.producesGood ? importance[chain.output] : 0;
}

int rateEconomyAttack(const EconomyAttack& a)
{
    // Ohne klare Überlegenheit kostet der Angriff nur Soldaten
    if(a.attackers == 0 || a.attackStrength * 100 < a.defenceStrength * kEconomyAttackRatio)
        return -1;
    const bool hasRevenge = !a.minutesLeft || *a.minutesLeft > kNoRevengeMinutes;
    if(hasRevenge)
    {
        // Ein Angriff macht zum Ziel: Wer schwächer ist oder die eigene Grenze entblößt, lässt es
        if(a.strengthPercent && *a.strengthPercent < 90)
            return -1;
        if(a.counterStrength * 2 > a.homeStrength * 3)
            return -1;
    }

    const int minutes = static_cast<int>(std::min<unsigned>(a.minutesLeft.value_or(kFullEffectMinutes + kMineMinutes),
                                                            kFullEffectMinutes + kMineMinutes));
    // Der Bestand eines Lagers fehlt sofort, die Betriebe fehlen erst mit der Zeit
    int benefit = 40 * static_cast<int>(a.warehouses);
    benefit += static_cast<int>(a.workplaces) * std::min(minutes, kFullEffectMinutes) / kFullEffectMinutes;
    benefit += std::min(30, static_cast<int>(a.resourceSpots) / 20) * std::max(0, minutes - kMineMinutes)
               / kFullEffectMinutes;
    // Weniger Land und Soldaten schwächen den Gegner auf Dauer. Je größer die Übermacht, desto sicherer
    // folgen weitere Angriffe bis zu seinen Lagern
    const unsigned strength = a.strengthPercent.value_or(0);
    const int weakening = strength >= 150 ? 30 : (strength >= 120 ? 18 : 8);
    benefit += weakening * std::min(minutes, kFullEffectMinutes) / kFullEffectMinutes;

    // Wer mit doppelter Stärke angreift, verliert etwa halb so viel
    const int lostSoldiers = static_cast<int>(a.attackers * a.defenceStrength / std::max(1u, a.attackStrength));
    int cost = kMinBenefit;
    cost += 2 * static_cast<int>(a.goodsPerSoldier) * std::max(0, lostSoldiers - static_cast<int>(a.defenders));
    if(hasRevenge)
    {
        if(!a.strengthPercent || *a.strengthPercent < 120)
            cost += 8;
        if(a.counterStrength > a.homeStrength)
            cost += 10;
    }
    return benefit - cost;
}

} // namespace advai
