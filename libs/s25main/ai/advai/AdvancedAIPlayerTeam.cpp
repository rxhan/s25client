// AdvancedAIPlayer – Zusammenspiel mit Verbündeten. Siehe AdvancedAIPlayer.h und TeamChat.h.
//
// Alles läuft über den Teamchat: Fehlt eine Ware, bittet die KI darum, und wer genug davon hat,
// schickt eine Karawane (nur mit dem Addon "Handel"). Reicht die eigene Stärke für ein Ziel nicht,
// fragt sie nach Mitstreitern. Wird sie angegriffen, ruft sie um Hilfe.
//
// SPDX-License-Identifier: GPL-2.0-or-later

#include "AIParams.h"
#include "AdvancedAIPlayer.h"

#include "GamePlayer.h"
#include "GlobalGameSettings.h"
#include "addons/const_addons.h"
#include "ai/AIInterface.h"
#include "buildings/nobBaseWarehouse.h"
#include "buildings/nobMilitary.h"
#include "figures/nofAttacker.h"
#include "helpers/containerUtils.h"
#include "world/GameWorldBase.h"
#include "gameTypes/Inventory.h"
#include "gameData/BuildingProperties.h"
#include "gameData/JobConsts.h"
#include "gameData/MilitaryConsts.h"
#include "gameData/ToolConsts.h"

#include <algorithm>
#include <array>
#include <cstdlib>
#include <iostream>

namespace advai {

namespace {
    constexpr unsigned kTeamInterval = 200;
    constexpr unsigned kAfterDeliveryGF = 12000;  ///< frühestens dann wieder um eine gelieferte Ware bitten
    constexpr unsigned kRequestValidGF = 48000;   ///< so lange merken sich Verbündete eine Bitte
    constexpr unsigned kMaxUnanswered = 2;        ///< danach wird der Abstand nicht mehr größer
    constexpr unsigned kRetryTicks = 6;           ///< offene Bitten alle 6 * kTeamInterval prüfen
    constexpr unsigned kMaterialRequestGF = 2400; ///< Mindestabstand für Bitten um Baustoffe
    constexpr unsigned kAnyGoodGF = 12000;        ///< und für alle anderen
    constexpr std::size_t kMaxGoodsPerRequest = 5;
    constexpr unsigned kHelpGF = 9000;
    constexpr unsigned kProposalGF = 3000;
    constexpr unsigned kProposalValidGF = 300; ///< so lange gilt eine Zusage zu einem vorgeschlagenen Angriff
    constexpr unsigned kAnnounceGF = 12000;
    constexpr unsigned kFocusGF = 12000;
    constexpr unsigned kReinforceGF = 4000;
    constexpr unsigned kKeepReinforcementGF = 12000;
    constexpr unsigned kMaxCaravan = 20;
    constexpr std::size_t kMaxChatLength = 200;
    constexpr std::size_t kMaxPendingMessages = 20;
    constexpr std::array<GoodType, 3> foods = {{GoodType::Fish, GoodType::Bread, GoodType::Meat}};

