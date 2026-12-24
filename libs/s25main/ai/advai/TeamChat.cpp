// Absprachen der AdvancedAI im Teamchat. Siehe TeamChat.h.
// SPDX-License-Identifier: GPL-2.0-or-later

#include "TeamChat.h"
#include "mygettext/mygettext.h"
#include <algorithm>
#include <array>
#include <initializer_list>
#include <vector>

namespace advai {

namespace {
    struct GoodWords
    {
        GoodType good;
        const char *german, *english;
        /// weitere Wörter in Kleinbuchstaben, durch | getrennt
        const char* synonyms;
    };
    // Längere Namen stehen vor Namen, die in ihnen als Wort vorkommen (iron ore, iron)
    const std::vector<GoodWords> goodWords = {
      {GoodType::Bread, "Nahrung", "food", "essen|brot|bread"},
      {GoodType::Fish, "Fisch", "fish", "fische"},
      {GoodType::Meat, "Fleisch", "meat", ""},
      {GoodType::Boards, "Bretter", "boards", "brett|board|planks"},
      {GoodType::Stones, "Steine", "stones", "stein|stone|granit"},
      {GoodType::Wood, "Holz", "wood", "baumstämme|logs"},
      {GoodType::Coal, "Kohle", "coal", "kohlen"},
      {GoodType::IronOre, "Eisenerz", "iron ore", "erz|ore"},
      {GoodType::Iron, "Eisen", "iron", ""},
      {GoodType::Gold, "Gold", "gold", ""},
      {GoodType::Coins, "Münzen", "coins", "münze|muenzen|coin"},
      {GoodType::Beer, "Bier", "beer", ""},
      {GoodType::Water, "Wasser", "water", ""},
      {GoodType::Grain, "Getreide", "grain", "korn"},
      {GoodType::Flour, "Mehl", "flour", ""},
      {GoodType::Ham, "Schinken", "ham", "schweine"},
      {GoodType::Sword, "Schwerter", "swords", "schwert|sword"},
      {GoodType::Tongs, "Zangen", "tongs", "zange"},
      {GoodType::Hammer, "Hämmer", "hammers", "hammer|haemmer"},
      {GoodType::Axe, "Äxte", "axes", "axt|aexte|axe"},
      {GoodType::Saw, "Sägen", "saws", "säge|saegen|saw"},
      {GoodType::PickAxe, "Spitzhacken", "pickaxes", "spitzhacke|pickaxe|pick axes|pick axe"},
      {GoodType::Shovel, "Schaufeln", "shovels", "schaufel|shovel"},
      {GoodType::Crucible, "Schmelztiegel", "crucibles", "tiegel|crucible"},
      {GoodType::RodAndLine, "Angeln", "fishing rods", "angel|fishing rod|rod and line"},
      {GoodType::Scythe, "Sensen", "scythes", "sense|scythe"},
      {GoodType::Cleaver, "Beile", "cleavers", "beil|cleaver"},
      {GoodType::Rollingpin, "Nudelhölzer", "rolling pins", "nudelholz|rolling pin"},
      {GoodType::Bow, "Bögen", "bows", "bogen|bow"},
    };

    bool hasWord(const std::string& normalized, const std::string& word)
    {
        return normalized.find(" " + word + " ") != std::string::npos;
    }
    bool hasAnyWord(const std::string& normalized, std::initializer_list<const char*> words)
    {
        return std::any_of(words.begin(), words.end(), [&](const char* word) { return hasWord(normalized, word); });
    }
    bool hasWordStart(const std::string& normalized, std::initializer_list<const char*> starts)
    {
        return std::any_of(starts.begin(), starts.end(), [&](const char* start) {
            return normalized.find(std::string(" ") + start) != std::string::npos;
        });
    }

    GoodType findGood(const std::string& normalized)
    {
        for(const GoodWords& words : goodWords)
        {
            // Umlaute großer Anfangsbuchstaben gleicht normalizeChatText an
            for(const char* name : {words.german, words.english})
            {
                if(normalized.find(normalizeChatText(name)) != std::string::npos)
                    return words.good;
            }
            const std::string synonyms = words.synonyms;
            for(std::size_t start = 0; start < synonyms.size();)
            {
                const std::size_t end = std::min(synonyms.find('|', start), synonyms.size());
                if(hasWord(normalized, synonyms.substr(start, end - start)))
                    return words.good;
                start = end + 1;
            }
        }
        return GoodType::Nothing;
    }

