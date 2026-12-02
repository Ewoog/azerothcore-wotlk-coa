/*
 * mod-coa-playerbots
 *
 * Generic, class-agnostic combat AI for a bot Player. See BotAI.cpp's header
 * comment for why this doesn't hand-tune a rotation per class -- CoA has 21
 * custom classes (mod-ascension-compat) and no rotation exists for any of them
 * yet (docs/architecture.md's "Beyond parity" section).
 */

#ifndef COA_PLAYERBOTS_BOT_AI_H
#define COA_PLAYERBOTS_BOT_AI_H

#include "Define.h"
#include "ObjectGuid.h"

#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

class ChatHandler;
class Creature;
class Item;
class Player;
struct ItemTemplate;
struct Loot;

// Bot role (Dps/Tank/Healer) that changes which target-selection and spell-selection
// path BotAI::Update() takes. By default, auto-detected from the bot's active Ascension
// specialization (Player::GetPlayerSetting("core.ascension_active_spec", 0)) via ClassSpecRoles.
// Can be manually overridden via BotMgr::SetRole / `.botcmd setrole`, or reset to auto with
// `.botcmd setrole <guid> auto`.
enum class BotRole
{
    Dps,
    Tank,
    Healer,
    // Fights like Dps (same target-acquisition/engage/cast path) but additionally maintains
    // a party/raid-wide buff on itself when one's known and ready -- see docs/roles.md's role
    // taxonomy: real Ascension "Support" specs are DPS-hybrids with buffing layered on top
    // (Bloodmage's Fleshweaver is the one pure-support exception), not a backline-only role.
    Support,
};

// Manual movement/engagement override from the bot-control addon (see docs/addon-protocol.md
// and BotAddonChat.cpp) -- orthogonal to BotRole: a Tank can be told to Stay just as easily
// as a Dps. None/Follow both mean "behave normally" (acquire the leader's target or whatever's
// attacking it, follow when idle); Follow only exists as an explicit verb to cancel a
// previously-set Stay/Pull. Stay suppresses following the leader while idle (still
// self-defends, same as always). Pull is one-shot: forces an immediate Attack() on a specific
// target, then reverts to None so normal role logic takes over the resulting fight.
enum class BotManualCommand
{
    None,
    Follow,
    Stay,
    Pull,
};

namespace BotAI
{
    // One tick of role-aware AI for a single bot. Dps/Tank: acquires a target (its own
    // combat victim, its group leader's if the leader is fighting, or whichever attacker
    // is currently hitting the bot if neither -- see the attacker-retaliation fallback in
    // BotAI.cpp), chases into melee range, auto-attacks, and casts any of its own known,
    // ready, affordable, in-range offensive spells; Tank additionally prioritizes a taunt
    // if it doesn't currently hold the target's aggro. Healer: finds the lowest-health
    // group member (self included) and casts a real known heal on them instead, falling
    // back to the Dps behavior when nobody needs healing. Falls back to following the group
    // leader once there's no target/heal work. Called from BotMgr::Update() for every
    // active bot session, every tick. While dead, runs death-handling instead (wait a grace
    // period for a real resurrect, else release spirit and corpse-run; wait at the graveyard
    // instead of corpse-running while in a battleground) -- see BotAI.cpp's
    // UpdateDeathHandling for the full behavior.
    void Update(Player* bot, uint32 diff);

    // Loads the static loot classification bot gathering needs (which gameobject loot templates are
    // quest-only). Called once from the module's OnStartup, after the world's loot store is loaded.
    void LoadGatherLootData();

    // Hooks for the ambient world-behavior layer (BotWorldBehavior.cpp), which lives in its own
    // translation unit and can't see BotAI.cpp's internals. Each one reuses the logic BotAI itself
    // already applies, so the two layers can never disagree about what a need is.
    bool IsQuestOnlyGameObjectLoot(uint32 lootId);
    bool NeedsRepair(Player* bot);
    bool NeedsVendor(Player* bot);
    void MaintainEquipmentNow(Player* bot);
    bool IsInCity(Player const* bot);
    void TryMountForTravel(Player* bot);

    // One pass of selling or destroying bag clutter. copperEarned is only set for stacks
    // actually sold to a vendor (OnPlayerCanSellItem passed and the item had a sell price).
    struct InventorySweepResult
    {
        uint32 copperEarned = 0;
        uint32 stacksSold = 0;
        uint32 stacksDestroyed = 0;
    };