    /// Um Nahrung wird immer als Brot gebeten, geliefert wird irgendeine
    GoodType requestedGood(const GoodType good) { return helpers::contains(foods, good) ? GoodType::Bread : good; }
} // namespace

bool AdvancedAIPlayer::isTeammate(const unsigned other) const
{
    return other != playerId && other < gwb.getNumPlayers() && gwb.getPlayer(other).isUsed()
           && !gwb.getPlayer(other).isDefeated() && player.isAlly(other);
}

bool AdvancedAIPlayer::hasTeammate() const
{
    for(unsigned i = 0; i < gwb.getNumPlayers(); ++i)
        if(isTeammate(i))
            return true;
    return false;
}

bool AdvancedAIPlayer::canTrade() const
{
    return AIParams::get().playerTeamTrade[playerId] != 0 && ggs.isEnabled(AddonId::TRADE);
}

bool AdvancedAIPlayer::plansAttacksWithTeam() const
{
    return AIParams::get().playerTeamAttack[playerId] != 0;
}

void AdvancedAIPlayer::sendTeamMessage(const TeamMessage& msg)
{
    aii.chat(formatTeamMessage(msg, isGermanGame()), ChatDestination::Allies);
}

void AdvancedAIPlayer::answerHuman(const unsigned other, const std::string& german, const std::string& english)
{
    if(gwb.getPlayer(other).isHuman())
        aii.chat(isGermanGame() ? german : english, ChatDestination::Allies);
}

void AdvancedAIPlayer::onTeamChat(const unsigned sender, const std::string& text)
{
    if(!isTeammate(sender) || text.size() > kMaxChatLength || teamInbox_.size() >= kMaxPendingMessages)
        return;
    const std::optional<TeamMessage> msg = parseTeamMessage(text);
    if(!msg)
        return;
    // Nacheinander antworten, damit nicht alle dieselbe Ware schicken
    const unsigned delay = msg->type == TeamMessageType::NeedGood ? 60u * (playerId + 1u) : 0u;
    teamInbox_.push_back({sender, *msg, findEnemyInText(text), findReceiverInText(text), currentGF_ + delay});
    for(const GoodAmount& more : msg->moreGoods)
    {
        TeamMessage request{TeamMessageType::NeedGood};
        request.good = more.good;
        request.count = more.count;
        teamInbox_.push_back({sender, request, std::nullopt, std::nullopt, currentGF_ + delay});
    }
}

template<class T_Filter>
std::optional<unsigned> AdvancedAIPlayer::findPlayerInText(const std::string& text, T_Filter&& filter) const
{
    const std::string normalized = normalizeChatText(text);
    std::optional<unsigned> result;
    std::size_t longest = 0;
    for(unsigned i = 0; i < gwb.getNumPlayers(); ++i)
    {
        const std::string name = normalizeChatText(gwb.getPlayer(i).name);
        if(name.size() <= longest || name == " " || normalized.find(name) == std::string::npos || !filter(i))
            continue;
        longest = name.size();
        result = i;
    }
    return result;
}

std::optional<unsigned> AdvancedAIPlayer::findEnemyInText(const std::string& text) const
{
    return findPlayerInText(text, [this](const unsigned i) {
        const GamePlayer& other = gwb.getPlayer(i);
        return i != playerId && other.isUsed() && !other.isDefeated() && aii.isPlayerAttackable(i);
    });
}

std::optional<unsigned> AdvancedAIPlayer::findReceiverInText(const std::string& text) const
{
    return findPlayerInText(text, [this](const unsigned i) { return i == playerId || isTeammate(i); });
}

void AdvancedAIPlayer::runTeam()
{
    for(std::size_t i = 0; i < teamInbox_.size();)
    {
        if(teamInbox_[i].dueGF > currentGF_)
        {
            ++i;
            continue;
        }
        const TeamInboxEntry entry = teamInbox_[i];
        teamInbox_.erase(teamInbox_.begin() + i);
        if(isTeammate(entry.sender))
            handleTeamMessage(entry);
    }

    if((currentGF_ + playerId) % kTeamInterval != 0 || !hasTeammate())
        return;
    callForHelp();
    retryOpenRequests();
    requestGoods();
    reinforceTeammate();
}

void AdvancedAIPlayer::handleTeamMessage(const TeamInboxEntry& entry)
{
    const TeamMessage& msg = entry.msg;
    const auto setFocus = [&]() {
        std::optional<unsigned> enemy = entry.enemy;
        if(!enemy && msg.pos.isValid() && msg.pos.x < gwb.getWidth() && msg.pos.y < gwb.getHeight())
        {
            const unsigned owner = gwb.getNode(msg.pos).owner;
            if(owner != 0 && owner - 1 != playerId && aii.isPlayerAttackable(owner - 1))
                enemy = owner - 1;
        }
        if(!enemy || !plansAttacksWithTeam())
            return;
        focusEnemy_ = enemy;
        focusUntilGF_ = currentGF_ + kFocusGF;
    };
    switch(msg.type)
    {
        case TeamMessageType::NeedGood:
            helpers::eraseIf(openRequests_, [&](const OpenRequest& open) {
                return open.sender == entry.sender && requestedGood(open.good) == requestedGood(msg.good);
            });
            if(!sendGoods(entry.sender, msg.good, msg.count))
                openRequests_.push_back({entry.sender, msg.good, msg.count, currentGF_ + kRequestValidGF});
            break;
        case TeamMessageType::SendGood:
        {
            // Ein anderer Verbündeter liefert schon
            const auto isFulfilled = [&](const unsigned requester, const GoodType good) {
                return requestedGood(good) == requestedGood(msg.good)
                       && (entry.receiver ? requester == *entry.receiver : requester != entry.sender);
            };
            helpers::eraseIf(teamInbox_, [&](const TeamInboxEntry& other) {
                return other.msg.type == TeamMessageType::NeedGood && isFulfilled(other.sender, other.msg.good);
            });
            helpers::eraseIf(openRequests_,
                             [&](const OpenRequest& open) { return isFulfilled(open.sender, open.good); });
            if(entry.receiver == playerId)
            {
                const auto it = goodRequests_.find(requestedGood(msg.good));
                if(it != goodRequests_.end())
                    it->second = {currentGF_, 0};
            }
            break;
        }
        case TeamMessageType::SendSoldiers:
            // Sonst wandern dieselben Soldaten gleich wieder zurück
            if(entry.receiver == playerId)
                nextReinforceGF_ = std::max(nextReinforceGF_, currentGF_ + kKeepReinforcementGF);
            break;
        case TeamMessageType::Help:
            setFocus();
            sendSoldiers(entry.sender);
            break;
        case TeamMessageType::ProposeAttack:
            setFocus();
            joinAttack(entry.sender, msg.pos, msg.percent);
            break;
        case TeamMessageType::Attack:
            setFocus();
            // Ein Mensch, der ein Ziel nennt, möchte dort Unterstützung
            if(msg.pos.isValid() && gwb.getPlayer(entry.sender).isHuman())
                joinAttack(entry.sender, msg.pos, msg.percent);
            break;
        case TeamMessageType::JoinAttack:
            if(msg.pos == proposedTarget_ && currentGF_ <= lastProposalGF_ + kProposalValidGF)
            {
                proposedTarget_ = MapPoint::invalid();
                const auto* target = gwb.getSpecObj<nobBaseMilitary>(msg.pos);
                const LandAttack own = target && canAttackOnLand(*target) ? rateLandAttack(*target) : LandAttack{};
                if(own.attackers > 0 && aii.Attack(msg.pos, own.attackers, true))
                    lastAttackGF_ = currentGF_;
            }
            break;
    }
}

// ===========================================================================
// Waren und Soldaten
// ===========================================================================
int AdvancedAIPlayer::spareGoods(const GoodType good) const
{
    constexpr int kReserve = 20;
    // NOLINTNEXTLINE(readability-qualified-auto)
    const auto isTool = std::find(TOOL_TO_GOOD.begin(), TOOL_TO_GOOD.end(), good);
    if(isTool != TOOL_TO_GOOD.end())
    {
        const auto demand = calculateToolDemand();
        const auto tool = static_cast<Tool>(std::distance(TOOL_TO_GOOD.begin(), isTool));
        return demand[tool] > 0 ? 0 : stock(good) - 1;
    }
    switch(good)
    {
        case GoodType::Boards:
            // Ohne Bretter kommt ein Verbündeter nicht mehr weiter, bei eigener Holznot aber auch wir nicht
            return isWoodShort() ? 0 :
                                   uncommittedMaterial().boards - openingBoardReserve_
                                     - (AIParams::get().woodPlan != 0 ? AIParams::get().spareBoardsReserve : kReserve);
        case GoodType::Stones: return uncommittedMaterial().stones - openingStoneReserve_ - kReserve;
        case GoodType::Fish:
        case GoodType::Bread:
        case GoodType::Meat:
        {
            int total = 0;
            for(const GoodType food : foods)
                total += stock(food);
            return minersStarving() ? 0 : std::min(stock(good), total - kReserve);
        }
        default: return stock(good) - kReserve;
    }
}

void AdvancedAIPlayer::requestGoods()
{
    constexpr unsigned kFirstRequestGF = 6000;
    if(!canTrade() || currentGF_ < kFirstRequestGF || currentGF_ < lastRequestGF_ + kMaterialRequestGF)
        return;
    std::vector<GoodAmount> wanted;
    const auto request = [&](const GoodType good, const int count) {
        const auto it = goodRequests_.find(good);
        const unsigned unanswered = it == goodRequests_.end() ? 0u : it->second.unanswered;
        // Verbündete merken sich die Bitte, so lange nicht wiederholen. Kann niemand helfen, noch seltener fragen
        const unsigned interval = unanswered == 0 ? kAfterDeliveryGF : kRequestValidGF << (unanswered - 1);
        if(it != goodRequests_.end() && currentGF_ < it->second.lastGF + interval)
            return;
        wanted.push_back({good, static_cast<unsigned>(std::clamp<int>(count, 1, kMaxCaravan))});
    };

    constexpr int kFew = 3;
    constexpr int kUnused = 10;
    constexpr int kDelivery = 12;
    // Ohne Baustoffe steht alles still
    const Material material = uncommittedMaterial();
    if((material.boards < 0 || isWoodShort()) && stock(GoodType::Boards) < kFew)
        request(GoodType::Boards, kDelivery);
    if(material.stones < 0 && stock(GoodType::Stones) < kFew)
        request(GoodType::Stones, kDelivery);
    // Alles andere sammeln, damit nicht für jede Ware eine eigene Nachricht kommt
    if(wanted.empty() && lastRequestGF_ != 0 && currentGF_ < lastRequestGF_ + kAnyGoodGF)
        return;
    // Ein einzelnes Werkzeug kann einen ganzen Betrieb freischalten
    if(stock(GoodType::Iron) < kFew)
    {
        const auto demand = calculateToolDemand();
        for(const Tool tool : {Tool::Saw, Tool::Axe, Tool::PickAxe, Tool::Crucible, Tool::Tongs, Tool::Scythe,
                               Tool::Rollingpin, Tool::Bow, Tool::RodAndLine})
            if(demand[tool] > 0)
                request(TOOL_TO_GOOD[tool], std::min(demand[tool], kFew));
    }
    if(minersStarving())
        request(GoodType::Bread, kMaxCaravan);
    const int coal = stock(GoodType::Coal);
    if(coal < kFew && stock(GoodType::IronOre) + stock(GoodType::Gold) >= kUnused)
        request(GoodType::Coal, kDelivery);
    if(coal >= kUnused)
    {
        if(stock(GoodType::IronOre) < kFew && countBuildings(BuildingType::Ironsmelter) > 0)
            request(GoodType::IronOre, kDelivery);
        if(stock(GoodType::Gold) < kFew && countBuildings(BuildingType::Mint) > 0)
            request(GoodType::Gold, kDelivery);
    }
    if(wanted.empty())
        return;
    // Der Rest kommt mit der nächsten Nachricht
    if(wanted.size() > kMaxGoodsPerRequest)
        wanted.resize(kMaxGoodsPerRequest);
    for(const GoodAmount& amount : wanted)
    {
        GoodRequest& last = goodRequests_[amount.good];
        last = {currentGF_, std::min(last.unanswered + 1, kMaxUnanswered)};
    }
    TeamMessage msg{TeamMessageType::NeedGood};
    msg.good = wanted.front().good;
    msg.count = wanted.front().count;
    msg.moreGoods.assign(wanted.begin() + 1, wanted.end());
    sendTeamMessage(msg);
    lastRequestGF_ = currentGF_;
}

MapPoint AdvancedAIPlayer::tradeGoal(const unsigned other) const
{
    std::vector<std::pair<unsigned, const nobBaseWarehouse*>> goals;
    for(const nobBaseWarehouse* goal : gwb.getPlayer(other).getBuildingRegister().getStorehouses())
    {
        unsigned distance = std::numeric_limits<unsigned>::max();
        for(const nobBaseWarehouse* own : aii.getStorehouses())
            distance = std::min(distance, gwb.calcDistance(own->getPos(), goal->getPos()));
        goals.emplace_back(distance, goal);
    }
    std::sort(goals.begin(), goals.end(), [](const auto& lhs, const auto& rhs) {
        return lhs.first < rhs.first || (lhs.first == rhs.first && lhs.second->getObjId() < rhs.second->getObjId());
    });
    // Jede Wegsuche geht über die ganze Karte
    constexpr std::size_t kMaxGoals = 3;
    if(goals.size() > kMaxGoals)
        goals.resize(kMaxGoals);
    for(const auto& goal : goals)
        if(!player.getWarehousesForTrading(*goal.second).empty())
            return goal.second->getPos();
    return MapPoint::invalid();
}

void AdvancedAIPlayer::retryOpenRequests()
{
    helpers::eraseIf(openRequests_, [this](const OpenRequest& open) {
        return currentGF_ >= open.untilGF || !isTeammate(open.sender);
    });
    // Zeitversetzt, damit nicht mehrere Verbündete gleichzeitig dasselbe schicken
    if((currentGF_ / kTeamInterval + playerId) % kRetryTicks != 0)
        return;
    helpers::eraseIf(openRequests_,
                     [this](const OpenRequest& open) { return sendGoods(open.sender, open.good, open.count, true); });
}

bool AdvancedAIPlayer::sendGoods(const unsigned receiver, GoodType good, unsigned count, const bool isRetry)
{
    const bool german = isGermanGame();
    if(!canTrade())
    {
        answerHuman(receiver, "Ohne das Addon Handel kann ich nichts schicken.",
                    "I can't send anything without the trade addon.");
        return true;
    }
    if(good == GoodType::Bread)
        good = *std::max_element(foods.begin(), foods.end(),
                                 [&](const GoodType lhs, const GoodType rhs) { return stock(lhs) < stock(rhs); });
    constexpr unsigned kDefaultCount = 10;
    if(count == 0)
        count = kDefaultCount;

    // Esel bleiben beim Empfänger. Die Hälfte behalten, sie tragen auf den eigenen Straßen
    unsigned available = 0;
    for(const nobBaseWarehouse* wh : aii.getStorehouses())
        available += std::min(wh->getAvailableWaresForTrading(good), (wh->getNumRealFigures(Job::PackDonkey) + 1) / 2);
    const int amount =
      std::min<int>({static_cast<int>(std::min(count, kMaxCaravan)), static_cast<int>(available), spareGoods(good)});
    if(std::getenv("RTTR_AI_DEBUG"))
        std::cerr << "[trade] p=" << static_cast<int>(playerId) << " min=" << currentGF_ / 1200 << " "
                  << goodName(good, false) << " stock=" << stock(good) << " spare=" << spareGoods(good)
                  << " available=" << available << " donkeys=" << stock(Job::PackDonkey) << "\n";
    // Später lohnt sich keine Karawane mit einer einzelnen Ware, wenn viele fehlen
    constexpr unsigned kMinLateDelivery = 5;
    const int minAmount = isRetry ? static_cast<int>(std::min(count, kMinLateDelivery)) : 1;
    if(amount < minAmount)
    {
        if(spareGoods(good) >= minAmount)
            tradeNeedsDonkeys_ = true;
        if(!isRetry)
            answerHuman(receiver, goodName(good, true) + " kann ich gerade nicht abgeben, aber ich denke daran.",
                        "I can't spare any " + goodName(good, false) + " right now, but I'll keep it in mind.");
        return false;
    }
    const MapPoint goal = tradeGoal(receiver);
    if(!goal.isValid())
    {
        answerHuman(receiver, "Meine Esel finden keinen Weg zu dir.", "My donkeys can't find a way to you.");
        return true;
    }
    if(!aii.TradeOverLand(goal, good, static_cast<unsigned>(amount)))
        return true;
    TeamMessage msg{TeamMessageType::SendGood};
    msg.good = good;
    msg.count = static_cast<unsigned>(amount);
    msg.player = gwb.getPlayer(receiver).name;
    aii.chat(formatTeamMessage(msg, german), ChatDestination::Allies);
    return true;
}

bool AdvancedAIPlayer::sendSoldiers(const unsigned receiver)
{
    constexpr unsigned kMinStored = 10;
    if(!canTrade() || currentGF_ < nextReinforceGF_ || numStoredSoldiers() < kMinStored)
        return false;
    // Den Dienstgrad, von dem am meisten übrig ist, höchstens die Hälfte
    Job best = Job::Private;
    unsigned bestCount = 0;
    for(const Job job : SOLDIER_JOBS)
    {
        unsigned count = 0;
        for(const nobBaseWarehouse* wh : aii.getStorehouses())
            count += wh->getAvailableFiguresForTrading(job);
        if(count > bestCount)
        {
            best = job;
            bestCount = count;
        }
    }
    const unsigned amount = std::min(bestCount, std::min(numStoredSoldiers() / 2, kMaxCaravan));
    if(amount == 0)
        return false;
    // Auch bei vergeblicher Wegsuche warten, sie ist teuer
    nextReinforceGF_ = currentGF_ + kReinforceGF;
    const MapPoint goal = tradeGoal(receiver);
    if(!goal.isValid() || !aii.TradeOverLand(goal, best, amount))
        return false;
    TeamMessage msg{TeamMessageType::SendSoldiers};
    msg.count = amount;
    msg.player = gwb.getPlayer(receiver).name;
    sendTeamMessage(msg);
    return true;
}

void AdvancedAIPlayer::reinforceTeammate()
{
    // Wer lange keinen Gegner erreicht, dessen Soldaten nützen beim Verbündeten an der Front mehr.
    // Einen kleineren Vorrat braucht er selbst, um weiter Land einzunehmen und zur Front vorzurücken
    constexpr unsigned kNoContactGF = 6000;
    const int manyStored = AIParams::get().teamSoldiersFrom;
    if(manyStored <= 0 || !canTrade() || currentGF_ < nextReinforceGF_ || currentGF_ < lastContactGF_ + kNoContactGF
       || static_cast<int>(numStoredSoldiers()) < manyStored)
        return;
    std::optional<unsigned> receiver;
    for(unsigned i = 0; i < gwb.getNumPlayers(); ++i)
    {
        if(!isTeammate(i))
            continue;
        const auto& buildings = gwb.getPlayer(i).getBuildingRegister().getMilitaryBuildings();
        const bool isAtFront = std::any_of(buildings.begin(), buildings.end(), [](const nobMilitary* building) {
            return building->getFrontierDistance() == FrontierDistance::Near;
        });
        const auto strength = [&](unsigned id) {
            return gwb.getPlayer(id).getStatisticCurrentValue(StatisticType::Military);
        };
        if(isAtFront && (!receiver || strength(i) < strength(*receiver)))
            receiver = i;
    }
    if(receiver)
        sendSoldiers(*receiver);
}

// ===========================================================================
// Angriff und Verteidigung
// ===========================================================================
void AdvancedAIPlayer::callForHelp()
{
    if(!plansAttacksWithTeam() || (lastHelpGF_ != 0 && currentGF_ < lastHelpGF_ + kHelpGF))
        return;
    for(const nobMilitary* building : aii.getMilitaryBuildings())
    {
        // Nach einer Eroberung stehen dort noch eigene Soldaten auf der Liste
        const nofAttacker* enemy = nullptr;
        unsigned numEnemies = 0;
        for(const nofAttacker* aggressor : building->getAggressors())
        {
            if(!aii.isPlayerAttackable(aggressor->getPlayer()))
                continue;
            enemy = aggressor;
            ++numEnemies;
        }
        // Einzelne Angreifer wehrt die Besatzung allein ab
        if(!enemy || numEnemies < building->getNumTroops())
            continue;
        TeamMessage msg{TeamMessageType::Help};
        msg.pos = building->getPos();
        msg.player = gwb.getPlayer(enemy->getPlayer()).name;
        sendTeamMessage(msg);
        lastHelpGF_ = currentGF_;
        return;
    }
}

bool AdvancedAIPlayer::canAttackOnLand(const nobBaseMilitary& target) const
{
    return target.getPlayer() != playerId && aii.isPlayerAttackable(target.getPlayer()) && target.isAttackable(playerId)
           && aii.isVisible(target.getPos());
}

void AdvancedAIPlayer::proposeAttack(const nobBaseMilitary& target, const unsigned ratio)
{
    if(!plansAttacksWithTeam() || (lastProposalGF_ != 0 && currentGF_ < lastProposalGF_ + kProposalGF)
       || !hasTeammate())
        return;
    // Nur fragen, wenn ein Verbündeter nah genug am Ziel steht
    const auto nearbyBuildings = gwb.lookForMilitaryBuildings(target.getPos(), 2);
    if(!helpers::containsIf(nearbyBuildings, [&](const nobBaseMilitary* building) {
           return isTeammate(building->getPlayer()) && BuildingProperties::isMilitary(building->getBuildingType())
                  && gwb.calcDistance(building->getPos(), target.getPos()) < BASE_ATTACKING_DISTANCE;
       }))
        return;
    TeamMessage msg{TeamMessageType::ProposeAttack};
    msg.pos = target.getPos();
    msg.player = gwb.getPlayer(target.getPlayer()).name;
    msg.percent = ratio * 100 / static_cast<unsigned>(std::max(1, AIParams::get().attackStrengthPct));
    sendTeamMessage(msg);
    proposedTarget_ = msg.pos;
    lastProposalGF_ = currentGF_;
}

void AdvancedAIPlayer::announceAttack(const nobBaseMilitary& target)
{
    const unsigned enemy = target.getPlayer();
    const auto last = lastAnnouncementGF_.find(enemy);
    if(!plansAttacksWithTeam() || (last != lastAnnouncementGF_.end() && currentGF_ < last->second + kAnnounceGF)
       || !hasTeammate())
        return;
    TeamMessage msg{TeamMessageType::Attack};
    msg.pos = target.getPos();
    msg.player = gwb.getPlayer(enemy).name;
    sendTeamMessage(msg);
    lastAnnouncementGF_[enemy] = currentGF_;
}

void AdvancedAIPlayer::joinAttack(const unsigned leader, const MapPoint pos, const unsigned leaderPercent)
{
    const AIParams& P = AIParams::get();
    if(!plansAttacksWithTeam() || pos.x >= gwb.getWidth() || pos.y >= gwb.getHeight())
        return;
    // Was ein Mensch mitbringt, ist nicht bekannt
    constexpr unsigned kHumanPercent = 60;
    // Sehr kleine Gruppen helfen nicht und fehlen dann in der eigenen Verteidigung
    constexpr unsigned kMinPercent = 25;
    const auto* target = gwb.getSpecObj<nobBaseMilitary>(pos);
    // Im Wirtschaftsmodus entscheidet attackForEconomy, welche Angriffe sich lohnen
    if(profile_.attack && ggs.objective != GameObjective::EconomyMode && target && canAttackOnLand(*target))
    {
        const LandAttack own = rateLandAttack(*target);
        const unsigned percent = own.ratio * 100 / static_cast<unsigned>(std::max(1, P.attackStrengthPct));
        const unsigned others = leaderPercent > 0 ? leaderPercent : kHumanPercent;
        if(own.attackers > 0 && percent >= kMinPercent && percent + others >= 100
           && aii.Attack(pos, own.attackers, true))
        {
            lastAttackGF_ = currentGF_;
            TeamMessage msg{TeamMessageType::JoinAttack};
            msg.pos = pos;
            sendTeamMessage(msg);
            return;
        }
    }
    answerHuman(leader, "Dort kann ich gerade nicht angreifen.", "I can't attack there right now.");
}

} // namespace advai
