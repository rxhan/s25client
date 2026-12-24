// Absprachen der AdvancedAI im Teamchat: übersetzt Nachrichten in lesbaren Text und zurück.
// So können Menschen im Team mitlesen und der KI auf dieselbe Weise schreiben.
// Reine Funktionen ohne Zugriff auf die Spielwelt -> einzeln testbar.
//
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "gameTypes/GoodTypes.h"
#include "gameTypes/MapCoordinates.h"
#include <optional>
#include <string>
#include <vector>

namespace advai {

enum class TeamMessageType
{
    NeedGood,      ///< Mir fehlt eine Ware
    SendGood,      ///< Lieferung ist unterwegs
    SendSoldiers,  ///< Soldaten sind unterwegs
    ProposeAttack, ///< Allein zu schwach für dieses Ziel, wer greift mit an?
    JoinAttack,    ///< Bin beim vorgeschlagenen Angriff dabei
    Attack,        ///< Ich greife dieses Ziel an
    Help           ///< Ich werde angegriffen
};

struct GoodAmount
{
    GoodType good;
    unsigned count; ///< 0 = nicht angegeben
};

struct TeamMessage
{
    explicit TeamMessage(TeamMessageType type) : type(type) {}

    TeamMessageType type;
    /// Bei NeedGood steht Brot für jede Nahrung der Bergleute
    GoodType good = GoodType::Nothing;
    unsigned count = 0; ///< 0 = nicht angegeben
    MapPoint pos = MapPoint::invalid();
    unsigned percent = 0;              ///< vorhandener Anteil der für den Angriff nötigen Stärke
    std::vector<GoodAmount> moreGoods; ///< Bei NeedGood weitere fehlende Waren
    std::string player;                ///< Empfänger oder Gegner, wird beim Lesen nicht gefüllt
};

/// Spricht das Spiel gerade Deutsch? Sonst schreibt die KI Englisch.
bool isGermanGame();
std::string goodName(GoodType good, bool german);
std::string formatTeamMessage(const TeamMessage& msg, bool german);
/// Versteht Deutsch und Englisch, auch frei geschriebene Sätze wie "Mir fehlt Kohle"
std::optional<TeamMessage> parseTeamMessage(const std::string& text);

/// Kleinbuchstaben, Satzzeichen als Leerzeichen und je ein Leerzeichen am Rand
std::string normalizeChatText(const std::string& text);

} // namespace advai
