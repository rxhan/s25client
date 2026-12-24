// SPDX-License-Identifier: GPL-2.0-or-later

#include "ChatComments.h"
#include "helpers/EnumArray.h"
#include "helpers/containerUtils.h"
#include "helpers/random.h"
#include <algorithm>
#include <utility>

namespace advai {

namespace {
    constexpr unsigned kMinute = 1200; // GF bei normaler Geschwindigkeit
    constexpr unsigned kSecond = kMinute / 60;
    constexpr unsigned kMinGap = 3 * kMinute;
    constexpr unsigned kMinGapStrength = 10 * kMinute;
    /// Vorher schwankt das Kräfteverhältnis bei wenigen Soldaten zu stark
    constexpr unsigned kFirstStrengthComment = 15 * kMinute;
    constexpr unsigned kAheadPercent = 150, kBehindPercent = 65;
    constexpr unsigned kMaxGreetings = 3;

    using Lines = helpers::EnumArray<std::vector<std::string>, ChatEvent>;

    const Lines& germanLines()
    {
        static const Lines lines = {{
          // Greeting
          std::vector<std::string>{
            "Moin! Wer zuerst Bretter hat, hat recht.",
            "Hallo zusammen! Meine Esel sind gesattelt, meine Ausreden auch.",
            "Seid gegrüßt! Möge der Bessere gewinnen. Also ich.",
            "Guten Tag! Ich bin nur zum Angeln hier. Beachtet meine Kaserne bitte nicht.",
            "Hallo! Ich habe extra für euch meine Schaltkreise poliert.",
            "Grüß Gott! Schönes Land habt ihr da. Noch.",
            "Servus! Mein Geologe sagt, es liegt Ärger in der Luft. Oder Granit.",
            "Willkommen! Bitte die Schuhe abtreten, bevor ihr über meine Grenze lauft.",
            "Hallo! Ich verspreche, fair zu spielen. Meine Soldaten haben nichts versprochen.",
            "Ahoi! Möge euer Bier kalt und euer Schwert stumpf sein.",
            "Guten Morgen! Der erste Baum ist schon gefällt. Er hieß Günther.",
            "Hallo! Falls ihr Rechtschreibfehler findet, das war der Schweinezüchter.",
          },
          // FirstConquest
          std::vector<std::string>{
            "Danke für das Gebäude, {name}! Die Vorhänge tausche ich aber aus.",
            "{name}, dein Gebäude steht jetzt unter neuer Leitung.",
            "Klopf, klopf, {name}! Ach, die Tür war ja offen.",
            "{name}, ich habe dein Gebäude gefunden. Finderlohn behalte ich gleich ein.",
            "Hübsche Aussicht hast du von hier, {name}. Hattest, meine ich.",
            "Keine Sorge, {name}, ich gieße auch deine Blumen.",
          },
          // FirstLoss
          std::vector<std::string>{
            "He, {name}! Da war noch mein Mittagessen drin!",
            "Schon gut, {name}, das Dach war sowieso undicht.",
            "{name}, das war nur geliehen! Ich komme es wieder abholen.",
            "Das Gebäude wollte ich ohnehin abreißen, {name}. Ehrlich.",
            "Autsch! {name}, darüber sprechen wir noch. Mit Schwertern.",
            "Glückwunsch, {name}! Die Miete ist jeden Ersten fällig.",
          },
          // TakesLead
          std::vector<std::string>{
            "Meine Soldaten passen nicht mehr ins Gruppenbild.",
            "Hört ihr das? So klingt eine gut gelaunte Armee mit genug Bier.",
            "Ich will ja nicht angeben, aber meine Schmiede macht Überstunden.",
            "Es läuft gerade verdächtig gut. Habe ich etwas übersehen?",
            "Wer möchte sich ergeben? Es gibt Kekse.",
          },
          // FallsBehind
          std::vector<std::string>{
            "Kein Grund zur Panik. Ich habe nur sehr viele Probleme gleichzeitig.",
            "Alles Teil des Plans. Den Plan suche ich gerade noch.",
            "Ich lasse euch nur gewinnen, damit es spannend bleibt.",
            "Kann mir jemand ein paar Soldaten leihen? Ich frage für einen Freund.",
            "Meine Armee macht gerade eine kreative Pause.",
          },
          // HeadquartersLost
          std::vector<std::string>{
            "Mein Hauptquartier! Da lagen meine ganzen Socken drin!",
            "Hauptquartiere werden sowieso überschätzt. Ich arbeite ab jetzt von zu Hause.",
            "Wer hat das Hauptquartier kaputt gemacht? Das war ein Erbstück!",
            "Gut, dann regiere ich eben aus der Holzfällerhütte.",
          },
          // EnemyDefeated
          std::vector<std::string>{
            "Mach es gut, {name}! Deine Esel sind bei mir in guten Händen.",
            "Eine Schweigeminute für {name}. So, reicht. Weiter.",
            "Tschüss, {name}! Mach bitte das Licht aus.",
            "{name} hat jetzt Zeit für ein anderes Hobby.",
            "Danke fürs Mitspielen, {name}! Der Trostpreis ist ein Fisch.",
          },
          // Victory
          std::vector<std::string>{
            "Gewonnen! Ich danke meinen Eseln, ohne die das alles nicht möglich gewesen wäre.",
            "Gutes Spiel! Freibier für alle, die noch stehen.",
            "Sieg! Und das ganz ohne Hände.",
            "Das war's! Wer hilft jetzt beim Aufräumen?",
          },
          // Defeat
          std::vector<std::string>{
            "Gut gespielt! Ich gehe dann mal Fische zählen.",
            "Verloren. Ich schiebe es auf die Esel.",
            "Glückwunsch! Beim nächsten Mal baue ich zuerst eine Ausrede.",
            "Na schön, ihr habt gewonnen. Aber meine Wege waren hübscher!",
            "Ich bin nicht besiegt, ich siedle nur woanders. Zurück zu den Wurzeln!",
          },
        }};
        return lines;
    }

