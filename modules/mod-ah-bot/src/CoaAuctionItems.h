/*
 * Conquest of Azeroth item rules for the auction house seller.
 *
 * Released under the GNU General Public License v2 or later, as the rest of
 * mod-ah-bot.
 */

#ifndef COA_AUCTION_ITEMS_H
#define COA_AUCTION_ITEMS_H

#include <cstdint>
#include <string>
#include <unordered_set>

struct ItemTemplate;

namespace CoaAuctionItems
{
    // Highest item entry shipped with the 3.3.5a client; everything above it
    // was added by Conquest of Azeroth.
    constexpr std::uint32_t LastStockItemEntry = 56806;

    // Runtime level-scaled copies of stock gear (src/server/coa/AscensionItemScalingPolicy.h).
    constexpr std::uint32_t FirstScaledEntry = 4400001;
    constexpr std::uint32_t LastScaledEntry  = 4912583;

    struct Candidate
    {
        std::uint32_t entry = 0;
        bool hasClientRow = false;
        bool worldforged = false;
        bool soulbound = false;
        bool craftedByProfession = false;
        bool teachesProfessionRecipe = false;
    };

    constexpr bool IsScaledEntry(std::uint32_t entry)
    {
        return entry >= FirstScaledEntry && entry <= LastScaledEntry;
    }

    // Stock items may be sold; Conquest of Azeroth items only when a
    // profession recipe makes them or they teach one. Scaled copies, Worldforged items,
    // soulbound items and items the client has no Item.dbc row for never are.
    constexpr bool Sellable(Candidate const& c)
    {
        if (!c.hasClientRow || c.worldforged || c.soulbound || IsScaledEntry(c.entry))
            return false;

        return c.entry <= LastStockItemEntry || c.craftedByProfession || c.teachesProfessionRecipe;
    }

    // Per-unit buyout range the seller lists an item at: its base price
    // (vendor sell or buy price) scaled by the quality's min/max percentages.
    struct PriceRange
    {
        std::uint64_t low = 0;
        std::uint64_t high = 0;
    };

    constexpr PriceRange ListingRange(std::uint64_t basePrice, std::uint32_t minPercent, std::uint32_t maxPercent)
    {
        if (maxPercent < minPercent)
        {
            std::uint32_t swap = minPercent;
            minPercent = maxPercent;
            maxPercent = swap;
        }

        return { basePrice * minPercent / 100, basePrice * maxPercent / 100 };
    }

    // Highest per-unit buyout the seller still treats as underpriced and buys
    // out to relist: a share of the bottom of its own listing range.
    constexpr std::uint64_t FlipCeiling(PriceRange range, std::uint32_t buyPercent)
    {
        return range.low * buyPercent / 100;
    }

    constexpr bool Underpriced(std::uint64_t buyout, std::uint32_t count, std::uint64_t ceiling)
    {
        return buyout > 0 && count > 0 && ceiling > 0 && buyout < ceiling * count;
    }

    // Lowest current listing of an item on one auction house, per unit.
    struct MarketSnapshot
    {
        std::uint64_t lowestUnitBuyout = 0;
        std::uint32_t auctions = 0;
        std::uint32_t units = 0;
    };

    constexpr void AddListing(MarketSnapshot& market, std::uint64_t buyout, std::uint32_t count)
    {
        ++market.auctions;
        market.units += count;

        if (buyout == 0 || count == 0)
            return;

        std::uint64_t perUnit = buyout / count;
        if (market.lowestUnitBuyout == 0 || perUnit < market.lowestUnitBuyout)
            market.lowestUnitBuyout = perUnit;
    }

    // Body of the COAAH addon reply the AltBots tooltip reads:
    // PRICE:<entry>:<low>:<high>:<flipCeiling>:<lowestUnitBuyout>:<auctions>:<units>
    inline std::string PriceReply(std::uint32_t entry, PriceRange range, std::uint64_t flipCeiling, MarketSnapshot market)
    {
        return "PRICE:" + std::to_string(entry) + ":" + std::to_string(range.low) + ":" + std::to_string(range.high) + ":"
            + std::to_string(flipCeiling) + ":" + std::to_string(market.lowestUnitBuyout) + ":"
            + std::to_string(market.auctions) + ":" + std::to_string(market.units);
    }

    // Items created by a spell taught on a primary or secondary profession
    // skill line, read once from the loaded DBC and spell stores.
    std::unordered_set<std::uint32_t> const& ProfessionCraftedItems();

    // The primary or secondary profession skill line whose recipe this item
    // teaches, or 0 when it teaches none.
    std::uint32_t TaughtProfession(ItemTemplate const& proto);

    Candidate Describe(ItemTemplate const& proto);
}

#endif
