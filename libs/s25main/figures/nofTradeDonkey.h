// Copyright (C) 2005 - 2024 Settlers Freaks (sf-team at siedler25.org)
//
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include "figures/noFigure.h"
#include "variant.h"
#include "gameTypes/GoodTypes.h"
#include "gameTypes/TradeDirection.h"
#include <deque>

class SerializedGameData;
class nofTradeLeader;

/// For wares: donkey who carry the wares and follow the leader
/// Can also be the other people following the leader!
class nofTradeDonkey : public noFigure
{
    /// Successor (nullptr if this is the last one)
    nofTradeDonkey* successor;
    /// The one walking directly in front, at most one of them is set.
    /// Not saved but restored from the successors when loading
    nofTradeDonkey* predecessor = nullptr;
    nofTradeLeader* leader = nullptr;
    /// Ware this donkey carries (empty if this is a normal figure)
    helpers::OptionalEnum<GoodType> gt;
    /// Last dir this donkey used
    std::deque<TradeDirection> next_dirs;

private:
    void goalReached() override;
    void walked() override;
    void handleDerivedEvent(unsigned id) override;
    void abrogateWorkplace() override;

    /// Returns next direction
    TradeDirection getNextDir()
    {
        TradeDirection dir = next_dirs.front();
        next_dirs.pop_front();
        return dir;
    }

    /// Leave the caravan before the goal was reached: Those in front must no longer send directions to this figure
    void leaveCaravan();

public:
    nofTradeDonkey(MapPoint pos, unsigned char player, const boost_variant2<GoodType, Job>& what);
    nofTradeDonkey(SerializedGameData& sgd, unsigned obj_id);

    void destroy() override
    {
        RTTR_Assert(!successor);
        noFigure::destroy();
    }

    void serialize(SerializedGameData& sgd) const override;

    GO_Type getGOT() const final { return GO_Type::NofTradedonkey; }

    void draw(DrawPoint drawPt) override;

    /// Wird aufgerufen, wenn die Flagge abgerissen wurde
    void lostWork();

    /// Adds the next direction, this is usually done by the predecessor
    void addNextDir(TradeDirection dir) { next_dirs.push_back(dir); }

    /// Gets the type of ware this donkey is carrying
    const auto& getCarriedWare() const { return gt; }

    /// Sets the successor in the caravane
    void setSuccessor(nofTradeDonkey* successor);
    /// Set who walks directly in front (nullptr if none)
    void setPredecessor(nofTradeDonkey* predecessor, nofTradeLeader* leader);

    // get the successor in the caravane
    nofTradeDonkey* getSuccessor() { return successor; }

    /// Inform successor that the caravane is canceled
    void cancelTradeCaravane();
};
