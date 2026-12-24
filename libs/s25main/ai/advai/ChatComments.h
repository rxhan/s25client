// Kommentare der AdvancedAI im allgemeinen Chat: wechselnde Begrüßung und Sprüche zu
// Wendepunkten der Partie. Ohne Zugriff auf die Spielwelt -> einzeln testbar.
//
// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include <boost/optional.hpp>
#include <random>
#include <string>
#include <vector>

namespace advai {

enum class ChatEvent
{
    Greeting,
    FirstConquest, ///< erstes Gebäude erobert
    FirstLoss,     ///< erstes Gebäude an einen Gegner verloren
    TakesLead,     ///< militärisch deutlich stärker als der stärkste Gegner
    FallsBehind,   ///< militärisch deutlich schwächer als der stärkste Gegner
    HeadquartersLost,
    EnemyDefeated,
    Victory,
    Defeat
};
constexpr auto maxEnumValue(ChatEvent)
{
    return ChatEvent::Defeat;
}

/// Alle Sprüche zu einem Ereignis. {name} steht für den anderen Spieler.
const std::vector<std::string>& chatLines(ChatEvent event, bool german);

/// Entscheidet, was die KI wann sagt. Hält Abstand zwischen den Nachrichten und
/// schweigt, wenn andere KIs dasselbe schon kommentiert haben.
class ChatComments
{
public:
    ChatComments(unsigned seed, bool german) : rng_(seed), german_(german) {}

    /// Merkt einen Spruch vor. name: der andere beteiligte Spieler, falls es einen gibt.
    void add(ChatEvent event, unsigned gf, const std::string& name = "");
    /// Eine andere KI hat etwas an alle geschrieben
    void onOtherAIMessage(const std::string& text);
    /// Militärstärke in Prozent des stärksten Gegners, leer = unbekannt
    void updateStrength(boost::optional<unsigned> percent, unsigned gf);
    /// Liefert den Spruch, der jetzt fällig ist
    boost::optional<std::string> poll(unsigned gf);

private:
    struct Pending
    {
        ChatEvent event;
        std::string name;
        unsigned dueGF;
        unsigned numHeard; ///< Nachrichten anderer KIs seit dem Vormerken
    };
    std::string chooseLine(ChatEvent event, const std::string& name);

    std::mt19937 rng_;
    bool german_;
    std::vector<Pending> pending_;
    std::vector<std::string> heardLines_; ///< schon gefallene Sprüche, um sie nicht zu wiederholen
    bool conquered_ = false, lost_ = false;
    /// 1 = zuletzt klar vorn, -1 = klar hinten, 0 = ausgeglichen, leer = noch nicht erfasst
    boost::optional<int> balance_;
    boost::optional<unsigned> lastMessageGF_;
};

} // namespace advai
