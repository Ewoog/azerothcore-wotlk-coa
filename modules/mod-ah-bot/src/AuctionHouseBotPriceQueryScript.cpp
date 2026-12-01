/*
 * Conquest of Azeroth auction price query for the AltBots tooltip.
 *
 * The AltBots addon whispers itself "COAAH\tPRICE:<item entry>" on the addon
 * channel; the reply carries the seller's listing range for that item, the
 * price under which the seller buys it out, and the cheapest current listing
 * on the player's auction house (CoaAuctionItems::PriceReply).
 *
 * Released under the GNU General Public License v2 or later, as the rest of
 * mod-ah-bot.
 */

#include "AuctionHouseMgr.h"
#include "Chat.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "ScriptMgr.h"
#include "SharedDefines.h"
#include "World.h"
#include "WorldPacket.h"
#include "WorldSession.h"

#include "AuctionHouseBotCommon.h"
#include "AuctionHouseBotConfig.h"
#include "CoaAuctionItems.h"

#include <cstdlib>
#include <string>
#include <string_view>

namespace
{
    constexpr std::string_view Prefix = "COAAH\t";
    constexpr std::string_view PriceVerb = "PRICE:";

    AHBConfig* ConfigFor(Player* player)
    {
        if (sWorld->getBoolConfig(CONFIG_ALLOW_TWO_SIDE_INTERACTION_AUCTION))
        {
            return gNeutralConfig;
        }

        return player->GetTeamId() == TEAM_HORDE ? gHordeConfig : gAllianceConfig;
    }

    CoaAuctionItems::MarketSnapshot Market(AHBConfig* config, uint32 entry)
    {
        CoaAuctionItems::MarketSnapshot market;
        AuctionHouseObject* auctionHouse = sAuctionMgr->GetAuctionsMap(config->GetAHFID());

        if (!auctionHouse)
        {
            return market;
        }

        for (AuctionHouseObject::AuctionEntryMap::const_iterator itr = auctionHouse->GetAuctionsBegin(); itr != auctionHouse->GetAuctionsEnd(); ++itr)
        {
            if (itr->second->item_template == entry)
            {
                CoaAuctionItems::AddListing(market, itr->second->buyout, itr->second->itemCount);
            }
        }

        return market;
    }

    void Reply(Player* player, std::string const& body)
    {
        WorldPacket packet;
        ChatHandler::BuildChatPacket(packet, CHAT_MSG_WHISPER, LANG_ADDON, player->GetGUID(), player->GetGUID(),
            std::string(Prefix) + body, 0, player->GetName(), player->GetName(), 0, false);
        player->SendDirectMessage(&packet);
    }

    void AnswerPrice(Player* player, std::string_view arguments)
    {
        uint32 entry = uint32(std::strtoul(std::string(arguments).c_str(), nullptr, 10));
        AHBConfig* config = ConfigFor(player);
        ItemTemplate const* prototype = entry ? sObjectMgr->GetItemTemplate(entry) : nullptr;

        if (!config || !prototype)
        {
            Reply(player, CoaAuctionItems::PriceReply(entry, {}, 0, {}));
            return;
        }

        Reply(player, CoaAuctionItems::PriceReply(entry, config->ListingRange(prototype), config->FlipCeiling(prototype), Market(config, entry)));
    }
}

class AHBot_PriceQueryScript : public PlayerScript
{
public:
    AHBot_PriceQueryScript() : PlayerScript("AHBot_PriceQueryScript", { PLAYERHOOK_CAN_PLAYER_USE_PRIVATE_CHAT }) { }

    bool OnPlayerCanUseChat(Player* player, uint32 type, uint32 language, std::string& message, Player* receiver) override
    {
        if (type != CHAT_MSG_WHISPER || language != LANG_ADDON || receiver != player)
        {
            return true;
        }

        std::string_view text(message);

        if (text.substr(0, Prefix.size()) != Prefix)
        {
            return true;
        }

        text.remove_prefix(Prefix.size());

        if (gNeutralConfig->CoaPriceQuery && text.substr(0, PriceVerb.size()) == PriceVerb)
        {
            AnswerPrice(player, text.substr(PriceVerb.size()));
        }

        return false;
    }
};

void AddAHBotPriceQueryScripts()
{
    new AHBot_PriceQueryScript();
}