    // Sells grey junk and outgrown white/green gear to a vendor within 20 yards. Blue or
    // better gear is kept unless the bot has two free bag slots or fewer. `force` skips the
    // "only when bags are nearly full" gate (the .botcmd inventory command and the hook that
    // fires when a grouped player opens a vendor both use it). Destruction without a vendor
    // still only happens when bags are completely full, and only when `allowDestroy` is true
    // -- the command and hook leave that off so they never throw items away in the field.
    InventorySweepResult SweepInventory(Player* bot, bool force = true, bool allowDestroy = false);
    // One line for the commander: gold earned and stacks sold or destroyed, or "had nothing to sell".
    std::string DescribeInventorySweep(Player const* bot, InventorySweepResult const& result);

    // A real (non-bot) player in a group opened a vendor, or gossip on a vendor NPC. Grouped
    // bots within 20 yards of that vendor sell their junk if CoaBots.Inventory.SellOnLeaderVendor
    // is on. Silent: the command and the COABOT INVENTORY verb are what report the result.
    void OnPlayerOpenedVendor(Player* player, Creature* vendor);

    // Forces an immediate junk/obsolete-gear sweep (sell to a vendor standing right there, else
    // destroy only if bags are truly out of room), skipping MaintainEquipmentNow's "only bother
    // once nearly full" opportunistic gate. For a caller that needs bag space *now* rather than
    // whenever the bot next happens to wander near a vendor -- BotMgr::GuildGather calls this
    // before handing out a task, so the bot starts with room to actually carry the result.
    void PrepareBagsForTask(Player* bot);

    // Makes at least `wanted` bag slots free: junk first (PrepareBagsForTask), then, if the bags are still full of things
    // that sell for something, the least valuable stacks that no open quest, bag, tool, consumable or epic needs. A finished
    // quest cannot be handed in with full bags, and bots hoard trade goods without end. Returns the free slots afterwards.
    uint32 FreeBagSlots(Player* bot, uint32 wanted);

    // The bot's persistent personality preferences for gathering and fishing (0-100), used to
    // shape its profession skills at creation the same way they shape its solo intent.
    void GetProfessionLeans(Player* bot, uint8& gathering, uint8& fishing);

    // Profession tools a bot must never part with -- not sold, destroyed, banked or deposited in a
    // guild bank: anything with a TotemCategory (pick, knife, hammer, spanner, axe, inking set,
    // enchanting rod, micro-adjustor), plus misc-class weapons and fishing poles.
    bool IsProfessionTool(ItemTemplate const* proto);

    // Moves an equipped profession tool out of `slot` into the bags instead of destroying it, for
    // the gear-up paths that replace whatever is equipped. Returns false when there is no bag room,
    // in which case the caller must leave the slot alone.
    bool MoveEquippedToolToBags(Player* bot, uint8 slot);

    // Drops any per-bot AI state (cast-gate timer, assigned role) held for this guid. Call
    // when a bot despawns, so BotAI's internal state map doesn't grow unbounded across
    // repeated spawn/despawn cycles.
    void Forget(ObjectGuid botGuid);

    // Forget() for a bot that stays logged in (AltBots' Summon and unstuck): drops every task,
    // movement plan, combat memory and order the bot is holding, but keeps what its owner set by
    // hand -- a role override, locked equipment slots and suspension.
    void ResetMemory(ObjectGuid botGuid);

    // Manually assigns (or reassigns) a bot's role, overriding auto-detection.
    void SetRole(ObjectGuid botGuid, BotRole role);

    // Clears any manual role override for this bot, restoring automatic role detection
    // from its active Ascension specialization.
    void ClearRoleOverride(ObjectGuid botGuid);

    // Returns the bot's effective role (manual override if set, else auto-detected).
    BotRole GetRole(ObjectGuid botGuid);

    // The random enchantment an item instance or a loot roll carries: a property id (> 0) or a suffix id (< 0)
    // with its suffix factor. Green "of the Monkey" style items keep all their stats here, not in the template.
    struct RandomEnchant
    {
        int32 propertyId = 0;
        uint32 suffixFactor = 0;
    };
    RandomEnchant RandomEnchantOf(Item const* item);

