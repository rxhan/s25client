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
    constexpr unsigned kSameGoodGF = 6000; ///< frühestens dann wieder um dieselbe Ware bitten
    constexpr unsigned kMaxUnanswered = 3; ///< danach wird der Abstand nicht mehr größer
    constexpr unsigned kAnyGoodGF = 2400;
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
    const bool isForMe = normalizeChatText(text).find(normalizeChatText(player.name)) != std::string::npos;
    teamInbox_.push_back({sender, *msg, findEnemyInText(text), isForMe, currentGF_ + delay});
}

std::optional<unsigned> AdvancedAIPlayer::findEnemyInText(const std::string& text) const
{
    const std::string normalized = normalizeChatText(text);
    std::optional<unsigned> result;
    std::size_t longest = 0;
    for(unsigned i = 0; i < gwb.getNumPlayers(); ++i)
    {
        const GamePlayer& other = gwb.getPlayer(i);
        const std::string name = normalizeChatText(other.name);
        if(i == playerId || !other.isUsed() || other.isDefeated() || !aii.isPlayerAttackable(i)
           || name.size() <= longest || name == " " || normalized.find(name) == std::string::npos)
            continue;
        longest = name.size();
        result = i;
    }
    return result;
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
        case TeamMessageType::NeedGood: sendGoods(entry.sender, msg.good, msg.count); break;
        case TeamMessageType::SendGood:
            // Ein anderer Verbündeter liefert schon
            helpers::eraseIf(teamInbox_, [&](const TeamInboxEntry& other) {
                return other.msg.type == TeamMessageType::NeedGood && other.msg.good == msg.good
                       && other.sender != entry.sender;
            });
            if(entry.isForMe)
            {
                const GoodType good = helpers::contains(foods, msg.good) ? GoodType::Bread : msg.good;
                const auto it = goodRequests_.find(good);
                if(it != goodRequests_.end())
                    it->second.unanswered = 0;
            }
            break;
        case TeamMessageType::SendSoldiers:
            // Sonst wandern dieselben Soldaten gleich wieder zurück
            if(entry.isForMe)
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
    if(!canTrade() || currentGF_ < kFirstRequestGF || currentGF_ < lastRequestGF_ + kAnyGoodGF)
        return;
    const auto request = [&](const GoodType good, const int count) {
        const auto it = goodRequests_.find(good);
        const unsigned unanswered = it == goodRequests_.end() ? 0u : it->second.unanswered;
        // Kann niemand helfen, immer seltener fragen
        if(it != goodRequests_.end() && currentGF_ < it->second.lastGF + (kSameGoodGF << unanswered))
            return false;
        TeamMessage msg{TeamMessageType::NeedGood};
        msg.good = good;
        msg.count = static_cast<unsigned>(std::clamp<int>(count, 1, kMaxCaravan));
        sendTeamMessage(msg);
        goodRequests_[good] = {currentGF_, std::min(unanswered + 1, kMaxUnanswered)};
        lastRequestGF_ = currentGF_;
        return true;
    };

    constexpr int kFew = 3;
    constexpr int kUnused = 10;
    constexpr int kDelivery = 12;
    // Ohne Baustoffe steht alles still
    const Material material = uncommittedMaterial();
    if((material.boards < 0 || isWoodShort()) && stock(GoodType::Boards) < kFew && request(GoodType::Boards, kDelivery))
        return;
    if(material.stones < 0 && stock(GoodType::Stones) < kFew && request(GoodType::Stones, kDelivery))
        return;
    // Ein einzelnes Werkzeug kann einen ganzen Betrieb freischalten
    if(stock(GoodType::Iron) < kFew)
    {
        const auto demand = calculateToolDemand();
        for(const Tool tool : {Tool::Saw, Tool::Axe, Tool::PickAxe, Tool::Crucible, Tool::Tongs, Tool::Scythe,
                               Tool::Rollingpin, Tool::Bow, Tool::RodAndLine})
            if(demand[tool] > 0 && request(TOOL_TO_GOOD[tool], std::min(demand[tool], kFew)))
                return;
    }
    if(minersStarving() && request(GoodType::Bread, kDelivery))
        return;
    const int coal = stock(GoodType::Coal);
    if(coal < kFew && stock(GoodType::IronOre) + stock(GoodType::Gold) >= kUnused && request(GoodType::Coal, kDelivery))
        return;
    if(coal < kUnused)
        return;
    if(stock(GoodType::IronOre) < kFew && countBuildings(BuildingType::Ironsmelter) > 0
       && request(GoodType::IronOre, kDelivery))
        return;
    if(stock(GoodType::Gold) < kFew && countBuildings(BuildingType::Mint) > 0)
        request(GoodType::Gold, kDelivery);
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

void AdvancedAIPlayer::sendGoods(const unsigned receiver, GoodType good, unsigned count)
{
    const bool german = isGermanGame();
    if(!canTrade())
    {
        answerHuman(receiver, "Ohne das Addon Handel kann ich nichts schicken.",
                    "I can't send anything without the trade addon.");
        return;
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
    if(amount <= 0)
    {
        if(spareGoods(good) > 0)
            tradeNeedsDonkeys_ = true;
        answerHuman(receiver, goodName(good, true) + " kann ich gerade nicht abgeben.",
                    "I can't spare any " + goodName(good, false) + " right now.");
        return;
    }
    const MapPoint goal = tradeGoal(receiver);
    if(!goal.isValid())
    {
        answerHuman(receiver, "Meine Esel finden keinen Weg zu dir.", "My donkeys can't find a way to you.");
        return;
    }
    if(!aii.TradeOverLand(goal, good, static_cast<unsigned>(amount)))
        return;
    TeamMessage msg{TeamMessageType::SendGood};
    msg.good = good;
    msg.count = static_cast<unsigned>(amount);
    msg.player = gwb.getPlayer(receiver).name;
    aii.chat(formatTeamMessage(msg, german), ChatDestination::Allies);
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
    // Wer lange keinen Gegner erreicht, dessen Soldaten nützen beim Verbündeten an der Front mehr
    constexpr unsigned kNoContactGF = 6000;
    constexpr unsigned kManyStored = 20;
    if(!canTrade() || currentGF_ < nextReinforceGF_ || currentGF_ < lastContactGF_ + kNoContactGF
       || numStoredSoldiers() < kManyStored)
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
    if(!plansAttacksWithTeam() || (announcedEnemy_ == enemy && currentGF_ < lastAnnouncementGF_ + kAnnounceGF)
       || !hasTeammate())
        return;
    TeamMessage msg{TeamMessageType::Attack};
    msg.pos = target.getPos();
    msg.player = gwb.getPlayer(enemy).name;
    sendTeamMessage(msg);
    announcedEnemy_ = enemy;
    lastAnnouncementGF_ = currentGF_;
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