    const Lines& englishLines()
    {
        static const Lines lines = {{
          // Greeting
          std::vector<std::string>{
            "Hello everyone! My donkeys are saddled and so are my excuses.",
            "Greetings! May the best player win. That would be me.",
            "Good day! I'm only here for the fishing. Please ignore my barracks.",
            "Hi! I polished my circuits just for you.",
            "Hello! Nice land you have there. For now.",
            "Hi there! My geologist says there is trouble in the air. Or granite.",
            "Welcome! Please wipe your feet before crossing my border.",
            "Hello! I promise to play fair. My soldiers promised nothing.",
            "Ahoy! May your beer be cold and your sword be blunt.",
            "Good morning! The first tree is already down. His name was Gunther.",
          },
          // FirstConquest
          std::vector<std::string>{
            "Thanks for the building, {name}! The curtains have to go, though.",
            "{name}, your building is now under new management.",
            "Knock, knock, {name}! Oh, the door was open.",
            "Lovely view you have here, {name}. Had, I mean.",
            "Don't worry, {name}, I will water your plants.",
          },
          // FirstLoss
          std::vector<std::string>{
            "Hey, {name}! My lunch was still in there!",
            "Never mind, {name}, the roof was leaking anyway.",
            "{name}, that was only a loan! I will come to collect it.",
            "I was going to demolish that one anyway, {name}. Honestly.",
            "Congratulations, {name}! Rent is due on the first.",
          },
          // TakesLead
          std::vector<std::string>{
            "My soldiers no longer fit into the group picture.",
            "Hear that? That is the sound of a happy army with enough beer.",
            "I don't want to brag, but my armory is working overtime.",
            "This is going suspiciously well. Did I miss something?",
            "Who would like to surrender? There are cookies.",
          },
          // FallsBehind
          std::vector<std::string>{
            "No need to panic. I just have a lot of problems at once.",
            "All part of the plan. I'm still looking for the plan.",
            "I'm only letting you win to keep it exciting.",
            "Could someone lend me some soldiers? Asking for a friend.",
            "My army is taking a creative break.",
          },
          // HeadquartersLost
          std::vector<std::string>{
            "My headquarters! All my socks were in there!",
            "Headquarters are overrated. I will be working from home now.",
            "Who broke the headquarters? That was an heirloom!",
            "Fine, I will rule from the woodcutter's hut then.",
          },
          // EnemyDefeated
          std::vector<std::string>{
            "Farewell, {name}! Your donkeys are in good hands with me.",
            "A minute of silence for {name}. Right, that's enough. Carry on.",
            "Bye, {name}! Please turn off the lights.",
            "Thanks for playing, {name}! The consolation prize is a fish.",
          },
          // Victory
          std::vector<std::string>{
            "Victory! I would like to thank my donkeys, who made all this possible.",
            "Good game! Free beer for everyone still standing.",
            "I won! And without any hands.",
            "That's it! Who is helping me clean up?",
          },
          // Defeat
          std::vector<std::string>{
            "Well played! I'm off to count some fish.",
            "I lost. I blame the donkeys.",
            "Congratulations! Next time I will build an excuse first.",
            "Fine, you win. But my roads were prettier!",
            "I'm not defeated, I'm just settling elsewhere. Back to the roots!",
          },
        }};
        return lines;
    }