    // Evaluates and scores an item for a bot based on role and the main stat of its class and specialization,
    // counting the stats of `random` alongside the template's own.
    float ScoreItemForBot(Player* bot, ItemTemplate const* proto, BotRole role, RandomEnchant random = {});

    // The main stat ScoreItemForBot weighs fully for this bot ("class guess" for a class without spec models).
    char const* MainStatName(Player* bot, BotRole role);

    // ScoreItemForBot for an item instance: its scaled template and its random enchantment.
    float ScoreItemInstance(Player* bot, Item const* item, BotRole role);

    // Whether a loot-roll item would replace what the bot wears: it can equip it now or within
    // CoaBots.Loot.NeedLevelsAhead levels, it suits its gear preference,
    // and it beats the weaker of its candidate slots by the same 5% margin the bag upgrade pass uses (an empty slot
    // always counts). Profession tools and slots the commander locked never count.
    // Why IsLootUpgrade / IsWantedUpgrade decided as they did, with the candidate's score and the score of what it
    // was compared against, for the loot-roll log.
    struct LootVerdict
    {
        char const* reason = "";
        float score = 0.0f;
        float worn = 0.0f;
    };
    bool IsLootUpgrade(Player* bot, ItemTemplate const* proto, LootVerdict* verdict = nullptr,
        RandomEnchant random = {});

    // Bag items the bot keeps as saved upgrades: per equipment slot only the best-scoring loot upgrade, two for the
    // paired ring and trinket slots. Every other held upgrade is surplus and is sold like superseded gear.
    using KeptUpgradeSet = std::unordered_set<std::uint64_t>;
    KeptUpgradeSet KeptUpgrades(Player* bot);
    bool IsKeptUpgrade(KeptUpgradeSet const& kept, Item const* item);

    // A loot upgrade that would also outrank the upgrades already saved for its slot, so winning it does not just
    // add a surplus piece to the bags.
    bool IsWantedUpgrade(Player* bot, ItemTemplate const* proto, LootVerdict* verdict = nullptr,
        RandomEnchant random = {});

    // The weapon part of ScoreItemForBot on its own: points for weapons (and an off-hand weapon where a
    // learned spell needs one) that the bot's learned Ascension kit can use, minus points for weapons that
    // would make learned spells uncastable (wrong subclass, two-hander with an off-hand-only spell).
    float WeaponKitFit(Player* bot, ItemTemplate const* proto);

    // True when the bot's learned Ascension kit needs a melee or ranged weapon subclass that nothing it has equipped
    // provides (a Sentinel with a staff and a wand and no bow): its core spells then fail with "equipped item
    // requirement" and it fights with white hits.
    bool KitGearMismatch(Player* bot);

    // Training A/B switch: true makes ScoreItemForBot use the old class-only stat guess instead of the spec stat model.
    void SetLegacyGearScoring(bool legacy);

    // Idle diagnostics (`.botcmd idle` / `.botcmd why`): a one-line summary of what has the bot
    // right now -- its group, standing order, brain activity, errand, how long it has stood still
    // and what the idle watchdog last did -- and the longer explanation behind it.
    std::string IdleSummary(Player* bot);
    std::vector<std::string> ExplainIdle(Player* bot);

    // Sets a manual movement/engagement command (see BotManualCommand above). pullTarget is
    // only used for Pull -- the guid of whatever the commanding player currently has
    // selected, resolved by the caller (BotAddonChat.cpp) so this API doesn't need to know
    // anything about who issued the command.
    void SetManualCommand(ObjectGuid botGuid, BotManualCommand command, ObjectGuid pullTarget = ObjectGuid::Empty);

    // Farm mode (`.botcmd farm` / the COABOT FARM verb): the bot keeps hunting one creature
    // entry around a fixed anchor (the bot's own position and map when the order is given)
    // until told to stop. Each idle tick, after looting and resting have had their turn, the
    // bot attacks the nearest live, attackable creature of that entry within `radius` of the
    // anchor that nobody outside its own group has tapped, and walks back to the anchor and
    // waits when there is none. Takes priority over the open-world layer (questing,
    // wandering) and over following the group leader. Radius is clamped to 10-100 yards.
    // Cleared by StopFarm, by Follow/Stay/StopAttack, by a map change or relog, and on
    // despawn (Forget). Returns false when the bot or entry is unusable.
    bool StartFarm(Player* bot, uint32 creatureEntry, float radius);
    void StopFarm(ObjectGuid botGuid);