    struct Number
    {
        unsigned value;
        std::size_t begin, end;
    };
    std::vector<Number> findNumbers(const std::string& text)
    {
        constexpr std::size_t kMaxDigits = 5;
        std::vector<Number> result;
        for(std::size_t i = 0; i < text.size();)
        {
            std::size_t end = i;
            unsigned value = 0;
            while(end < text.size() && text[end] >= '0' && text[end] <= '9')
            {
                if(end - i < kMaxDigits)
                    value = value * 10 + static_cast<unsigned>(text[end] - '0');
                ++end;
            }
            if(end > i && end - i <= kMaxDigits)
                result.push_back({value, i, end});
            i = std::max(end, i + 1);
        }
        return result;
    }

    /// Alle Waren einer Aufzählung wie "Kohle (12), Eisen und 3 Äxte"
    std::vector<GoodAmount> findGoodAmounts(const std::string& text)
    {
        constexpr std::array<const char*, 5> separators = {{",", ";", " und ", " and ", " & "}};
        std::vector<GoodAmount> result;
        for(std::size_t start = 0; start < text.size();)
        {
            std::size_t end = text.size(), next = text.size();
            for(const std::string separator : separators)
            {
                const std::size_t pos = text.find(separator, start);
                if(pos < end)
                {
                    end = pos;
                    next = pos + separator.size();
                }
            }
            const std::string part = text.substr(start, end - start);
            start = next;
            const GoodType good = findGood(normalizeChatText(part));
            const std::vector<Number> numbers = findNumbers(part);
            if(good != GoodType::Nothing && std::none_of(result.begin(), result.end(), [good](const GoodAmount& other) {
                   return other.good == good;
               }))
                result.push_back({good, numbers.empty() ? 0 : numbers.front().value});
        }
        return result;
    }

    /// Zwei Zahlen mit nur Trennzeichen dazwischen
    MapPoint findPosition(const std::string& text)
    {
        constexpr unsigned kMaxCoordinate = 0x7FFF;
        const std::vector<Number> numbers = findNumbers(text);
        for(std::size_t i = 1; i < numbers.size(); ++i)
        {
            const std::string between = text.substr(numbers[i - 1].end, numbers[i].begin - numbers[i - 1].end);
            if(between.find_first_not_of(" ,;:/") == std::string::npos && numbers[i - 1].value <= kMaxCoordinate
               && numbers[i].value <= kMaxCoordinate)
                return MapPoint(numbers[i - 1].value, numbers[i].value);
        }
        return MapPoint::invalid();
    }

    unsigned findPercent(const std::string& text)
    {
        for(const Number& number : findNumbers(text))
        {
            const std::size_t next = text.find_first_not_of(' ', number.end);
            if(next != std::string::npos && text[next] == '%')
                return number.value;
        }
        return 0;
    }