    /// Dazu braucht nur eine KI etwas zu sagen
    bool isSharedEvent(ChatEvent event)
    {
        return event == ChatEvent::EnemyDefeated || event == ChatEvent::Victory;
    }

    /// Nicht wichtig genug, um kurz nach einer anderen Nachricht zu kommen
    bool isMinorEvent(ChatEvent event)
    {
        return event == ChatEvent::FirstConquest || event == ChatEvent::FirstLoss || event == ChatEvent::TakesLead
               || event == ChatEvent::FallsBehind;
    }

    std::string insertName(std::string line, const std::string& name)
    {
        static const std::string placeholder = "{name}";
        const auto pos = line.find(placeholder);
        if(pos != std::string::npos)
            line.replace(pos, placeholder.size(), name);
        return line;
    }
} // namespace

const std::vector<std::string>& chatLines(ChatEvent event, bool german)
{
    return (german ? germanLines() : englishLines())[event];
}

void ChatComments::add(ChatEvent event, unsigned gf, const std::string& name)
{
    if(event == ChatEvent::FirstConquest && std::exchange(conquered_, true))
        return;
    if(event == ChatEvent::FirstLoss && std::exchange(lost_, true))
        return;
    unsigned delay = 0;
    if(event == ChatEvent::Greeting)
        delay = helpers::randomValue(rng_, 5 * kSecond, 30 * kSecond);
    else if(event != ChatEvent::Defeat)
        delay = helpers::randomValue(rng_, 2 * kSecond, 8 * kSecond);
    // Danach gibt es nichts anderes mehr zu sagen
    if(event == ChatEvent::Defeat || event == ChatEvent::Victory)
        pending_.clear();
    pending_.push_back({event, name, gf + delay, 0});
}

void ChatComments::onOtherAIMessage(const std::string& text)
{
    heardLines_.push_back(text);
    for(Pending& pending : pending_)
        ++pending.numHeard;
}

void ChatComments::updateStrength(boost::optional<unsigned> percent, unsigned gf)
{
    if(!percent)
        return;
    if(balance_)
    {
        if(gf < kFirstStrengthComment || (lastMessageGF_ && gf < *lastMessageGF_ + kMinGapStrength))
            return;
    }
    const int balance = (*percent >= kAheadPercent) ? 1 : (*percent <= kBehindPercent) ? -1 : 0;
    // Zwischen den Grenzen bleibt der alte Stand, sonst wiederholt sich der Spruch beim kleinsten Schwanken
    if(balance == 0 && balance_)
        return;
    const bool changed = balance_ && *balance_ != balance;
    balance_ = balance; // Der erste Stand ist nur der Ausgangspunkt, zum Beispiel in einem geladenen Spiel
    if(changed)
        add(balance > 0 ? ChatEvent::TakesLead : ChatEvent::FallsBehind, gf);
}

boost::optional<std::string> ChatComments::poll(unsigned gf)
{
    const auto it = std::find_if(pending_.begin(), pending_.end(), [gf](const Pending& p) { return p.dueGF <= gf; });
    if(it == pending_.end())
        return boost::none;
    const Pending pending = *it;
    pending_.erase(it);
    if(isSharedEvent(pending.event) && pending.numHeard > 0)
        return boost::none;
    if(pending.event == ChatEvent::Greeting && pending.numHeard >= kMaxGreetings)
        return boost::none;
    if(isMinorEvent(pending.event) && lastMessageGF_ && gf < *lastMessageGF_ + kMinGap)
        return boost::none;
    lastMessageGF_ = gf;
    return chooseLine(pending.event, pending.name);
}

std::string ChatComments::chooseLine(ChatEvent event, const std::string& name)
{
    std::vector<std::string> unused;
    for(const std::string& line : chatLines(event, german_))
    {
        std::string text = insertName(line, name);
        if(!helpers::contains(heardLines_, text))
            unused.push_back(std::move(text));
    }
    if(unused.empty())
        return insertName(chatLines(event, german_).front(), name);
    std::string text = unused[helpers::getRandomIndex(rng_, unused.size())];
    heardLines_.push_back(text); // auch sich selbst nicht wiederholen
    return text;
}

} // namespace advai
