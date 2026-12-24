// Grundtaktiken der AdvancedAI – siehe Tactics.h.
// SPDX-License-Identifier: GPL-2.0-or-later

#include "Tactics.h"
#include "helpers/EnumRange.h"
#include <type_traits>

namespace advai {

namespace {
    // Schwellen, grob an den Testkarten ausgerichtet. Dort sind es zu Beginn 44 bis 112 Felder Laufweg,
    // 2600 bis 10500 freie Felder, 340 bis 720 Felder mit Kohle oder Eisen und 20 bis 140 mit Gold.
    constexpr unsigned kNearEnemy = 55;
    constexpr unsigned kFarEnemy = 95;
    constexpr unsigned kMuchOpenLand = 8000;
    constexpr unsigned kLittleOpenLand = 1000;
    constexpr unsigned kRichOre = 650;
    constexpr unsigned kPoorOre = 400;
    constexpr unsigned kRichGold = 100;
    /// Nach dieser Zeit bestimmt die Wirtschaft das Tempo, nicht mehr der Startbestand
    constexpr int kStartWaresFadeMinutes = 120;

    /// Ein Wechsel kostet Zeit, weil Gebäude und Soldaten zur alten Taktik passen
    constexpr int kSwitchMargin = 10;
    constexpr unsigned kMinMinutesPerTactic = 15;

    int startWaresPressure(StartWares wares)
    {
        switch(wares)
        {
            case StartWares::VLow: return -25;
            case StartWares::Low: return -10;
            case StartWares::Normal: return 5;
            case StartWares::ALot: return 15;
        }
        return 0;
    }
} // namespace

const char* toString(Tactic tactic)
{
    switch(tactic)
    {
        case Tactic::Pressure: return "pressure";
        case Tactic::LandElite: return "land_elite";
        case Tactic::SafeBuildup: return "safe_buildup";
    }
    return "";
}

TacticScores rateTactics(const Situation& s)
{
    TacticScores scores{};
    // Aufbau ohne Angriffe gelingt gegen erreichbare Gegner selten -> nur, wenn es keine gibt.
    scores[Tactic::SafeBuildup] = 0;
    if(!s.attacksUseful || (!s.enemyDistance && !s.enemyBySea))
    {
        scores[Tactic::Pressure] = scores[Tactic::LandElite] = -1;
        return scores;
    }

    int pressure = 50;
    int elite = 50;

    // Mit wenigen Startwaren kommen Waffen spät, frühe Angriffe scheitern am Nachschub
    const int remaining = kStartWaresFadeMinutes - static_cast<int>(s.minutes);
    if(remaining > 0)
        pressure += startWaresPressure(s.startWares) * remaining / kStartWaresFadeMinutes;

    // Übers Meer dauert der Angriff noch länger als auf dem weitesten Landweg
    const unsigned enemyDistance = s.enemyDistance.value_or(kFarEnemy);
    if(enemyDistance <= kNearEnemy)
        pressure += 15;
    else if(enemyDistance >= kFarEnemy)
        pressure -= 15;

    if(s.openLand >= kMuchOpenLand)
        elite += 10;
    else if(s.openLand < kLittleOpenLand)
    {
        // Land gibt es nur noch beim Gegner
        pressure += 15;
        elite -= 5;
    }

    if(s.coalAndIron >= kRichOre)
        pressure += 10;
    else if(s.coalAndIron < kPoorOre)
        pressure -= 15;

    if(s.maxRank == 0 || s.gold == 0)
        elite -= 25; // keine Beförderung möglich
    else if(s.gold >= kRichGold)
        elite += 10;

    if(s.strengthPercent)
    {
        if(*s.strengthPercent >= 130)
            pressure += 15;
        else if(*s.strengthPercent <= 60)
            pressure -= 15;
    }

    // Auch in ungünstiger Lage bleiben beide besser, als gar nicht anzugreifen
    scores[Tactic::Pressure] = pressure;
    scores[Tactic::LandElite] = elite;
    return scores;
}

bool TacticSelector::update(const Situation& situation)
{
    const TacticScores scores = rateTactics(situation);
    Tactic best = Tactic::SafeBuildup;
    for(const Tactic tactic : helpers::enumRange<Tactic>())
        if(scores[tactic] > scores[best])
            best = tactic;

    if(current_)
    {
        if(best == *current_)
            return false;
        // Nicht mehr wählbare Taktiken und das bloße Abwarten sofort verlassen
        const bool mustSwitch = scores[*current_] < 0 || *current_ == Tactic::SafeBuildup;
        if(!mustSwitch
           && (situation.minutes < chosenAtMinute_ + kMinMinutesPerTactic
               || scores[best] < scores[*current_] + kSwitchMargin))
            return false;
    }
    current_ = best;
    chosenAtMinute_ = situation.minutes;
    return true;
}

TacticProfile getProfile(Tactic tactic)
{
    TacticProfile p;
    switch(tactic)
    {
        case Tactic::Pressure:
            p.attackIntervalPct = 50;
            p.attackMinSoldiersPct = 75;
            p.attackFractionPct = 60;
            p.extraOreMines = 2;
            p.extraFarms = 1;
            p.armoriesPer100Smelters = 75;
            p.pickaxesFirst = true;
            p.economyFirst = false; // wer früh kämpft, braucht früh Waffen und Münzen
            p.milSettingsBonus = {{2, 0, 0, 0, 0, 0, 0, 0}};
            break;
        case Tactic::LandElite:
            p.attackIntervalPct = 150;
            p.attackMinSoldiersPct = 150;
            p.expandPerTickBonus = 2;
            p.bigMilitaryEarlier = 1; // mehr kostet Steine und damit frühes Land
            p.extraGoldMines = 1;
            // Stärkere Verteidiger halten Festungen mit weniger Soldaten
            p.milSettingsBonus = {{0, 1, 0, 0, 0, 0, 0, 0}};
            break;
        case Tactic::SafeBuildup:
            p.attack = false;
            p.extraOreMines = 1;
            p.extraGoldMines = 1;
            p.extraFarms = 2;
            break;
    }
    return p;
}

void applyProfileOverrides(TacticProfile& p, const std::map<std::string, int>& overrides)
{
    const auto apply = [&overrides](const char* name, auto& value) {
        const auto it = overrides.find(name);
        if(it != overrides.end())
            value = static_cast<std::decay_t<decltype(value)>>(it->second);
    };
    apply("attack", p.attack);
    apply("attackIntervalPct", p.attackIntervalPct);
    apply("attackMinSoldiersPct", p.attackMinSoldiersPct);
    apply("attackFractionPct", p.attackFractionPct);
    apply("expandPerTickBonus", p.expandPerTickBonus);
    apply("bigMilitaryEarlier", p.bigMilitaryEarlier);
    apply("extraOreMines", p.extraOreMines);
    apply("extraGoldMines", p.extraGoldMines);
    apply("extraFarms", p.extraFarms);
    apply("armoriesPer100Smelters", p.armoriesPer100Smelters);
    apply("pickaxesFirst", p.pickaxesFirst);
    apply("economyFirst", p.economyFirst);
    for(unsigned i = 0; i < p.milSettingsBonus.size(); ++i)
        apply(("mil" + std::to_string(i)).c_str(), p.milSettingsBonus[i]);
}

} // namespace advai