    // Collect order (COABOT COLLECT): the bot walks to the nearest object it may still open within
    // `radius` (5-80 yd) of the commander -- a worldforged pickup first, otherwise a plain chest --
    // opens it, takes the loot and goes back to following. Ends when done, after 45 s, or on
    // Follow/Stay/StopAttack. The commander gets an ORDER:<guid>:collect:<ok|failed> reply.
    enum class CollectStart : uint8
    {
        Started,
        NoObject,
        Combat,
        Dead,
        TooFar
    };
    CollectStart StartCollect(Player* bot, Player* commander, float radius, std::string* objectName = nullptr);
    // True while the bot is farming; fills the farmed entry, radius and anchor map.
    bool GetFarm(ObjectGuid botGuid, uint32& creatureEntry, float& radius, uint32& mapId);

    // Result codes for EQUIP/UNEQUIP addon verbs. Wire form is "ok" or "err:<token>"
    // with no colons inside the token (see BotAddonChat.cpp). Do not name a token
    // "error" -- Windows headers #define ERROR.
    enum class GearActionResult : uint8
    {
        Ok = 0,
        Combat,
        Trade,
        Teleport,
        Dead,
        Empty,
        Invalid,
        Cannot,
        NoSpace
    };
    char const* GearActionToken(GearActionResult result);

    // Manual equipment locks: EQUIP and UNEQUIP set a bit on the destination / emptied
    // slot so TryUpgradeGearOnce will not immediately undo the player's choice (swap a
    // lower-scored item back off, or refill an emptied slot). Locks live only in the
    // in-memory BotAIState, so they clear when the bot despawns or relogs (Forget).
    // UNLOCK:<guid>:<slot|all> clears them while the bot stays online. Slot 0-18 only
    // (EQUIPMENT_SLOT_*); bag containers in slots 19-22 are not locked.
    void LockEquipSlot(ObjectGuid botGuid, uint8 slot);
    void UnlockEquipSlot(ObjectGuid botGuid, uint8 slot);
    void UnlockAllEquipSlots(ObjectGuid botGuid);
    bool IsEquipSlotLocked(ObjectGuid botGuid, uint8 slot);
    uint32 GetLockedEquipMask(ObjectGuid botGuid);

    // Equip the bag item at (bag, slot). bag is INVENTORY_SLOT_BAG_0 (255) for the
    // backpack, or 19-22 for an equipped bag. Locks the destination equipment slot on
    // success. Refuses in combat, while trading, while teleporting, or when dead.
    GearActionResult EquipBagItem(Player* bot, uint8 bag, uint8 slot, uint8* outDestSlot = nullptr);

    // Move the item in equipment slot `equipSlot` into bags if there is room, then lock
    // that slot so auto-upgrade does not refill it. Same combat/trade/teleport/dead
    // refusals as EquipBagItem. Refuses to unequip a bag that still has items in it.
    GearActionResult UnequipToBags(Player* bot, uint8 equipSlot);

    // Occupied backpack and equipped-bag slots, no item names (the client uses
    // GetItemInfo). Caller pages these into BAGS replies under the addon size limit.
    struct BagSlotInfo
    {
        uint8 bag = 0;
        uint8 slot = 0;
        uint32 entry = 0;
        uint32 count = 0;
    };
    void CollectBagSlots(Player* bot, std::vector<BagSlotInfo>& out);
    // Backpack slot count, then the size of each equipped bag (0 if that bag slot is empty).
    void CollectBagSizes(Player* bot, uint8& backpackSlots, uint8 bagSizes[4]);

    // Immediately stops the bot's current attack and reverts any manual command to None
    // (falls back to normal follow/idle behavior next tick).
    void StopAttack(ObjectGuid botGuid);

    // Fully disables BotAI::Update() for this guid while suspended -- for any other system
    // that spawns a session through BotMgr (any spawned Player becomes a tracked bot session,
    // subject to this file's own combat AI every tick) but needs sole control of that Player
    // itself. Built for mod-ascension-compat's AscensionClassTester: it spawns test
    // characters via .botcmd spawnbot for convenience, then manipulates them directly
    // (repositioning, swapping gear, forcing casts) -- without this, BotAI's own combat loop
    // was independently attacking the same test dummies at the same time, and the two
    // systems' concurrent CombatStop()/item-swap/cast calls on the same Player crashed the
    // server (confirmed live via a crash dump landing in Item::IsBroken mid-delayed-spell-
    // effect). Suspension is per-guid and persists until explicitly cleared or the bot
    // despawns (Forget() below already clears all per-guid state, suspension included).
    void SetSuspended(ObjectGuid botGuid, bool suspended);