    std::string positionText(const MapPoint pos)
    {
        return "(" + std::to_string(pos.x) + ", " + std::to_string(pos.y) + ")";
    }
} // namespace

bool isGermanGame()
{
    return std::string(_("Coal")) == "Kohle";
}

std::string normalizeChatText(const std::string& text)
{
    std::string result = " ";
    for(std::size_t i = 0; i < text.size(); ++i)
    {
        const char c = text[i];
        if(c >= 'A' && c <= 'Z')
            result += static_cast<char>(c - 'A' + 'a');
        else if((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9'))
            result += c;
        else if(static_cast<unsigned char>(c) >= 0x80)
        {
            // Ä, Ö, Ü in UTF-8: Die Kleinbuchstaben liegen 0x20 höher
            const auto byte = static_cast<unsigned char>(c);
            const bool isUpper = i > 0 && static_cast<unsigned char>(text[i - 1]) == 0xC3
                                 && (byte == 0x84 || byte == 0x96 || byte == 0x9C);
            result += static_cast<char>(isUpper ? byte + 0x20 : byte);
        } else if(result.back() != ' ')
            result += ' ';
    }
    if(result.back() != ' ')
        result += ' ';
    return result;
}

std::string goodName(const GoodType good, const bool german)
{
    const auto it =
      std::find_if(goodWords.begin(), goodWords.end(), [good](const GoodWords& words) { return words.good == good; });
    if(it == goodWords.end())
        return "";
    return german ? it->german : it->english;
}

std::string formatTeamMessage(const TeamMessage& msg, const bool german)
{
    const std::string count = std::to_string(msg.count);
    const std::string pos = positionText(msg.pos);
    switch(msg.type)
    {
        case TeamMessageType::NeedGood:
        {
            std::string goods = goodName(msg.good, german) + " (" + count + ")";
            for(const GoodAmount& more : msg.moreGoods)
                goods += ", " + goodName(more.good, german) + " (" + std::to_string(more.count) + ")";
            return german ? "Ich brauche " + goods + ". Kann jemand etwas abgeben?" :
                            "I need " + goods + ". Can anyone spare some?";
        }
        case TeamMessageType::SendGood:
        {
            // Die Lieferung nennt die Ware, die wirklich kommt
            const std::string name =
              msg.good == GoodType::Bread ? (german ? "Brot" : "bread") : goodName(msg.good, german);
            return german ? "Unterwegs zu " + msg.player + ": " + name + " (" + count + ")." :
                            "On the way to " + msg.player + ": " + name + " (" + count + ").";
        }
        case TeamMessageType::SendSoldiers:
            return german ? "Unterwegs zu " + msg.player + ": Soldaten (" + count + ")." :
                            "On the way to " + msg.player + ": soldiers (" + count + ").";
        case TeamMessageType::ProposeAttack:
            return german ? "Wer greift mit mir " + msg.player + " bei " + pos + " an? Allein habe ich nur "
                              + std::to_string(msg.percent) + " % der nötigen Stärke." :
                            "Who will attack " + msg.player + " at " + pos + " with me? Alone I only have "
                              + std::to_string(msg.percent) + " % of the strength needed.";
        case TeamMessageType::JoinAttack:
            return german ? "Bin dabei, meine Soldaten ziehen nach " + pos + "!" :
                            "Count me in, my soldiers are marching to " + pos + "!";
        case TeamMessageType::Attack:
            return german ? "Ich greife " + msg.player + " bei " + pos + " an." :
                            "I am attacking " + msg.player + " at " + pos + ".";
        case TeamMessageType::Help:
            return german ? "Hilfe, " + msg.player + " greift mich bei " + pos + " an!" :
                            "Help, " + msg.player + " is attacking me at " + pos + "!";
    }
    return "";
}

std::optional<TeamMessage> parseTeamMessage(const std::string& text)
{
    const std::string normalized = normalizeChatText(text);
    TeamMessage msg{};
    msg.good = GoodType::Nothing;
    msg.pos = MapPoint::invalid();

    if(hasAnyWord(normalized, {"unterwegs", "on the way"}))
    {
        const std::vector<Number> numbers = findNumbers(text);
        msg.count = numbers.empty() ? 0 : numbers.back().value; // davor steht der Name des Empfängers
        // Spieler heißen manchmal wie Waren, deshalb zählt nur der Teil hinter dem letzten Doppelpunkt
        const std::size_t colon = text.rfind(':');
        const std::string what = colon == std::string::npos ? normalized : normalizeChatText(text.substr(colon));
        if(hasAnyWord(what, {"soldaten", "soldiers"}))
        {
            msg.type = TeamMessageType::SendSoldiers;
            return msg;
        }
        msg.type = TeamMessageType::SendGood;
        msg.good = findGood(what);
        return msg.good != GoodType::Nothing ? std::make_optional(msg) : std::nullopt;
    }
    if(hasAnyWord(normalized, {"brauche", "brauchen", "bräuchte", "benötige", "benötigen", "fehlt", "fehlen", "need",
                               "needs", "schick mir", "schickt mir", "send me"}))
    {
        msg.type = TeamMessageType::NeedGood;
        for(const GoodAmount& amount : findGoodAmounts(text))
        {
            if(msg.good == GoodType::Nothing)
            {
                msg.good = amount.good;
                msg.count = amount.count;
            } else
                msg.moreGoods.push_back(amount);
        }
        if(msg.good != GoodType::Nothing)
            return msg;
    }

    msg.pos = findPosition(text);
    if(hasAnyWord(normalized, {"bin dabei", "count me in"}))
        msg.type = TeamMessageType::JoinAttack;
    else if(hasAnyWord(normalized, {"hilfe", "help", "angegriffen", "under attack", "greift mich", "attacking me"}))
        msg.type = TeamMessageType::Help;
    else if(hasWordStart(normalized, {"angriff", "angreif", "greif", "attack"}))
    {
        msg.percent = findPercent(text);
        const bool asks = hasAnyWord(normalized, {"wer", "who"});
        msg.type =
          (asks || msg.percent > 0) && msg.pos.isValid() ? TeamMessageType::ProposeAttack : TeamMessageType::Attack;
    } else
        return std::nullopt;
    return msg;
}

} // namespace advai