    // Diagnostic: scans the bot's own known spellbook with the same three predicates
    // SelectSpell/SelectTauntSpell/SelectHealSpell use (offensive/taunt/heal-shaped),
    // reporting counts and a few example spell ids for each to `handler`. Doesn't check
    // cooldown/range/cost (there's no target for those checks to run against) -- this is
    // "what could this bot ever cast in principle," not "what can it cast right now."
    // Built to empirically map a class's numeric Ascension specialization id to its real
    // role (docs/roles.md only has spec *names*, nothing maps those back to the SpecId
    // CoATalentEntry::SpecId actually uses) -- set a candidate spec id, relog the bot, run
    // this, and see which predicate lights up.
    void ReportSpellbookRoleSignals(Player* bot, ChatHandler* handler);

    // Prints the persistent personality and current solo intent for one bot. This is both an
    // operator-facing inspection tool and a deliberately small first UI for the human-behavior layer.
    void ReportProfile(Player* bot, ChatHandler* handler);

    // Prints this bot's full resource snapshot (native power bar(s) + every custom Ascension
    // resource channel its class has) -- see engine/CombatResource.h. Live-testing/verification
    // tool for the universal resource-management engine, e.g. `.botcmd resources <guid>`.
    void ReportResources(Player* bot, ChatHandler* handler);

    // Prints the full resource-requirement breakdown for one specific already-resolved spellId
    // against this bot (need/have/consumption per requirement, whether each conditional
    // requirement is currently active, and the final CanAfford verdict) -- the per-ability
    // diagnostic form, e.g. `.botcmd resources <guid> <spellId>`.
    void ReportSpellResources(Player* bot, uint32 resolvedSpellId, ChatHandler* handler);

    // Prints the PvE strategic combat state for one bot (spec, role, phase, form status,
    // pull readiness, tank/healer ready flags, and pull blockers), e.g. `.botcmd strategy <guid>`.
    void ReportStrategy(Player* bot, ChatHandler* handler);

    // Per-bot follow angle derived from this bot's position within its own group (stable across
    // ticks, and collision-free for any group up to 8 real members) spread evenly around the
    // leader instead of every bot using the engine's default Unit::GetFollowAngle() (a single
    // fixed angle shared by everyone), which made multiple followers stack on top of each
    // other and walk into one another. Shared here so every MoveFollow call site (BotAI.cpp's
    // own resume-following, and BotMgr.cpp's post-teleport re-follow) spreads bots into the
    // same slots.
    float ComputeFollowAngle(Player* bot);

    // Companion to ComputeFollowAngle -- a small, stable per-bot distance jitter around
    // BOT_FOLLOW_DIST so the whole formation doesn't read as a perfect circle either. Shared
    // for the same reason ComputeFollowAngle is (both MoveFollow call sites should agree).
    float ComputeFollowDistance(Player* bot);

    // Deliberately wider than the engine's own PET_FOLLOW_DIST (2.0yd, PetDefines.h) -- that
    // constant is tuned for a single pet standing next to its owner, not several bots spread
    // around a leader in a circle. At 2yd, adjacent 45-degree follow slots (see
    // ComputeFollowAngle above) sit under 1.5yd apart center-to-center -- easily close enough
    // for normal-to-large character models to visually overlap even once each bot has its own,
    // genuinely distinct slot. Confirmed live as still looking "clustered" at 2yd.
    constexpr float BOT_FOLLOW_DIST = 3.5f;

    // Enqueues a killed creature into the bot's (and its bot groupmates') pending loot queue.
    void EnqueuePendingLoot(Player* player, ObjectGuid creatureGuid);

    // Takes everything in a loot window the bot has open -- regular items and this bot's
    // quest-only drops -- through the same autostore handler a client's loot clicks reach.
    void TakeAllLoot(Player* bot, Loot& loot);
}

#endif // COA_PLAYERBOTS_BOT_AI_H
