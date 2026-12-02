#include "BotPerformance.h"
#include "BotScheduling.h"
#include "BotWorkBudget.h"
#include "training/TrainingArenaManager.h"
#include "BotGear.h"
#include "BotGearPolicy.h"
/*
 * mod-coa-playerbots
 *
 * CoA has 21 custom Ascension classes and, per docs/research/ascension-class-status.md
 * and docs/architecture.md, zero rotation AI exists for any of them in either base bot
 * project (NPCBots or Playerbots) -- both only know the 11 stock classes. Some of these
 * custom classes (Venomancer especially -- see docs/venomancer-completion.md's 190-point
 * audit) have deep, bespoke resource/form/summon systems that would each need substantial
 * dedicated research to hand-write a faithful rotation for.
 *
 * Rather than hand-curating a priority list per class (21 of them, each a multi-file research
 * project), this AI works generically off the bot's own real, already-learned spellbook
 * (Player::GetSpellMap()) and each spell's real SpellInfo properties -- the same data a real
 * client's own cast-bar would use. It doesn't know what a spell is "for," only whether it
 * looks like an offensive/heal/taunt ability that's currently usable (see the Is*Spell
 * predicates below). This is deliberately a floor, not a ceiling: it makes every class
 * immediately capable of *some* role-appropriate behavior with no per-class work, and can be
 * refined into real per-class priority logic later once a given class's kit has been
 * properly researched (see AGENTS.md's "Not yet decided" section, and docs/roles.md for the
 * per-class/per-spec role assignments this is meant to eventually dispatch on automatically).
 *
 * Role (Dps/Tank/Healer/Support) auto-detects from the bot's active Ascension spec
 * (ClassSpecRoles) by default, and can be manually overridden (BotAI::SetRole,
 * `.botcmd setrole`, or the COABOT addon's SETROLE verb) -- see BotAI::Update's
 * manualRoleOverride check.
 */

#include "BotAI.h"
#include "dungeon/DcNeverTargetRegistry.h"
#include "dungeon/DungeonRoster.h"
#include "dungeon/DungeonRuntime.h"
#include "BotSpecStats.h"
#include "AscensionCollectibleSpellData.h"
#include "BotClassRotations.h"
#include "BotMgr.h"
#include "BotTalentBuilds.h"
#include "BotClassRotationsBloodmage.h"
#include "BotClassRotationsChronomancer.h"
#include "BotClassRotationsFelsworn.h"
#include "BotClassRotationsNecromancer.h"
#include "BotClassRotationsPrimalist.h"
#include "BotClassRotationsReaper.h"
#include "BotClassRotationsRunemaster.h"
#include "BotClassRotationsStormbringer.h"
#include "BotClassRotationsXoroth.h"
#include "engine/HealerEngine.h"
#include "engine/DpsEngine.h"
#include "engine/TankEngine.h"
#include "engine/SpellResolver.h"
#include "engine/ActionEvaluator.h"
#include "engine/SpecStrategyRegistry.h"
#include "profiles/ProfileRegistry.h"
#include "engine/CombatContext.h"
#include "engine/CombatMovement.h"
#include "engine/BotDebugLog.h"
#include "BotStuckDetector.h"
#include "engine/CastGuard.h"
#include "engine/CombatResource.h"
#include "engine/CombatReservations.h"
#include "engine/GroupDirector.h"
#include "engine/CombatUtility.h"
#include "engine/DamageTracker.h"
#include "engine/HealEvaluator.h"
#include "engine/SpellPredicates.h"
#include "engine/TargetEvaluator.h"
#include "engine/ThreatEvaluator.h"
#include "ClassSpecRoles.h"
#include "CombatManager.h"
#include "StringFormat.h"
#include "Config.h"
#include "Bag.h"
#include "CellImpl.h"
#include <deque>
#include "CharacterCache.h"
#include "Chat.h"
#include "Corpse.h"
#include "Creature.h"
#include "DBCStores.h"
#include "DatabaseEnv.h"
#include "DBCStructure.h"
#include "GameObject.h"
#include "GameObjectAI.h"
#include "GridNotifiers.h"
#include "GridNotifiersImpl.h"
#include "Group.h"
#include "Item.h"
#include "BotAvoidance.h"
#include "BotBattlegroundAI.h"
#include "BotDungeonEncounters.h"
#include "BotFlee.h"
#include "BotFormations.h"
#include "BotMovement.h"
#include "BotProgression.h"
#include "BotTaxi.h"
#include "BotEconomy.h"
#include "BotWorldBehavior.h"
#include "BotMaintenance.h"
#include "BotZoneProgression.h"
#include "BotSpawnRandom.h"
#include "WorldBrain.h"
#include "QuestKnowledgeBase.h"
#include "WorldParties.h"
#include "encounters/WorldEncounterDirector.h"
#include "GameTime.h"
#include "Log.h"
#include "LootMgr.h"
#include "MotionMaster.h"
#include "ObjectAccessor.h"
#include "ObjectDefines.h"
#include "ObjectMgr.h"
#include "PetDefines.h"
#include "Pet.h"
#include "CharmInfo.h"
#include "PetitionMgr.h"
#include "Player.h"
#include "InstanceScript.h"
#include "PlayerScript.h"
#include "QuestDef.h"
#include "ScriptMgr.h"
#include "SharedDefines.h"
#include "StringFormat.h"
#include "SpellAuraEffects.h"
#include "SpellInfo.h"
#include "Spell.h"
#include "SpellMgr.h"
#include "Unit.h"
#include "World.h"
#include "WorldPacket.h"
#include "WorldSession.h"
#include <algorithm>
#include <list>
#include <map>
#include <atomic>
#include <array>
#include <cmath>
#include <mutex>
#include <unordered_map>
#include <unordered_set>

using namespace CoaDungeon;  // the scripted dungeon code, kept apart from mod-dungeon-clear

namespace
{
// Real per-spell GCD is now queried directly off the engine's own Player::GetGlobalCooldownMgr()
// (populated automatically by every real CastSpell -- see engine/SpellPredicates.h's
// IsOffGlobalCooldown), not approximated. After a successful cast this AI reaction gate is all
// that throttles the next decision tick -- short enough that an off-GCD/instant follow-up fires
// promptly, long enough that a spellbook scan doesn't run every single 100ms world tick.
constexpr uint32 AI_REACTION_GATE_MS = 150;
constexpr float MELEE_ENGAGE_RANGE = 4.0f;
constexpr float RANGED_ENGAGE_DISTANCE = 22.0f;

// How close a Healer bot tries to stay to whoever it's healing. Set to 35 yards to accommodate
// heal spells with 35-40 yard range without requiring the target to be within the rigid 25yd bound.
// This allows healers to reach party members who are far from the group and still be in spell range.
constexpr float HEAL_ENGAGE_RANGE = 35.0f;

// Retry gate used when nothing was castable this tick (e.g. everything's on cooldown or
// unaffordable) -- much shorter than the real GCD so a newly-ready spell gets used quickly,
// without re-scanning the whole spellbook every single world tick while idle-in-combat.
constexpr uint32 NO_CANDIDATE_RETRY_MS = 500;

enum class BotArchetype : uint8 { Balanced, Quester, Gatherer, Angler, Grinder, Explorer };
enum class SoloIntent : uint8 { None, Quest, Gather, Fish, Grind, Explore };

struct BotPersonality
{
    BotArchetype archetype = BotArchetype::Balanced;
    uint32 seed = 0;
    uint8 questing = 50, gathering = 50, fishing = 25, grinding = 50, patience = 50, sociability = 50;
    // Sociability currently makes questing (the most hub/group-adjacent solo activity) more attractive.
};

struct BotEngageProfile
{
    float preferredDist = MELEE_ENGAGE_RANGE;
    bool useRangedAutoRepeat = false;
};

struct BotAIState
{
    uint32 nextCastAllowedMs = 0;
    uint32 noCandidateLogMs = 0;
    uint32 nextBuffCheckMs = 0;
    uint32 nextPetCheckMs = 0;
    uint8 petAttempts = 0;
    BotRole role = BotRole::Dps;
    bool manualRoleOverride = false;
    uint8 lastLevel = 0;
    BotPersonality personality;
    bool hasPersonality = false;
    SoloIntent soloIntent = SoloIntent::None;
    uint32 soloIntentRemainingMs = 0;
    uint32 soloIntentGeneration = 0;
    std::unordered_map<uint32, uint32> lastBuffCastTimeMs;

    // Cached engagement profile
    BotEngageProfile engageProfile;
    bool engageProfileCached = false;
    uint32 engageCachedSpec = 0;
    uint8 engageCachedClass = 0;
    BotRole engageCachedRole = BotRole::Dps;
    size_t engageCachedSpellCount = 0;

    // Cast-hold diagnostics are DEBUG-only and throttled per bot/cast.
    uint32 castHoldLogMs = 0;
    uint32 heldCastSpellId = 0;
    uint32 castPreemptionCheckMs = 0;
    // How long CastGuard::CurrentSpellRemainingMs has read 0 for the same heldCastSpellId --
    // resets whenever the held spell changes. Feeds CastGuard::ForceClearIfStaleCast so a cast the
    // core never transitions to SPELL_STATE_FINISHED can't hold the bot hostage forever.
    uint32 heldCastZeroMs = 0;

    // Generic combat-tick watchdog (BotStuckDetector.h) -- flags a bot making literally no
    // progress in a fight for 9s straight, whatever the cause. Log-only; see the header comment
    // for why this never tries to self-heal.
    StuckDetector stuckDetector;

    // Open-world "abandon this fight, it's unwinnable" response (BotFlee.h) -- unlike
    // stuckDetector above, this one *does* act on what it sees.
    BotFleeState flee;

    // Death handling (see UpdateDeathHandling): true once this death has already started its
    // grace-period wait for an incoming resurrect, so the wait isn't restarted every tick.
    bool awaitingRezGrace = false;
    uint32 deathReleaseGraceMs = 0;

    // Manual command from the bot-control addon -- see BotManualCommand's comment in BotAI.h.
    BotManualCommand manualCommand = BotManualCommand::None;
    ObjectGuid pullTargetGuid;

    // Farm mode -- see BotAI::StartFarm in BotAI.h and TryFarm below. The anchor is where the
    // bot stood when the order was given; map, instance and login time pin it to that one
    // place and session, so a teleport, map change or relog ends the order instead of sending
    // the bot back across the world.
    bool farmActive = false;
    uint32 farmEntry = 0;
    float farmRadius = 0.0f;
    uint32 farmMapId = 0;
    uint32 farmInstanceId = 0;
    time_t farmLoginTime = 0;
    float farmAnchorX = 0.0f, farmAnchorY = 0.0f, farmAnchorZ = 0.0f;
    uint32 farmNextScanAtMs = 0;

    // Collect order (BotAI::StartCollect): one chest-type object near the commander to open and
    // empty, then the bot goes back to what it was doing. Cleared when done, on timeout, or by
    // Follow/Stay/StopAttack.
    ObjectGuid collectTargetGuid;
    ObjectGuid collectCommanderGuid;
    uint32 collectDeadlineMs = 0;
    uint32 collectWaitUntilMs = 0;
    bool collectOpening = false;

    // Bit i set means EQUIPMENT_SLOT i was locked by a commander EQUIP/UNEQUIP and
    // TryUpgradeGearOnce must leave it alone. Cleared by Forget (despawn / bot relog)
    // or by the UNLOCK verb. See BotAI::LockEquipSlot.
    uint32 manualEquipLockMask = 0;

    // See BotAI::SetSuspended's comment in BotAI.h.
    bool suspended = false;

    // See TryGrindWhenSolo -- the point an ungrouped bot wanders back to once it's fought its
    // way too far away, so a solo bot roughly stays in one area instead of drifting across the
    // whole zone one grind-chase at a time. Set the first time this bot is ever seen idle and
    // ungrouped; re-set if a map change (teleport/summon) makes the old one meaningless.
    bool hasGrindAnchor = false;
    uint32 grindAnchorMapId = 0;
    float grindAnchorX = 0.0f, grindAnchorY = 0.0f, grindAnchorZ = 0.0f;
    uint32 nextGrindScanMs = 0;

    // The most recent Unit this bot had as Unit::GetVictim(), remembered across the single tick
    // where that stops being true (killed, fled out of range, whatever) so TryAutoLootDeadTarget
    // has something to check -- by the time a tick sees GetVictim()==null, the fight is already
    // over and there's no other way to ask "what was I just fighting."
    ObjectGuid lastCombatTargetGuid;

    // See TryStartGathering/TryFinishGathering. Set once a gathering cast is actually underway;
    // empty means "not currently gathering anything."
    ObjectGuid gatherTargetGuid;
    uint32 nextGatherScanMs = 0;

    // How long a targeted guild-gather order (see UpdateSoloWorld's gatherOrder branch) has gone
    // without finding a single node carrying its ordered item nearby. Drives GUILD_GATHER_RETELEPORT_MS
    // below -- without this a node already consumed by the time the bot arrived (or picked up by
    // another bot first) left the order stalled at the original spot forever, since nothing else
    // ever nudged it toward a fresh location for the same item.
    uint32 gatherOrderStallMs = 0;
    // Travel watchdog for a guild gather order's walk to its spot: the closest the bot has got to
    // the spot it is walking to (and which spot that is), and how long it has gone without getting
    // at least GATHER_ORDER_TRAVEL_MIN_GAIN yards closer. A walk that stops gaining is finished by
    // a teleport instead of being retried forever (see UpdateSoloWorld).
    float gatherTravelBestDist = 0.0f;
    uint32 gatherTravelNoGainMs = 0;
    float gatherTravelForX = 0.0f;
    float gatherTravelForY = 0.0f;
    bool gatherTravelTeleported = false;

    // Guild-order hunting (TryHuntForOrder): the corpse a Skinning cast is in flight on and when
    // it started; the 1 s target-scan throttle and whether the last scan found a target.
    ObjectGuid huntSkinGuid;
    uint32 huntSkinStartMs = 0;
    // The corpse the last Skinning attempts failed on (interrupted, or refused by CheckCast) and how
    // many in a row: a corpse is given up only after HUNT_SKIN_MAX_ATTEMPTS, not on the first miss.
    ObjectGuid huntSkinFailGuid;
    uint32 huntSkinFailCount = 0;
    // The creature the hunt last attacked: counted as a kill for the order once it dies ours.
    ObjectGuid huntTargetGuid;
    uint32 nextHuntScanMs = 0;
    bool huntLastScanFound = false;

    // Idle watchdog (UpdateIdleWatchdog): where the bot stood when its current still stretch
    // began and since when, the last tick the watchdog saw it (a gap means something else --
    // combat, resting, looting -- had the bot), how many times in a row it has had to step in,
    // and what it last did, for `.botcmd idle` / `.botcmd why`. idleWasGrouped catches the
    // moment a bot leaves its group, so a Stay/Follow meant for that group can be dropped.
    uint32 idleMapId = 0;
    float idleAnchorX = 0.0f;
    float idleAnchorY = 0.0f;
    uint32 idleSinceMs = 0;
    uint32 idleLastSeenMs = 0;
    uint32 idleLastActionMs = 0;
    uint8 idleStrikes = 0;
    bool idleWasGrouped = false;
    std::string idleLastReason;

    // Nodes this bot has tried and failed to gather from, each mapped to the GameTime ms at which
    // it becomes eligible again (see GATHER_NODE_RETRY_MS). Absolute deadlines rather than
    // countdowns on purpose: nothing has to tick this map every frame, which matters with
    // thousands of bots each holding one.
    std::unordered_map<ObjectGuid, uint32> gatherNodeRetryAtMs;

    // Remaining time to reach the current gatherWalkTargetGuid before giving up on it.
    uint32 gatherWalkTimeoutMs = 0;

    // Set by TryStartGathering while walking toward a node found by an earlier scan, cleared
    // once in range (see TryContinueGatherWalk). Deliberately separate from gatherTargetGuid,
    // which covers the casting phase: this one answers "which node am I walking to", and the
    // two phases need different arrival handling.
    //
    // Historically this guid also had to carry movement ownership. Every subsystem issued
    // MovePoint(0, ...) and cleaned up with a bare "if the generator is POINT_MOTION_TYPE,
    // Clear() it", so TryGrindWhenSolo's own cleanup cancelled the *gather* walk on the ticks
    // between gather scans -- confirmed live: the node kept being found fresh at a different
    // distance every scan because the bot was yanked back toward its grind anchor mid-walk and
    // never arrived. Ownership now lives in BotMovement (see BotMovement.h), so a subsystem can
    // only stop movement it actually claimed, and this guid is free to mean just the target.
    ObjectGuid gatherWalkTargetGuid;

    // See TryStartFishing/TryWaitForFishingCast/TryFinishFishing. fishingCastInProgress covers
    // the real cast-time delay between casting Fishing and its bobber actually existing;
    // fishingBobberGuid then covers the (much longer, variable) wait for that bobber to reach
    // GO_READY once it does.
    bool fishingCastInProgress = false;
    ObjectGuid fishingBobberGuid;
    ObjectGuid preFishingMainHandGuid;
    uint32 fishingTimeoutMs = 0;
    uint32 nextFishingScanMs = 0;
    // Grace window (see TryWaitForFishingCast) for the bobber to actually appear after
    // IsNonMeleeSpellCast first reports the Fishing cast as finished -- confirmed live that the
    // two don't land the same tick.
    uint32 fishingBobberGraceMs = 0;
    uint32 fishingReactionDelayMs = 0;

    // Consecutive fishing casts (from a guild fishing order) that ended without a catch --
    // incremented when a cast starts, reset the moment one actually lands a fish. A cast that
    // never bites is not detected by anything else (TryStartFishing returning true just means
    // "a cast got issued", not "this spot is any good"), so without this a genuinely dead spot
    // -- confirmed live 2026-09-29, one bot cast 131 times at the same location with zero
    // catches -- would loop forever with no self-healing retry at all.
    uint32 fishlessCastStreak = 0;

    // Quest state lives in the open-world layer now (world/WorldBrain.h): the task, its phase,
    // its target and its area persist there, not as walk-tracking guids here.

    // See TryMaintainProgression -- shared throttle for both the mount-ownership check and the
    // gear-upgrade bag scan.
    uint32 nextProgressionCheckMs = 0;

    // The spell tools (totems, standards) are checked once, then again whenever the bot learns or forgets a spell
    // (BotProgression::SpellbookRevision counts those events; the size of the spellbook would miss a replaced spell).
    uint32 nextFollowCheckAtMs = 0;
    bool toolsChecked = false;
    uint32 toolCheckRevision = 0;

    // Flight paths a character of this level would know are granted once per session: bots created
    // before flight paths existed knew none and could never fly, and the grant is idempotent, so
    // doing it again on the next login is harmless but not worth doing every check.
    bool flightPathsGranted = false;

    // Loot queue: corpses of creatures killed in combat or by party members
    std::deque<ObjectGuid> pendingLootGuids;

    // Out-of-combat rest state (eating/drinking between pulls)
    bool isResting = false;

    // Death failsafe: duration spent as a ghost (for stuck ghost fallback)
    uint32 ghostDurationMs = 0;
    // How long the corpse run has been refused by the movement layer in a row (no path, held by another owner).
    uint32 ghostMoveFailMs = 0;
    // Game time (ms) until which the ghost is walking the last stretch to its body in a straight line (the navigation mesh has no path there).
    uint32 ghostStraightUntilMs = 0;
    // How long the ghost has stood at its body waiting for the creatures around it to leave.
    uint32 ghostHoldMs = 0;
    // Set when a dead bot comes back (a corpse reclaim restores half its health): it rests to near full before it goes
    // on, instead of walking back into the mobs that killed it, which it did within seconds.
    bool recoverAfterDeath = false;
    uint32 recoverAfterDeathMs = 0;

    // Natural follow latency
    uint32 followReactionDelayMs = 0;
    bool followWaitingReaction = false;
    // Set while the bot is dead or a ghost; the first tick it is alive again logs where it came back (dungeon-death diagnosis).
    bool wasDead = false;
    // The reaction delay has run out and the bot may now start following; consumed by ResumeFollowingLeader.
    bool followReactionElapsed = false;
};

// How long a freshly-dead bot waits, body not yet released, before giving up on a real
// group healer resurrecting it and releasing its own spirit -- long enough to cover a
// healer's own GCD/cast-time/reaction, short enough that a bot doesn't sit dead for a full
// minute in a group with no healer at all. See UpdateDeathHandling.
constexpr uint32 DEATH_REZ_GRACE_MS = 15000;

// A ghost that cannot reach its corpse is brought back where it stands after this long, and sooner when
// the movement layer refuses the corpse run for GHOST_MOVE_GIVE_UP_MS in a row (no path to the corpse).
constexpr uint32 GHOST_FAILSAFE_MS = 240000;
constexpr uint32 GHOST_MOVE_GIVE_UP_MS = 20000;
// Navigate() reports Stuck only after its whole recovery ladder (leg, detour, route waypoint, backtrack) has failed: no point waiting out the rest of the 20 s.
constexpr uint32 GHOST_STUCK_GIVE_UP_MS = 4000;
// A ghost whose path is refused this long, and whose body is nearer than the range, walks the rest in a straight line.
constexpr uint32 GHOST_STRAIGHT_AFTER_MS = 3000;
constexpr float GHOST_STRAIGHT_RANGE = 350.0f;
// A ghost at its body waits this long for hostile creatures standing next to it to wander off before it comes back
// anyway; they usually killed it, and coming back at half health among them killed it again within seconds.
constexpr uint32 GHOST_HOLD_MAX_MS = 45000;
constexpr float GHOST_HOLD_RANGE = 24.0f;
// A body this close with creatures it cannot beat standing over it (CorpseIsCamped) is given up on, the ghost coming back
// where it stands instead of walking the rest of the way into them.
constexpr float GHOST_CAMP_RANGE = 30.0f;
constexpr float GHOST_ABANDON_RANGE = 110.0f;

// How often a Support bot re-checks whether its party/raid buff needs (re)applying. Real
// Ascension buffs of this shape run tens of minutes; checking every 15s is cheap and still
// reapplies promptly after a dispel/death/relog without scanning the spellbook every tick.
constexpr uint32 BUFF_CHECK_INTERVAL_MS = 15000;

// A grouped bot has a leader to fight alongside or follow; an ungrouped one has neither, and
// without this would just stand exactly where it was spawned forever. These four constants
// govern that solo behavior -- see TryGrindWhenSolo.
float GrindSearchRadius() { return sConfigMgr->GetOption<float>("CoaBots.Grind.SearchRadius", 30.0f); } // matches BotMgr::AttackNearestHostile's default
constexpr float GRIND_LEASH_RADIUS = 40.0f;          // don't drift farther than this from the anchor
constexpr uint32 GRIND_SCAN_INTERVAL_MS = 3000;      // idle behavior -- no need to grid-scan every tick
uint32 GrindMaxLevelAbove() { return sConfigMgr->GetOption<uint32>("CoaBots.Grind.MaxLevelAbove", 3); } // skip mobs this far above the bot's own level

// Herbalism/Mining nodes only, for this increment -- LOCKTYPE_PICKLOCK, LOCKTYPE_FISHING and
// LOCKTYPE_INSCRIPTION (SkillByLockType's other three mappings) are separate features
// (lockboxes, fishing's own water-finding geometry, and inscription's milling minigame
// respectively), not what "gathering" means here. These are the real WotLK gathering spell
// ids (confirmed against the client's own Spell.dbc: both have SPELL_EFFECT_OPEN_LOCK with
// EffectMiscValue 2/3 matching LOCKTYPE_HERBALISM/LOCKTYPE_MINING) -- casting one at a node is
// exactly what a real player's right-click on it does.
constexpr uint32 SPELL_HERB_GATHERING = 2366;
constexpr uint32 SPELL_MINING = 2575;
// CoA's Woodcutting (mod-woodworking): the spell the Apprentice Woodcutter row teaches.
constexpr uint32 SPELL_WOODCUTTING_GATHER = 13977859;
constexpr float GATHER_SEARCH_RADIUS = 30.0f;
constexpr uint32 GATHER_SCAN_INTERVAL_MS = 4000;

// How long a node the bot failed to gather from is skipped for. Without this, a node that keeps
// refusing the cast is re-found by the very next scan and the bot spins scan -> walk -> arrive
// -> fail forever. Confirmed live: 8040 of 8042 gather casts in ten minutes across 200 bots
// failed with SPELL_FAILED_OUT_OF_RANGE, 8032 of them against one single node entry. Long enough
// that the bot goes and does something else, short enough that a node which failed for a
// transient reason (someone else looted it first, it despawned mid-walk) comes back into play.
constexpr uint32 GATHER_NODE_RETRY_MS = 60000;

// Budget for actually reaching a node's interact distance once a walk has started. Guards the
// opposite failure from the one above: a node the bot can never path close enough to (blocked
// approach, node embedded in geometry) would otherwise be walked toward indefinitely, because
// the arrival test simply never becomes true.
constexpr uint32 GATHER_WALK_TIMEOUT_MS = 20000;

// Opportunistic herb/ore gathering while following a real player. Shorter than the solo
// walk budget: the bot should not wander off the group for long. Scan more often than
// idle solo gathering because the window for passing a node is brief.
constexpr uint32 FOLLOW_GATHER_WALK_TIMEOUT_MS = 8000;
constexpr uint32 FOLLOW_GATHER_SCAN_INTERVAL_MS = 2500;
constexpr float FOLLOW_GATHER_LEADER_RANGE = 40.0f;

// How long a targeted guild-gather order tolerates finding zero matching nodes nearby before
// asking BotMgr to resolve and teleport to a fresh location for the same item. Node respawn
// timers and other bots/players competing for the same resource both mean "nothing here right
// now" is routine, not a failure worth abandoning the order over -- see gatherOrderStallMs.
constexpr uint32 GUILD_GATHER_RETELEPORT_MS = 45000;
// A node order standing at its spot with no node of its item in GATHER_ORDER_SEARCH_RADIUS gives the
// spot up sooner than a hunt (nodes don't wander in; a spot with nothing up is just empty).
constexpr uint32 GUILD_GATHER_NODE_STALL_MS = 12000;
// How far an order's targeted node search looks around the bot.
constexpr float GATHER_ORDER_SEARCH_RADIUS = 80.0f;
// An order bot rescans this often (idle solo gathering waits GATHER_SCAN_INTERVAL_MS), so it goes
// straight on to the next node instead of standing at the last one.
constexpr uint32 GATHER_ORDER_SCAN_INTERVAL_MS = 1000;
// When nothing is up within GATHER_ORDER_SEARCH_RADIUS, an order checks the known spawn points of
// its node types this far out (loaded grids only, live objects only) and rides to the nearest one
// before giving the spot up.
constexpr float GATHER_ORDER_SPAWN_SEARCH_RADIUS = 400.0f;
// Order bots mount for shorter walks than idle gatherers.
constexpr float GATHER_ORDER_MOUNT_DISTANCE = 50.0f;
// The walk to an order's spot must get this many yards closer at least once every
// GATHER_ORDER_TRAVEL_NO_GAIN_MS, or the bot is teleported the rest of the way.
constexpr float GATHER_ORDER_TRAVEL_MIN_GAIN = 10.0f;
constexpr uint32 GATHER_ORDER_TRAVEL_NO_GAIN_MS = 30000;

// A guild fishing order can be actively fishing (real casts, real bites waited for) at a spot
// that simply never produces a catch -- e.g. technically "water" by FindNearbyWater's own check
// but too shallow/edge-of-mesh for the real bite roll to ever land -- and TryStartFishing keeps
// returning true (a cast really did get issued) every time, so GUILD_GATHER_RETELEPORT_MS's own
// "found nothing, stalled" counter never even starts. Confirmed live 2026-09-29: one bot cast 131
// times at the same spot, zero catches, no self-healing retry at all. This counts consecutive
// fishless casts instead (see BotAIState::fishlessCastStreak) and asks for a fresh spot once it's
// clearly not this bot's fishing skill (a bite is still possible even for a low-skill bot, just
// less likely) but the location itself.
constexpr uint32 FISHING_STREAK_RETELEPORT_THRESHOLD = 20;

// Real WotLK Fishing (confirmed against Spell.dbc: EquippedItemClass/SubclassMask requires a
// fishing pole, Effect 0 is a summon-object effect whose EffectMiscValue is 35591 -- the real
// bobber GameObject template). Deliberately does not search for water the way it searches for
// hostiles/nodes -- FindNearbyWater only samples a ring around wherever the bot already is (see
// its own comment), so this only ever fires for a bot already standing near a lake/river, not
// one that goes looking for the nearest water in the zone.
constexpr uint32 SPELL_FISHING = 7620;
constexpr uint32 FISHING_BOBBER_ENTRY = 35591;
constexpr float FISHING_MIN_DISTANCE = 5.0f;
constexpr float FISHING_MAX_DISTANCE = 18.0f;
constexpr uint32 FISHING_SCAN_INTERVAL_MS = 6000;
constexpr uint32 FISHING_BITE_TIMEOUT_MS = 40000;

// How often TryMaintainProgression re-checks mount/gear state -- infrequent on purpose (a
// bot's spellbook/bags don't change fast enough to need per-tick scanning), shared by both
// checks it bundles so there's one throttle field, not two.
constexpr uint32 PROGRESSION_CHECK_INTERVAL_MS = 10000;

// TryMaintainEquipment: repair/bag-cleanup only ever fire opportunistically, when a bot
// happens to already be standing next to the right NPC (quest hubs usually have both a
// repairer and a vendor) -- deliberately no pathing-to-a-vendor logic, that's flight-path
// scale future work. Kept tight (most quest-hub NPCs cluster within a few yards of each
// other) so a bot doesn't "repair" off some unrelated vendor two zones over.
constexpr float VENDOR_SEARCH_RADIUS = 20.0f;
// Repair once any equipped piece drops below this percent of max durability -- proactive
// (matches how a real player tops off before it hits 0%, not a last-second panic repair).
constexpr uint32 DURABILITY_REPAIR_THRESHOLD_PCT = 25;
// Bag cleanup only kicks in once free space is this low -- avoids destroying/selling grey
// clutter a bot might still want a use for (e.g. as a gathering-node byproduct) while there's
// still room to carry it.
constexpr uint32 BAG_CLEANUP_FREE_SLOT_THRESHOLD = 2;

std::unordered_map<ObjectGuid, BotAIState> states;

// Stored in the existing core character_settings table. This survives relogs/restarts without
// a module-specific table or any per-tick database work.
constexpr char const* BOT_PROFILE_SETTING = "coa.bot_profile";
constexpr uint32 PROFILE_VERSION = 1;

uint32 MixProfileSeed(uint32 value)
{
    value ^= value >> 16;
    value *= 0x7feb352dU;
    value ^= value >> 15;
    value *= 0x846ca68bU;
    return value ^ (value >> 16);
}

uint8 ProfileValue(uint32& seed, uint8 base)
{
    seed = MixProfileSeed(seed);
    return uint8(std::max(5, std::min(95, int32(base) + int32(seed % 31) - 15)));
}

char const* ArchetypeName(BotArchetype archetype)
{
    switch (archetype)
    {
        case BotArchetype::Quester: return "Quester";
        case BotArchetype::Gatherer: return "Gatherer";
        case BotArchetype::Angler: return "Angler";
        case BotArchetype::Grinder: return "Grinder";
        case BotArchetype::Explorer: return "Explorer";
        default: return "Balanced";
    }
}

char const* IntentName(SoloIntent intent)
{
    switch (intent)
    {
        case SoloIntent::Quest: return "questing";
        case SoloIntent::Gather: return "gathering";
        case SoloIntent::Fish: return "fishing";
        case SoloIntent::Grind: return "grinding";
        case SoloIntent::Explore: return "exploring";
        default: return "none";
    }
}

void SavePersonality(Player* bot, BotPersonality const& profile)
{
    bot->UpdatePlayerSetting(BOT_PROFILE_SETTING, 0, PROFILE_VERSION);
    bot->UpdatePlayerSetting(BOT_PROFILE_SETTING, 1, uint32(profile.archetype));
    bot->UpdatePlayerSetting(BOT_PROFILE_SETTING, 2, profile.questing);
    bot->UpdatePlayerSetting(BOT_PROFILE_SETTING, 3, profile.gathering);
    bot->UpdatePlayerSetting(BOT_PROFILE_SETTING, 4, profile.fishing);
    bot->UpdatePlayerSetting(BOT_PROFILE_SETTING, 5, profile.grinding);
    bot->UpdatePlayerSetting(BOT_PROFILE_SETTING, 6, profile.patience);
    bot->UpdatePlayerSetting(BOT_PROFILE_SETTING, 7, profile.sociability);
    bot->UpdatePlayerSetting(BOT_PROFILE_SETTING, 8, profile.seed);
}

void EnsurePersonality(Player* bot, BotAIState& state)
{
    if (state.hasPersonality)
        return;
    if (bot->GetPlayerSetting(BOT_PROFILE_SETTING, 0).value == PROFILE_VERSION)
    {
        state.personality.archetype = BotArchetype(std::min<uint32>(5, bot->GetPlayerSetting(BOT_PROFILE_SETTING, 1).value));
        state.personality.questing = uint8(bot->GetPlayerSetting(BOT_PROFILE_SETTING, 2).value);
        state.personality.gathering = uint8(bot->GetPlayerSetting(BOT_PROFILE_SETTING, 3).value);
        state.personality.fishing = uint8(bot->GetPlayerSetting(BOT_PROFILE_SETTING, 4).value);
        state.personality.grinding = uint8(bot->GetPlayerSetting(BOT_PROFILE_SETTING, 5).value);
        state.personality.patience = uint8(bot->GetPlayerSetting(BOT_PROFILE_SETTING, 6).value);
        state.personality.sociability = uint8(bot->GetPlayerSetting(BOT_PROFILE_SETTING, 7).value);
        state.personality.seed = bot->GetPlayerSetting(BOT_PROFILE_SETTING, 8).value;
    }
    else
    {
        BotPersonality profile;
        uint32 seed = MixProfileSeed(bot->GetGUID().GetCounter() ^ (uint32(bot->getClass()) << 24));
        profile.seed = seed;
        profile.archetype = BotArchetype(seed % 6);
        uint8 quest = 50, gather = 50, fish = 25, grind = 50;
        switch (profile.archetype)
        {
            case BotArchetype::Quester: quest = 85; grind = 35; break;
            case BotArchetype::Gatherer: gather = 88; quest = 55; grind = 35; break;
            case BotArchetype::Angler: fish = 90; gather = 45; quest = 40; break;
            case BotArchetype::Grinder: grind = 88; quest = 35; gather = 30; break;
            case BotArchetype::Explorer: quest = 70; gather = 65; fish = 45; grind = 30; break;
            default: break;
        }
        profile.questing = ProfileValue(seed, quest);
        profile.gathering = ProfileValue(seed, gather);
        profile.fishing = ProfileValue(seed, fish);
        profile.grinding = ProfileValue(seed, grind);
        profile.patience = ProfileValue(seed, 55);
        profile.sociability = ProfileValue(seed, 45);
        SavePersonality(bot, profile);
        state.personality = profile;
        LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotMgr: assigned {} profile to '{}' (guid {}, seed {}).", ArchetypeName(profile.archetype), bot->GetName(), bot->GetGUID().GetCounter(), profile.seed);
    }
    state.hasPersonality = true;
}

void UpdateSoloIntent(Player* bot, uint32 diff, BotAIState& state)
{
    EnsurePersonality(bot, state);
    if (state.soloIntent != SoloIntent::None && state.soloIntentRemainingMs > diff)
    {
        state.soloIntentRemainingMs -= diff;
        return;
    }
    BotPersonality const& p = state.personality;
    uint32 seed = MixProfileSeed(p.seed ^ ++state.soloIntentGeneration ^ (bot->GetZoneId() * 2654435761U));
    auto score = [&seed](uint8 preference) { seed = MixProfileSeed(seed); return int32(preference) * 10 + int32(seed % 161) - 80; };
    uint8 socialQuesting = uint8(std::min(100U, uint32(p.questing) + p.sociability / 4));
    std::array<std::pair<SoloIntent, int32>, 5> options = {{{ SoloIntent::Quest, score(socialQuesting) }, { SoloIntent::Gather, score(p.gathering) }, { SoloIntent::Fish, score(p.fishing) }, { SoloIntent::Grind, score(p.grinding) }, { SoloIntent::Explore, score(uint8(std::min(100U, (uint32(p.questing) + p.gathering) / 2 + 10))) }}};
    auto chosen = std::max_element(options.begin(), options.end(), [](auto const& left, auto const& right) { return left.second < right.second; });
    state.soloIntent = chosen->first;
    uint32 minMs = sConfigMgr->GetOption<uint32>("CoaBots.Profile.IntentMinMs", 900000);
    uint32 maxMs = std::max(minMs, sConfigMgr->GetOption<uint32>("CoaBots.Profile.IntentMaxMs", 2100000));
    uint32 baseDuration = minMs + (MixProfileSeed(seed) % (maxMs - minMs + 1));
    state.soloIntentRemainingMs = uint32((uint64(baseDuration) * (50 + p.patience)) / 100);
    LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotMgr: '{}' chose solo intent {} for {}ms.", bot->GetName(), IntentName(state.soloIntent), state.soloIntentRemainingMs);
}

// Real, verified (checked by parsing this server's own Spell.dbc byte-for-byte -- SpellName and
// EffectApplyAuraName fields, not recalled from memory) basic 60%-speed racial ground mount for
// each WotLK race. Used only to guarantee every bot owns *something* thematic to ride -- a bot
// that already knows a mount keeps using that (SelectKnownMountSpell always prefers whatever's
// already known), this is strictly a "never own zero mounts" floor, granted through the same
// real Player::learnSpell a trainer purchase or quest reward would call. Actually riding one for
// zone-to-zone travel is a follow-up (see AGENTS.md) -- this alone only guarantees the bot HAS a
// mount to use once that travel logic exists.
uint32 RacialGroundMountSpellFor(uint8 race)
{
    switch (race)
    {
        case RACE_HUMAN:         return 458;   // Brown Horse
        case RACE_ORC:           return 6654;  // Brown Wolf
        case RACE_DWARF:         return 6777;  // Gray Ram
        case RACE_NIGHTELF:      return 10793; // Striped Nightsaber
        case RACE_UNDEAD_PLAYER: return 17462; // Red Skeletal Horse (13819 is the paladin class Warhorse)
        case RACE_TAUREN:        return 18990; // Brown Kodo
        case RACE_GNOME:         return 10873; // Red Mechanostrider
        case RACE_TROLL:         return 8395;  // Emerald Raptor
        case RACE_BLOODELF:      return 34795; // Red Hawkstrider
        case RACE_DRAENEI:       return 34406; // Brown Elekk
        default:                 return 0;
    }
}

// Faction-specific default flying mounts: Golden Gryphon (Alliance) and Tawny Wind Rider (Horde),
// the same two BotProgression::GrantMounts hands out, so this fallback is always one the bot knows.
uint32 DefaultFlyingMountSpellFor(Player const* bot)
{
    return bot->GetTeamId() == TEAM_ALLIANCE ? 32235 : 32243;
}

bool IsMountSpell(SpellInfo const* spellInfo)
{
    return spellInfo && !spellInfo->IsPassive() && spellInfo->HasAura(SPELL_AURA_MOUNTED) &&
        spellInfo->GetMaxDuration() == -1;
}

// Determines if a spell confers flying capability, checking engine flight auras as well as
// Ascension mount wrapper definitions.
bool IsFlyingMountSpell(SpellInfo const* spellInfo)
{
    if (!spellInfo || spellInfo->IsPassive() || spellInfo->GetMaxDuration() != -1)
        return false;

    if (spellInfo->HasAura(SPELL_AURA_FLY) ||
        spellInfo->HasAura(SPELL_AURA_MOD_INCREASE_MOUNTED_FLIGHT_SPEED) ||
        spellInfo->HasAura(SPELL_AURA_MOD_FLIGHT_SPEED_ALWAYS))
        return true;

    auto const& entries = AscensionCollectibles::MountWrappers;
    auto itr = std::lower_bound(entries.begin(), entries.end(), spellInfo->Id,
        [](AscensionCollectibles::MountWrapper const& entry, uint32 id) { return entry.SpellId < id; });
    if (itr != entries.end() && itr->SpellId == spellInfo->Id)
    {
        return (itr->Flying150 != 0 || itr->Flying280 != 0 || itr->Flying310 != 0);
    }

    return false;
}

// Checks whether a Unit (leader or bot) is currently mounted on a flying mount
bool IsUnitOnFlyingMount(Unit const* unit)
{
    if (!unit || !unit->IsMounted())
        return false;

    if (unit->HasAuraType(SPELL_AURA_MOD_INCREASE_MOUNTED_FLIGHT_SPEED) ||
        unit->HasAuraType(SPELL_AURA_FLY) ||
        unit->HasAuraType(SPELL_AURA_MOD_FLIGHT_SPEED_ALWAYS) ||
        unit->IsFlying())
        return true;

    for (AuraEffect const* aura : unit->GetAuraEffectsByType(SPELL_AURA_MOUNTED))
    {
        SpellInfo const* spellInfo = aura->GetSpellInfo();
        if (spellInfo && (spellInfo->HasAura(SPELL_AURA_FLY) ||
            spellInfo->HasAura(SPELL_AURA_MOD_INCREASE_MOUNTED_FLIGHT_SPEED) ||
            spellInfo->HasAura(SPELL_AURA_MOD_FLIGHT_SPEED_ALWAYS)))
            return true;
    }
    return false;
}

// Searches bot's known spells for a matching mount.
// If wantFlying == true, matches ONLY flying mounts.
// If wantFlying == false, matches STRICTLY ground-only mounts (excludes any flying mounts or wrappers with flight forms).
uint32 SelectKnownMountSpell(Player* bot, bool wantFlying = false, std::unordered_set<uint32> const& excluded = {})
{
    for (auto const& [spellId, playerSpell] : bot->GetSpellMap())
    {
        if (!playerSpell || playerSpell->State == PLAYERSPELL_REMOVED || !playerSpell->Active)
            continue;
        if (excluded.count(spellId))
            continue;
        SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(spellId);
        if (!spellInfo || spellInfo->IsPassive() || spellInfo->GetMaxDuration() != -1)
            continue;
        if (!spellInfo->HasAura(SPELL_AURA_MOUNTED))
            continue;

        bool flying = IsFlyingMountSpell(spellInfo);
        if (wantFlying)
        {
            if (flying)
                return spellId;
        }
        else
        {
            // Ground only: strictly exclude flying mounts
            if (!flying)
                return spellId;
        }
    }
    return 0;
}

// Provision mounts and riding through the shared progression path.
void EnsureBotHasMount(Player* bot)
{
    BotProgression::GrantMounts(bot);
}

void ClearActiveFollow(Player* bot);

// Resolves in-progress mount cast for both grouped and solo bots
void ResolvePendingMountCast(Player* bot, BotAIState& /*state*/)
{
    BotMovement::ResolveMountCast(bot);
}

// Synchronizes the bot's mounted state and mount type (ground vs flying) with the group leader.
void TryMatchLeaderMountState(Player* bot, BotAIState& /*state*/)
{
    Group* group = bot->GetGroup();
    if (!group)
        return;

    Player* leader = ObjectAccessor::FindPlayer(group->GetLeaderGUID());
    if (!leader || leader == bot || !leader->IsInWorld() || leader->GetMap() != bot->GetMap())
        return;

    DesiredMountState pref = DesiredMountState::None;
    if (!leader->IsMounted())
    {
        pref = DesiredMountState::PreferUnmounted;
    }
    else
    {
        bool leaderFlying = IsUnitOnFlyingMount(leader);
        pref = leaderFlying ? DesiredMountState::PreferFlying : DesiredMountState::PreferGround;
    }

    BotMovement::SetLeaderMountPreference(bot, pref);
}

// Rough per-role/class stat-fit weighting for ScoreItemForBot -- deliberately not a full
// per-spec stat-priority system (that needs the same kind of dedicated per-class research as
// BotClassRotations.cpp, which doesn't exist yet for most of the 21 custom classes), but enough
// to stop a bot "upgrading" into an item just because its raw ItemLevel is higher while its
// actual stat budget is wasted on stats that class/role never uses (e.g. a caster picking up a
// Strength/Agility weapon, or a Tank picking up a pure-Intellect trinket). Confirmed live: the
// ItemLevel-only version this replaces did exactly that. Base class (not the Ascension 12-32
// classId) is enough here since it's what actually drives armor/weapon proficiency and the
// underlying stock stat pools (Str/Agi/Int/Spirit/Stam) every one of the 21 custom classes still
// inherits.
} // anonymous namespace

namespace BotAI
{
namespace
{
// Which weapons the bot's learned kit can actually use. An Ascension spell may carry
// EquippedItemClass=WEAPON with a subclass mask (Annihilan Strike: one-hand axe/mace/sword/dagger/fist only)
// and SPELL_ATTR3_REQUIRES_OFF_HAND_WEAPON (Twin Slice). Item scoring used to ignore both, so a Slayer
// could take a two-handed polearm and lose its whole weapon kit (training fixture: 686 -> 6800 dmg/s once
// it carried two one-handers). Computed once per learned-spell count per bot.
struct KitWeaponDemand
{
    size_t spellCount = 0;
    std::vector<uint32> melee;  // one subclass mask per spell family that needs a melee weapon
    std::vector<uint32> ranged; // ... that needs a ranged weapon (bow/gun/crossbow/thrown/wand)
    uint32 needsOffHand = 0;    // spell families that require an off-hand weapon
    uint32 needsShield = 0;     // spell families that require an equipped shield (Shieldgore, Pulverize, Ram, ...)
    bool offHandProc = false;   // a learned passive whose native proc only fires on off-hand swings
};

// Passives that no Spell.dbc field marks as off-hand dependent. Templar Zealot's Zealotry (92108) procs only on
// OFF_ATTACK hits (AscensionTemplarEvents.cpp, case 92108); without an off-hand weapon the spec's resource
// loop never starts, and its only weapon-gated active spell (Righteous Upheaval) is too thin a signal.
constexpr uint32 OFFHAND_PROC_PASSIVES[] = { 92108 };

std::mutex s_kitWeaponMutex;
std::unordered_map<ObjectGuid, KitWeaponDemand> s_kitWeapon;

constexpr uint32 KIT_RANGED_SUBCLASSES = (1u << ITEM_SUBCLASS_WEAPON_BOW) | (1u << ITEM_SUBCLASS_WEAPON_GUN) |
    (1u << ITEM_SUBCLASS_WEAPON_CROSSBOW) | (1u << ITEM_SUBCLASS_WEAPON_THROWN) | (1u << ITEM_SUBCLASS_WEAPON_WAND);
constexpr float KIT_WEAPON_POINTS = 25.0f;
constexpr float KIT_SUBCLASS_CAP = 75.0f;
constexpr float KIT_DUAL_WIELD_POINTS = 150.0f;
constexpr float KIT_DUAL_WIELD_ENABLE = 50.0f;
constexpr float KIT_WEAPON_CAP = 200.0f;
constexpr float KIT_SHIELD_POINTS = 100.0f;

KitWeaponDemand GetKitWeaponDemand(Player* bot)
{
    std::lock_guard<std::mutex> lock(s_kitWeaponMutex);
    KitWeaponDemand& demand = s_kitWeapon[bot->GetGUID()];
    if (demand.spellCount == bot->GetSpellMap().size())
        return demand;

    demand = KitWeaponDemand();
    demand.spellCount = bot->GetSpellMap().size();
    std::unordered_set<uint32> families;
    for (uint32 passive : OFFHAND_PROC_PASSIVES)
        if (bot->HasSpell(passive))
            demand.offHandProc = true;
    for (auto const& [spellId, playerSpell] : bot->GetSpellMap())
    {
        if (!playerSpell || playerSpell->State == PLAYERSPELL_REMOVED || !playerSpell->Active)
            continue;
        SpellInfo const* info = sSpellMgr->GetSpellInfo(spellId);
        if (!info || info->IsPassive() || info->EquippedItemSubClassMask <= 0)
            continue;
        // Enchanting recipes name the item they enchant ("Enchant Shield - Minor Stamina", "Enchant 2H Weapon - Minor
        // Impact") through the same equipment fields as a combat ability. Bots learn every profession, so every one of
        // them counted a shield as required and a two-hander as a loss: a Crusader (whose core spells need a two-hander)
        // always kept one-handed maces.
        if (info->HasEffect(SPELL_EFFECT_ENCHANT_ITEM) || info->HasEffect(SPELL_EFFECT_ENCHANT_ITEM_TEMPORARY) ||
            info->HasEffect(SPELL_EFFECT_ENCHANT_HELD_ITEM) || info->HasEffect(SPELL_EFFECT_ENCHANT_ITEM_PRISMATIC))
            continue;
        if (info->EquippedItemClass == ITEM_CLASS_ARMOR && (info->EquippedItemSubClassMask & (1 << ITEM_SUBCLASS_ARMOR_SHIELD)))
        {
            if (families.insert(sSpellMgr->GetFirstSpellInChain(spellId)).second)
                ++demand.needsShield;
            continue;
        }
        if (info->EquippedItemClass != ITEM_CLASS_WEAPON)
            continue;
        if (!families.insert(sSpellMgr->GetFirstSpellInChain(spellId)).second)
            continue;
        uint32 mask = uint32(info->EquippedItemSubClassMask);
        if (mask & ~KIT_RANGED_SUBCLASSES)
            demand.melee.push_back(mask);
        else
            demand.ranged.push_back(mask);
        if (info->HasAttribute(SPELL_ATTR3_REQUIRES_OFF_HAND_WEAPON))
            ++demand.needsOffHand;
    }
    return demand;
}
} // namespace

float WeaponKitFit(Player* bot, ItemTemplate const* proto)
{
    // Evaluates kit weapon fit across all realms (CoA, Reborn, Wildcard)
    if (!bot || !proto || bot->getClass() < 1)
        return 0.0f;
    bool const isShield = proto->Class == ITEM_CLASS_ARMOR && proto->InventoryType == INVTYPE_SHIELD;
    if (proto->Class != ITEM_CLASS_WEAPON && !isShield)
        return 0.0f;

    KitWeaponDemand const demand = GetKitWeaponDemand(bot);
    // A learned spell that requires an equipped shield makes a shield decisive and a two-hander (which blocks the
    // off-hand slot) a loss. Defiance's only such spell, Shieldgore, failed every retry with no shield equipped.
    if (isShield)
        return demand.needsShield ? KIT_SHIELD_POINTS : 0.0f;
    uint32 const bit = 1u << proto->SubClass;
    // Subclass fit: +/-25 per learned spell family that is gated on weapon subclass, bounded so a long
    // kit cannot swamp item level and stats.
    auto subclassFit = [&](std::vector<uint32> const& masks)
    {
        float sum = 0.0f;
        for (uint32 mask : masks)
            sum += (mask & bit) ? KIT_WEAPON_POINTS : -KIT_WEAPON_POINTS;
        return std::max(-KIT_SUBCLASS_CAP, std::min(KIT_SUBCLASS_CAP, sum));
    };
    // A weapon kit with an off-hand-weapon spell is a dual-wield kit: a two-hander forfeits it (decisive), a
    // one-hander or an off-hand weapon enables it. "Weapon kit" = at least three weapon-gated melee spell
    // families: the Felsworn caster spec also learns Twin Slice but has no weapon kit, and its staff must
    // not lose to two daggers (Reaper Soul's single Dirge family sits on a full weapon kit and does count).
    bool const dualKit = demand.offHandProc || (demand.needsOffHand >= 1 && demand.melee.size() >= 3);
    float fit = 0.0f;
    switch (proto->InventoryType)
    {
        case INVTYPE_2HWEAPON:
            fit = subclassFit(demand.melee) - (dualKit ? KIT_DUAL_WIELD_POINTS : 0.0f) - (demand.needsShield ? KIT_SHIELD_POINTS : 0.0f);
            break;
        case INVTYPE_WEAPON:
        case INVTYPE_WEAPONMAINHAND:
            fit = subclassFit(demand.melee) + (dualKit ? KIT_DUAL_WIELD_ENABLE : 0.0f);
            break;
        case INVTYPE_WEAPONOFFHAND:
            fit = dualKit ? KIT_DUAL_WIELD_ENABLE : 0.0f;
            break;
        case INVTYPE_RANGED:
        case INVTYPE_RANGEDRIGHT:
        case INVTYPE_THROWN:
            fit = subclassFit(demand.ranged);
            break;
        default:
            break;
    }
    return std::max(-KIT_WEAPON_CAP, std::min(KIT_WEAPON_CAP, fit));
}

bool KitGearMismatch(Player* bot)
{
    if (!bot || bot->getClass() < 1)
        return false;
    KitWeaponDemand const demand = GetKitWeaponDemand(bot);
    auto satisfied = [&](std::vector<uint32> const& masks, uint8 slot)
    {
        if (masks.empty())
            return true;
        Item* item = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot);
        if (!item || item->GetTemplate()->Class != ITEM_CLASS_WEAPON)
            return false;
        uint32 const bit = 1u << item->GetTemplate()->SubClass;
        for (uint32 mask : masks)
            if (mask & bit)
                return true;
        return false;
    };
    return !satisfied(demand.melee, EQUIPMENT_SLOT_MAINHAND) || !satisfied(demand.ranged, EQUIPMENT_SLOT_RANGED);
}

namespace
{
std::atomic<bool> s_legacyGearScoring{false};
}

void SetLegacyGearScoring(bool legacy)
{
    s_legacyGearScoring.store(legacy, std::memory_order_relaxed);
}

static SpecStatModel const* StatModelFor(Player* bot, BotRole role)
{
    if (s_legacyGearScoring.load(std::memory_order_relaxed))
        return nullptr;
    uint8 const cls = bot->getClass();
    uint32 const spec = bot->GetPlayerSetting("core.ascension_active_spec", 0).value;
    if (SpecStatModel const* model = FindSpecStatModel(cls, spec))
        return model;
    return FindClassStatModel(cls, role == BotRole::Healer || role == BotRole::Support);
}

char const* MainStatName(Player* bot, BotRole role)
{
    SpecStatModel const* model = bot ? StatModelFor(bot, role) : nullptr;
    switch (model ? model->primary : 0)
    {
        case ITEM_MOD_AGILITY: return "Agility";
        case ITEM_MOD_STRENGTH: return "Strength";
        case ITEM_MOD_INTELLECT: return "Intellect";
        case ITEM_MOD_SPIRIT: return "Spirit";
        default: return "class guess";
    }
}

template <typename Visit>
static void ForEachEnchantStat(uint32 enchantId, ItemRandomSuffixEntry const* suffix, uint32 suffixFactor,
    Visit&& visit)
{
    SpellItemEnchantmentEntry const* enchant = sSpellItemEnchantmentStore.LookupEntry(enchantId);
    if (!enchant)
        return;
    for (uint8 effect = 0; effect < MAX_SPELL_ITEM_ENCHANTMENT_EFFECTS; ++effect)
    {
        if (enchant->type[effect] != ITEM_ENCHANTMENT_TYPE_STAT)
            continue;
        uint32 amount = enchant->amount[effect];
        if (!amount && suffix)
            for (uint8 k = 0; k < MAX_ITEM_ENCHANTMENT_EFFECTS; ++k)
                if (suffix->Enchantment[k] == enchantId)
                {
                    amount = suffix->AllocationPct[k] * suffixFactor / 10000;
                    break;
                }
        visit(enchant->spellid[effect], int32(amount));
    }
}

template <typename Visit>
static void ForEachRandomStat(RandomEnchant random, Visit&& visit)
{
    if (random.propertyId > 0)
    {
        ItemRandomPropertiesEntry const* property = sItemRandomPropertiesStore.LookupEntry(uint32(random.propertyId));
        if (property)
            for (uint32 enchantId : property->Enchantment)
                if (enchantId)
                    ForEachEnchantStat(enchantId, nullptr, 0, visit);
    }
    else if (random.propertyId < 0)
    {
        if (ItemRandomSuffixEntry const* suffix = sItemRandomSuffixStore.LookupEntry(uint32(-random.propertyId)))
            for (uint32 enchantId : suffix->Enchantment)
                if (enchantId)
                    ForEachEnchantStat(enchantId, suffix, random.suffixFactor, visit);
    }
}

RandomEnchant RandomEnchantOf(Item const* item)
{
    if (!item)
        return {};
    return { item->GetItemRandomPropertyId(), item->GetItemSuffixFactor() };
}

float ScoreItemInstance(Player* bot, Item const* item, BotRole role)
{
    ItemTemplate const* proto = BotGear::Effective(item);
    return proto ? ScoreItemForBot(bot, proto, role, RandomEnchantOf(item)) : 0.0f;
}

float ScoreItemForBot(Player* bot, ItemTemplate const* proto, BotRole role, RandomEnchant random)
{
    uint8 cls = bot->getClass();

    bool isCasterDps = (cls == CLASS_MAGE || cls == CLASS_WARLOCK || cls == CLASS_PRIEST ||
                        cls == 13 /* Witch Doctor */ || cls == 20 /* Bloodmage */ ||
                        cls == 22 /* Chronomancer */ || cls == 23 /* Necromancer */ ||
                        cls == 24 /* Pyromancer */ || cls == 25 /* Cultist */ ||
                        cls == 26 /* Starcaller */);
    bool isAgiDps = (cls == CLASS_HUNTER || cls == CLASS_ROGUE || cls == CLASS_DRUID || cls == CLASS_SHAMAN ||
                     cls == 14 /* Felsworn */ || cls == 15 /* Witch Hunter */ ||
                     cls == 16 /* Stormbringer */ || cls == 21 /* Ranger */ ||
                     cls == 28 /* Tinker */ || cls == 29 /* Venomancer */ ||
                     cls == 30 /* Primalist */);
    bool isStrDps = (cls == CLASS_WARRIOR || cls == CLASS_PALADIN || cls == CLASS_DEATH_KNIGHT ||
                     cls == 12 /* Barbarian */ || cls == 17 /* Xoroth */ ||
                     cls == 18 /* Guardian */ || cls == 19 /* Templar */ ||
                     cls == 31 /* Runemaster */ || cls == 32 /* Reaper */);

    bool wantsInt = role == BotRole::Healer || role == BotRole::Support || (role == BotRole::Dps && isCasterDps);
    bool wantsAgility = role == BotRole::Dps && isAgiDps;
    bool wantsStrength = (role == BotRole::Tank) || (role == BotRole::Dps && isStrDps);
    bool wantsSpirit = role == BotRole::Healer;
    bool wantsTankStats = role == BotRole::Tank;
    bool wantsDpsRatings = role == BotRole::Dps;
    bool wantsHealPower = role == BotRole::Healer || role == BotRole::Support;

    // The class-only guesses above get Reaper / Primalist / Runemaster mixed up and cannot tell the specs of one class apart
    // (Sanguine and Artificer scale with Spirit, Accursed and Zealot with Agility, Stormbringer with Intellect, Sun Cleric damage
    // specs were not listed at all). When the active specialization is known, its Sidekick stat model decides.
    SpecStatModel const* model = StatModelFor(bot, role);
    auto statWeight = [&](uint8 stat, float fallback) -> float
    {
        if (!model)
            return fallback;
        if (model->primary == stat)
            return 1.0f;
        if (model->secondary == stat)
            return 0.55f;
        return 0.0f;
    };
    if (model && role == BotRole::Support && (model->usesAttackPower || model->usesSpellPower))
        wantsDpsRatings = true;

    // Effective (quality-adjusted) item level as the base score -- still the floor, same as
    // before, just no longer the *only* signal: a stat-appropriate rare can now outscore a
    // stat-inappropriate epic of similar ilvl instead of always losing on raw ItemLevel alone.
    float score = proto->GetItemLevelIncludingQuality(bot->GetLevel());
    auto addStat = [&](uint32 statType, int32 value)
    {
        if (!value)
            return;

        float weight = 0.0f;
        switch (statType)
        {
            case ITEM_MOD_STAMINA:             weight = wantsTankStats ? 1.0f : 0.3f; break;
            case ITEM_MOD_INTELLECT:           weight = statWeight(5, wantsInt ? 1.0f : 0.0f); break;
            case ITEM_MOD_SPIRIT:              weight = model ? std::max(statWeight(6, 0.0f), wantsSpirit ? 0.5f : 0.0f) : (wantsSpirit ? 0.8f : 0.0f); break;
            case ITEM_MOD_STRENGTH:            weight = statWeight(4, wantsStrength ? 1.0f : 0.0f); break;
            case ITEM_MOD_AGILITY:             weight = statWeight(3, wantsAgility ? 1.0f : 0.0f); break;
            case ITEM_MOD_DEFENSE_SKILL_RATING:
            case ITEM_MOD_DODGE_RATING:
            case ITEM_MOD_PARRY_RATING:
            case ITEM_MOD_BLOCK_RATING:         weight = wantsTankStats ? 0.6f : 0.0f; break;
            case ITEM_MOD_HIT_RATING:
            case ITEM_MOD_CRIT_RATING:
            case ITEM_MOD_HASTE_RATING:         weight = wantsDpsRatings ? 0.4f : 0.0f; break;
            case ITEM_MOD_ATTACK_POWER:         weight = wantsDpsRatings ? ((!model || model->usesAttackPower) ? 0.4f : 0.0f) : 0.0f; break;
            case ITEM_MOD_SPELL_POWER:          weight = model ? ((wantsHealPower || model->usesSpellPower) ? 0.4f : 0.0f) : ((wantsHealPower || wantsInt) ? 0.4f : 0.0f); break;
            case ITEM_MOD_MANA_REGENERATION:    weight = wantsHealPower ? 0.4f : 0.0f; break;
            default: break;
        }
        score += float(value) * weight;
    };
    for (uint32 i = 0; i < MAX_ITEM_PROTO_STATS; ++i)
        addStat(proto->ItemStat[i].ItemStatType, proto->ItemStat[i].ItemStatValue);
    ForEachRandomStat(random, addStat);
    return score + WeaponKitFit(bot, proto);
}

static uint8 PairedEquipSlot(uint8 slot)
{
    switch (slot)
    {
        case EQUIPMENT_SLOT_FINGER1: return EQUIPMENT_SLOT_FINGER2;
        case EQUIPMENT_SLOT_FINGER2: return EQUIPMENT_SLOT_FINGER1;
        case EQUIPMENT_SLOT_TRINKET1: return EQUIPMENT_SLOT_TRINKET2;
        case EQUIPMENT_SLOT_TRINKET2: return EQUIPMENT_SLOT_TRINKET1;
        default: return NULL_SLOT;
    }
}

static float UpgradeScore(Player* bot, ItemTemplate const* proto, BotRole role, RandomEnchant random = {})
{
    return ScoreItemForBot(bot, proto, role, random) + BotGear::PowerScore(bot, proto);
}

static float WornUpgradeScore(Player* bot, Item const* item, BotRole role)
{
    ItemTemplate const* proto = BotGear::Effective(item);
    return ScoreItemForBot(bot, proto, role, RandomEnchantOf(item)) + BotGear::PowerScore(bot, proto);
}

static bool CanWearSoon(Player* bot, ItemTemplate const* proto)
{
    if (!sBotMgr->MatchesGearPreference(bot, proto->ItemId))
        return false;
    uint16 dest = 0;
    InventoryResult const equip = bot->CanEquipNewItem(NULL_SLOT, dest, proto->ItemId, true);
    if (equip == EQUIP_ERR_OK)
        return true;
    return equip == EQUIP_ERR_CANT_EQUIP_LEVEL_I && BotGear::ProficientIgnoringLevel(bot, proto);
}

static bool SetVerdict(LootVerdict* verdict, char const* reason, bool upgrade)
{
    if (verdict)
        verdict->reason = reason;
    return upgrade;
}

static bool WearableVerdict(Player* bot, ItemTemplate const* proto, LootVerdict* verdict)
{
    if (CanWearSoon(bot, proto))
        return SetVerdict(verdict, "upgrade", true);
    return SetVerdict(verdict, "wrong armor or weapon type", false);
}

bool IsLootUpgrade(Player* bot, ItemTemplate const* proto, LootVerdict* verdict, RandomEnchant random)
{
    if (!bot || !proto)
        return SetVerdict(verdict, "unknown item", false);
    if (proto->Class != ITEM_CLASS_ARMOR && proto->Class != ITEM_CLASS_WEAPON)
        return SetVerdict(verdict, "not armor or a weapon", false);
    if (BotAI::IsProfessionTool(proto))
        return SetVerdict(verdict, "profession tool", false);
    if (!BotGear::Wearable(bot, proto, sBotMgr->LootNeedLevelsAhead()))
    {
        if (proto->RequiredLevel > bot->GetLevel() + sBotMgr->LootNeedLevelsAhead())
            return SetVerdict(verdict, "required level too far above the bot", false);
        if (!BotGear::ProficientIgnoringLevel(bot, proto))
            return SetVerdict(verdict, "its class, race or proficiency cannot use it", false);
        return SetVerdict(verdict, "poor quality or the other content's power", false);
    }

    uint8 const eslot = bot->FindEquipSlot(proto, NULL_SLOT, true);
    if (eslot == NULL_SLOT)
        return SetVerdict(verdict, "no equipment slot", false);

    BotRole const role = BotAI::GetRole(bot->GetGUID());
    auto const state = states.find(bot->GetGUID());
    uint32 const lockMask = state != states.end() ? state->second.manualEquipLockMask : 0;
    float const newScore = UpgradeScore(bot, proto, role, random);
    if (verdict)
        verdict->score = newScore;
    bool anyOpen = false;
    for (uint8 slot : { eslot, PairedEquipSlot(eslot) })
    {
        if (slot == NULL_SLOT || (slot < 32 && (lockMask & (1u << slot))))
            continue;
        anyOpen = true;
        Item* const wornItem = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot);
        ItemTemplate const* worn = BotGear::Effective(wornItem);
        if (!worn || !BotGear::Wearable(bot, worn, 0))
        {
            if (verdict)
                verdict->worn = 0.0f;
            return WearableVerdict(bot, proto, verdict);
        }
        float const wornScore = WornUpgradeScore(bot, wornItem, role);
        if (verdict)
            verdict->worn = wornScore;
        if (BotGearPolicy::BeatsWorn(newScore, wornScore))
            return WearableVerdict(bot, proto, verdict);
    }
    if (!anyOpen)
        return SetVerdict(verdict, "slot locked by the commander", false);
    if (!BotGearPolicy::BeatsWorn(newScore, 0.0f))
        return SetVerdict(verdict, "none of its stats count for this bot", false);
    return SetVerdict(verdict, "not 5% better than what it wears", false);
}

static uint8 UpgradeGroup(uint8 slot)
{
    uint8 const pair = PairedEquipSlot(slot);
    return pair != NULL_SLOT && pair < slot ? pair : slot;
}

static unsigned UpgradeCapacity(uint8 slot)
{
    return BotGearPolicy::HeldUpgradeCapacity(PairedEquipSlot(slot) != NULL_SLOT);
}

static std::vector<BotGearPolicy::HeldUpgrade> HeldUpgrades(Player* bot)
{
    std::vector<BotGearPolicy::HeldUpgrade> held;
    BotRole const role = BotAI::GetRole(bot->GetGUID());
    auto consider = [&](Item* item)
    {
        if (!item || BotGear::Archived(item))
            return;
        ItemTemplate const* proto = BotGear::Effective(item);
        if (!IsLootUpgrade(bot, proto, nullptr, RandomEnchantOf(item)))
            return;
        uint8 const slot = bot->FindEquipSlot(proto, NULL_SLOT, true);
        held.push_back({ UpgradeGroup(slot), UpgradeCapacity(slot), WornUpgradeScore(bot, item, role),
            item->GetGUID().GetCounter() });
    };
    for (uint8 slot = INVENTORY_SLOT_ITEM_START; slot < INVENTORY_SLOT_ITEM_END; ++slot)
        consider(bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot));
    for (uint8 bag = INVENTORY_SLOT_BAG_START; bag < INVENTORY_SLOT_BAG_END; ++bag)
        if (Bag* pBag = bot->GetBagByPos(bag))
            for (uint32 j = 0; j < pBag->GetBagSize(); ++j)
                consider(pBag->GetItemByPos(j));
    return held;
}

KeptUpgradeSet KeptUpgrades(Player* bot)
{
    if (!bot)
        return {};
    std::vector<std::uint64_t> const kept = BotGearPolicy::KeptUpgrades(HeldUpgrades(bot));
    return KeptUpgradeSet(kept.begin(), kept.end());
}

bool IsKeptUpgrade(KeptUpgradeSet const& kept, Item const* item)
{
    return item && kept.count(item->GetGUID().GetCounter());
}

bool IsWantedUpgrade(Player* bot, ItemTemplate const* proto, LootVerdict* verdict, RandomEnchant random)
{
    if (!IsLootUpgrade(bot, proto, verdict, random))
        return false;
    uint8 const slot = bot->FindEquipSlot(proto, NULL_SLOT, true);
    if (BotGearPolicy::OutranksHeld(HeldUpgrades(bot), UpgradeGroup(slot), UpgradeCapacity(slot),
        UpgradeScore(bot, proto, BotAI::GetRole(bot->GetGUID()), random)))
        return true;
    return SetVerdict(verdict, "already saving a better upgrade for that slot", false);
}
} // namespace BotAI

namespace
{
using BotAI::ScoreItemForBot;

// Periodic, throttled bag scan for a gear upgrade -- same shape as TryMaintainBuff. Reuses the
// real engine's own authoritative "can this class/race actually equip this" check
// (Player::CanEquipItem, the same one WorldSession::HandleAutoEquipItemOpcode itself calls --
// covers armor-type proficiency, weapon-type proficiency, level requirement, everything -- so an
// item the bot's class/spec genuinely can't wear, wrong armor or weapon type included, never
// gets this far) and Player::FindEquipSlot (the same real method that picks the correct slot for
// a two-hander, a ring, a trinket, an off-hand item, etc). ScoreItemForBot above decides whether
// a legal candidate is actually worth swapping to.
void TryUpgradeGearOnce(Player* bot, BotRole role)
{
    auto considerItem = [&](Item* item) -> bool
    {
        if (!item)
            return false;
        ItemTemplate const* proto = BotGear::Effective(item);
        if (!BotGear::Wearable(bot, proto, 0))
            return false;

        // Profession tools stay tools. CoA makes several of them scaling heirloom weapons, so on raw
        // score a Mining Pick beats a levelling bot's real weapon -- confirmed live, a level 17 bot
        // swapped its weapon for its pick. Fishing poles are equipped by the fishing code itself.
        if (BotAI::IsProfessionTool(proto))
            return false;
        if (!sBotMgr->MatchesGearPreference(bot, item->GetEntry()))
            return false;

        uint8 eslot = bot->FindEquipSlot(proto, NULL_SLOT, true);
        if (eslot == NULL_SLOT)
            return false;

        // A commander-chosen piece (or an emptied slot) stays put until UNLOCK or relog.
        uint32 const lockMask = states[bot->GetGUID()].manualEquipLockMask;
        auto locked = [lockMask](uint8 slot) { return slot < 32 && (lockMask & (1u << slot)); };
        auto wornScore = [&](uint8 slot) -> float
        {
            Item* const wornItem = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot);
            ItemTemplate const* worn = BotGear::Effective(wornItem);
            if (!worn || !BotGear::Wearable(bot, worn, 0))
                return 0.0f;
            return ScoreItemForBot(bot, worn, role, BotAI::RandomEnchantOf(wornItem)) + BotGear::PowerScore(bot, worn);
        };
        // With both rings (or trinkets) worn FindEquipSlot always names the first slot. Replace the weaker one, as
        // IsLootUpgrade judges it, or a saved ring that only beats the second one stays in the bags for good.
        uint8 const pair = BotAI::PairedEquipSlot(eslot);
        if (pair != NULL_SLOT && !locked(pair) && (locked(eslot) || wornScore(pair) < wornScore(eslot)))
            eslot = pair;
        if (locked(eslot))
            return false;

        Item* current = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, eslot);
        float newScore = BotAI::ScoreItemInstance(bot, item, role) + BotGear::PowerScore(bot, proto);
        if (current)
        {
            // Small margin, not a strict ">" -- avoids swapping back and forth every scan
            // between two items that score within noise of each other.
            if (BotGear::Wearable(bot, BotGear::Effective(current), 0) && newScore <= wornScore(eslot) * 1.05f)
                return false;
        }

        uint16 dest = uint16(eslot) | (uint16(INVENTORY_SLOT_BAG_0) << 8);
        if (bot->CanEquipItem(NULL_SLOT, dest, item, true) != EQUIP_ERR_OK)
            return false; // class/race/level can't actually use this one

        float const replacedScore = current ? wornScore(eslot) : 0.0f;
        bot->SwapItem(item->GetPos(), dest);
        LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotAI: bot '{}' equipped '{}' (score {:.0f}) over slot {} (was score {:.0f}).",
            bot->GetName(), proto->Name1, newScore, uint32(eslot), replacedScore);
        return true;
    };

    for (uint8 slot = INVENTORY_SLOT_ITEM_START; slot < INVENTORY_SLOT_ITEM_END; ++slot)
        if (considerItem(bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot)))
            return; // one upgrade per scan is plenty -- avoids repeated bag-order churn same tick

    for (uint8 bag = INVENTORY_SLOT_BAG_START; bag < INVENTORY_SLOT_BAG_END; ++bag)
    {
        Bag* pBag = bot->GetBagByPos(bag);
        if (!pBag)
            continue;
        for (uint32 j = 0; j < pBag->GetBagSize(); ++j)
            if (considerItem(pBag->GetItemByPos(j)))
                return;
    }
}

// Shrinking-radius nearest-in-range search for a nearby repair vendor.
class RepairNpcCheck
{
public:
    RepairNpcCheck(Player* bot, float range) : _bot(bot), _range(range) { }
    bool operator()(Creature* creature)
    {
        if (!creature->IsAlive() || !creature->IsArmorer())
            return false;
        if (!_bot->IsWithinDistInMap(creature, _range))
            return false;
        _range = _bot->GetDistance(creature);
        return true;
    }

private:
    Player* _bot;
    float _range;
};

// Same idea, but for a generic item vendor (may or may not be the same NPC as above).
class VendorNpcCheck
{
public:
    VendorNpcCheck(Player* bot, float range) : _bot(bot), _range(range) { }
    bool operator()(Creature* creature)
    {
        if (!creature->IsAlive() || !creature->IsVendor())
            return false;
        if (!_bot->IsWithinDistInMap(creature, _range))
            return false;
        _range = _bot->GetDistance(creature);
        return true;
    }

private:
    Player* _bot;
    float _range;
};

// Opportunistic gear repair and bag-clutter cleanup -- part of TryMaintainProgression's
// throttled bundle, so this only runs once every PROGRESSION_CHECK_INTERVAL_MS. Neither half
// paths the bot anywhere: both only act when the right NPC is already within
// VENDOR_SEARCH_RADIUS, i.e. the bot happens to be standing at a quest hub or town it was
// already going to visit anyway. Real engine calls throughout (Player::DurabilityRepairAll,
// Player::ModifyMoney, Player::DestroyItem) -- same "call the real thing" pattern as the rest
// of this module.
// Shared by TryMaintainEquipment (acting when a repair NPC happens to be near) and the ambient
// layer's Repair errand (walking to one), so both agree on what "needs repair" means.
bool HasGearBelowRepairThreshold(Player* bot)
{
    for (uint8 slot = EQUIPMENT_SLOT_START; slot < EQUIPMENT_SLOT_END; ++slot)
    {
        Item* item = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot);
        if (!item)
            continue;
        uint32 maxDurability = item->GetUInt32Value(ITEM_FIELD_MAXDURABILITY);
        if (maxDurability && item->GetUInt32Value(ITEM_FIELD_DURABILITY) * 100 < maxDurability * DURABILITY_REPAIR_THRESHOLD_PCT)
            return true;
    }
    return false;
}

// True when this group contains at least one online, non-bot player. The relaxed "sell when a
// vendor is already within 20 yards" gate is only for companions travelling with a person, not
// for a pack of ungrouped or bot-only party members.
bool GroupedWithRealPlayer(Player* bot)
{
    Group* group = bot->GetGroup();
    if (!group)
        return false;
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->GetSource();
        if (!member || member == bot || !member->GetSession())
            continue;
        if (!BotMgr::IsBotAccountId(member->GetSession()->GetAccountId()))
            return true;
    }
    return false;
}

bool CanSweepInventory(Player const* bot)
{
    return bot && bot->IsAlive() && bot->IsInWorld()
        && !bot->IsInCombat()
        && !bot->IsBeingTeleported()
        && !bot->GetTradeData()
        && bot->GetLootGUID().IsEmpty();
}

// True grey vendor trash, OR gear this bot could equip but has already been superseded in that
// exact slot -- the same "is this an upgrade" comparison TryUpgradeGearOnce makes, just answering
// the opposite question. Shared by HasSellableJunk (the ambient "go find a vendor" signal) and
// TryMaintainEquipment's actual clearing pass, so the two can never disagree about what counts.
// Never touches quest items, trade goods, profession tools, bags, consumables, or archived gear.
// Blue (or whatever CoaBots.Inventory.KeepQuality is set to) and better superseded gear is kept
// unless the bags are down to BAG_CLEANUP_FREE_SLOT_THRESHOLD free slots or fewer.
bool IsClutterItem(Player* bot, Item const* item, BotRole role, BotAI::KeptUpgradeSet const& kept)
{
    if (!item || BotGear::Archived(item))
        return false;
    ItemTemplate const* proto = item->GetTemplate();
    if (!proto)
        return false;

    if (proto->Class == ITEM_CLASS_QUEST || proto->StartQuest || proto->Bonding == BIND_QUEST_ITEM ||
        proto->Bonding == BIND_QUEST_ITEM1 || bot->HasQuestForItem(proto->ItemId, 0, true))
        return false;
    uint32 orderItem = 0; // a gather order's own item is never junk, whatever its class
    if (sBotMgr->GetGatherOrderItem(bot->GetGUID(), &orderItem) && orderItem == proto->ItemId)
        return false;
    if (BotEconomy::IsReservedItem(bot, item))
        return false;
    if (proto->Class == ITEM_CLASS_TRADE_GOODS || proto->Class == ITEM_CLASS_CONTAINER ||
        proto->Class == ITEM_CLASS_CONSUMABLE || BotAI::IsProfessionTool(proto))
        return false;

    if (proto->Quality == ITEM_QUALITY_POOR && proto->SellPrice > 0)
        return true;

    if (proto->Class != ITEM_CLASS_ARMOR && proto->Class != ITEM_CLASS_WEAPON)
        return false;
    proto = BotGear::Effective(item);
    if (BotAI::IsLootUpgrade(bot, proto, nullptr, BotAI::RandomEnchantOf(item)))
    {
        if (BotAI::IsKeptUpgrade(kept, item))
            return false; // the best upgrade saved for its slot, held until the bot can wear it
    }
    else
    {
        uint8 eslot = bot->FindEquipSlot(proto, NULL_SLOT, true);
        if (eslot == NULL_SLOT)
            return false; // not something this bot could even wear -- not "old gear", just irrelevant

        Item* current = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, eslot);
        if (!current)
            return false; // would fill a currently-empty slot -- not obsolete

        // Same 5% margin as TryUpgradeGearOnce, inverted: anything that wouldn't even count as an
        // upgrade there is dead weight here.
        float const wornScore = BotAI::ScoreItemInstance(bot, current, role);
        if (BotAI::ScoreItemInstance(bot, item, role) > wornScore * 1.05f)
            return false;
    }

    uint32 const keepQuality = sBotMgr->InventoryKeepQuality();
    if (proto->Quality >= keepQuality && bot->GetFreeInventorySpace() > BAG_CLEANUP_FREE_SLOT_THRESHOLD)
        return false;
    return true;
}

// The ambient Vendor errand only makes sense when a vendor can actually help: this module only
// ever sells grey items and superseded gear, so bags full of anything else would send the bot to
// a vendor forever.
bool HasSellableJunk(Player* bot, BotRole role)
{
    BotAI::KeptUpgradeSet const kept = BotAI::KeptUpgrades(bot);
    for (uint8 slot = INVENTORY_SLOT_ITEM_START; slot < INVENTORY_SLOT_ITEM_END; ++slot)
        if (IsClutterItem(bot, bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot), role, kept))
            return true;

    for (uint8 bag = INVENTORY_SLOT_BAG_START; bag < INVENTORY_SLOT_BAG_END; ++bag)
    {
        Bag* pBag = bot->GetBagByPos(bag);
        if (!pBag)
            continue;
        for (uint32 j = 0; j < pBag->GetBagSize(); ++j)
            if (IsClutterItem(bot, pBag->GetItemByPos(j), role, kept))
                return true;
    }
    return false;
}

// force skips the "only bother once nearly full" opportunistic gate below -- for a caller that
// needs bag space right now (a guild task about to start, TakeAllLoot finding zero room, or a
// player telling the bot to clean its bags). The *destroy-with-no-vendor* safety gate further
// down stays in effect when allowDestroy is true: force never makes this throw away items it
// wouldn't otherwise have thrown away, it only makes it check sooner. allowDestroy is false
// for the command and the "leader opened a vendor" hook, so those paths never destroy in the field.
// Grouped bots travelling with a real player also skip the nearly-full gate when a vendor is
// already within VENDOR_SEARCH_RADIUS (CoaBots.Inventory.SellWhenNearVendor).
BotAI::InventorySweepResult TryMaintainEquipment(Player* bot, BotRole role, bool force, bool allowDestroy = true)
{
    BotAI::InventorySweepResult result;

    if (HasGearBelowRepairThreshold(bot))
    {
        Creature* repairNpc = nullptr;
        RepairNpcCheck repairCheck(bot, VENDOR_SEARCH_RADIUS);
        Acore::CreatureLastSearcher<RepairNpcCheck> repairSearcher(bot, repairNpc, repairCheck);
        Cell::VisitObjects(bot, repairSearcher, VENDOR_SEARCH_RADIUS);

        if (repairNpc)
        {
            uint32 cost = bot->DurabilityRepairAll(true, 1.0f, false);
            // Whatever the paid repair left undone is mended without a charge. On this server the paid path returned 0
            // copper and mended nothing, even for bots holding plenty of gold (the cost lookup finds no entry for these
            // items), so gear stayed broken -- a third of the gear of the level 15-25 bots was at 0 durability -- the bots
            // died more, and walked to a repairer again every minute instead of questing.
            bool credit = false;
            if (HasGearBelowRepairThreshold(bot))
            {
                bot->DurabilityRepairAll(false, 1.0f, false);
                credit = true;
            }
            LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotAI: bot '{}' repaired gear at '{}' for {} copper{}.",
                bot->GetName(), repairNpc->GetName(), cost, credit ? " (the rest free)" : "");
        }
    }

    // Selling and destroying stay out of combat, trades, teleports, and open loot windows.
    // Repair above is unchanged: it still runs when an armorer is already in range.
    if (!CanSweepInventory(bot))
        return result;

    Creature* vendorNpc = nullptr;
    VendorNpcCheck vendorCheck(bot, VENDOR_SEARCH_RADIUS);
    Acore::CreatureLastSearcher<VendorNpcCheck> vendorSearcher(bot, vendorNpc, vendorCheck);
    Cell::VisitObjects(bot, vendorSearcher, VENDOR_SEARCH_RADIUS);

    bool skipNearlyFullGate = force;
    if (!skipNearlyFullGate && vendorNpc && sBotMgr->InventorySellWhenNearVendor() && GroupedWithRealPlayer(bot))
        skipNearlyFullGate = true;
    if (!skipNearlyFullGate && bot->GetFreeInventorySpace() > BAG_CLEANUP_FREE_SLOT_THRESHOLD)
        return result;

    // No vendor nearby: only force clutter out as a last resort once bags are truly full --
    // otherwise leave it for a later scan that might catch a vendor instead. The command and
    // the vendor-open hook set allowDestroy to false so they never take this branch.
    if (!vendorNpc && (!allowDestroy || bot->GetFreeInventorySpace() > 0))
        return result;

    BotAI::KeptUpgradeSet const kept = BotAI::KeptUpgrades(bot);
    auto clearIfJunk = [&](Item* item) -> bool
    {
        if (!IsClutterItem(bot, item, role, kept))
            return false;
        ItemTemplate const* proto = item->GetTemplate();
        if (item->IsNotEmptyBag() || item->IsRefundable() || bot->GetLootGUID() == item->GetGUID())
            return false;

        if (vendorNpc)
        {
            // Honor OnPlayerCanSellItem: if another module (or the core) refuses the sale, leave
            // the stack alone rather than destroying it for no gold.
            if (proto->SellPrice <= 0 || !sScriptMgr->OnPlayerCanSellItem(bot, item, vendorNpc))
                return false;
            uint32 money = proto->SellPrice * item->GetCount();
            bot->ModifyMoney(money);
            result.copperEarned += money;
            bot->DestroyItem(item->GetBagSlot(), item->GetSlot(), true);
            ++result.stacksSold;
            return true;
        }

        bot->DestroyItem(item->GetBagSlot(), item->GetSlot(), true);
        ++result.stacksDestroyed;
        return true;
    };

    for (uint8 slot = INVENTORY_SLOT_ITEM_START; slot < INVENTORY_SLOT_ITEM_END; ++slot)
        clearIfJunk(bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot));

    for (uint8 bag = INVENTORY_SLOT_BAG_START; bag < INVENTORY_SLOT_BAG_END; ++bag)
    {
        Bag* pBag = bot->GetBagByPos(bag);
        if (!pBag)
            continue;
        for (uint32 j = 0; j < pBag->GetBagSize(); ++j)
            clearIfJunk(pBag->GetItemByPos(j));
    }

    if (result.stacksSold || result.stacksDestroyed)
    {
        if (vendorNpc)
            LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotAI: bot '{}' sold {} junk item stack(s) to '{}' for {} copper.",
                bot->GetName(), result.stacksSold, vendorNpc->GetName(), result.copperEarned);
        else
            LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotAI: bot '{}' destroyed {} junk item stack(s) (bags full, no vendor nearby).",
                bot->GetName(), result.stacksDestroyed);
    }
    return result;
}

// Confirmed live -- explicit user pushback on the original design: auto-signing the moment a
// bot is merely in the leader's group meant *every* bot that ever joins the party ends up
// bound to the leader's guild, with no way to bring a bot along without also committing it to
// membership. A real second player has to be individually asked ("Request Signature") before
// their client even offers them the choice; a bot should need the exact same explicit ask, not
// group membership alone. Requires one small core hook (PLAYERHOOK_ON_PETITION_OFFERED, fired
// from WorldSession::HandleOfferPetitionOpcode -- the real "Request Signature" action) since
// nothing else exposes "this specific player was just asked" as a signal a module can react to.
std::unordered_map<ObjectGuid, std::unordered_set<ObjectGuid>> requestedPetitionSignatures;

class coa_bot_petition_offer_script : public PlayerScript
{
public:
    coa_bot_petition_offer_script() : PlayerScript("coa_bot_petition_offer_script", { PLAYERHOOK_ON_PETITION_OFFERED }) { }

    void OnPetitionOffered(Player* player, ObjectGuid petitionGuid) override
    {
        if (sBotMgr->BotsEnabled() && sBotMgr->FindBotPlayer(player->GetGUID().GetCounter()))
            requestedPetitionSignatures[petitionGuid].insert(player->GetGUID());
    }
};

// Lets a solo player -- whose only "friends" available to sign a guild charter are their own
// bots -- actually found a guild through the normal charter/petition flow instead of being
// stuck with zero real players to ask. No new opcode needed for the sign itself: PetitionMgr
// already exposes everything read-only (GetPetitionByOwnerWithType, GetSignature), and signing
// is the same "build a minimal real packet, call the real handler" trick as everything else in
// this module (WorldSession::HandlePetitionSignOpcode does the actual DB insert + PetitionMgr
// bookkeeping). Only signs once the leader has actually clicked "Request Signature" on this
// specific bot (see coa_bot_petition_offer_script above) -- not merely because the bot is in
// the leader's group.
void TryAutoSignLeaderPetition(Player* bot)
{
    Group* group = bot->GetGroup();
    if (!group)
        return;

    Player* leader = ObjectAccessor::FindPlayer(group->GetLeaderGUID());
    if (!leader || leader == bot)
        return;

    Petition const* petition = sPetitionMgr->GetPetitionByOwnerWithType(leader->GetGUID(), GUILD_CHARTER_TYPE);
    if (!petition)
        return;

    auto requestedItr = requestedPetitionSignatures.find(petition->petitionGuid);
    if (requestedItr == requestedPetitionSignatures.end() || !requestedItr->second.count(bot->GetGUID()))
        return; // leader hasn't asked this specific bot to sign yet

    if (Signatures const* signatures = sPetitionMgr->GetSignature(petition->petitionGuid))
        if (signatures->signatureMap.count(bot->GetGUID()))
            return; // already signed

    // Confirmed live, twice now: bots kept re-attempting this every progression-check tick
    // forever, with `petition_sign` staying completely empty in the DB the whole time.
    // HandlePetitionSignOpcode is a void function that silently no-ops on several guards with
    // zero server-side trace, so the "signed" log line here used to report success it never
    // verified. The first round's fix (clearing a stale GetGuildIdInvited()) did NOT resolve
    // it -- confirmed by the failure log still firing every time after that fix shipped -- so
    // every other guard in that function's GUILD_CHARTER_TYPE branch is dumped here in full
    // before the call, since guessing again without evidence isn't productive. Team mismatch,
    // guild membership, and a stale invite have all already been ruled out via direct DB/RA
    // checks; this will catch whatever's actually left (trial-restriction misfire, a team-cache
    // miss, an already-at-max signature count, or the same-account "already signed" rule if two
    // bots share a bot-hosting account).
    if (bot->GetGuildIdInvited())
        bot->SetGuildIdInvited(0);
    if (uint32 guildId = bot->GetGuildId())
    {
        LOG_ERROR(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotAI: bot '{}' can't sign '{}'s guild charter -- already in guild {}.",
            bot->GetName(), leader->GetName(), guildId);
        return;
    }

    WorldPacket signPacket;
    signPacket << petition->petitionGuid;
    signPacket << uint8(0);
    bot->GetSession()->HandlePetitionSignOpcode(signPacket);

    // Verify it actually landed instead of trusting the void call.
    bool actuallySigned = false;
    uint32 signCount = 0;
    bool alreadySignedByAccount = false;
    if (Signatures const* signedNow = sPetitionMgr->GetSignature(petition->petitionGuid))
    {
        actuallySigned = signedNow->signatureMap.count(bot->GetGUID()) != 0;
        signCount = uint32(signedNow->signatureMap.size());
        for (auto const& [signerGuid, accountId] : signedNow->signatureMap)
            if (accountId == bot->GetSession()->GetAccountId())
                alreadySignedByAccount = true;
    }

    if (actuallySigned)
    {
        LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotAI: bot '{}' signed '{}'s guild charter for '{}'.",
            bot->GetName(), leader->GetName(), petition->petitionName);
        return;
    }

    // Confirmed by design, not a bug: HandlePetitionSignOpcode's one-signature-per-account rule
    // exists to stop a real player padding a charter with their own alts -- it doesn't reflect
    // a meaningful ownership boundary for bots, which get pooled onto a handful of hosting
    // accounts purely as infrastructure (see BotSpawnRandom.cpp's account-creation comments).
    // A solo player relying entirely on bots must be able to have *every* bot sign, not just one
    // per hosting account, or a full charter becomes impossible whenever two bots happen to
    // share one. Sign directly in that one specific case -- same DB insert + PetitionMgr
    // bookkeeping HandlePetitionSignOpcode itself performs, just without the account check that
    // doesn't apply here -- rather than trying to work around it through the opcode.
    if (alreadySignedByAccount)
    {
        CharacterDatabasePreparedStatement* stmt = CharacterDatabase.GetPreparedStatement(CHAR_INS_PETITION_SIGNATURE);
        stmt->SetData(0, petition->ownerGuid.GetCounter());
        stmt->SetData(1, petition->petitionId);
        stmt->SetData(2, bot->GetGUID().GetCounter());
        stmt->SetData(3, bot->GetSession()->GetAccountId());
        CharacterDatabase.Execute(stmt);
        sPetitionMgr->AddSignature(petition->petitionGuid, bot->GetSession()->GetAccountId(), bot->GetGUID());

        LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()),
            "BotAI: bot '{}' signed '{}'s guild charter for '{}' directly -- shares a hosting account with an already-signed bot.",
            bot->GetName(), leader->GetName(), petition->petitionName);
        return;
    }

    LOG_ERROR(BotAI::BotDebugLog::LoggerName(bot->GetGUID()),
        "BotAI: bot '{}' FAILED to sign '{}'s guild charter for '{}' -- diagnostic dump: "
        "botTeam={} ownerTeamViaCache={} allowTwoSideGuild={} trialRestrictionGuild={} isTrialAccount={} "
        "guildId={} guildIdInvited={} signCount={} maxSigns={} alreadySignedByThisAccount={} accountId={}.",
        bot->GetName(), leader->GetName(), petition->petitionName,
        uint32(bot->GetTeamId()), sCharacterCache->GetCharacterTeamByGuid(petition->ownerGuid),
        sWorld->getBoolConfig(CONFIG_ALLOW_TWO_SIDE_INTERACTION_GUILD),
        sWorld->getBoolConfig(CONFIG_TRIAL_RESTRICTION_GUILD), bot->GetSession()->IsTrialAccount(),
        bot->GetGuildId(), bot->GetGuildIdInvited(), signCount, uint32(petition->petitionType),
        alreadySignedByAccount, bot->GetSession()->GetAccountId());
}

// Called every tick from BotAI::Update, unconditional on role/combat/group state (gearing up
// and owning a mount matter regardless of what else the bot is doing right now, same reasoning
// as TryMaintainBuff running independent of combat state) -- throttled internally so the actual
// bag scan and spellbook scan only run once every PROGRESSION_CHECK_INTERVAL_MS.
void TryMaintainProgression(Player* bot, uint32 diff, BotAIState& state)
{
    CoaBotPerf::Scope perfScope(CoaBotPerf::Metric::Progression);
    bool dirty = CoaBotScheduling::Enabled() && CoaBotScheduling::ConsumeMaintenance(bot->GetGUID());
    if (!dirty && state.nextProgressionCheckMs > diff)
    {
        state.nextProgressionCheckMs -= diff;
        return;
    }
    state.nextProgressionCheckMs = CoaBotScheduling::Enabled() ?
        CoaBotScheduling::MaintenanceInterval(bot) : PROGRESSION_CHECK_INTERVAL_MS;

    EnsureBotHasMount(bot);
    if (!state.flightPathsGranted)
    {
        BotTaxi::GrantNodesForLevel(bot);
        state.flightPathsGranted = true;
    }
    uint32 const spellbookRevision = BotProgression::SpellbookRevision(bot->GetGUID());
    if (!state.toolsChecked || spellbookRevision != state.toolCheckRevision)
    {
        state.toolsChecked = true;
        state.toolCheckRevision = spellbookRevision;
        BotProgression::GrantSpellTools(bot);
    }
    TryUpgradeGearOnce(bot, state.role);
    TryMaintainEquipment(bot, state.role, false);
    BotMaintenance::ServiceNearby(bot, false, false, nullptr);
    BotMaintenance::MaintainBags(bot);
    TryAutoSignLeaderPetition(bot);
}

// "Is this known spell shaped like an offensive/taunt/heal/interrupt/dispel ability" and the
// generic spellbook scanners built on them now live in engine/SpellPredicates.h -- pulled out
// of this anonymous namespace so engine/CombatUtility.cpp's Global Combat Utility Layer can
// reuse the exact same taunt/interrupt/dispel shape checks instead of re-deriving its own copy.
// See that header's own comment. Brought into scope here via `using` so every call site below
// (SelectSpell, SelectTauntSpell, IsUsableOffensiveSpell, etc.) keeps working unqualified.
using BotAI::BURST_SPELL_MIN_COOLDOWN_MS;
using BotAI::IsBossOrEliteTarget;
using BotAI::IsTargetCastingInterruptibleSpell;
using BotAI::IsUsableAoeSpell;
using BotAI::IsUsableBuffSpell;
using BotAI::IsUsableBurstSpell;
using BotAI::IsUsableHealSpell;
using BotAI::IsUsableInterruptSpell;
using BotAI::IsUsableOffensiveSpell;
using BotAI::IsUsableSingleTargetOffensiveSpell;
using BotAI::IsUsableTauntSpell;
using BotAI::IsUnitUnderBreakableCrowdControl;
using BotAI::SelectAoeSpell;
using BotAI::SelectBuffSpell;
using BotAI::SelectBurstSpell;
using BotAI::SelectHealSpell;
using BotAI::SelectInterruptSpell;
using BotAI::SelectKnownSpell;
using BotAI::SelectSingleTargetSpell;
using BotAI::SelectSpell;
using BotAI::SelectTauntSpell;
using BotAI::CountNearbyEnemies;
using BotAI::CombatContext;
using BotAI::CombatReservations;
using BotAI::CombatUtility;
using BotAI::HealEvaluator;
using BotAI::TargetEvaluator;
using BotAI::ThreatEvaluator;
using BotAI::ThreatDecision;
using BotAI::AbilityDescriptor;
using BotAI::AbilityTag;
using BotAI::TargetType;
using BotAI::HasTag;
using BotAI::CastGuard;
using BotAI::CastInterruptReason;
using BotAI::CombatProfile;
using BotAI::ProfileRegistry;

uint32 FindKnownAutoRepeatRangedSpell(Player const* bot)
{
    if (!bot)
        return 0;

    for (auto const& [spellId, playerSpell] : bot->GetSpellMap())
    {
        if (!playerSpell || playerSpell->State == PLAYERSPELL_REMOVED || !playerSpell->Active)
            continue;

        SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(spellId);
        if (spellInfo && spellInfo->IsAutoRepeatRangedSpell() && bot->HasItemFitToSpellRequirements(spellInfo))
            return spellId;
    }
    return 0;
}

BotEngageProfile GetOrComputeBotEngageProfile(Player* bot, BotRole role, BotAIState& state)
{
    if (!bot)
        return {};

    uint8 classId = bot->getClass();
    uint32 activeSpec = bot->GetPlayerSetting("core.ascension_active_spec", 0).value;

    if (state.engageProfileCached &&
        state.engageCachedClass == classId &&
        state.engageCachedSpec == activeSpec &&
        state.engageCachedRole == role &&
        state.engageCachedSpellCount == bot->GetSpellMap().size())
    {
        return state.engageProfile;
    }

    BotEngageProfile profile;

    // Last-resort drafted-kit analysis: what can this bot's *actual current spellbook* do, ignoring
    // any registered profile entirely. Auto-repeat itself is excluded by IsUsableOffensiveSpell and
    // can never vote a kit into ranged mode. Shared by both "no profile registered for this class/
    // spec/role" and "a profile exists, but the bot hasn't actually learned any of the abilities
    // it lists yet" (see below) -- factored out so the two callers can't drift apart.
    auto draftedKitPreferredDist = [&]() -> float
    {
        uint32 meleeAttacks = 0;
        uint32 rangedNukes = 0;
        for (auto const& [spellId, playerSpell] : bot->GetSpellMap())
        {
            if (!playerSpell || playerSpell->State == PLAYERSPELL_REMOVED || !playerSpell->Active)
                continue;
            SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(spellId);
            if (!spellInfo || spellInfo->IsPassive() || spellInfo->IsPositive() || !spellInfo->CanBeUsedInCombat())
                continue;
            if (!IsUsableOffensiveSpell(spellInfo))
                continue;

            if (spellInfo->DmgClass == SPELL_DAMAGE_CLASS_MELEE)
                ++meleeAttacks;
            else if (spellInfo->GetMaxRange(false, bot) <= 5.0f)
                ++meleeAttacks;
            else if (spellInfo->DmgClass == SPELL_DAMAGE_CLASS_RANGED || spellInfo->GetMaxRange(false, bot) >= 20.0f)
                ++rangedNukes;
        }

        return (rangedNukes >= 2 && rangedNukes > meleeAttacks) ? RANGED_ENGAGE_DISTANCE : MELEE_ENGAGE_RANGE;
    };

    if (role == BotRole::Tank)
    {
        profile.preferredDist = MELEE_ENGAGE_RANGE;
        profile.useRangedAutoRepeat = false;
    }
    else if (role == BotRole::Healer)
    {
        profile.preferredDist = RANGED_ENGAGE_DISTANCE;
        // A healer whose healing is dealt through melee-range attacks (Heretic's Malevolence and Blade of the Empire) asks for it in its profile.
        if (CombatProfile const* healerProfile = ProfileRegistry::FindProfile(classId, activeSpec, role))
            if (healerProfile->preferredEngageDistance > 0.0f)
                profile.preferredDist = healerProfile->preferredEngageDistance;
        profile.useRangedAutoRepeat = false;
    }
    else // Dps / Support
    {
        CombatProfile const* cp = ProfileRegistry::FindProfile(classId, activeSpec, role);
        if (!cp && role == BotRole::Support)
            cp = ProfileRegistry::FindProfile(classId, activeSpec, BotRole::Dps);

        if (cp)
        {
            profile.useRangedAutoRepeat = cp->useRangedAutoRepeat;
            if (cp->preferredEngageDistance > 0.0f)
            {
                profile.preferredDist = cp->preferredEngageDistance;
            }
            else
            {
                // Confirmed live (Runemaster/Traeminotham, 21-bot fleet, 2026-09-26): a bot spawned
                // with a spec already assigned (e.g. `.botcmd spawnfleet`) does NOT actually learn
                // that spec's real abilities until it has talent points to spend on them (level 10+
                // in this realm's talent system) -- `ApplyFreshBotSetup` only calls
                // LearnSpecialization/ApplyBuildForLevel past that gate. Below that level, counting
                // the *profile's declared* tags (what the fully-specced kit will eventually have)
                // rather than what the bot can *actually cast right now* voted this bot into a
                // ranged engage distance for abilities it didn't know a single one of, while its one
                // real known attack (a melee spell shared across specs) sat permanently out of
                // reach -- a bot that can never land a hit can never level up to unlock the abilities
                // that would fix this, a genuine dead end confirmed live (3+ hours, zero level
                // progress). Only count an ability toward the vote if SpellResolver can actually
                // resolve it for this bot right now; if that leaves nothing on either side (the
                // profile's full kit is entirely unlearned so far), fall back to the same
                // real-spellbook drafted-kit analysis used when there's no profile at all, rather
                // than trusting tags for abilities the bot doesn't have.
                uint32 meleeAbilities = 0;
                uint32 rangedAbilities = 0;
                for (auto const& ab : cp->abilities)
                {
                    if (!BotAI::SpellResolver::ResolveSpell(bot, ab.rootSpellId))
                        continue;
                    if (HasTag(ab.tags, AbilityTag::MeleeAttack))
                        ++meleeAbilities;
                    if (HasTag(ab.tags, AbilityTag::RangedAttack))
                        ++rangedAbilities;
                }
                if (meleeAbilities == 0 && rangedAbilities == 0)
                    profile.preferredDist = draftedKitPreferredDist();
                else if (rangedAbilities > meleeAbilities)
                    profile.preferredDist = RANGED_ENGAGE_DISTANCE;
                else
                    profile.preferredDist = MELEE_ENGAGE_RANGE;
            }
        }
        else
        {
            profile.preferredDist = draftedKitPreferredDist();
            profile.useRangedAutoRepeat = false;
        }
    }

    state.engageProfile = profile;
    state.engageProfileCached = true;
    state.engageCachedClass = classId;
    state.engageCachedSpec = activeSpec;
    state.engageCachedRole = role;
    state.engageCachedSpellCount = bot->GetSpellMap().size();
    return profile;
}

float GetBotPreferredEngageDistance(Player* bot, BotRole role)
{
    if (!bot)
        return MELEE_ENGAGE_RANGE;

    auto itr = states.find(bot->GetGUID());
    if (itr != states.end())
        return GetOrComputeBotEngageProfile(bot, role, itr->second).preferredDist;

    BotAIState tempState;
    return GetOrComputeBotEngageProfile(bot, role, tempState).preferredDist;
}

class HostileEnemyCheck
{
public:
    HostileEnemyCheck(Player const* bot, Unit const* center, float range)
        : _bot(bot), _center(center), _range(range) { }

    bool operator()(Unit* u) const
    {
        if (!u || !u->IsAlive() || u == _bot)
            return false;
        if (!_center->IsWithinDistInMap(u, _range))
            return false;
        if (!_bot->IsValidAttackTarget(u))
            return false;
        return true;
    }

private:
    Player const* _bot;
    Unit const* _center;
    float _range;
};

// CountNearbyEnemies, SelectKnownSpell, and the Select*Spell wrappers now live in
// engine/SpellPredicates.h (brought into scope by the `using` block above) -- HostileEnemyCheck
// stays here since FindAllyThreatenedTarget below needs the actual unit list, not just a count.

// Same shrinking-radius nearest-hostile shape as BotMgr::AttackNearestHostile's own
// NearestHostileUnitInObjectRangeCheck, plus a level cap that check doesn't need: a directed
// `.botcmd attack` trusts whatever the caller aimed it at, but a bot picking its own fights
// while nobody's around to notice it dying must not pick something far above its own level.
// Quest targets are not this check's business any more: quest objectives are executed by the
// open-world layer (world/QuestExecutor), which searches for its own live targets around the
// objective area. Grinding is only ever grinding.
// Creatures a bot gave up on because it stood in front of them for seconds without either side losing health (unreachable behind a gate or a
// ledge, evading, immune): not picked as a pull or grind target again for a while. Without this a tank re-picked the same Scholomance Adept
// every tick and the whole group stood at the entrance until the run was called stuck.
std::unordered_map<ObjectGuid, std::unordered_map<ObjectGuid, uint32>> s_ignoredTargets;

void IgnoreTargetFor(ObjectGuid bot, ObjectGuid target, uint32 ms)
{
    s_ignoredTargets[bot][target] = getMSTime() + ms;
}

bool IsIgnoredTarget(ObjectGuid bot, ObjectGuid target)
{
    auto it = s_ignoredTargets.find(bot);
    if (it == s_ignoredTargets.end())
        return false;
    auto t = it->second.find(target);
    if (t == it->second.end())
        return false;
    if (int32(t->second - getMSTime()) <= 0)
    {
        it->second.erase(t);
        return false;
    }
    return true;
}

class GrindHostileUnitCheck
{
public:
    GrindHostileUnitCheck(Unit const* me, float range, uint32 maxLevel)
        : _me(me), _range(range), _maxLevel(maxLevel) { }
    bool operator()(Unit* u)
    {
        if (!_me->IsWithinDistInMap(u, _range, true, false, false))
            return false;
        if (!_me->IsValidAttackTarget(u))
            return false;
        if (IsIgnoredTarget(_me->GetGUID(), u->GetGUID()))
            return false;
        // Creatures a dungeon run must never go after (scripted never to die, encounter staging, endless respawns): dungeon/DcNeverTargetRegistry.h.
        if (DungeonRuntime::Enabled() && u->GetMap() && u->GetMap()->IsDungeon() && DcNeverTargetRegistry::IsNeverTarget(u->GetMapId(), u->GetEntry(), u->GetPositionX(), u->GetPositionY()))
            return false;
        if (u->GetLevel() > _maxLevel)
            return false;
        // Training/practice dummies -- every creature using the `npc_training_dummy` AI script
        // (confirmed via direct DB query: 16 rows, not just the 13 "*Training Dummy"-named ones
        // -- also catches "Highlord's Nemesis Trainer", "Love Fool", "Theramore Combat Dummy",
        // none of which have "Training Dummy" literally in their name) -- pass every other check
        // here just fine: they're real, right-click-attackable (friendly faction 7/35, but still
        // a valid attack target per Unit::IsValidAttackTarget's own special-case for this
        // creature shape), hostile-flagged-for-combat-purposes units. Without this a solo/idle
        // bot standing anywhere near a town's dummy would happily "grind" it forever (confirmed
        // live: bots stood in town whacking dummies instead of actually questing/leveling).
        //
        // History of getting this check right, kept because both wrong attempts looked
        // plausible and passed a compile with no warning:
        // 1. `ct->type == CREATURE_TYPE_TOTEM` (11) -- wrong, confirmed live to filter nothing:
        //    every dummy variant's real `type` column is 9 (CREATURE_TYPE_MECHANICAL, not
        //    TOTEM -- a dummy is inanimate machinery, not a shaman totem). Matching on `type` at
        //    all would also have excluded every other real mechanical creature in the game from
        //    ever being a legitimate grind target (mechanical dragonkin, gnomish constructs).
        // 2. `ct->Name.find("Training Dummy")` -- an improvement (confirmed live: stopped the 13
        //    literally-named variants), but still wrong: missed "Highlord's Nemesis Trainer" and
        //    others that use the identical dummy AI/script but don't share that name substring
        //    (confirmed live again: bots kept "successfully" -- SPELL_CAST_OK, not a failure --
        //    endlessly casting at one). The AI script, not the display name, is what actually
        //    defines "this is a stationary practice target," so it's the only signal that
        //    generalizes to every current and future dummy-shaped NPC regardless of name.
        if (Creature const* creature = u->ToCreature())
        {
            // Confirmed live -- reported again after this realm's own custom test dummies
            // ("CoA Test Attacking Dummy", "CoA Test Demon Dummy", etc.) turned out to use
            // entirely different AI scripts (npc_coa_test_attacking_dummy, npc_coa_test_
            // enemy_dummy, npc_coa_test_evasion_dummy, npc_coa_test_friendly_dummy -- confirmed
            // via direct DB query) than the stock npc_training_dummy this check already
            // excluded, so a solo/idle bot near the class-template spawn point (where every one
            // of these lives) piled onto them exactly like the original town-dummy problem: an
            // un-killable target these can never actually finish off, endlessly re-attempting
            // every tick. Matched by prefix, not each name individually, so any future
            // npc_coa_test_* variant is excluded automatically without needing another report.
            // Also excludes critters (rabbits, squirrels, etc. -- CREATURE_TYPE_CRITTER): valid
            // attack targets per Unit::IsValidAttackTarget, but not something a real player
            // grinds for XP/loot, and killing them en masse across a large solo-bot population
            // serves no purpose worth the extra unit updates.
            std::string const& scriptName = creature->GetScriptName();
            if (scriptName == "npc_training_dummy" || scriptName.rfind("npc_coa_test_", 0) == 0)
                return false;
            if (creature->GetCreatureTemplate() && creature->GetCreatureTemplate()->type == CREATURE_TYPE_CRITTER)
                return false;
        }
        _range = _me->GetDistance(u); // shrink the search radius to the closest hit so far
        return true;
    }

private:
    Unit const* _me;
    float _range;
    uint32 _maxLevel;
};

// Every caller names the subsystem the walk belongs to, so a "stop walking" from one subsystem
// can no longer cancel another's walk in flight -- see BotMovement.h for the bug that cost.
// Returns false when a higher-priority owner holds the movement slot, which a caller that has
// alternatives can act on instead of assuming its walk started.
bool MoveBotToPoint(Player* bot, MoveOwner owner, float x, float y, float z)
{
    return bool(BotMovement::MoveTo(bot, owner, x, y, z));
}

// Real "open, take everything, release" loot flow draining the bot's pending loot queue.
// Allows bots to systematically path to and loot all trash and boss kills in an encounter.
bool TryProcessPendingLoot(Player* bot, uint32 /*diff*/, BotAIState& state)
{
    // A farming bot loots its own kills even in a group -- picking up the drops is the point of farming.
    if (bot->GetGroup() && !sBotMgr->AutoLootInGroup() && !state.farmActive)
    {
        state.pendingLootGuids.clear();
        state.lastCombatTargetGuid = ObjectGuid::Empty;
        BotMovement::ForceReleaseOwner(bot, MoveOwner::Loot);
        return false;
    }

    // If we have a single lastCombatTargetGuid from combat, push it into pendingLootGuids
    if (!state.lastCombatTargetGuid.IsEmpty())
    {
        bool alreadyInQueue = false;
        for (auto const& g : state.pendingLootGuids)
        {
            if (g == state.lastCombatTargetGuid)
            {
                alreadyInQueue = true;
                break;
            }
        }
        if (!alreadyInQueue)
        {
            if (state.pendingLootGuids.size() >= 15)
                state.pendingLootGuids.pop_front();
            state.pendingLootGuids.push_back(state.lastCombatTargetGuid);
        }
        state.lastCombatTargetGuid = ObjectGuid::Empty;
    }

    if (state.pendingLootGuids.empty())
        return false;

    // If leader is far away or fighting, abort looting to stay with group (a farming bot has
    // been told to stay at its farm, so the leader's distance does not matter to it).
    if (Group* group = state.farmActive ? nullptr : bot->GetGroup())
    {
        if (Player* leader = ObjectAccessor::FindPlayer(group->GetLeaderGUID()))
        {
            if (leader->IsInCombat() || bot->GetDistance(leader) > 40.0f)
                return false;
        }
    }

    while (!state.pendingLootGuids.empty())
    {
        ObjectGuid corpseGuid = state.pendingLootGuids.front();
        Creature* creature = ObjectAccessor::GetCreature(*bot, corpseGuid);
        if (!creature || creature->IsAlive() || creature->loot.isLooted() || creature->GetMap() != bot->GetMap())
        {
            state.pendingLootGuids.pop_front();
            continue;
        }

        float dist = bot->GetDistance(creature);
        if (dist > 30.0f)
        {
            state.pendingLootGuids.pop_front();
            continue;
        }

        if (dist > INTERACTION_DISTANCE)
        {
            MoveBotToPoint(bot, MoveOwner::Loot, creature->GetPositionX(), creature->GetPositionY(),
                creature->GetPositionZ());
            return true;
        }

        // Administrative release: bot arrived within interaction distance of loot
        BotMovement::ForceReleaseOwner(bot, MoveOwner::Loot);

        bool isRecipient = creature->GetLootRecipientGUID() == bot->GetGUID();
        if (!isRecipient && bot->GetGroup())
            isRecipient = creature->GetLootRecipientGroup() == bot->GetGroup();

        if (isRecipient)
        {
            WorldPacket openPacket;
            openPacket << creature->GetGUID();
            bot->GetSession()->HandleLootOpcode(openPacket);

            if (bot->GetLootGUID() == creature->GetGUID())
            {
                Loot& loot = creature->loot;
                BotAI::TakeAllLoot(bot, loot);
                if (loot.gold)
                {
                    WorldPacket moneyPacket;
                    bot->GetSession()->HandleLootMoneyOpcode(moneyPacket);
                }

                WorldPacket releasePacket;
                releasePacket << creature->GetGUID();
                bot->GetSession()->HandleLootReleaseOpcode(releasePacket);

                LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotAI: bot '{}' auto-looted '{}'.", bot->GetName(), creature->GetName());
            }
        }

        state.pendingLootGuids.pop_front();
        return true;
    }

    return false;
}

// Out-of-combat rest behavior: sits and consumes food/drink when HP or mana are depleted between pulls
bool TryRestIfNeeded(Player* bot, uint32 diff, BotRole role, BotAIState& state)
{
    if (bot->IsInCombat())
    {
        if (state.isResting)
        {
            bot->SetStandState(UNIT_STAND_STATE_STAND);
            state.isResting = false;
        }
        return false;
    }

    if (bot->IsMounted() || BotMovement::GetPendingMountSpell(bot))
    {
        if (state.isResting)
        {
            bot->SetStandState(UNIT_STAND_STATE_STAND);
            state.isResting = false;
        }
        return false;
    }

    if (Group* group = bot->GetGroup())
    {
        for (GroupReference* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
        {
            if (Player* member = itr->GetSource())
            {
                if (member->IsInCombat())
                {
                    if (state.isResting)
                    {
                        bot->SetStandState(UNIT_STAND_STATE_STAND);
                        state.isResting = false;
                    }
                    return false;
                }
            }
        }

        // In an auto-dungeon the group follows the tank, not the player leader, who may be anywhere; the tank waits for the bots to recover, so they
        // have to be able to sit and drink wherever they stand.
        Map* restMap = bot->GetMap();
        bool const autoDungeon = restMap && (restMap->IsDungeon() || restMap->IsRaid()) && sBotMgr->IsAutoDungeonModeEnabled(group->GetLeaderGUID());
        if (Player* leader = autoDungeon ? nullptr : ObjectAccessor::FindPlayer(group->GetLeaderGUID()))
        {
            if (leader->IsMounted() || bot->GetDistance(leader) > 35.0f)
            {
                if (state.isResting)
                {
                    bot->SetStandState(UNIT_STAND_STATE_STAND);
                    state.isResting = false;
                }
                return false;
            }
        }
    }

    float hpPct = bot->GetHealthPct();
    bool usesMana = (bot->getPowerType() == POWER_MANA);
    float manaPct = usesMana ? bot->GetPowerPct(POWER_MANA) : 100.0f;

    // A level-20 bot has a few hundred health and dies in a handful of hits, so it sits down well before it is low and
    // stands up nearly full; the rest aura makes this cheap.
    float startHpPct = 60.0f;
    float startManaPct = 35.0f;
    float endHpPct = 88.0f;
    float endManaPct = 75.0f;

    if (role == BotRole::Healer)
    {
        startHpPct = 65.0f;
        startManaPct = 50.0f;
        endHpPct = 90.0f;
        endManaPct = 85.0f;
    }
    else if (role == BotRole::Tank)
    {
        startHpPct = 70.0f;
        startManaPct = 35.0f;
        endHpPct = 92.0f;
        endManaPct = 65.0f;
    }

    if (state.recoverAfterDeath)
    {
        state.recoverAfterDeathMs += diff;
        if (state.recoverAfterDeathMs > 150000 || (!state.isResting && hpPct >= 92.0f && manaPct >= 70.0f))
            state.recoverAfterDeath = false;
        else
        {
            startHpPct = std::max(startHpPct, 92.0f);
            startManaPct = std::max(startManaPct, 70.0f);
            endHpPct = std::max(endHpPct, 95.0f);
            endManaPct = std::max(endManaPct, 80.0f);
        }
    }

    // In an auto-dungeon the tank holds the pull until everybody is above AutoDungeonWaitReason's limits (health 70% to start waiting and 90% to go on,
    // mana 60% and 80%). A bot that only sat down below its own, lower thresholds (25-50% mana) never recovered in between and held the group for the
    // whole 150 s wait after every pull; here it rests as soon as it would make the tank wait, and until the tank is satisfied.
    if (Group const* restGroup = bot->GetGroup())
        if (Map const* restMap = bot->GetMap(); restMap && (restMap->IsDungeon() || restMap->IsRaid()) &&
            sBotMgr->IsAutoDungeonModeEnabled(restGroup->GetLeaderGUID()))
        {
            startHpPct = std::max(startHpPct, 72.0f);
            startManaPct = std::max(startManaPct, 62.0f);
            endHpPct = std::max(endHpPct, 92.0f);
            endManaPct = std::max(endManaPct, 82.0f);
        }

    if (!state.isResting)
    {
        bool needsHp = (hpPct < startHpPct);
        bool needsMana = (usesMana && manaPct < startManaPct);
        if (!needsHp && !needsMana)
            return false;

        // Administrative stop: halt travel to sit and rest
        BotMovement::ForceStopOwner(bot, MoveOwner::Travel);
        bot->SetStandState(UNIT_STAND_STATE_SIT);
        state.isResting = true;

        if (needsHp && !BotEconomy::HasRestAura(bot, true))
            BotEconomy::StartRestAura(bot, true);
        if (needsMana && !BotEconomy::HasRestAura(bot, false))
            BotEconomy::StartRestAura(bot, false);

        return true;
    }

    bool doneHp = (hpPct >= endHpPct);
    bool doneMana = (!usesMana || manaPct >= endManaPct);

    if (doneHp && doneMana)
    {
        bot->SetStandState(UNIT_STAND_STATE_STAND);
        BotEconomy::StopRestAuras(bot);
        state.isResting = false;
        return false;
    }

    if (hpPct < endHpPct && !BotEconomy::HasRestAura(bot, true))
        BotEconomy::StartRestAura(bot, true);
    if (usesMana && manaPct < endManaPct && !BotEconomy::HasRestAura(bot, false))
        BotEconomy::StartRestAura(bot, false);

    return true;
}

bool IsCityOrSanctuary(Player const* bot)
{
    if (bot->IsInSanctuary())
        return true;

    uint32 zoneId = bot->GetZoneId();
    switch (zoneId)
    {
        case 1519: // Stormwind
        case 1537: // Ironforge
        case 1657: // Darnassus
        case 3557: // Exodar
        case 1637: // Orgrimmar
        case 1638: // Thunder Bluff
        case 1497: // Undercity
        case 3487: // Silvermoon
        case 4395: // Dalaran
        case 3703: // Shattrath
            return true;
        default:
            break;
    }
    return false;
}

// Called from UpdateOffensive's idle branch, only for a bot with no group at all (a grouped
// bot follows/assists its leader instead -- see ResumeFollowingLeader). Mirrors a real solo
// player: look for a nearby fight, and don't wander far from one spot doing it. Manual Stay
// already excludes this at the call site, same as it excludes inheriting the leader's target.
// Returns true when it started something this tick (an attack or a walk), so the ambient layer can
// tell a bot that is busy grinding from one whose scans keep coming up empty.
bool TryGrindWhenSolo(Player* bot, uint32 diff, BotAIState& state)
{
    if (IsCityOrSanctuary(bot))
    {
        // Administrative release: do not grind inside city/sanctuary
        BotMovement::ForceReleaseOwner(bot, MoveOwner::Grind);
        return false;
    }

    if (!state.hasGrindAnchor || state.grindAnchorMapId != bot->GetMapId())
    {
        // First time this bot's been seen idle and ungrouped, or the old anchor was on a map
        // this bot isn't even on anymore (teleported/summoned elsewhere) -- anchor here instead
        // of trying to walk back across two different maps.
        state.hasGrindAnchor = true;
        state.grindAnchorMapId = bot->GetMapId();
        state.grindAnchorX = bot->GetPositionX();
        state.grindAnchorY = bot->GetPositionY();
        state.grindAnchorZ = bot->GetPositionZ();
        return false;
    }

    if (bot->GetDistance(state.grindAnchorX, state.grindAnchorY, state.grindAnchorZ) > GRIND_LEASH_RADIUS)
    {
        // A grind-chase can drag a bot well past its anchor by the time the fight ends --
        // walk back before looking for another one, same idea as ResumeFollowingLeader walking
        // a grouped bot back to its leader.
        return MoveBotToPoint(bot, MoveOwner::Grind, state.grindAnchorX, state.grindAnchorY, state.grindAnchorZ);
    }

    // Administrative release: bot within anchor leash, clear grind movement before scanning
    BotMovement::ForceReleaseOwner(bot, MoveOwner::Grind);

    if (state.nextGrindScanMs > diff)
    {
        state.nextGrindScanMs -= diff;
        return false;
    }
    state.nextGrindScanMs = GRIND_SCAN_INTERVAL_MS;

    Unit* target = nullptr;
    GrindHostileUnitCheck check(bot, GrindSearchRadius(), bot->GetLevel() + GrindMaxLevelAbove());
    Acore::UnitLastSearcher<GrindHostileUnitCheck> searcher(bot, target, check);
    Cell::VisitObjects(bot, searcher, GrindSearchRadius());

    if (target)
    {
        bot->Attack(target, true);
        return true;
    }
    return false;
}

// Farm mode (BotAI::StartFarm). Scans are throttled to one a second per bot; the radius is
// measured from the anchor, not from wherever the last chase left the bot.
constexpr uint32 FARM_SCAN_INTERVAL_MS = 1000;
constexpr float FARM_MIN_RADIUS = 10.0f;
constexpr float FARM_MAX_RADIUS = 100.0f;
constexpr float FARM_ANCHOR_ARRIVE_DIST = 4.0f;

// Nearest (to the bot) live creature of the farmed entry within the radius of the anchor that
// the bot may attack and that nobody outside the bot's own group has tapped. Same shrinking-
// "best so far" shape as GrindHostileUnitCheck, so CreatureLastSearcher ends on the nearest.
class FarmTargetCheck
{
public:
    FarmTargetCheck(Player const* bot, uint32 entry, float ax, float ay, float az, float radius)
        : _bot(bot), _entry(entry), _ax(ax), _ay(ay), _az(az), _radius(radius), _best(1.0e9f) { }

    bool operator()(Creature* c)
    {
        if (!c || c->GetEntry() != _entry || !c->IsAlive() || c->IsInEvadeMode())
            return false;
        if (c->GetDistance(_ax, _ay, _az) > _radius)
            return false;
        if (!_bot->IsValidAttackTarget(c))
            return false;
        if (c->hasLootRecipient() && !c->isTappedBy(_bot))
            return false;
        if (IsIgnoredTarget(_bot->GetGUID(), c->GetGUID()))
            return false;
        float dist = _bot->GetDistance(c);
        if (dist >= _best)
            return false;
        _best = dist;
        return true;
    }

private:
    Player const* _bot;
    uint32 _entry;
    float _ax, _ay, _az;
    float _radius;
    float _best;
};

void ClearFarmState(BotAIState& state)
{
    state.farmActive = false;
    state.farmEntry = 0;
    state.farmRadius = 0.0f;
    state.farmNextScanAtMs = 0;
}

// Called from UpdateOffensive's idle branch (every role ends up there when idle), after loot
// and rest have had their turn and before following the leader or the open-world layer.
// Returns true when farm mode owns this idle tick.
bool TryFarm(Player* bot, BotAIState& state)
{
    if (!state.farmActive)
        return false;

    if (bot->GetMapId() != state.farmMapId || bot->GetInstanceId() != state.farmInstanceId ||
        bot->m_logintime != state.farmLoginTime || bot->InBattleground())
    {
        LOG_INFO("module.coa-playerbots", "BotAI: bot '{}' stops farming entry {} (left the farm map or relogged).",
            bot->GetName(), state.farmEntry);
        ClearFarmState(state);
        BotMovement::ForceReleaseOwner(bot, MoveOwner::Grind);
        return false;
    }

    // Farm owns the bot: the open-world layer steps back (same as for Stay or a group).
    WorldBrain::Suspend(bot, SuspendReason::ManualCommand);

    uint32 now = getMSTime();
    if (state.farmNextScanAtMs && int32(now - state.farmNextScanAtMs) < 0)
        return true;
    state.farmNextScanAtMs = now + FARM_SCAN_INTERVAL_MS;

    // A buff, pet summon or other cast in progress finishes first; moving or attacking would cut it.
    if (bot->IsNonMeleeSpellCast(false))
        return true;

    Creature* target = nullptr;
    FarmTargetCheck check(bot, state.farmEntry, state.farmAnchorX, state.farmAnchorY, state.farmAnchorZ, state.farmRadius);
    Acore::CreatureLastSearcher<FarmTargetCheck> searcher(bot, target, check);
    Cell::VisitObjects(state.farmAnchorX, state.farmAnchorY, bot->GetMap(), searcher, state.farmRadius);

    if (target)
    {
        BotMovement::ForceReleaseOwner(bot, MoveOwner::Grind);
        bot->Attack(target, true);
        return true;
    }

    // Nothing up right now: walk back to the anchor and wait there for a respawn.
    if (bot->GetDistance(state.farmAnchorX, state.farmAnchorY, state.farmAnchorZ) > FARM_ANCHOR_ARRIVE_DIST)
    {
        if (!MoveBotToPoint(bot, MoveOwner::Grind, state.farmAnchorX, state.farmAnchorY, state.farmAnchorZ) &&
            BotMovement::CurrentOwner(bot) == MoveOwner::Travel)
            ClearActiveFollow(bot); // a leftover follow holds the slot; the walk is retried next scan
        return true;
    }

    BotMovement::ForceReleaseOwner(bot, MoveOwner::Grind);
    return true;
}

// The tank runs point and the other bots follow it, so a pull that starts while the healer or a damage dealer is out of mana, hurt, dead or far behind
// ends in a wipe. Why the tank should stand still instead of walking on or pulling, empty when the group is fit to go. Starts waiting a little earlier
// than it stops (hysteresis) so the group is not left half recovered, and gives up after 150 s so one bot that never recovers cannot hold the run
// for good. Players in the group are not waited for.
std::string AutoDungeonWaitReason(Player* tank, Group* group)
{
    struct WaitState
    {
        bool waiting = false;
        uint32 sinceMs = 0;
        uint32 giveUpUntilMs = 0;
    };
    static std::unordered_map<ObjectGuid, WaitState> states;
    WaitState& st = states[tank->GetGUID()];
    uint32 const now = getMSTime();
    if (now < st.giveUpUntilMs)
        return {};

    float const farLimit = st.waiting ? 25.0f : 35.0f;
    float const manaLimit = st.waiting ? 80.0f : 60.0f;
    float const hpLimit = st.waiting ? 90.0f : 70.0f;

    std::string reason;
    Player* straggler = nullptr;
    for (GroupReference const* ref = group->GetFirstMember(); ref && reason.empty(); ref = ref->next())
    {
        Player* member = ref->GetSource();
        if (!member || member == tank || !member->IsBot())
            continue;

        if (!member->IsAlive())
            reason = member->GetName() + " is dead and on the way back";
        else if (member->GetMap() != tank->GetMap() || tank->GetDistance(member) > farLimit)
        {
            reason = member->GetName() + " is too far behind";
            straggler = member;
        }
        else if (member->getPowerType() == POWER_MANA && member->GetMaxPower(POWER_MANA) > 0 &&
                 member->GetPower(POWER_MANA) * 100.0f / member->GetMaxPower(POWER_MANA) < manaLimit)
            reason = member->GetName() + " is low on mana";
        else if (member->GetHealthPct() < hpLimit)
            reason = member->GetName() + " is hurt";
    }

    if (reason.empty())
    {
        st.waiting = false;
        return {};
    }
    if (!st.waiting)
    {
        st.waiting = true;
        st.sinceMs = now;
    }
    else if (DungeonRuntime::Enabled() && straggler && now - st.sinceMs > 45000 && straggler->GetMap() == tank->GetMap())
    {
        // A member that has been left behind for good (it died and came back at the entrance, or lost the way) is called to the tank, the way
        // a meeting stone or a summon would: waiting for it costs two and a half minutes every few minutes of the run. Soak test: Blood Furnace.
        LOG_INFO("module.coa-playerbots", "AutoDungeon: tank '{}' calls '{}' to the group ({:.0f} yd behind; it stands at {:.0f} {:.0f} {:.0f}, the tank at {:.0f} {:.0f} {:.0f}, teleport pending {}).",
            tank->GetName(), straggler->GetName(), tank->GetDistance(straggler), straggler->GetPositionX(), straggler->GetPositionY(), straggler->GetPositionZ(),
            tank->GetPositionX(), tank->GetPositionY(), tank->GetPositionZ(), straggler->IsBeingTeleported());
        straggler->NearTeleportTo(tank->GetPositionX(), tank->GetPositionY(), tank->GetPositionZ() + 0.5f, straggler->GetOrientation());
        st.sinceMs = now;
    }
    else if (now - st.sinceMs > 150000)
    {
        st.waiting = false;
        st.giveUpUntilMs = now + 120000;
        LOG_INFO("module.coa-playerbots", "AutoDungeon: tank '{}' has waited 150 s for the group ({}), going on.", tank->GetName(), reason);
        return {};
    }
    return reason;
}

// A mob that has turned on a damage dealer or the healer belongs on the tank. Standing and fighting it there, or running anywhere else, drags the
// next pack in; running to the tank lets the tank pick it up. Returns true when the bot is running to the tank this tick.
bool RunToTankIfTargeted(Player* bot)
{
    Group* group = bot->GetGroup();
    if (!group || !bot->IsAlive())
        return false;
    Map* map = bot->GetMap();
    if (!map || (!map->IsDungeon() && !map->IsRaid()))
        return false;
    if (BotAI::GetRole(bot->GetGUID()) == BotRole::Tank)
        return false;

    Player* tank = nullptr;
    for (GroupReference const* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->GetSource();
        if (member && member != bot && member->IsAlive() && member->GetMap() == map && BotAI::GetRole(member->GetGUID()) == BotRole::Tank)
        {
            tank = member;
            break;
        }
    }
    if (!tank)
        return false;

    bool targeted = false;
    for (Unit* attacker : bot->getAttackers())
    {
        if (attacker && attacker->IsAlive() && attacker->GetTypeId() == TYPEID_UNIT && attacker->GetVictim() == bot)
        {
            targeted = true;
            break;
        }
    }
    if (!targeted)
        return false;

    float const dist = bot->GetDistance(tank);
    if (dist <= 6.0f || dist > 60.0f)
        return false;

    if (dist > 10.0f)
        bot->InterruptNonMeleeSpells(false);
    BotMovement::Follow(bot, MoveOwner::Combat, tank, 3.0f, 0.0f);
    return true;
}

// Commit-and-hold for TryAutoPullInInstance's boss selection, per group leader: once a boss is
// chosen, keep heading to that exact spawnId for as long as it's still a valid (uncleared)
// candidate, instead of re-ranking every tick -- straight-line distance swings as the bot rounds
// corners, and re-deciding on that every tick would flip-flop between two similarly-distanced
// bosses near a decision boundary and wedge the tank between competing routes. Released the
// instant the committed boss stops being a candidate (cleared, or no longer present).
std::unordered_map<ObjectGuid, uint64> _autoDungeonCommittedBoss;
// The last reason TryAutoPullInInstance gave for a tank (for the training probe, which reads it without waiting for a log line).
std::unordered_map<ObjectGuid, std::string> _autoDungeonLastNote;

// Bosses a group could not get to, per group leader and spawn id: the game time (ms) until which the next-boss choice leaves them out. Without it
// the choice went straight back to the same boss in encounter order and the group stood at the same dead end (soak test: Gnomeregan, Scholomance,
// Shadowfang... ended "STUCK" with "no path" refusals for minutes).
std::map<std::pair<ObjectGuid, uint64>, uint32> _autoDungeonUnreachableUntil;
constexpr uint32 AUTO_DUNGEON_UNREACHABLE_MS = 6 * 60 * 1000;

// How long the tank has been heading for the committed boss without getting 8 yards closer than ever before (only ticks that really tried to walk
// count, so waiting for mana does not).
struct AutoDungeonBossProgress
{
    uint64 spawnId = 0;
    float bestDist = 1.0e9f;
    uint32 lastTickMs = 0;
    uint32 stalledMs = 0;
};
std::unordered_map<ObjectGuid, AutoDungeonBossProgress> _autoDungeonBossProgress;
constexpr uint32 AUTO_DUNGEON_STALL_MS = 180 * 1000;

void MarkBossUnreachable(ObjectGuid leader, uint64 spawnId)
{
    _autoDungeonUnreachableUntil[{ leader, spawnId }] = getMSTime() + AUTO_DUNGEON_UNREACHABLE_MS;
    _autoDungeonCommittedBoss.erase(leader);
    _autoDungeonBossProgress.erase(leader);
}

// The dungeon "boss checklist": true once every CREATURE_FLAG_EXTRA_DUNGEON_BOSS/world-boss spawn
// on this map is cleared (via real DungeonEncounter data where it exists, BotMgr's _clearedBosses
// fallback otherwise). Confirmed live (2026-09-27): without this, TryAutoPullInInstance's own boss
// scan correctly stops once every boss is dead (its candidate list goes empty), but the earlier
// "pull nearby hostile creature" grind step below has no such awareness at all -- it kept engaging
// whatever was nearby after the last boss died, chasing trash out past the dungeon's own geometry
// (through a wall, into unrendered space outside the instance) with no boss left to justify it.
bool IsDungeonFullyCleared(Map* map, Player* leader)
{
    CreatureDataContainer const& allCreatures = sObjectMgr->GetAllCreatureData();
    for (auto const& [spawnId, data] : allCreatures)
    {
        if (data.mapid != map->GetId())
            continue;

        CreatureTemplate const* cinfo = sObjectMgr->GetCreatureTemplate(data.id);
        if (!cinfo)
            continue;

        bool isBoss = cinfo->HasFlagsExtra(CREATURE_FLAG_EXTRA_DUNGEON_BOSS) || (cinfo->rank == CREATURE_ELITE_WORLDBOSS);
        if (!isBoss)
            continue;

        bool hasEncounterData = BotDungeonEncounters::HasEncounterData(map, data.id);
        bool cleared = hasEncounterData
            ? BotDungeonEncounters::IsEncounterCompleted(map, data.id)
            : sBotMgr->IsBossCleared(leader->GetGUID(), data.id);
        if (!cleared)
            return false;
    }
    return true;
}

// A fight that goes nowhere: the same creatures keep a group in combat, their health does not move and nobody of the group is hurt (a pack
// that cannot be reached across water or a ledge, creatures that keep evading). Soak test: a group stood in such a fight in Blackfathom Deeps
// for 42 minutes. After a long time without any change the group gives those creatures up for five minutes and drops the combat.
struct StalemateWatch
{
    uint32 lastTickMs = 0;
    uint32 lastProgressMs = 0;
    float lastMobHp = -1.0f;
    float lastMemberHp = -1.0f;
};
std::unordered_map<ObjectGuid, StalemateWatch> s_stalemate;
constexpr uint32 STALEMATE_MS = 150 * 1000;
constexpr uint32 STALEMATE_BOSS_MS = 420 * 1000;

void BreakGroupStalemate(Player* tank, Group* group)
{
    uint32 const now = getMSTime();
    StalemateWatch& w = s_stalemate[group->GetGUID()];
    if (!w.lastProgressMs || now - w.lastTickMs > 8000)
    {
        w = StalemateWatch{};
        w.lastProgressMs = now;
    }
    w.lastTickMs = now;

    std::vector<Unit*> mobs;
    float memberHp = 0.0f;
    bool boss = false;
    auto addMob = [&](Unit* u)
    {
        if (!u || !u->IsAlive() || u->GetTypeId() != TYPEID_UNIT || std::find(mobs.begin(), mobs.end(), u) != mobs.end())
            return;
        mobs.push_back(u);
        if (Creature* c = u->ToCreature(); c && (c->IsDungeonBoss() || c->isWorldBoss()))
            boss = true;
    };
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->GetSource();
        if (!member || !member->IsAlive() || member->GetMapId() != tank->GetMapId())
            continue;
        memberHp += float(member->GetHealth());
        for (Unit* attacker : member->getAttackers())
            addMob(attacker);
        addMob(member->GetVictim());
        // Creatures the member is in combat with without being attacked or attacking (behind a gate, out of reach, evading): they keep the group
        // "in combat" all the same. Soak test: a group stood in such a fight in the Nexus for 38 minutes.
        for (auto const& [guid, combatRef] : member->GetCombatManager().GetPvECombatRefs())
            if (combatRef)
                addMob(combatRef->GetOther(member));
    }
    if (mobs.empty())
    {
        w.lastProgressMs = now;
        w.lastMobHp = -1.0f;
        return;
    }
    float mobHp = 0.0f;
    for (Unit* m : mobs)
        mobHp += float(m->GetHealth());

    bool const moved = w.lastMobHp < 0.0f || std::fabs(mobHp - w.lastMobHp) > 0.01f * w.lastMobHp || memberHp < w.lastMemberHp * 0.97f;
    if (moved)
    {
        w.lastProgressMs = now;
        w.lastMobHp = mobHp;
        w.lastMemberHp = memberHp;
        return;
    }
    if (now - w.lastProgressMs < (boss ? STALEMATE_BOSS_MS : STALEMATE_MS))
        return;

    std::string names;
    for (Unit* m : mobs)
        names += Acore::StringFormat("{}({}) at {:.0f},{:.0f},{:.0f} {:.0f}yd; ", m->GetName(), m->GetEntry(), m->GetPositionX(), m->GetPositionY(), m->GetPositionZ(), tank->GetExactDist(m));
    LOG_WARN("module.coa-playerbots.dungeon", "Group of '{}': a fight with {} creature(s) made no progress for {} s; breaking it off: {}", tank->GetName(), mobs.size(),
        (now - w.lastProgressMs) / 1000, names);
    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->GetSource();
        if (!member)
            continue;
        for (Unit* m : mobs)
            IgnoreTargetFor(member->GetGUID(), m->GetGUID(), 300000);
        member->AttackStop();
        BotMovement::ForceStopOwner(member, MoveOwner::Combat);
    }
    for (Unit* m : mobs)
    {
        m->CombatStop(true);
        if (Creature* c = m->ToCreature(); c && c->AI())
            c->AI()->EnterEvadeMode();
    }
    w = StalemateWatch{};
}

// Opt-in "Auto Dungeon Mode" (BotMgr::SetAutoDungeonMode, toggled via .botcmd autodungeon on/off
// or the addon's AUTODUNGEON verb) lets a Tank bot run point through an instance on its own.
// It engages nearby hostile packs and pathfinds sequentially to uncleared bosses using real
// creature spawn data and CREATURE_FLAG_EXTRA_DUNGEON_BOSS flags.
void TryAutoPullInInstance(Player* bot)
{
    // Why the tank is not running point, one line per reason change (at most every 5 s per bot): without it a tank that just stands there
    // gives no hint which of the checks below stopped it.
    auto note = [bot](char const* reason)
    {
        static std::unordered_map<ObjectGuid, std::pair<std::string, uint32>> last;
        _autoDungeonLastNote[bot->GetGUID()] = reason;
        auto& entry = last[bot->GetGUID()];
        uint32 now = getMSTime();
        if (entry.first == reason && now - entry.second < 5000)
            return;
        entry = { reason, now };
        LOG_INFO("module.coa-playerbots", "AutoDungeon: tank '{}': {}.", bot->GetName(), reason);
    };

    Group* group = bot->GetGroup();
    if (!group)
        return;
    bool const isPointRunnerTank = BotAI::GetRole(bot->GetGUID()) == BotRole::Tank;

    Player* leader = ObjectAccessor::FindPlayer(group->GetLeaderGUID());
    if (!leader)
        return note("group leader not found");
    if (leader->IsInCombat())
    {
        if (isPointRunnerTank && DungeonRuntime::Enabled())
        {
            Map* combatMap = bot->GetMap();
            if (combatMap && (combatMap->IsDungeon() || combatMap->IsRaid()) && DungeonRuntime::AdvanceInCombat(bot, group))
                return note("driving a wave event in combat");
            BreakGroupStalemate(bot, group);
        }
        return note("leader is in combat, waiting");
    }

    Map* map = bot->GetMap();
    if (!map || (!map->IsDungeon() && !map->IsRaid()))
        return note("not inside a dungeon or raid map");

    if (!sBotMgr->IsAutoDungeonModeEnabled(leader->GetGUID()))
        return note("auto dungeon is off for this group's leader");

    // Point runner Tank check
    bool isPointRunner = (BotAI::GetRole(bot->GetGUID()) == BotRole::Tank);
    if (!isPointRunner)
        return;

    bool const rosterDriven = DungeonRuntime::Enabled() && DungeonRuntime::HasRoster(map, bot);
    if (rosterDriven ? DungeonRuntime::IsCleared(map, bot) : IsDungeonFullyCleared(map, leader))
    {
        note("every boss on this map counts as cleared");
        if (sBotMgr->IsAutoDungeonModeEnabled(leader->GetGUID()))
        {
            LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()),
                "AutoDungeon: bot '{}' -- every boss on this map is cleared, standing down (not pulling trash).",
                bot->GetName());
            sBotMgr->SetAutoDungeonMode(leader->GetGUID(), false);
        }
        return;
    }

    // Nothing starts - no pull, no walk to the next boss - until the group has caught up and recovered.
    std::string const waitReason = AutoDungeonWaitReason(bot, group);
    if (!waitReason.empty())
    {
        note(("waiting: " + waitReason).c_str());
        BotMovement::ForceReleaseOwner(bot, MoveOwner::AutoDungeon);
        return;
    }

    // 1. Pull nearby hostile creature
    Unit* target = nullptr;
    GrindHostileUnitCheck check(bot, GrindSearchRadius(), 255);
    Acore::UnitLastSearcher<GrindHostileUnitCheck> searcher(bot, target, check);
    Cell::VisitObjects(bot, searcher, GrindSearchRadius());

    if (target)
    {
        uint32 activeSpec = bot->GetPlayerSetting("core.ascension_active_spec", 0).value;
        BotAI::SpecStrategyRuntime& tankRuntime = BotAI::SpecStrategyRegistry::GetRuntime(bot->GetGUID());
        uint32 now = getMSTime();

        // 1. Tank autonomous PrePull execution
        BotAI::PrePullResult tankPreRes = BotAI::SpecStrategyRegistry::ExecutePrePullStrategy(bot, group, 100);
        if (tankPreRes == BotAI::PrePullResult::ActionExecuted || tankPreRes == BotAI::PrePullResult::Waiting)
        {
            return;
        }

        // 2. Scan group members: Healer PrePull and group member setup
        for (GroupReference const* ref = group->GetFirstMember(); ref; ref = ref->next())
        {
            Player* member = ref->GetSource();
            if (!member || member == bot || !member->IsAlive())
                continue;

            BotAI::PrePullResult memPreRes = BotAI::SpecStrategyRegistry::ExecutePrePullStrategy(member, group, 100);
            if (memPreRes == BotAI::PrePullResult::ActionExecuted)
            {
                return;
            }
        }

        // Baron Rivendare (Stratholme): his SmartAI shuts the door of his room (spawn 35848, at 4033 -3365) the moment he is engaged, and whoever stands
        // outside is locked out of the fight; he also resets when the fight drifts toward the hall. So the party is pulled from INSIDE the room, all
        // of it: the tank walks in to the first yards behind the door (26 yd short of him, outside his own aggro), everybody follows, and only then
        // is he pulled (60 s at most, so one member that cannot get in does not hold the run).
        if (DungeonRuntime::Enabled() && target->GetTypeId() == TYPEID_UNIT && target->GetEntry() == 10440 && bot->GetMapId() == 329)
        {
            constexpr float STAGE_X = 4033.0f, STAGE_Y = -3354.0f, STAGE_Z = 115.5f;
            constexpr float INSIDE_Y = -3363.0f;  // the door line is at -3365: a member has to be two yards past it
            static std::unordered_map<ObjectGuid, uint32> baronGatherSince;
            static std::unordered_map<ObjectGuid, uint32> baronReleasedUntil;
            uint32& since = baronGatherSince[bot->GetGUID()];
            uint32& released = baronReleasedUntil[bot->GetGUID()];
            bool allInside = bot->GetPositionY() > INSIDE_Y || (released && int32(released - now) > 0);
            for (GroupReference const* ref = group->GetFirstMember(); ref && allInside; ref = ref->next())
                if (Player* member = ref->GetSource(); member && member != bot && member->IsAlive() && member->GetMapId() == bot->GetMapId() &&
                    (member->GetPositionY() <= INSIDE_Y || member->GetDistance(bot) > 14.0f))
                    allInside = false;
            if (!allInside && since && now - since >= 60000)
                released = now + 180000;  // waited long enough: pull, and do not wait again for three minutes
            if (!allInside && !(released && int32(released - now) > 0) && (!since || now - since < 60000))
            {
                if (!since)
                    since = now;
                // Ten seconds at the door and still not all in (the hall behind keeps sending skeletons at the stragglers): the party is put in the
                // room, on the staging point, the way a summon does it.
                if (now - since > 10000 && bot->GetExactDist2d(STAGE_X, STAGE_Y) < 40.0f)
                {
                    LOG_INFO("module.coa-playerbots", "AutoDungeon: tank '{}' and the group are moved into Baron's room.", bot->GetName());
                    for (GroupReference const* ref = group->GetFirstMember(); ref; ref = ref->next())
                        if (Player* member = ref->GetSource(); member && member->IsAlive() && member->IsInWorld() && member->GetMapId() == bot->GetMapId())
                            member->NearTeleportTo(STAGE_X + frand(-2.5f, 2.5f), STAGE_Y + frand(-1.5f, 1.5f), STAGE_Z, member->GetOrientation());
                    since = now - 5000;
                    return;
                }
                // The tank goes well in, so that the members trailing it stand inside too.
                if (bot->GetPositionY() < STAGE_Y - 2.0f && bot->GetExactDist(STAGE_X, STAGE_Y, STAGE_Z) > 3.0f)
                    BotMovement::MoveTo(bot, MoveOwner::AutoDungeon, STAGE_X, STAGE_Y, STAGE_Z);
                else
                    BotMovement::ForceReleaseOwner(bot, MoveOwner::AutoDungeon);
                note("gathering the group inside Baron's room");
                return;
            }
            since = 0;
        }

        // Baron Rivendare (Stratholme) shuts the door of his room behind the party at the pull and resets when the fight drifts out of it.
        // Loken (Halls of Lightning) shocks everybody for more the FARTHER they stand from him (Pulsing Shockwave), from the moment he is pulled: a
        // group that trails the tank by sixty yards dies on the way up while the tank fights. He is not pulled until everybody is at the tank
        // (45 s at most, so one member that cannot get there does not hold the run).
        if (DungeonRuntime::Enabled() && target->GetTypeId() == TYPEID_UNIT && target->GetEntry() == 28923)
        {
            static std::unordered_map<ObjectGuid, uint32> gatherSince;
            uint32& since = gatherSince[bot->GetGUID()];
            bool allClose = true;
            for (GroupReference const* ref = group->GetFirstMember(); ref; ref = ref->next())
                if (Player* member = ref->GetSource(); member && member != bot && member->IsAlive() && member->GetMapId() == bot->GetMapId() && member->GetDistance(bot) > 12.0f)
                    allClose = false;
            if (!allClose && (!since || now - since < 45000))
            {
                if (!since)
                    since = now;
                BotMovement::ForceReleaseOwner(bot, MoveOwner::AutoDungeon);
                note("gathering the group before Loken");
                return;
            }
            since = 0;
        }

        // 3. Evaluate group pull readiness
        BotAI::PullReadinessInfo pullInfo = BotAI::SpecStrategyRegistry::EvaluateGroupPullReadiness(bot, group);
        if (!pullInfo.IsReady())
        {
            note((std::string("pull not ready: ") + pullInfo.reason).c_str());
            if (now >= tankRuntime.lastLogTimeMs + 2000 || tankRuntime.lastLoggedPullReason != pullInfo.reason)
            {
                tankRuntime.lastLogTimeMs = now;
                tankRuntime.lastLoggedPullReason = pullInfo.reason;
                LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "PullAI: tank='{}' spec={} TankReady={} HealerReady={} PullReady=false reason='{}'",
                    bot->GetName(), activeSpec, pullInfo.tankReady, pullInfo.healerReady, pullInfo.reason);
            }
            return;
        }

        if (now >= tankRuntime.lastLogTimeMs + 2000 || tankRuntime.lastLoggedPullReason != "Ready")
        {
            tankRuntime.lastLogTimeMs = now;
            tankRuntime.lastLoggedPullReason = "Ready";
            LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "PullAI: tank='{}' spec={} TankReady=true HealerReady=true PullReady=true target='{}'",
                bot->GetName(), activeSpec, target->GetName());
        }

        // Administrative release: tank ready to pull, clear pathing movement
        BotMovement::ForceReleaseOwner(bot, MoveOwner::AutoDungeon);
        bot->Attack(target, true);
        return;
    }

    // 2. The roster-driven path: scripted events, objectives, wings, room clears (dungeon/DungeonRuntime.cpp).
    if (rosterDriven)
    {
        DungeonRuntime::Advance(bot, group, note);
        return;
    }

    // 2b. Fallback for a map without a roster: head toward the next uncleared dungeon encounter boss, in real encounter order where
    // that data exists (BotDungeonEncounters, backed by the same DungeonEncounter/DBC data the
    // client tracks), falling back to nearest-distance only for a boss with no encounter row at
    // all (a plain CREATURE_FLAG_EXTRA_DUNGEON_BOSS flag with nothing formally tracked).
    CreatureDataContainer const& allCreatures = sObjectMgr->GetAllCreatureData();

    struct BossCandidate
    {
        uint64 spawnId;
        Position pos;
        int32 encounterIndex; // -1 when this boss has no DungeonEncounter row
        float distSq;
    };
    std::vector<BossCandidate> candidates;

    for (auto const& [spawnId, data] : allCreatures)
    {
        if (data.mapid != map->GetId())
            continue;

        bool hasEncounterData = BotDungeonEncounters::HasEncounterData(map, data.id);
        bool cleared = hasEncounterData
            ? BotDungeonEncounters::IsEncounterCompleted(map, data.id)
            : sBotMgr->IsBossCleared(leader->GetGUID(), data.id);
        if (cleared)
            continue;

        CreatureTemplate const* cinfo = sObjectMgr->GetCreatureTemplate(data.id);
        if (!cinfo)
            continue;

        bool isBoss = cinfo->HasFlagsExtra(CREATURE_FLAG_EXTRA_DUNGEON_BOSS) || (cinfo->rank == CREATURE_ELITE_WORLDBOSS);
        if (!isBoss)
            continue;

        float dx = data.posX - bot->GetPositionX();
        float dy = data.posY - bot->GetPositionY();
        float dz = data.posZ - bot->GetPositionZ();

        BossCandidate candidate;
        candidate.spawnId = spawnId;
        candidate.pos.Relocate(data.posX, data.posY, data.posZ);
        candidate.encounterIndex = BotDungeonEncounters::GetEncounterOrderIndex(map, data.id);
        candidate.distSq = dx * dx + dy * dy + dz * dz;
        candidates.push_back(candidate);
    }

    // Leave out bosses the group could not reach lately; if that leaves nothing, try them all again rather than stand still.
    {
        uint32 const nowMs = getMSTime();
        std::vector<BossCandidate> reachable;
        for (BossCandidate const& candidate : candidates)
        {
            auto skip = _autoDungeonUnreachableUntil.find({ leader->GetGUID(), candidate.spawnId });
            if (skip != _autoDungeonUnreachableUntil.end() && int32(skip->second - nowMs) > 0)
                continue;
            reachable.push_back(candidate);
        }
        if (!reachable.empty())
            candidates.swap(reachable);
    }

    BossCandidate const* chosen = nullptr;

    // Commit-and-hold: if the previously-committed boss is still a candidate, keep heading there
    // rather than re-ranking -- only a boss that's dropped out of the candidate list (cleared, or
    // no longer present) releases the commitment.
    auto committedIt = _autoDungeonCommittedBoss.find(leader->GetGUID());
    if (committedIt != _autoDungeonCommittedBoss.end())
    {
        for (BossCandidate const& candidate : candidates)
        {
            if (candidate.spawnId == committedIt->second)
            {
                chosen = &candidate;
                break;
            }
        }
        if (!chosen)
            _autoDungeonCommittedBoss.erase(committedIt);
    }

    if (!chosen && !candidates.empty())
    {
        // Prefer real encounter order (lowest encounterIndex = next in the intended kill order)
        // over any candidate with no encounter data at all; among candidates with no encounter
        // data anywhere in this map, fall back to nearest-distance exactly as before.
        bool anyHasEncounterData = std::any_of(candidates.begin(), candidates.end(),
            [](BossCandidate const& c) { return c.encounterIndex >= 0; });

        auto best = candidates.begin();
        for (auto it = candidates.begin() + 1; it != candidates.end(); ++it)
        {
            if (anyHasEncounterData)
            {
                // Missing encounter data sorts after every real encounter index.
                int32 bestKey = best->encounterIndex >= 0 ? best->encounterIndex : INT32_MAX;
                int32 itKey = it->encounterIndex >= 0 ? it->encounterIndex : INT32_MAX;
                if (itKey < bestKey || (itKey == bestKey && it->distSq < best->distSq))
                    best = it;
            }
            else if (it->distSq < best->distSq)
                best = it;
        }
        chosen = &*best;
        _autoDungeonCommittedBoss[leader->GetGUID()] = chosen->spawnId;
    }

    if (!chosen)
        note("no uncleared boss to head for");
    if (chosen)
    {
        note("heading for the next boss");
        uint64 bestBossSpawnId = chosen->spawnId;
        Position const& bestBossPos = chosen->pos;
        // Navigate() (not the old single-shot MoveTo) so the boss approach gets the same
        // repath/detour recovery ladder grind/quest travel already rely on, chained through
        // forceDestination=false legs (see BotMovement.cpp's IssueLeg) instead of one long call
        // that would force-shortcut straight through a wall when the navmesh path doesn't quite
        // reach the boss's exact spawn point.
        NavStatus status = BotMovement::Navigate(bot, MoveOwner::AutoDungeon, bestBossSpawnId,
            bestBossPos.GetPositionX(), bestBossPos.GetPositionY(), bestBossPos.GetPositionZ(), 8.0f);
        if (status == NavStatus::Stuck)
        {
            // Genuinely unreachable from here (recovery ladder exhausted) -- let go rather than
            // wedging the tank on this boss forever; the next tick's scan will reconsider every
            // uncleared boss, including this one, once the bot has moved.
            LOG_ERROR(BotAI::BotDebugLog::LoggerName(bot->GetGUID()),
                "AutoDungeon: bot '{}' could not reach boss spawn {} -- giving up on this approach for now.",
                bot->GetName(), bestBossSpawnId);
            // Administrative release: navigate unreachable, clear dungeon approach
            BotMovement::ForceReleaseOwner(bot, MoveOwner::AutoDungeon);
            // Release the commitment too -- otherwise the next tick's commit-and-hold check would
            // find this same still-uncleared boss and immediately recommit to the exact spawn that
            // was just found unreachable, defeating the point of giving up on it.
            MarkBossUnreachable(leader->GetGUID(), bestBossSpawnId);
        }
        else
        {
            // The ladder is not exhausted but the group does not get any closer (Navigate keeps returning "moving" while every leg is refused):
            // give the boss up after a while of that, the same way.
            AutoDungeonBossProgress& progress = _autoDungeonBossProgress[leader->GetGUID()];
            uint32 const nowMs = getMSTime();
            float const dist = std::hypot(bestBossPos.GetPositionX() - bot->GetPositionX(), bestBossPos.GetPositionY() - bot->GetPositionY());
            if (progress.spawnId != bestBossSpawnId)
                progress = AutoDungeonBossProgress{ bestBossSpawnId, dist, nowMs, 0 };
            else
            {
                progress.stalledMs += std::min<uint32>(nowMs - progress.lastTickMs, 1000);
                progress.lastTickMs = nowMs;
                if (dist < progress.bestDist - 8.0f)
                {
                    progress.bestDist = dist;
                    progress.stalledMs = 0;
                }
                else if (progress.stalledMs > AUTO_DUNGEON_STALL_MS && !bot->IsInCombat())
                {
                    LOG_ERROR(BotAI::BotDebugLog::LoggerName(bot->GetGUID()),
                        "AutoDungeon: bot '{}' has not got closer to boss spawn {} in {} s ({:.0f} yd away) -- leaving it for {} min.",
                        bot->GetName(), bestBossSpawnId, progress.stalledMs / 1000, dist, AUTO_DUNGEON_UNREACHABLE_MS / 60000);
                    BotMovement::ForceReleaseOwner(bot, MoveOwner::AutoDungeon);
                    MarkBossUnreachable(leader->GetGUID(), bestBossSpawnId);
                }
            }
        }
        // Arrived/Moving/Blocked: nothing else to do this tick -- Navigate() already issued
        // (or is still working through) whatever movement is needed, same as the old dist<=8.0f
        // check's implicit "close enough, stop calling MoveTo" behavior for Arrived.
    }
}

// Maps a gathering skill to the real spell that gathers it -- returns 0 for anything else
// SkillByLockType can produce (lockpicking/fishing/inscription aren't "gathering" here).
uint32 GatheringSpellFor(SkillType skillId)
{
    if (skillId == SKILL_HERBALISM)
        return SPELL_HERB_GATHERING;
    if (skillId == SKILL_MINING)
        return SPELL_MINING;
    if (skillId == SKILL_WOODCUTTING)
        return SPELL_WOODCUTTING_GATHER;
    return 0;
}

// The real eligibility check Spell::CanOpenLock itself makes at cast time (Spell.cpp), against
// one already-known GameObject -- shared by GatherableNodeCheck (deciding what's worth walking
// toward across a whole area scan) and TryContinueGatherWalk (re-checking this exact node once
// the bot has actually arrived). Returns 0 if this bot's skill can't open it (or it isn't a
// herbalism/mining node at all).
uint32 GatherSpellForNode(Player const* bot, GameObject* go)
{
    LockEntry const* lockInfo = sLockStore.LookupEntry(go->GetGOInfo()->GetLockId());
    if (!lockInfo)
        return 0;

    for (uint8 i = 0; i < MAX_LOCK_CASE; ++i)
    {
        if (lockInfo->Type[i] != LOCK_KEY_SKILL)
            continue;

        SkillType skillId = SkillByLockType(LockType(lockInfo->Index[i]));
        uint32 spellId = GatheringSpellFor(skillId);
        if (spellId && uint32(bot->GetSkillValue(skillId)) >= lockInfo->Skill[i])
            return spellId;
    }
    return 0;
}

// The only correct "can I cast at this node from here" test is the one the spell itself will
// run: Spell::CheckRange hands the GameObject to GameObject::IsAtInteractDistance along with the
// spell being cast, and that accounts for the node's own display bounds. The gathering code used
// to approximate it with GetDistance(node) <= INTERACTION_DISTANCE, which measures on a different
// basis -- Object::GetDistance subtracts both objects' bounding radii -- so a node with a
// sizeable model reported five yards while the spell still saw the bot as out of range. Confirmed
// live: 8040 of 8042 casts failed with SPELL_FAILED_OUT_OF_RANGE, almost all against Wild Mustard
// (GameObject size 1.5). Asking the engine removes the mismatch instead of tuning a magic number.
bool IsInGatherRange(Player* bot, GameObject* node, uint32 gatherSpellId)
{
    return node->IsAtInteractDistance(bot, sSpellMgr->GetSpellInfo(gatherSpellId));
}

bool IsGatherNodeOnRetryCooldown(BotAIState const& state, ObjectGuid nodeGuid)
{
    auto itr = state.gatherNodeRetryAtMs.find(nodeGuid);
    return itr != state.gatherNodeRetryAtMs.end() && itr->second > uint32(GameTime::GetGameTimeMS().count());
}

// Expired entries are dropped here rather than on a timer: the gather code is the only reader of
// the map, so pruning on write keeps it bounded without any per-frame work.
void SetGatherNodeRetryCooldown(BotAIState& state, ObjectGuid nodeGuid)
{
    uint32 nowMs = uint32(GameTime::GetGameTimeMS().count());
    for (auto itr = state.gatherNodeRetryAtMs.begin(); itr != state.gatherNodeRetryAtMs.end();)
        itr = (itr->second <= nowMs) ? state.gatherNodeRetryAtMs.erase(itr) : std::next(itr);

    state.gatherNodeRetryAtMs[nodeGuid] = nowMs + GATHER_NODE_RETRY_MS;
}

// One bot at a time per node, shared by solo gathering and gather-while-following, so two
// grouped companions do not walk to the same herb. Key is the node's guid, value is the
// claiming bot. Released when the gather finishes, is abandoned, or the bot is Forgotten.
std::unordered_map<ObjectGuid, ObjectGuid> claimedGatherNodes;

bool IsGatherNodeClaimedByOther(ObjectGuid nodeGuid, ObjectGuid botGuid)
{
    auto itr = claimedGatherNodes.find(nodeGuid);
    return itr != claimedGatherNodes.end() && itr->second != botGuid;
}

void ClaimGatherNode(ObjectGuid nodeGuid, ObjectGuid botGuid)
{
    for (auto itr = claimedGatherNodes.begin(); itr != claimedGatherNodes.end();)
        itr = (itr->second == botGuid) ? claimedGatherNodes.erase(itr) : std::next(itr);
    claimedGatherNodes[nodeGuid] = botGuid;
}

void ReleaseGatherClaim(ObjectGuid botGuid)
{
    for (auto itr = claimedGatherNodes.begin(); itr != claimedGatherNodes.end();)
        itr = (itr->second == botGuid) ? claimedGatherNodes.erase(itr) : std::next(itr);
}

// Loot ids of chest-type objects whose every loot row requires a quest. Filled once at startup by
// BotAI::LoadGatherLootData -- the split is static data, so there's no reason to re-derive it.
std::unordered_set<uint32> _questOnlyGameObjectLoot;

// A node whose loot is entirely quest drops opens empty for anyone without that quest; a real
// client doesn't even highlight it for them. Wild Mustard in Dalaran is the case confirmed live:
// its only loot row is QuestRequired, level 80 bots are relocated to Dalaran, and 174 of them spent
// their gathering on the same 7 quest herbs, 984 successful casts for a single real gather.
// Mixed nodes -- ordinary herbs that also carry a quest drop -- are deliberately not excluded:
// 51 such templates with 4300 spawns exist, and hiding them would remove real gathering.
bool YieldsNothingForBot(GameObject const* go, Player const* bot)
{
    uint32 lootId = go->GetGOInfo()->GetLootId();
    return _questOnlyGameObjectLoot.count(lootId) && !LootTemplates_Gameobject.HaveQuestLootForPlayer(lootId, bot);
}

// Gameobject loot-table ids (== GameObjectTemplate::data1 for herbalism/mining nodes, the same
// field ResolveGatherLocationForItem's own join in BotMgr.cpp uses) that can yield a given item,
// built once from gameobject_loot_template and cached process-wide -- same reasoning and shape as
// BotMgr's GatherableCatalog(). Backs the targeted search a guild gather order uses: without this,
// TryStartGathering only ever grabbed whichever node was nearest regardless of type, so an order
// for one specific item sat at 0 progress indefinitely whenever the bot's teleport spot didn't
// happen to still have that exact node up (already consumed, or picked up by someone else first)
// -- confirmed live 2026-09-29, 7 of 9 in-progress guild gather orders stuck at 0 gathered after
// several minutes of the bot actively (and uselessly) gathering *other* nodes nearby instead.
std::unordered_map<uint32, std::unordered_set<uint32>> const& GatherLootIdsByItem()
{
    static std::unordered_map<uint32, std::unordered_set<uint32>> map = []
    {
        std::unordered_map<uint32, std::unordered_set<uint32>> result;
        QueryResult res = WorldDatabase.Query("SELECT Item, Entry FROM gameobject_loot_template");
        if (res)
        {
            do
            {
                Field* fields = res->Fetch();
                result[fields[0].Get<uint32>()].insert(fields[1].Get<uint32>());
            } while (res->NextRow());
        }
        return result;
    }();
    return map;
}

// Every item id real open-water fishing (SPELL_FISHING, cast by TryStartFishing) can produce
// anywhere, cached process-wide the same way as GatherLootIdsByItem. Backs a guild fishing order:
// TryStartGathering has no idea what fishing is, so a fish-entry order needs its own branch in
// UpdateSoloWorld driving TryStartFishing/TryFinishFishing instead.
bool IsFishSourcedItem(uint32 itemEntry)
{
    static std::unordered_set<uint32> const items = []
    {
        std::unordered_set<uint32> result;
        QueryResult res = WorldDatabase.Query("SELECT DISTINCT Item FROM fishing_loot_template");
        if (res)
        {
            do
            {
                result.insert(res->Fetch()[0].Get<uint32>());
            } while (res->NextRow());
        }
        return result;
    }();
    return items.count(itemEntry) != 0;
}

// Same shrinking-radius nearest-in-range shape as GrindHostileUnitCheck, but for a lockable
// herbalism/mining node this bot's own skill can actually open. Fills in gatherSpellId with
// whichever of the two gathering spells applies to whatever node is found. Nodes this bot has
// recently failed on are skipped, so a single unreachable node can't monopolise every scan.
// requiredItemEntry, when non-zero (an active targeted guild gather order), additionally rejects
// any node whose loot table can't produce that item -- otherwise this is the same "whatever's
// closest and openable" scan idle solo gathering uses.
class GatherableNodeCheck
{
public:
    GatherableNodeCheck(Player const* bot, float range, uint32& gatherSpellId, BotAIState const& state,
        uint32 requiredItemEntry = 0)
        : _bot(bot), _range(range), _gatherSpellId(gatherSpellId), _state(state), _requiredItemEntry(requiredItemEntry) { }

    bool operator()(GameObject* go)
    {
        if (!go->isSpawned() || !_bot->IsWithinDistInMap(go, _range))
            return false;

        if (IsGatherNodeOnRetryCooldown(_state, go->GetGUID()))
            return false;

        if (IsGatherNodeClaimedByOther(go->GetGUID(), _bot->GetGUID()))
            return false;

        if (YieldsNothingForBot(go, _bot))
            return false;

        if (_requiredItemEntry)
        {
            auto const& lootIdsByItem = GatherLootIdsByItem();
            auto itr = lootIdsByItem.find(_requiredItemEntry);
            if (itr == lootIdsByItem.end() || !itr->second.count(go->GetGOInfo()->GetLootId()))
                return false;
        }

        uint32 spellId = GatherSpellForNode(_bot, go);
        if (!spellId)
            return false;

        _gatherSpellId = spellId;
        _range = _bot->GetDistance(go); // shrink the search radius to the closest hit so far
        return true;
    }

private:
    Player const* _bot;
    float _range;
    uint32& _gatherSpellId;
    BotAIState const& _state;
    uint32 _requiredItemEntry;
};

// Checked every idle-solo tick while a gathering cast (started by TryStartGathering) is
// underway. Player::IsNonMeleeSpellCast reflects the real, skill-adjusted cast time --  not
// instant -- so this just waits for it to actually finish before deciding what happened.
// Success or failure, EffectOpenLock (Spell.cpp) already did the real work: on success it
// calls SendLoot itself, exactly as if this were HandleLootOpcode; on failure (interrupted,
// moved out of range mid-cast, etc.) bot->GetLootGUID() simply never becomes the node's guid
// and this quietly does nothing. Same "open, take everything, release" shape as
// TryAutoLootDeadTarget, just against the node's own Loot instead of a creature's, and with no
// separate open step needed since the spell effect already did that part.
void TryFinishGathering(Player* bot, BotAIState& state)
{
    if (bot->IsNonMeleeSpellCast(false))
        return; // still casting -- check again next tick

    ObjectGuid nodeGuid = state.gatherTargetGuid;
    state.gatherTargetGuid = ObjectGuid::Empty; // one-shot regardless of outcome below
    ReleaseGatherClaim(bot->GetGUID());

    GameObject* node = ObjectAccessor::GetGameObject(*bot, nodeGuid);
    if (!node || bot->GetLootGUID() != node->GetGUID())
    {
        // A cast that started fine can still end without opening anything -- interrupted, or the
        // node despawned mid-cast. Without the cooldown the next scan re-picks the same node.
        SetGatherNodeRetryCooldown(state, nodeGuid);
        LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotAI: bot '{}' got nothing from node {} ({}).",
            bot->GetName(), nodeGuid.ToString(), node ? "cast ended without opening the node" : "node gone");
        return;
    }

    bool wasAlreadyLooted = node->loot.isLooted();
    if (!wasAlreadyLooted)
        BotAI::TakeAllLoot(bot, node->loot);

    // Always close the loot window once it opened, empty or not, exactly as a real client does.
    // WorldSession::DoLootRelease is the only place a fully looted chest-type node is moved to
    // GO_JUST_DEACTIVATED (despawn, then respawn with fresh loot) and has its loot cleared. The
    // old early return on an already-looted node skipped that, so the node stayed open and empty
    // forever and every later bot re-opened it -- confirmed live: 2269 "already looted" results
    // across only 7 distinct nodes in four minutes, against a single real gather. Releasing here
    // also un-sticks any node some earlier opener left in that state.
    WorldPacket releasePacket;
    releasePacket << node->GetGUID();
    bot->GetSession()->HandleLootReleaseOpcode(releasePacket);

    if (wasAlreadyLooted)
    {
        SetGatherNodeRetryCooldown(state, nodeGuid);
        LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotAI: bot '{}' got nothing from node {} (already looted, released).",
            bot->GetName(), nodeGuid.ToString());
        return;
    }

    LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotAI: bot '{}' gathered from node {} {}.", bot->GetName(), node->GetEntry(),
        nodeGuid.ToString());
}

// Shared by both entry points (already in range on the scan, or arrived after a walk) so the
// cast and its failure handling live in exactly one place. A failed cast puts the node on
// retry cooldown: before this, gatherTargetGuid was simply left unset on failure, the next scan
// found the same node again, and the bot looped scan -> walk -> fail indefinitely.
//
// Arriving is not the same as standing still. The walk's MovePoint targets the node's centre, so
// the bot crosses into interact distance while still walking, and Spell::CheckCast refuses any
// cast-time spell while Unit::isMoving() -- confirmed live: once the range mismatch was fixed, all
// 2051 failures in the next four minutes were SPELL_FAILED_MOVING. Stopping and casting in the
// same tick isn't enough either, because the movement flags only clear once the stop has been
// processed, so the cast is handed back to TryContinueGatherWalk for the following tick.
void CastGatherAt(Player* bot, BotAIState& state, GameObject* node, uint32 gatherSpellId)
{
    // Administrative release: bot arrived in range of node
    BotMovement::ForceReleaseOwner(bot, MoveOwner::Gather);

    if (bot->isMoving())
    {
        // Administrative stop: halt physical movement before casting
        BotMovement::ForceStopOwner(bot, MoveOwner::Gather);
        state.gatherWalkTargetGuid = node->GetGUID();
        if (!state.gatherWalkTimeoutMs)
            state.gatherWalkTimeoutMs = GATHER_WALK_TIMEOUT_MS;
        return;
    }

    state.gatherWalkTimeoutMs = 0;

    if (bot->IsMounted())
        BotMovement::RequestDismount(bot, MoveOwner::Gather, DismountReason::ActionForbidden);

    SpellCastResult result = bot->CastSpell(node, gatherSpellId, false);
    if (result == SPELL_CAST_OK)
    {
        state.gatherTargetGuid = node->GetGUID();
        LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotAI: bot '{}' cast gathering spell {} on node {} {}.",
            bot->GetName(), gatherSpellId, node->GetEntry(), node->GetGUID().ToString());
        return;
    }

    SetGatherNodeRetryCooldown(state, node->GetGUID());
    LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotAI: bot '{}' failed gathering spell {} on node {} (result {}), "
        "skipping it for {}s.", bot->GetName(), gatherSpellId, node->GetEntry(), uint32(result),
        GATHER_NODE_RETRY_MS / IN_MILLISECONDS);
}

void AbandonGatherWalk(Player* bot, BotAIState& state, char const* reason)
{
    LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotAI: bot '{}' abandoned gather walk ({}).", bot->GetName(), reason);
    SetGatherNodeRetryCooldown(state, state.gatherWalkTargetGuid);
    state.gatherWalkTargetGuid = ObjectGuid::Empty;
    ReleaseGatherClaim(bot->GetGUID());
    // Administrative release: abandoned gather walk
    BotMovement::ForceReleaseOwner(bot, MoveOwner::Gather);
}

// Checked every idle-solo tick while state.gatherWalkTargetGuid is set (a node TryStartGathering
// found but was too far to cast at yet). Deliberately does NOT touch movement while still out of
// range -- the MovePoint TryStartGathering already issued keeps running on its own; re-checking
// or re-issuing it here was the original bug (see gatherWalkTargetGuid's own comment in
// BotAIState). Arrival is judged by the same engine check the cast will use (IsInGatherRange),
// and a walk that never gets there within GATHER_WALK_TIMEOUT_MS is abandoned with the node put
// on retry cooldown, so an unreachable node can't hold the bot forever.
void TryContinueGatherWalk(Player* bot, uint32 diff, BotAIState& state)
{
    GameObject* node = ObjectAccessor::GetGameObject(*bot, state.gatherWalkTargetGuid);
    if (!node || !node->isSpawned())
    {
        state.gatherWalkTargetGuid = ObjectGuid::Empty;
        ReleaseGatherClaim(bot->GetGUID());
        // Administrative release: node despawned
        BotMovement::ForceReleaseOwner(bot, MoveOwner::Gather);
        return;
    }

    uint32 gatherSpellId = GatherSpellForNode(bot, node);
    if (!gatherSpellId)
    {
        AbandonGatherWalk(bot, state, "skill no longer matches node");
        return;
    }

    // Counted on every tick of the walk, including the in-range ticks spent waiting for the bot to
    // stop -- if the budget only ran while out of range, a bot whose movement flags never cleared
    // would bounce between here and CastGatherAt forever.
    bool inRange = IsInGatherRange(bot, node, gatherSpellId);
    if (state.gatherWalkTimeoutMs <= diff)
    {
        AbandonGatherWalk(bot, state, inRange ? "never stopped moving at the node" : "never reached interact distance");
        return;
    }

    if (BotMovement::GetMountState(bot) == MountState::MountCasting)
    {
        return; // Casting mount; wait for cast to finish, do not burn walk timeout
    }

    state.gatherWalkTimeoutMs -= diff;

    if (!inRange)
    {
        float dist = bot->GetDistance(node);
        if (dist >= 90.0f && !bot->IsMounted())
        {
            if (BotMovement::RequestMount(bot, MoveOwner::Gather, dist))
                return;
        }

        MoveBotToPoint(bot, MoveOwner::Gather, node->GetPositionX(), node->GetPositionY(), node->GetPositionZ());
        return; // still walking toward node
    }

    state.gatherWalkTargetGuid = ObjectGuid::Empty;
    CastGatherAt(bot, state, node, gatherSpellId);
}

// Wide search for a gather order whose close scan came up empty: the known spawn points of the
// order's node types within GATHER_ORDER_SPAWN_SEARCH_RADIUS on this map, nearest first, checked
// against the live object (spawned, openable by this bot, not claimed or on cooldown). Starts the
// walk (or ride) to the first one that qualifies; TryContinueGatherWalk takes it from there.
bool TryWalkToKnownOrderNode(Player* bot, BotAIState& state, uint32 itemEntry, std::vector<uint32> const& nodeEntries)
{
    Map* map = bot->GetMap();
    if (!map || nodeEntries.empty())
        return false;

    float const maxSq = GATHER_ORDER_SPAWN_SEARCH_RADIUS * GATHER_ORDER_SPAWN_SEARCH_RADIUS;
    std::vector<std::pair<float, uint32>> candidates;
    for (uint32 entry : nodeEntries)
    {
        std::vector<SpawnPoint> const* spawns = QuestKB::GameObjectSpawns(entry);
        if (!spawns)
            continue;
        for (SpawnPoint const& spawn : *spawns)
        {
            if (spawn.mapId != bot->GetMapId())
                continue;
            float const dx = spawn.x - bot->GetPositionX();
            float const dy = spawn.y - bot->GetPositionY();
            float const distSq = dx * dx + dy * dy;
            if (distSq <= maxSq)
                candidates.emplace_back(distSq, spawn.spawnId);
        }
    }
    if (candidates.empty())
        return false;
    std::sort(candidates.begin(), candidates.end());

    uint32 gatherSpellId = 0;
    GatherableNodeCheck check(bot, GATHER_ORDER_SPAWN_SEARCH_RADIUS, gatherSpellId, state, itemEntry);
    auto const& store = map->GetGameObjectBySpawnIdStore();
    for (auto const& [distSq, spawnId] : candidates)
    {
        auto range = store.equal_range(spawnId);
        for (auto itr = range.first; itr != range.second; ++itr)
        {
            GameObject* node = itr->second;
            if (!node || !node->IsInWorld() || node->getLootState() != GO_READY || !check(node))
                continue;

            ClaimGatherNode(node->GetGUID(), bot->GetGUID());
            float const dist = bot->GetDistance(node);
            state.gatherWalkTargetGuid = node->GetGUID();
            state.gatherWalkTimeoutMs = std::max<uint32>(GATHER_WALK_TIMEOUT_MS, uint32(dist / 5.0f * IN_MILLISECONDS) + 10000);
            if (dist >= GATHER_ORDER_MOUNT_DISTANCE && !bot->IsMounted() && BotMovement::RequestMount(bot, MoveOwner::Gather, dist))
                return true;
            if (!MoveBotToPoint(bot, MoveOwner::Gather, node->GetPositionX(), node->GetPositionY(), node->GetPositionZ()))
            {
                state.gatherWalkTargetGuid = ObjectGuid::Empty;
                ReleaseGatherClaim(bot->GetGUID());
                return false;
            }
            return true;
        }
    }
    return false;
}

// Called from the idle-solo routine (same scope as TryGrindWhenSolo), only when no gathering
// cast or walk is already in progress. Scans for a nearby eligible node and either casts the
// real gathering spell at it immediately (already in range) or starts walking toward it and
// hands off to TryContinueGatherWalk for the rest -- either way, exactly what a player's own
// right-click on the node would trigger. Returns true if it did anything at all (moving counts,
// not just casting) so the caller knows not to also try grinding this tick.
bool TryStartGathering(Player* bot, uint32 diff, BotAIState& state, uint32 requiredItemEntry)
{
    if (state.nextGatherScanMs > diff)
    {
        state.nextGatherScanMs -= diff;
        return false;
    }
    state.nextGatherScanMs = requiredItemEntry ? GATHER_ORDER_SCAN_INTERVAL_MS : GATHER_SCAN_INTERVAL_MS;

    // A targeted order is worth searching further for than idle ambient gathering: the bot was
    // deliberately sent here for this one item, not just topping up materials on the way past.
    float searchRadius = requiredItemEntry ? GATHER_ORDER_SEARCH_RADIUS : GATHER_SEARCH_RADIUS;

    uint32 gatherSpellId = 0;
    GameObject* node = nullptr;
    GatherableNodeCheck check(bot, searchRadius, gatherSpellId, state, requiredItemEntry);
    Acore::GameObjectLastSearcher<GatherableNodeCheck> searcher(bot, node, check);
    Cell::VisitObjects(bot, searcher, searchRadius);

    if (!node || !gatherSpellId)
        return false;

    ClaimGatherNode(node->GetGUID(), bot->GetGUID());

    if (!IsInGatherRange(bot, node, gatherSpellId))
    {
        state.gatherWalkTargetGuid = node->GetGUID();
        state.gatherWalkTimeoutMs = GATHER_WALK_TIMEOUT_MS;

        float dist = bot->GetDistance(node);
        if (dist >= (requiredItemEntry ? GATHER_ORDER_MOUNT_DISTANCE : 90.0f) && !bot->IsMounted())
        {
            if (BotMovement::RequestMount(bot, MoveOwner::Gather, dist))
                return true; // Mount cast initiated; TryContinueGatherWalk will resume walk after cast
        }

        if (!MoveBotToPoint(bot, MoveOwner::Gather, node->GetPositionX(), node->GetPositionY(), node->GetPositionZ()))
        {
            state.gatherWalkTargetGuid = ObjectGuid::Empty;
            ReleaseGatherClaim(bot->GetGUID());
            return false;
        }

        return true;
    }

    CastGatherAt(bot, state, node, gatherSpellId);
    return true;
}

bool GroupMemberInCombat(Group* group)
{
    if (!group)
        return false;
    for (GroupReference* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
    {
        if (Player* member = itr->GetSource())
            if (member->IsInCombat())
                return true;
    }
    return false;
}

// Grouped companions following a real player pick up herbalism/mining nodes they walk past,
// using the same GatherSpellForNode / CastGatherAt path as solo gathering (real spells, so
// skill-ups apply). Not used during farm mode, Stay, group combat, or when the leader is
// another bot. Returns true while a gather is in progress so the caller can skip follow.
bool TryGatherWhileFollowing(Player* bot, uint32 diff, BotAIState& state)
{
    auto abandonIfBusy = [&]() -> bool
    {
        if (!state.gatherTargetGuid.IsEmpty() || !state.gatherWalkTargetGuid.IsEmpty())
        {
            if (!state.gatherTargetGuid.IsEmpty())
            {
                // Do not interrupt a cast already underway; finish it next ticks if possible.
                if (bot->IsNonMeleeSpellCast(false))
                    return true;
                TryFinishGathering(bot, state);
            }
            if (!state.gatherWalkTargetGuid.IsEmpty())
                AbandonGatherWalk(bot, state, "follow-gather conditions no longer hold");
            return true;
        }
        return false;
    };

    if (!sBotMgr->GatherWhileFollowing() || state.farmActive)
        return abandonIfBusy();
    if (state.manualCommand == BotManualCommand::Stay)
        return abandonIfBusy();
    if (!bot->IsAlive() || bot->GetTrader() || bot->IsBeingTeleported())
        return abandonIfBusy();

    Group* group = bot->GetGroup();
    if (!group)
        return abandonIfBusy();

    Player* leader = ObjectAccessor::FindPlayer(group->GetLeaderGUID());
    if (!leader || leader == bot)
        return abandonIfBusy();
    // Only when following a real player, not another bot.
    if (sBotMgr->FindBotPlayer(leader->GetGUID().GetCounter()))
        return abandonIfBusy();

    if (bot->GetMap() && (bot->GetMap()->IsDungeon() || bot->GetMap()->IsRaid() || bot->InBattleground()))
        return abandonIfBusy();

    if (GroupMemberInCombat(group))
        return abandonIfBusy();

    if (bot->GetDistance(leader) > FOLLOW_GATHER_LEADER_RANGE)
        return abandonIfBusy();

    if (bot->GetFreeInventorySpace() == 0)
        return abandonIfBusy();

    if (!state.gatherTargetGuid.IsEmpty())
    {
        TryFinishGathering(bot, state);
        return !state.gatherTargetGuid.IsEmpty() || !state.gatherWalkTargetGuid.IsEmpty() || bot->IsNonMeleeSpellCast(false);
    }
    if (!state.gatherWalkTargetGuid.IsEmpty())
    {
        TryContinueGatherWalk(bot, diff, state);
        return !state.gatherTargetGuid.IsEmpty() || !state.gatherWalkTargetGuid.IsEmpty();
    }

    if (state.nextGatherScanMs > diff)
    {
        state.nextGatherScanMs -= diff;
        return false;
    }
    state.nextGatherScanMs = FOLLOW_GATHER_SCAN_INTERVAL_MS;

    float searchRadius = sBotMgr->GatherFollowRadius();
    uint32 gatherSpellId = 0;
    GameObject* node = nullptr;
    GatherableNodeCheck check(bot, searchRadius, gatherSpellId, state);
    Acore::GameObjectLastSearcher<GatherableNodeCheck> searcher(bot, node, check);
    Cell::VisitObjects(bot, searcher, searchRadius);
    if (!node || !gatherSpellId)
        return false;

    ClaimGatherNode(node->GetGUID(), bot->GetGUID());

    if (!IsInGatherRange(bot, node, gatherSpellId))
    {
        state.gatherWalkTargetGuid = node->GetGUID();
        state.gatherWalkTimeoutMs = FOLLOW_GATHER_WALK_TIMEOUT_MS;
        if (!MoveBotToPoint(bot, MoveOwner::Gather, node->GetPositionX(), node->GetPositionY(), node->GetPositionZ()))
        {
            state.gatherWalkTargetGuid = ObjectGuid::Empty;
            ReleaseGatherClaim(bot->GetGUID());
            return false;
        }
        return true;
    }

    CastGatherAt(bot, state, node, gatherSpellId);
    return !state.gatherTargetGuid.IsEmpty() || !state.gatherWalkTargetGuid.IsEmpty();
}

bool IsFishingPole(Item const* item)
{
    if (!item)
        return false;
    ItemTemplate const* proto = item->GetTemplate();
    return proto && proto->Class == ITEM_CLASS_WEAPON && proto->SubClass == ITEM_SUBCLASS_WEAPON_FISHING_POLE;
}

// Real Fishing (7620) is gated on EquippedItemClass/SubclassMask like any weapon-restricted
// spell -- casting it at all requires a fishing pole in the mainhand slot first. Only equips one
// the bot already owns (bags checked, then equipped bags); doesn't acquire one from a vendor.
// bot->SwapItem is the same real Player method WorldSession::HandleAutoEquipItemSlotOpcode
// itself calls once it's unpacked the client's packet -- calling it directly skips synthesizing
// a packet for a case with no other validation worth reusing.
bool EnsureFishingPoleEquipped(Player* bot, BotAIState& state)
{
    if (IsFishingPole(bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_MAINHAND)))
        return true;

    uint16 mainHandDst = uint16(EQUIPMENT_SLOT_MAINHAND) | (uint16(INVENTORY_SLOT_BAG_0) << 8);
    Item* previousMainHand = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_MAINHAND);
    state.preFishingMainHandGuid = previousMainHand && !BotAI::IsProfessionTool(previousMainHand->GetTemplate())
        ? previousMainHand->GetGUID() : ObjectGuid::Empty;

    for (uint8 slot = INVENTORY_SLOT_ITEM_START; slot < INVENTORY_SLOT_ITEM_END; ++slot)
    {
        if (Item* item = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot); IsFishingPole(item))
        {
            bot->SwapItem(item->GetPos(), mainHandDst);
            return true;
        }
    }
    for (uint8 bag = INVENTORY_SLOT_BAG_START; bag < INVENTORY_SLOT_BAG_END; ++bag)
    {
        Bag* pBag = bot->GetBagByPos(bag);
        if (!pBag)
            continue;
        for (uint32 j = 0; j < pBag->GetBagSize(); ++j)
        {
            if (Item* item = pBag->GetItemByPos(j); IsFishingPole(item))
            {
                bot->SwapItem(item->GetPos(), mainHandDst);
                return true;
            }
        }
    }

    // No fishing pole in bags -- auto-grant a standard Fishing Pole (item 6256)
    if (bot->AddItem(6256, 1))
    {
        for (uint8 slot = INVENTORY_SLOT_ITEM_START; slot < INVENTORY_SLOT_ITEM_END; ++slot)
        {
            if (Item* item = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot); IsFishingPole(item))
            {
                bot->SwapItem(item->GetPos(), mainHandDst);
                return true;
            }
        }
    }

    return false;
}

void RestoreWeaponAfterFishing(Player* bot, BotAIState& state)
{
    Item* equipped = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, EQUIPMENT_SLOT_MAINHAND);
    if (!IsFishingPole(equipped))
    {
        state.preFishingMainHandGuid = ObjectGuid::Empty;
        return;
    }

    uint16 mainHandDst = uint16(EQUIPMENT_SLOT_MAINHAND) | (uint16(INVENTORY_SLOT_BAG_0) << 8);
    Item* replacement = state.preFishingMainHandGuid.IsEmpty() ? nullptr : bot->GetItemByGuid(state.preFishingMainHandGuid);
    if (replacement && !BotGear::Allowed(bot, replacement->GetTemplate()))
        replacement = nullptr;
    if (replacement && replacement != equipped && !BotAI::IsProfessionTool(replacement->GetTemplate()))
    {
        uint16 dest = 0;
        if (bot->CanEquipItem(NULL_SLOT, dest, replacement, true) != EQUIP_ERR_OK)
            replacement = nullptr;
    }

    float bestItemLevel = replacement && replacement->GetTemplate()
        ? replacement->GetTemplate()->GetItemLevelIncludingQuality(bot->GetLevel()) : -1.0f;
    auto consider = [&](Item* item)
    {
        if (!item || item == equipped || !BotGear::Allowed(bot, item->GetTemplate()) || BotAI::IsProfessionTool(item->GetTemplate()) ||
            item->GetTemplate()->Class != ITEM_CLASS_WEAPON)
            return;
        uint16 dest = 0;
        if (bot->CanEquipItem(NULL_SLOT, dest, item, true) != EQUIP_ERR_OK)
            return;
        float itemLevel = item->GetTemplate()->GetItemLevelIncludingQuality(bot->GetLevel());
        if (!replacement || itemLevel > bestItemLevel)
        {
            replacement = item;
            bestItemLevel = itemLevel;
        }
    };

    if (!replacement)
    {
        for (uint8 slot = INVENTORY_SLOT_ITEM_START; slot < INVENTORY_SLOT_ITEM_END; ++slot)
            consider(bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot));
        for (uint8 bag = INVENTORY_SLOT_BAG_START; bag < INVENTORY_SLOT_BAG_END; ++bag)
        {
            Bag* pBag = bot->GetBagByPos(bag);
            if (!pBag)
                continue;
            for (uint32 slot = 0; slot < pBag->GetBagSize(); ++slot)
                consider(pBag->GetItemByPos(slot));
        }
    }

    if (replacement)
    {
        bot->SwapItem(replacement->GetPos(), mainHandDst);
        state.preFishingMainHandGuid = ObjectGuid::Empty;
    }
}

// Deliberately simple compared to mod-playerbots' own FishingAction, which walks the shoreline
// to find water anywhere nearby -- this only samples a ring of points at the real spell's own
// casting distance around wherever the bot already is. Good enough for "already standing near a
// lake/river" (which idle solo bots will be plenty of the time just by existing in most outdoor
// zones), not "go seek out the nearest water in the zone."
bool FindNearbyWater(Player* bot, float& outX, float& outY, float& outZ)
{
    Map* map = bot->GetMap();
    uint32 phaseMask = bot->GetPhaseMask();
    float bx = bot->GetPositionX(), by = bot->GetPositionY(), bz = bot->GetPositionZ();

    for (float dist : {FISHING_MAX_DISTANCE, (FISHING_MIN_DISTANCE + FISHING_MAX_DISTANCE) / 2.0f, FISHING_MIN_DISTANCE})
    {
        for (int i = 0; i < 16; ++i)
        {
            float angle = (2.0f * float(M_PI) * i) / 16.0f;
            float x = bx + dist * std::cos(angle);
            float y = by + dist * std::sin(angle);

            LiquidData liquid = map->GetLiquidData(phaseMask, x, y, bz + 2.0f, 2.0f, std::nullopt);
            if (liquid.Status == LIQUID_MAP_NO_WATER)
                continue;
            if (!bot->IsWithinLOS(x, y, liquid.Level))
                continue;

            outX = x;
            outY = y;
            outZ = liquid.Level;
            return true;
        }
    }
    return false;
}

// Checked every idle-solo tick while channeling Fishing or while fishingBobberGuid is active.
// Fishing is a CHANNELED spell (SPELL_FISHING 7620) whose summoned bobber reaches GO_READY
// while the channel is active. When a fish bites, we apply a realistic human-like reaction delay,
// use the bobber to generate and autostore loot, and conclude the channel.
void TryFinishFishing(Player* bot, uint32 diff, BotAIState& state)
{
    if (state.fishingBobberGuid.IsEmpty())
    {
        ObjectGuid chanGuid = bot->GetGuidValue(UNIT_FIELD_CHANNEL_OBJECT);
        if (!chanGuid.IsEmpty())
            state.fishingBobberGuid = chanGuid;
    }

    Spell* chanSpell = bot->GetCurrentSpell(CURRENT_CHANNELED_SPELL);
    if (!chanSpell || chanSpell->GetSpellInfo()->Id != SPELL_FISHING)
    {
        state.fishingBobberGuid = ObjectGuid::Empty;
        state.fishingCastInProgress = false;
        return;
    }

    GameObject* bobber = ObjectAccessor::GetGameObject(*bot, state.fishingBobberGuid);
    if (!bobber)
    {
        std::list<GameObject*> nearby;
        Acore::AllGameObjectsWithEntryInRange check(bot, FISHING_BOBBER_ENTRY, FISHING_MAX_DISTANCE + 5.0f);
        Acore::GameObjectListSearcher<Acore::AllGameObjectsWithEntryInRange> searcher(bot, nearby, check);
        Cell::VisitObjects(bot, searcher, FISHING_MAX_DISTANCE + 5.0f);
        for (GameObject* go : nearby)
        {
            if (go->GetOwnerGUID() == bot->GetGUID())
            {
                bobber = go;
                state.fishingBobberGuid = go->GetGUID();
                break;
            }
        }
    }

    if (!bobber || bobber->GetOwnerGUID() != bot->GetGUID())
    {
        if (state.fishingTimeoutMs <= diff)
        {
            state.fishingBobberGuid = ObjectGuid::Empty;
            bot->InterruptSpell(CURRENT_CHANNELED_SPELL);
        }
        else
            state.fishingTimeoutMs -= diff;
        return;
    }

    if (bobber->getLootState() != GO_READY)
    {
        if (state.fishingTimeoutMs <= diff)
        {
            state.fishingBobberGuid = ObjectGuid::Empty;
            bot->InterruptSpell(CURRENT_CHANNELED_SPELL);
        }
        else
            state.fishingTimeoutMs -= diff;
        return;
    }

    if (state.fishingReactionDelayMs > diff)
    {
        state.fishingReactionDelayMs -= diff;
        return;
    }

    state.fishingBobberGuid = ObjectGuid::Empty;
    bobber->Use(bot);

    if (bot->GetLootGUID() == bobber->GetGUID())
    {
        Loot& loot = bobber->loot;
        for (uint8 slot = 0; slot < loot.items.size(); ++slot)
        {
            WorldPacket storePacket;
            storePacket << slot;
            bot->GetSession()->HandleAutostoreLootItemOpcode(storePacket);
        }

        WorldPacket releasePacket;
        releasePacket << bobber->GetGUID();
        bot->GetSession()->HandleLootReleaseOpcode(releasePacket);

        LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotAI: bot '{}' caught something fishing.", bot->GetName());
        state.fishlessCastStreak = 0;
    }

    bot->InterruptSpell(CURRENT_CHANNELED_SPELL);
}

void TryWaitForFishingCast(Player* bot, uint32 diff, BotAIState& state)
{
    TryFinishFishing(bot, diff, state);
}

bool TryStartFishing(Player* bot, uint32 diff, BotAIState& state)
{
    if (state.nextFishingScanMs > diff)
    {
        state.nextFishingScanMs -= diff;
        return false;
    }
    state.nextFishingScanMs = FISHING_SCAN_INTERVAL_MS;

    if (bot->IsMounted())
        BotMovement::RequestDismount(bot, MoveOwner::Fish, DismountReason::ActionForbidden);

    float waterX = 0.0f, waterY = 0.0f, waterZ = 0.0f;
    if (!FindNearbyWater(bot, waterX, waterY, waterZ))
        return false;

    if (!EnsureFishingPoleEquipped(bot, state))
        return false;

    if (!bot->HasSpell(SPELL_FISHING))
        bot->learnSpell(SPELL_FISHING);

    bot->SetOrientation(bot->GetAngle(waterX, waterY));

    SpellCastResult result = bot->CastSpell(bot, SPELL_FISHING, false);
    LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotAI: bot '{}' cast Fishing (result {}).", bot->GetName(), uint32(result));
    if (result != SPELL_CAST_OK)
        return false;

    state.fishingCastInProgress = false;
    state.fishingTimeoutMs = FISHING_BITE_TIMEOUT_MS;
    state.fishingReactionDelayMs = urand(400, 800);
    ++state.fishlessCastStreak; // reset by TryFinishFishing the moment one actually lands a fish

    ObjectGuid bobberGuid = bot->GetGuidValue(UNIT_FIELD_CHANNEL_OBJECT);
    if (!bobberGuid.IsEmpty())
        state.fishingBobberGuid = bobberGuid;

    return true;
}

// Stops whatever follow motion is already running -- needed because a FOLLOW_MOTION_TYPE
// generator, once started, keeps chasing its target on its own every tick until something
// explicitly clears it. Simply skipping a *new* MoveFollow call (what this function used to
// do below) is not enough to stop one already in progress.
void ClearActiveFollow(Player* bot)
{
    // Administrative stop: explicitly clear active follow movement
    BotMovement::ForceStopOwner(bot, MoveOwner::Travel);
}

void ResumeFollowingLeader(Player* bot, BotAIState& state)
{
    CoaBotPerf::Scope perfScope(CoaBotPerf::Metric::Follow);
    if (CoaBotScheduling::Enabled())
    {
        uint32 now = getMSTime();
        if (state.nextFollowCheckAtMs && int32(now - state.nextFollowCheckAtMs) < 0) return;
        state.nextFollowCheckAtMs = now + 200;
    }
    // Suppress follow movement while a mount attempt is pending or the bot is actively casting
    // a non-melee spell (such as a 1.5s mount cast). Issuing movement while casting immediately
    // aborts the spell cast.
    if (BotMovement::GetPendingMountSpell(bot) || bot->IsNonMeleeSpellCast(false, false, /*skipAutorepeat=*/true))
        return;

    // A follow-gather walk or cast owns movement until it finishes. Travel outranks Gather
    // in MoveOwner, so issuing follow here would yank the bot off the node every tick.
    if (!state.gatherTargetGuid.IsEmpty() || !state.gatherWalkTargetGuid.IsEmpty())
        return;

    // Stay means exactly this: don't resume following just because there's nothing to fight
    // right now. Self-defense (the attacker-retaliation fallback in UpdateOffensive) still
    // applies regardless -- Stay only suppresses the idle-follow behavior, not combat. Confirmed
    // live bug report: a bot already mid-follow when Stay was issued kept walking after the
    // leader regardless, because this branch used to just return without stopping the
    // already-running follow generator -- explicitly clear it now.
    if (state.manualCommand == BotManualCommand::Stay)
    {
        ClearActiveFollow(bot);
        return;
    }

    Group* group = bot->GetGroup();
    if (!group)
    {
        // No group (left/kicked/disbanded) means no leader to follow -- same "stop, don't
        // just skip re-issuing" fix as Stay above. Confirmed live bug report: a bot kept
        // following the player after the player left the party, because this branch also
        // used to return without touching an already-active follow generator.
        ClearActiveFollow(bot);
        return;
    }

    Player* leader = ObjectAccessor::FindPlayer(group->GetLeaderGUID());
    if (!leader || leader == bot)
    {
        ClearActiveFollow(bot);
        return;
    }

    // A dead leader, or one running back as a ghost, is not led: the bots stay where they are (and rezzing or fighting goes on as usual) instead
    // of trailing the ghost to the graveyard.
    if (!leader->IsAlive() || leader->HasPlayerFlag(PLAYER_FLAGS_GHOST))
    {
        ClearActiveFollow(bot);
        state.followWaitingReaction = false;
        state.followReactionElapsed = false;
        return;
    }

    Map* map = bot->GetMap();
    if (map && (map->IsDungeon() || map->IsRaid()) && sBotMgr->IsAutoDungeonModeEnabled(group->GetLeaderGUID()))
    {
        // In auto-dungeon mode, followers follow the Tank (the point runner) rather than the player leader,
        // or if this bot IS the tank, it navigates toward the current boss/trash rather than following anyone.
        // Toggling auto-dungeon off cleanly restores standard following.
        Player* tank = nullptr;
        for (GroupReference* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
        {
            if (Player* m = itr->GetSource())
            {
                if (BotAI::GetRole(m->GetGUID()) == BotRole::Tank)
                {
                    tank = m;
                    break;
                }
            }
        }

        if (bot == tank)
            return; // Tank runs point in TryAutoPullInInstance

        Player* targetToFollow = tank ? tank : leader;
        if (targetToFollow && targetToFollow != bot)
        {
            BotMovement::Follow(bot, MoveOwner::Travel, targetToFollow, BotAI::ComputeFollowDistance(bot), BotAI::ComputeFollowAngle(bot));
        }
        return;
    }

    // Normal follow behavior with Deadzone Slack & Reaction Latency:
    float dist = bot->GetDistance(leader);
    float followDist = BotAI::ComputeFollowDistance(bot);

    // Deadzone slack: if leader is stationary and bot is within acceptable range, stay idle
    if (!leader->isMoving() && dist >= (followDist - 1.5f) && dist <= (followDist + 2.5f))
    {
        ClearActiveFollow(bot);
        state.followWaitingReaction = false;
        state.followReactionElapsed = false;
        return;
    }

    // Reaction latency when the leader moves: wait a fraction of a second, then follow. The delay used to be re-armed
    // the moment it ran out (the timer clears the flag, this function saw "not waiting" and started it again), so a bot
    // never got to the Follow call below while its leader was running and stood still until the leader stopped.
    // A bot that has already fallen far behind does not wait at all.
    if (leader->isMoving() && BotMovement::CurrentMode(bot) != MoveMode::Follow && dist < followDist * 3.0f + 10.0f)
    {
        if (state.followReactionElapsed)
            state.followReactionElapsed = false;
        else
        {
            if (!state.followWaitingReaction)
            {
                state.followWaitingReaction = true;
                state.followReactionDelayMs = 150 + (bot->GetGUID().GetCounter() % 250);
            }
            return;
        }
    }

    if (state.followWaitingReaction)
        return;

    BotMovement::Follow(bot, MoveOwner::Travel, leader, followDist, BotAI::ComputeFollowAngle(bot));
}

// Lowest-health-percent group member (bot included), below a "worth healing" threshold --
// avoids a healer bot compulsively topping off everyone at 99% the instant a HoT ticks.
// Solo (no group): only ever considers the bot itself.
Player* FindHealTarget(Player* bot)
{
    constexpr float HEAL_THRESHOLD_PCT = 95.0f;

    Player* best = nullptr;
    float bestPct = HEAL_THRESHOLD_PCT;

    auto consider = [&](Player* candidate)
    {
        if (!candidate || !candidate->IsAlive() || !candidate->IsInWorld() || candidate->GetMap() != bot->GetMap())
            return;
        float dist = bot->GetDistance(candidate);
        if (dist > 45.0f)
            return;
        float pct = candidate->GetHealthPct();
        if (pct < bestPct)
        {
            best = candidate;
            bestPct = pct;
        }
    };

    consider(bot);
    if (Group* group = bot->GetGroup())
        for (GroupReference* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
            consider(itr->GetSource());

    return best;
}

SpellCastResult LogCastAttempt(Player* bot, uint32 spellId, Unit* target, char const* verb)
{
    if (!bot || !target || !spellId)
        return SPELL_FAILED_NOT_KNOWN;

    BotAI::CombatContext ctx = BotAI::CombatContext::Build(bot, target);
    BotAI::BotAction action;
    action.spellId = spellId;
    action.rootSpellId = spellId;
    action.target = target;
    action.score = 100.0f;
    action.name = verb;
    if (!BotAI::ActionEvaluator::ValidateAction(ctx, action))
        return SPELL_FAILED_DONT_REPORT;

    if (target != bot)
    {
        bot->SetInFront(target);
        bot->SetFacingToObject(target);
    }
    SpellCastResult result = bot->CastSpell(target, spellId, false);
    CoaTraining::CastResult(bot, spellId, uint32(result), target);
    LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotAI: bot '{}' {} spell {} on '{}' (result {}).",
        bot->GetName(), verb, spellId, target->GetName(), uint32(result));
    BotAI::SpecStrategyRegistry::OnActionCastResult(bot, action, result == SPELL_CAST_OK);
    if (result != SPELL_CAST_OK)
        BotAI::HandleSpellCastFailure(bot, target, spellId, result);
    return result;
}

// Support-only: periodically (not every tick -- a spellbook scan for something that changes
// on a multi-minute cadence at most doesn't need to run 20x/second) tries to (re)apply a
// party/raid buff. Runs independent of combat/target state -- a real support player keeps
// their buff up whether or not anyone's fighting right now, not just mid-encounter.
// The Wildwalker is a pet class: Primal Shred, Savage Frenzy (NO_PET) and the pet rush of Rylak's Bite all need a pet and the
// Sidekick guide builds the spec around it. Taming means a 20 s channel on a wild beast, which a bot cannot arrange on its own, so a
// bot without a pet gets a tamed beast of the plainest tameable family through the call GMs use (Player::CreatePet), and a stabled one
// is called back. The "Beastmaster's Whistle" items do not help here: their spells are dummy effects with no handler in the core.
uint32 FindSpiritBeastEntry()
{
    static uint32 cached = 0;
    static bool searched = false;
    if (searched)
        return cached;
    searched = true;
    for (auto const& pair : *sObjectMgr->GetCreatureTemplates())
    {
        CreatureTemplate const& t = pair.second;
        if (t.type == CREATURE_TYPE_BEAST && t.family == CREATURE_FAMILY_WOLF && t.rank == 0 && !t.IsExotic() &&
            t.IsTameable(false) && (!cached || t.Entry < cached))
            cached = t.Entry;
    }
    return cached;
}

void TryMaintainClassPet(Player* bot, uint32 diff, BotAIState& state)
{
    constexpr uint32 SPELL_SPIRIT_BEAST_MASTER = 92148;
    constexpr uint32 SPELL_CALL_ANIMAL_SPIRIT = 574302;
    constexpr uint32 SPELL_TAME_BEAST = 574304;
    constexpr uint32 WILDWALKER_SPEC = 59;
    constexpr uint8 MAX_ATTEMPTS = 5;

    if (bot->getClass() != CLASS_WILDWALKER)
        return;
    if (state.nextPetCheckMs > diff)
    {
        state.nextPetCheckMs -= diff;
        return;
    }
    state.nextPetCheckMs = 5000;
    if (!bot->IsAlive() || bot->IsInFlight() || bot->IsMounted())
        return;
    if (Pet* pet = bot->GetPet())
    {
        state.petAttempts = 0;
        // A pet made through CreatePet came up PASSIVE in the training runs (it never attacked); it must assist its owner
        if (pet->GetReactState() == REACT_PASSIVE)
            pet->SetReactState(REACT_DEFENSIVE);
        return;
    }
    if (state.petAttempts >= MAX_ATTEMPTS || bot->GetPlayerSetting("core.ascension_active_spec", 0).value != WILDWALKER_SPEC ||
        !bot->HasSpell(SPELL_SPIRIT_BEAST_MASTER))
        return;
    ++state.petAttempts;
    if (bot->IsExistPet())
        bot->CastSpell(bot, SPELL_CALL_ANIMAL_SPIRIT, true);
    else if (uint32 entry = FindSpiritBeastEntry())
    {
        if (Pet* pet = bot->CreatePet(entry, SPELL_TAME_BEAST))
            pet->SetReactState(REACT_DEFENSIVE);
    }
}

void TryMaintainBuff(Player* bot, uint32 diff, BotAIState& state)
{
    if (state.nextBuffCheckMs > diff)
    {
        state.nextBuffCheckMs -= diff;
        return;
    }
    state.nextBuffCheckMs = BUFF_CHECK_INTERVAL_MS;

    if (uint32 spellId = SelectBuffSpell(bot))
    {
        uint32 activeSpec = bot->GetPlayerSetting("core.ascension_active_spec", 0).value;
        BotAI::CombatProfile const* profile = BotAI::ProfileRegistry::FindProfile(bot->getClass(), activeSpec, state.role);
        if (!profile)
            profile = BotAI::ProfileRegistry::FindProfile(bot->getClass(), activeSpec, BotRole::Support);
        if (!profile)
            profile = BotAI::ProfileRegistry::FindProfile(bot->getClass(), activeSpec, BotRole::Dps);

        // Buff maintenance safety:
        // A cast spell ID may not equal the resulting aura ID (e.g. driver/triggered aura or profile descriptor override).
        AbilityDescriptor const* matchedDesc = nullptr;
        if (profile)
        {
            for (auto const& desc : profile->abilities)
            {
                uint32 resolvedId = BotAI::SpellResolver::ResolveSpell(bot, desc.rootSpellId);
                if (desc.rootSpellId == spellId || (resolvedId && resolvedId == spellId))
                {
                    matchedDesc = &desc;
                    break;
                }
            }
        }

        // Never maintain defensive or offensive cooldowns via routine buff maintenance
        if (matchedDesc && (HasTag(matchedDesc->tags, AbilityTag::DefensiveCD) || HasTag(matchedDesc->tags, AbilityTag::OffensiveCD)))
            return;

        Aura const* aura = nullptr;
        if (matchedDesc)
        {
            uint32 resolvedId = BotAI::SpellResolver::ResolveSpell(bot, matchedDesc->rootSpellId);
            aura = BotAI::FindCasterAuraForDescriptor(bot, *matchedDesc, resolvedId ? resolvedId : spellId);
        }

        if (!aura)
        {
            // Fallback when no descriptor: walk triggered auras + resolved rank directly
            if (SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(spellId))
            {
                for (uint8 i = 0; i < MAX_SPELL_EFFECTS; ++i)
                {
                    if (spellInfo->Effects[i].TriggerSpell)
                    {
                        if (Aura const* trigAura = bot->GetAura(spellInfo->Effects[i].TriggerSpell))
                        {
                            aura = trigAura;
                            break;
                        }
                    }
                }
            }
        }

        if (!aura)
        {
            uint32 resolvedId = BotAI::SpellResolver::ResolveSpell(bot, spellId);
            if (resolvedId && resolvedId != spellId)
                aura = bot->GetAura(resolvedId);
        }

        if (!aura)
            aura = bot->GetAura(spellId);

        if (aura)
        {
            // Delegate all refresh-policy decisions to shared helper (Round 3.2.2).
            // ShouldRefreshCasterAura returns true  → recast is warranted (fall through to cast).
            //                           returns false → aura is good, skip cast.
            if (matchedDesc)
            {
                if (!BotAI::ShouldRefreshCasterAura(aura, *matchedDesc))
                    return;
                // ShouldRefreshCasterAura returned true → proceed to recast below.
            }
            else
            {
                // No descriptor: legacy fallback — only recast once aura expires.
                if (!aura->IsPermanent())
                {
                    // If there's no policy info at all, treat as presence-only: skip.
                    return;
                }
                // Permanent without descriptor → never recast.
                return;
            }
        }
        else
        {
            // 5. Fallback: If no aura could be matched, avoid spamming by checking last successful cast timestamp
            uint32 now = getMSTime();
            auto it = state.lastBuffCastTimeMs.find(spellId);
            if (it != state.lastBuffCastTimeMs.end())
            {
                if (now < it->second + 60000)
                    return;
            }
        }

        SpellCastResult res = LogCastAttempt(bot, spellId, bot, "cast buff");
        if (res == SPELL_CAST_OK)
        {
            state.lastBuffCastTimeMs[spellId] = getMSTime();
        }
    }
}

// Finds whatever the bot's group is currently fighting -- prefers the designated group leader
// (usual case, and keeps prior behavior when the leader IS the one fighting), but falls through
// to ANY other online member already in combat. Confirmed live: DPS/healer bots that only ever
// checked group->GetLeaderGUID() sat there doing nothing whenever the real player (who's
// usually the group leader in this project's Quick-Fill-formed groups) stood back and let the
// Tank bot pull -- the player's own Player::IsInCombat() stays false the whole fight unless
// something personally targets/is attacked by them, so nothing ever inherited a target from the
// Tank actually fighting a few yards away. A real party's DPS reacts to whoever pulled, not
// specifically to the party leader.
Unit* FindGroupCombatTarget(Player* bot, Group* group)
{
    CoaBotPerf::Scope perfScope(CoaBotPerf::Metric::TargetScan);
    if (!group)
        return nullptr;

    // A member's GetVictim() (who THEY'RE swinging on) is the strongest signal, but confirmed
    // live it isn't always reliable for a real player who pulled with a ranged spell rather than
    // melee -- bots stood completely still the moment the real player attacked something,
    // because IsInCombat() went true but GetVictim() stayed null. GetSelectedUnit() (whatever
    // they currently have targeted) and getAttackers() (who's hitting them back) both cover
    // that gap without needing melee autoattack to have fired.
    auto combatTargetOf = [](Player* member) -> Unit*
    {
        if (!member->IsInCombat())
            return nullptr;
        if (Unit* victim = member->GetVictim())
            return victim;
        if (Unit* selected = member->GetSelectedUnit())
            if (selected->IsAlive() && member->IsValidAttackTarget(selected))
                return selected;
        for (Unit* attacker : member->getAttackers())
            if (attacker && attacker->IsAlive() && member->IsValidAttackTarget(attacker))
                return attacker;
        for (auto const& pair : member->GetCombatManager().GetPvECombatRefs())
        {
            if (CombatReference* ref = pair.second)
            {
                if (!ref->IsSuppressedFor(member))
                {
                    if (Unit* enemy = ref->GetOther(member))
                        if (enemy->IsAlive() && member->IsValidAttackTarget(enemy))
                            return enemy;
                }
            }
        }
        for (auto const& pair : member->GetCombatManager().GetPvPCombatRefs())
        {
            if (CombatReference* ref = pair.second)
            {
                if (!ref->IsSuppressedFor(member))
                {
                    if (Unit* enemy = ref->GetOther(member))
                        if (enemy->IsAlive() && member->IsValidAttackTarget(enemy))
                            return enemy;
                }
            }
        }
        return nullptr;
    };

    if (Player* leader = ObjectAccessor::FindPlayer(group->GetLeaderGUID()))
        if (leader != bot)
            if (Unit* target = combatTargetOf(leader))
                return target;

    for (GroupReference* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
    {
        Player* member = itr->GetSource();
        if (!member || member == bot)
            continue;
        if (Unit* target = combatTargetOf(member))
            return target;
    }
    return nullptr;
}

// Tank-only: scans nearby hostiles for one currently attacking a GROUPMATE other than this
// tank. Confirmed live -- explicit user feedback: "tank doesn't watch aggro on teammates, never
// reacts, even though it should throw taunt." The existing taunt-priority check below only ever
// looked at `target->GetVictim()` -- the tank's own single currently-engaged enemy -- so a
// SECOND enemy peeling off onto the healer or a DPS went completely unnoticed; nothing was ever
// even looking at any other nearby hostile. A real tank picks up a loose add immediately, even
// while already tanking something else fine, rather than let it free-hit the healer.
Unit* FindAllyThreatenedTarget(Player* tank, float range = 30.0f)
{
    Group* group = tank->GetGroup();
    if (!group)
        return nullptr;

    std::vector<Unit*> enemies;
    HostileEnemyCheck check(tank, tank, range);
    Acore::UnitListSearcher<HostileEnemyCheck> searcher(tank, enemies, check);
    Cell::VisitObjects(tank, searcher, range);

    for (Unit* enemy : enemies)
    {
        Unit* victim = enemy->GetVictim();
        if (!victim || victim == tank || !victim->IsAlive())
            continue;
        Player* victimPlayer = victim->ToPlayer();
        if (!victimPlayer || victimPlayer->GetGroup() != group)
            continue; // ignore an enemy fighting some unrelated bystander
        return enemy;
    }
    return nullptr;
}

// Dps and Tank share this whole loop -- Tank's only difference is a taunt-priority check
// spliced in right before the normal offensive-spell pick (see the `role == BotRole::Tank`
// branch below). Also used as a Healer's fallback when nobody currently needs healing (a
// real healer doesn't stand still doing nothing just because no one's low), passed
// BotRole::Dps so no taunt logic applies -- a healer without a Tank role assigned shouldn't
// be trying to hold aggro.
// --- Targeted hunting for guild gather orders (cloth/meat/hides) -------------------------
// A gather order for an item that no node or fishing pool yields, but that some creature's corpse
// or skinning loot does (BotMgr::GatherSourceInfo::IsHunt), attacks only those creatures near the
// order's spot and skins the ones whose hide carries the item. Same 45 s stall ->
// RetryGuildGatherLocation recovery as the node search when nothing matching is around.
constexpr float HUNT_SEARCH_RADIUS = 50.0f;     // yards around the bot
constexpr float HUNT_SKIN_SEARCH_RADIUS = 30.0f;
constexpr float HUNT_LEASH_RADIUS = 80.0f;      // walk back to the order's spot beyond this
constexpr uint32 HUNT_MAX_LEVEL_ABOVE = 3;      // never pick a fight further above itself
constexpr uint32 HUNT_SCAN_INTERVAL_MS = 1000;
constexpr uint32 HUNT_SKIN_CAST_TIMEOUT_MS = 10000;
constexpr uint32 HUNT_SKIN_IGNORE_MS = 120000;
constexpr uint32 HUNT_SKIN_MAX_ATTEMPTS = 3;

// Same formula as Spell::EffectSkinning's reqValue.
uint32 HuntSkinSkillNeeded(uint32 creatureLevel)
{
    return creatureLevel < 10 ? 0 : creatureLevel < 20 ? (creatureLevel - 10) * 10 : creatureLevel * 5;
}

// The Skinning cast to use on a corpse: the highest rank the bot knows, else (a bot that has the
// skill line from GrantAllProfessions but never learned a rank spell) the apprentice rank, which
// the server casts fine -- EffectSkinning reads the skill value, not the rank. 0 = can't skin.
uint32 FindSkinningSpell(Player* bot)
{
    static uint32 const ranks[] = { 50305, 32678, 10768, 8618, 8617, 8613 };
    if (!bot->HasSkill(SKILL_SKINNING))
        return 0;
    uint32 fallback = 0;
    for (uint32 spellId : ranks)
    {
        SpellInfo const* info = sSpellMgr->GetSpellInfo(spellId);
        if (!info || !info->HasEffect(SPELL_EFFECT_SKINNING))
            continue;
        if (bot->HasSpell(spellId))
            return spellId;
        fallback = spellId; // ends on the lowest valid rank
    }
    return fallback;
}

class HuntTargetCheck
{
public:
    // skinSkill: the bot's Skinning value, or -1 when it cannot skin. skinOnly: accept only creatures
    // whose hide this bot can open (the preferred pass; corpse-drop sources are the fallback).
    HuntTargetCheck(Player const* bot, BotMgr::GatherSourceInfo const& info, int32 skinSkill, bool skinOnly,
        float range, uint32 maxLevel)
        : _bot(bot), _info(info), _skinSkill(skinSkill), _skinOnly(skinOnly), _range(range), _maxLevel(maxLevel) { }

    bool operator()(Creature* c)
    {
        if (!c || !c->IsAlive() || c->IsInEvadeMode())
            return false;
        uint32 const entry = c->GetEntry();
        // A hide source counts only when the bot's Skinning can open it once it is dead: killing
        // beasts above the skill never yielded a single hide and kept the order "hunting" forever.
        bool const skinSource = _skinSkill >= 0 && _info.huntSkinEntries.count(entry) &&
            int32(HuntSkinSkillNeeded(c->GetLevel())) <= _skinSkill;
        bool const corpseSource = !_skinOnly && _info.huntCorpseEntries.count(entry);
        if (!skinSource && !corpseSource)
            return false;
        if (c->GetLevel() > _maxLevel)
            return false;
        if (!_bot->IsWithinDistInMap(c, _range))
            return false;
        if (!_bot->IsValidAttackTarget(c))
            return false;
        if (c->hasLootRecipient() && !c->isTappedBy(_bot))
            return false;
        if (IsIgnoredTarget(_bot->GetGUID(), c->GetGUID()))
            return false;
        _range = _bot->GetDistance(c);
        return true;
    }

private:
    Player const* _bot;
    BotMgr::GatherSourceInfo const& _info;
    int32 _skinSkill;
    bool _skinOnly;
    float _range;
    uint32 _maxLevel;
};

// A corpse this bot killed and looted (AllLootRemovedFromCorpse then sets UNIT_FLAG_SKINNABLE),
// of a creature whose hide carries the ordered item, that its Skinning skill can open.
class HuntSkinCheck
{
public:
    HuntSkinCheck(Player const* bot, BotMgr::GatherSourceInfo const& info, uint32 skill, float range)
        : _bot(bot), _info(info), _skill(skill), _range(range) { }

    bool operator()(Creature* c)
    {
        if (!c || c->IsAlive() || !c->HasUnitFlag(UNIT_FLAG_SKINNABLE))
            return false;
        if (!_info.huntSkinEntries.count(c->GetEntry()))
            return false;
        if (c->GetLootRecipientGUID() != _bot->GetGUID())
            return false;
        if (HuntSkinSkillNeeded(c->GetLootSkillLevelFor(_bot)) > _skill)
            return false;
        if (!_bot->IsWithinDistInMap(c, _range))
            return false;
        if (IsIgnoredTarget(_bot->GetGUID(), c->GetGUID()))
            return false;
        _range = _bot->GetDistance(c);
        return true;
    }

private:
    Player const* _bot;
    BotMgr::GatherSourceInfo const& _info;
    uint32 _skill;
    float _range;
};

// Our own kill of a hide source that never became skinnable because loot is still on it (a drop
// that did not fit in the bags, a unique item already carried): AllLootRemovedFromCorpse only runs
// once the corpse loot is empty, so such a corpse could never be skinned.
class HuntBlockedCorpseCheck
{
public:
    HuntBlockedCorpseCheck(Player const* bot, BotAIState const& state, BotMgr::GatherSourceInfo const& info,
        uint32 skill, float range)
        : _bot(bot), _state(state), _info(info), _skill(skill), _range(range) { }

    bool operator()(Creature* c)
    {
        if (!c || c->IsAlive() || c->HasUnitFlag(UNIT_FLAG_SKINNABLE) || c->loot.isLooted())
            return false;
        if (c->loot.loot_type == LOOT_SKINNING || !c->GetCreatureTemplate()->SkinLootId)
            return false;
        if (!_info.huntSkinEntries.count(c->GetEntry()))
            return false;
        if (c->GetLootRecipientGUID() != _bot->GetGUID())
            return false;
        if (HuntSkinSkillNeeded(c->GetLootSkillLevelFor(_bot)) > _skill)
            return false;
        auto const& pending = _state.pendingLootGuids;
        if (std::find(pending.begin(), pending.end(), c->GetGUID()) != pending.end())
            return false; // TryProcessPendingLoot has not had its turn yet
        if (!_bot->IsWithinDistInMap(c, _range))
            return false;
        if (IsIgnoredTarget(_bot->GetGUID(), c->GetGUID()))
            return false;
        _range = _bot->GetDistance(c);
        return true;
    }

private:
    Player const* _bot;
    BotAIState const& _state;
    BotMgr::GatherSourceInfo const& _info;
    uint32 _skill;
    float _range;
};

// Loots what still fits, then leaves the rest so the corpse turns skinnable the same way
// WorldSession::DoLootRelease does for an emptied corpse.
void ClearBlockedHuntCorpse(Player* bot, Creature* corpse)
{
    WorldPacket openPacket;
    openPacket << corpse->GetGUID();
    bot->GetSession()->HandleLootOpcode(openPacket);
    if (bot->GetLootGUID() == corpse->GetGUID())
    {
        BotAI::TakeAllLoot(bot, corpse->loot);
        if (corpse->loot.gold)
        {
            WorldPacket moneyPacket;
            bot->GetSession()->HandleLootMoneyOpcode(moneyPacket);
        }
        WorldPacket releasePacket;
        releasePacket << corpse->GetGUID();
        bot->GetSession()->HandleLootReleaseOpcode(releasePacket);
    }
    if (corpse->HasUnitFlag(UNIT_FLAG_SKINNABLE))
        return;
    LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()),
        "BotAI: bot '{}' left {} unlootable item(s) on '{}' to skin it.", bot->GetName(), corpse->loot.unlootedCount,
        corpse->GetName());
    corpse->AllLootRemovedFromCorpse();
    corpse->RemoveDynamicFlag(UNIT_DYNFLAG_LOOTABLE);
    corpse->loot.clear();
}

// A Skinning attempt on `corpse` that did not open it: retried up to HUNT_SKIN_MAX_ATTEMPTS, then
// the corpse is given up for HUNT_SKIN_IGNORE_MS.
void NoteHuntSkinFailure(Player* bot, BotAIState& state, ObjectGuid corpse)
{
    if (state.huntSkinFailGuid != corpse)
    {
        state.huntSkinFailGuid = corpse;
        state.huntSkinFailCount = 0;
    }
    if (++state.huntSkinFailCount < HUNT_SKIN_MAX_ATTEMPTS)
        return;
    IgnoreTargetFor(bot->GetGUID(), corpse, HUNT_SKIN_IGNORE_MS);
    state.huntSkinFailGuid = ObjectGuid::Empty;
    state.huntSkinFailCount = 0;
}

// Returns true when the hunt did something this tick (skinning, walking to a corpse, a fight
// started, or a scan that found something within the last second), false when nothing matching
// is around -- the caller counts that toward GUILD_GATHER_RETELEPORT_MS. Corpse looting itself is
// TryProcessPendingLoot's job (it runs before UpdateSoloWorld and loots every kill).
bool TryHuntForOrder(Player* bot, uint32 diff, BotAIState& state, BotMgr::GatherSourceInfo const& info)
{
    if (!state.huntTargetGuid.IsEmpty())
    {
        Creature* last = ObjectAccessor::GetCreature(*bot, state.huntTargetGuid);
        if (!last || !last->IsAlive())
        {
            if (last && last->GetLootRecipientGUID() == bot->GetGUID())
                sBotMgr->NoteHuntKill(bot->GetGUID());
            state.huntTargetGuid = ObjectGuid::Empty;
        }
    }

    // 1. A skinning cast in flight: wait for it, then take the hide and close the loot window.
    if (!state.huntSkinGuid.IsEmpty())
    {
        if (bot->IsNonMeleeSpellCast(false) && getMSTimeDiff(state.huntSkinStartMs, getMSTime()) < HUNT_SKIN_CAST_TIMEOUT_MS)
            return true;
        if (bot->IsNonMeleeSpellCast(false))
            bot->InterruptNonMeleeSpells(false);
        ObjectGuid const corpseGuid = state.huntSkinGuid;
        state.huntSkinGuid = ObjectGuid::Empty;
        Creature* corpse = ObjectAccessor::GetCreature(*bot, corpseGuid);
        if (corpse && bot->GetLootGUID() == corpseGuid)
        {
            BotAI::TakeAllLoot(bot, corpse->loot);
            WorldPacket releasePacket;
            releasePacket << corpseGuid;
            bot->GetSession()->HandleLootReleaseOpcode(releasePacket);
            state.huntSkinFailGuid = ObjectGuid::Empty;
            state.huntSkinFailCount = 0;
            LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotAI: bot '{}' skinned '{}' for a guild order.",
                bot->GetName(), corpse->GetName());
        }
        else if (corpse && corpse->HasUnitFlag(UNIT_FLAG_SKINNABLE))
            NoteHuntSkinFailure(bot, state, corpseGuid); // interrupted (a mob, a knock-back): try again
        else
            IgnoreTargetFor(bot->GetGUID(), corpseGuid, HUNT_SKIN_IGNORE_MS);
        return true;
    }

    if (bot->IsNonMeleeSpellCast(false))
        return true; // a buff or pet summon finishes first

    uint32 const skinSpell = info.huntSkinEntries.empty() ? 0 : FindSkinningSpell(bot);

    // 2. Skin our own looted corpses before looking for the next fight; first free the ones whose
    //    leftover loot keeps them from becoming skinnable.
    if (skinSpell)
    {
        Creature* blocked = nullptr;
        HuntBlockedCorpseCheck blockedCheck(bot, state, info, bot->GetSkillValue(SKILL_SKINNING),
            HUNT_SKIN_SEARCH_RADIUS);
        Acore::CreatureLastSearcher<HuntBlockedCorpseCheck> blockedSearcher(bot, blocked, blockedCheck);
        Cell::VisitObjects(bot, blockedSearcher, HUNT_SKIN_SEARCH_RADIUS);
        if (blocked)
        {
            if (!bot->IsWithinLootDistance(blocked))
            {
                MoveBotToPoint(bot, MoveOwner::Gather, blocked->GetPositionX(), blocked->GetPositionY(),
                    blocked->GetPositionZ());
                return true;
            }
            BotMovement::ForceReleaseOwner(bot, MoveOwner::Gather);
            ClearBlockedHuntCorpse(bot, blocked);
            if (!blocked->HasUnitFlag(UNIT_FLAG_SKINNABLE))
                IgnoreTargetFor(bot->GetGUID(), blocked->GetGUID(), HUNT_SKIN_IGNORE_MS);
            return true;
        }

        Creature* corpse = nullptr;
        HuntSkinCheck check(bot, info, bot->GetSkillValue(SKILL_SKINNING), HUNT_SKIN_SEARCH_RADIUS);
        Acore::CreatureLastSearcher<HuntSkinCheck> searcher(bot, corpse, check);
        Cell::VisitObjects(bot, searcher, HUNT_SKIN_SEARCH_RADIUS);
        if (corpse)
        {
            if (!bot->IsWithinDistInMap(corpse, INTERACTION_DISTANCE))
            {
                MoveBotToPoint(bot, MoveOwner::Gather, corpse->GetPositionX(), corpse->GetPositionY(), corpse->GetPositionZ());
                return true;
            }
            BotMovement::ForceReleaseOwner(bot, MoveOwner::Gather);
            if (bot->isMoving())
            {
                // Spell::CheckCast refuses a cast-time spell while moving (see CastGatherAt).
                BotMovement::ForceStopOwner(bot, MoveOwner::Gather);
                return true;
            }
            if (bot->IsMounted())
            {
                BotMovement::RequestDismount(bot, MoveOwner::Gather, DismountReason::ActionForbidden);
                return true; // CheckCast refuses Skinning while mounted
            }
            bot->SetFacingToObject(corpse);
            SpellCastResult const result = bot->CastSpell(corpse, skinSpell, false);
            sBotMgr->NoteHuntSkinCast(bot->GetGUID(), result == SPELL_CAST_OK ? 0 : uint32(result));
            // No Skinning Knife (sold, destroyed by a bag sweep, never granted into full bags).
            if (result == SPELL_FAILED_TOTEMS || result == SPELL_FAILED_TOTEM_CATEGORY)
            {
                sBotMgr->MakeRoomForGatherOrder(bot);
                BotProgression::GrantProfessionTools(bot);
            }
            if (result == SPELL_CAST_OK)
            {
                state.huntSkinGuid = corpse->GetGUID();
                state.huntSkinStartMs = getMSTime();
            }
            else
            {
                NoteHuntSkinFailure(bot, state, corpse->GetGUID());
                LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotAI: bot '{}' failed Skinning ({}) on '{}' (result {}).",
                    bot->GetName(), skinSpell, corpse->GetName(), uint32(result));
            }
            return true;
        }
    }

    // 3. Attack the nearest live creature that can drop the item (or carry it as a hide we can skin).
    if (state.nextHuntScanMs > diff)
    {
        state.nextHuntScanMs -= diff;
        return state.huntLastScanFound;
    }
    state.nextHuntScanMs = HUNT_SCAN_INTERVAL_MS;

    // Hides the bot can skin come first (a guaranteed skin roll per kill); corpse drops after.
    Creature* target = nullptr;
    int32 const skinSkill = skinSpell ? int32(bot->GetSkillValue(SKILL_SKINNING)) : -1;
    uint32 const maxLevel = bot->GetLevel() + HUNT_MAX_LEVEL_ABOVE;
    if (skinSkill >= 0)
    {
        HuntTargetCheck skinCheck(bot, info, skinSkill, true, HUNT_SEARCH_RADIUS, maxLevel);
        Acore::CreatureLastSearcher<HuntTargetCheck> skinSearcher(bot, target, skinCheck);
        Cell::VisitObjects(bot, skinSearcher, HUNT_SEARCH_RADIUS);
    }
    if (!target && !info.huntCorpseEntries.empty())
    {
        HuntTargetCheck check(bot, info, skinSkill, false, HUNT_SEARCH_RADIUS, maxLevel);
        Acore::CreatureLastSearcher<HuntTargetCheck> searcher(bot, target, check);
        Cell::VisitObjects(bot, searcher, HUNT_SEARCH_RADIUS);
    }
    state.huntLastScanFound = target != nullptr;
    if (!target)
        return false;

    BotMovement::ForceReleaseOwner(bot, MoveOwner::Gather);
    BotMovement::ForceReleaseOwner(bot, MoveOwner::Grind);
    bot->Attack(target, true);
    state.huntTargetGuid = target->GetGUID();
    return true;
}

AmbientLean LeanFor(SoloIntent intent)
{
    switch (intent)
    {
        case SoloIntent::Quest:   return AmbientLean::Quest;
        case SoloIntent::Gather:  return AmbientLean::Gather;
        case SoloIntent::Fish:    return AmbientLean::Fish;
        case SoloIntent::Grind:   return AmbientLean::Grind;
        case SoloIntent::Explore: return AmbientLean::Explore;
        default:                  return AmbientLean::None;
    }
}

AmbientProfile MakeAmbientProfile(Player* bot, BotAIState& state)
{
    EnsurePersonality(bot, state);
    BotPersonality const& p = state.personality;
    AmbientProfile profile;
    profile.seed = p.seed;
    profile.questing = p.questing;
    profile.gathering = p.gathering;
    profile.grinding = p.grinding;
    profile.patience = p.patience;
    profile.sociability = p.sociability;
    profile.lean = LeanFor(state.soloIntent);
    return profile;
}

WorldPersona MakeWorldPersona(Player* bot, BotAIState& state)
{
    EnsurePersonality(bot, state);
    BotPersonality const& p = state.personality;
    WorldPersona persona;
    persona.seed = p.seed;
    persona.questing = p.questing;
    persona.gathering = p.gathering;
    persona.fishing = p.fishing;
    persona.grinding = p.grinding;
    persona.patience = p.patience;
    persona.sociability = p.sociability;
    persona.lean = uint8(state.soloIntent);
    return persona;
}

// The idle-solo tick of an ungrouped bot with no fight, no loot and no rest to do. Order:
//  1. repair and ammo need-trips (and any such trip already underway) -- these also preempt an
//     active guild gather order; the order stays assigned and resumes when the trip finishes;
//  2. an explicit guild gather order from a player;
//  3. the ambient layer's other needs (selling) and any errand or flight already in flight --
//     they pause the brain's task while they have the bot;
//  4. the open-world brain (world/WorldBrain.h), which either acts itself (quests, travel) or
//     names the one activity -- gather, fish, grind, ambient life -- that gets this tick.
// Before the brain existed, SoloIntent's scan order, the quest scans, the long-distance quest walk,
// the grind anchor and the ambient errands each decided on their own to move the bot; now exactly
// one of them runs per tick, the one the brain chose.
void UpdateSoloWorld(Player* bot, uint32 diff, BotAIState& state)
{
    CoaBotPerf::Scope perfScope(CoaBotPerf::Metric::SoloWorld);
    // Active guild gather order: travel to target area and gather the requested resource
    BotMgr::GuildGatherOrder const* gatherOrder = sBotMgr->GetGuildGatherOrder(bot->GetGUID());

    // Repair and ammo need-trips (and any such trip already underway) preempt gather-order
    // work. The order stays assigned; when the trip finishes this function runs the gather
    // branch again and the bot walks or teleports back to its source spot.
    if (!WorldEncounterDirector::IsBotInEncounter(bot->GetGUID()))
    {
        AmbientTick const needTick = BotWorldBehavior::UpdateBeforeSolo(bot, MakeAmbientProfile(bot, state));
        if (needTick == AmbientTick::Busy)
        {
            if (gatherOrder)
                sBotMgr->PauseGuildGatherWatchdog(bot->GetGUID());
            WorldBrain::NotifyAmbientBusy(bot);
            return;
        }
        if (needTick == AmbientTick::Relocated)
            state.hasGrindAnchor = false;
    }

    if (gatherOrder && gatherOrder->remainingCount > 0)
    {
        // An explicit instruction owns the bot: the open-world task steps back with its clocks
        // stopped, exactly as for any other manual command.
        WorldBrain::Suspend(bot, SuspendReason::ManualCommand);

        ObjectGuid const botGuid = bot->GetGUID();
        auto status = [botGuid](std::string const& text) { sBotMgr->SetGatherOrderStatus(botGuid, text); };
        // Stall at the current spot: past `limit`, ask BotMgr for a different one.
        auto stall = [&](uint32 limit, char const* what)
        {
            state.gatherOrderStallMs += diff;
            if (state.gatherOrderStallMs >= limit)
            {
                state.gatherOrderStallMs = 0;
                state.gatherTravelBestDist = 0.0f;
                state.gatherTravelTeleported = false;
                status(std::string(what) + " - trying another spot");
                sBotMgr->RetryGuildGatherLocation(botGuid); // may end the order (gatherOrder dangles)
                return;
            }
            status(std::string(what) + " (" + std::to_string((limit - state.gatherOrderStallMs) / IN_MILLISECONDS) + "s)");
        };

        // Drop/skin-sourced items (cloth, meat, hides) get a targeted hunt instead of the old
        // grind-and-hope fallback -- see TryHuntForOrder.
        BotMgr::GatherSourceInfo const& sourceInfo = sBotMgr->GetGatherSourceInfo(gatherOrder->itemEntry);
        bool const hunting = sourceInfo.IsHunt();
        if (hunting && sourceInfo.SkinOnly() && !FindSkinningSpell(bot))
        {
            // Assigned while dead or busy: learn it now. Only a refusal that waiting cannot fix
            // ends the order.
            std::string const learned = BotProgression::LearnProfession(bot, SKILL_SKINNING);
            if (!FindSkinningSpell(bot))
            {
                if (learned == "dead" || learned == "combat" || learned == "trade" || learned == "teleport")
                {
                    status("waiting to learn Skinning");
                    return;
                }
                sBotMgr->FailGuildGatherOrder(bot->GetGUID(), "noskinning"); // gatherOrder dangles from here on
                return;
            }
            BotProgression::GrantProfessionTools(bot);
        }
        // A skinning cast in flight finishes before any walk could cancel it.
        if (hunting && !state.huntSkinGuid.IsEmpty())
        {
            status("skinning");
            TryHuntForOrder(bot, diff, state, sourceInfo);
            return;
        }

        if (gatherOrder->hasTargetLocation)
        {
            if (bot->GetMapId() != gatherOrder->targetMapId)
            {
                if (bot->IsBeingTeleported())
                    return;
                status("teleporting to the spot");
                bot->TeleportTo(gatherOrder->targetMapId, gatherOrder->targetX, gatherOrder->targetY, gatherOrder->targetZ, 0.0f);
                sBotMgr->QueueTeleportAck(bot->GetSession());
                return;
            }

            float dist = bot->GetExactDist2d(gatherOrder->targetX, gatherOrder->targetY);
            // A hunt ranges further from its spot than a node search (mobs wander and get chased).
            if (dist > (hunting ? HUNT_LEASH_RADIUS : 40.0f))
            {
                // A new spot restarts the travel watchdog.
                if (state.gatherTravelForX != gatherOrder->targetX || state.gatherTravelForY != gatherOrder->targetY)
                {
                    state.gatherTravelForX = gatherOrder->targetX;
                    state.gatherTravelForY = gatherOrder->targetY;
                    state.gatherTravelBestDist = 0.0f;
                    state.gatherTravelNoGainMs = 0;
                    state.gatherTravelTeleported = false;
                }

                if (BotMovement::GetMountState(bot) == MountState::MountCasting)
                {
                    status("mounting up");
                    return; // Wait for mount cast to complete; do not count as stall
                }

                if (dist >= 90.0f && !bot->IsMounted())
                {
                    if (BotMovement::RequestMount(bot, MoveOwner::Gather, dist))
                        return; // Mount cast initiated; move will resume next tick
                }

                // Watchdog: the walk has to keep getting closer. A spot across water, inside
                // geometry, or simply with no path from here used to be retried tick after tick
                // (MoveBotToPoint refusing, or accepting and never arriving) -- the order sat at 0
                // with the bot "travelling" for minutes. Not getting GATHER_ORDER_TRAVEL_MIN_GAIN
                // closer for GATHER_ORDER_TRAVEL_NO_GAIN_MS teleports it the rest of the way once;
                // if even that doesn't land it near the spot, the spot is given up.
                if (state.gatherTravelBestDist <= 0.0f || dist + GATHER_ORDER_TRAVEL_MIN_GAIN < state.gatherTravelBestDist)
                {
                    state.gatherTravelBestDist = dist;
                    state.gatherTravelNoGainMs = 0;
                }
                else
                    state.gatherTravelNoGainMs += diff;

                if (state.gatherTravelNoGainMs >= GATHER_ORDER_TRAVEL_NO_GAIN_MS)
                {
                    state.gatherTravelNoGainMs = 0;
                    state.gatherTravelBestDist = 0.0f;
                    if (!state.gatherTravelTeleported && !bot->IsBeingTeleported())
                    {
                        state.gatherTravelTeleported = true;
                        status("stuck on the way - teleporting to the spot");
                        LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotAI: bot '{}' made no headway toward its gather spot ({:.0f} yd) -- teleporting.",
                            bot->GetName(), dist);
                        if (bot->IsInCombat())
                            bot->CombatStop(true);
                        bot->TeleportTo(gatherOrder->targetMapId, gatherOrder->targetX, gatherOrder->targetY, gatherOrder->targetZ, 0.0f);
                        sBotMgr->QueueTeleportAck(bot->GetSession());
                    }
                    else
                    {
                        state.gatherTravelTeleported = false;
                        state.gatherOrderStallMs = 0;
                        status("can't reach the spot - trying another");
                        sBotMgr->RetryGuildGatherLocation(botGuid); // may end the order (gatherOrder dangles)
                    }
                    return;
                }

                if (MoveBotToPoint(bot, MoveOwner::Gather, gatherOrder->targetX, gatherOrder->targetY, gatherOrder->targetZ))
                    status(std::string(bot->IsMounted() ? "riding" : "walking") + " to the spot (" + std::to_string(uint32(dist)) + " yd)");
                else
                    status("finding a path to the spot (" + std::to_string(uint32(dist)) + " yd)");
                state.gatherOrderStallMs = 0;
                return;
            }
            state.gatherTravelBestDist = 0.0f;
            state.gatherTravelNoGainMs = 0;
        }
        if (hunting && sBotMgr->HuntSpotUnproductive(botGuid))
        {
            // Twenty loot windows here and none had the item: these creatures drop another tier.
            state.gatherOrderStallMs = 0;
            status("nothing here drops it - trying another spot");
            sBotMgr->RetryGuildGatherLocation(botGuid); // may end the order (gatherOrder dangles)
            return;
        }
        if (hunting)
        {
            if (TryHuntForOrder(bot, diff, state, sourceInfo))
            {
                state.gatherOrderStallMs = 0;
                Unit* victim = bot->GetVictim();
                status(victim ? "hunting - fighting " + victim->GetName() : std::string("hunting"));
            }
            else
            {
                // Nothing matching alive (or skinnable) around this spot: same stall-and-ask-for-
                // somewhere-else recovery as the node search below.
                stall(GUILD_GATHER_RETELEPORT_MS, "no matching creatures here");
            }
            return;
        }

        // A fish-only entry (never in any gameobject loot table) gets its own real fishing loop --
        // TryStartGathering has no idea what a fishing rod is. The teleport target for a fishing
        // order is a real GameObjectTemplate type 25 (FISHINGHOLE) spawn -- guaranteed to actually
        // be in water, which is the one thing FindNearbyWater can't fix on its own (it only ever
        // samples a ring around wherever the bot already happens to be standing).
        if (GatherLootIdsByItem().count(gatherOrder->itemEntry) == 0 && IsFishSourcedItem(gatherOrder->itemEntry))
        {
            // An in-flight cast/bobber never reaches here at all -- the dispatcher just above
            // UpdateSoloWorld's own caller routes to TryFinishFishing/TryWaitForFishingCast
            // instead whenever either is set, same as it already does for every other bot activity.
            if (state.fishlessCastStreak >= FISHING_STREAK_RETELEPORT_THRESHOLD)
            {
                state.fishlessCastStreak = 0;
                state.gatherOrderStallMs = 0;
                status("nothing biting - trying another spot");
                sBotMgr->RetryGuildGatherLocation(botGuid);
                return;
            }

            if (TryStartFishing(bot, diff, state))
            {
                state.gatherOrderStallMs = 0;
                status("fishing");
            }
            else
            {
                // No water in range of wherever the teleport landed, no fishing pole, whatever --
                // same stall-and-ask-for-somewhere-else recovery as the node search below.
                stall(GUILD_GATHER_RETELEPORT_MS, "looking for water");
            }
            return;
        }

        // Nodes (herbalism/mining) can be targeted precisely -- see GatherLootIdsByItem. Drop and
        // skin items were handled by the hunt above; anything left here (an item with no spawned
        // creature source at all) keeps the old opportunistic behavior (whatever's nearest, grind
        // fallback included) rather than going strictly idle forever.
        bool itemIsNodeSourced = GatherLootIdsByItem().count(gatherOrder->itemEntry) != 0;
        uint32 targetItem = itemIsNodeSourced ? gatherOrder->itemEntry : 0;

        if (TryStartGathering(bot, diff, state, targetItem))
        {
            state.gatherOrderStallMs = 0;
            status(!state.gatherWalkTargetGuid.IsEmpty() ? "walking to a node" : "gathering a node");
        }
        else if (itemIsNodeSourced && state.gatherWalkTargetGuid.IsEmpty() &&
                 TryWalkToKnownOrderNode(bot, state, gatherOrder->itemEntry, sourceInfo.nodeGoEntries))
        {
            state.gatherOrderStallMs = 0;
            status("heading to a node further out");
        }
        else if (itemIsNodeSourced)
        {
            // Actively searched for this item's own node type and found nothing in range -- a
            // node already consumed (respawn pending), pooled out, or claimed by someone else
            // first, not a reason to wander off into a fight. After a short while, a fresh spot.
            stall(GUILD_GATHER_NODE_STALL_MS, "no nodes up here");
        }
        else
        {
            status("grinding for drops");
            TryGrindWhenSolo(bot, diff, state);
        }
        return;
    }

    // Persistent half-hour lean (personality + session variety); the brain uses it as a bias.
    UpdateSoloIntent(bot, diff, state);

    AmbientProfile ambientProfile = MakeAmbientProfile(bot, state);

    // While a bot is actively owned by a Dynamic Bot Encounter, do not let economy errands or
    // ambient solo idles preempt the encounter before WorldBrain::Update dispatches UpdateBot.
    if (!WorldEncounterDirector::IsBotInEncounter(bot->GetGUID()))
    {
        // A trip to town to sell (BotEconomy.h) owns the tick while the bot is walking there.
        if (BotEconomy::UpdateTrip(bot, diff))
        {
            WorldBrain::NotifyAmbientBusy(bot);
            return;
        }

        AmbientTick ambient = BotWorldBehavior::UpdateBeforeSolo(bot, ambientProfile);
        if (ambient == AmbientTick::Busy)
        {
            WorldBrain::NotifyAmbientBusy(bot);
            return;
        }
        if (ambient == AmbientTick::Relocated)
            state.hasGrindAnchor = false;
    }

    WorldDirective directive = WorldBrain::Update(bot, diff, MakeWorldPersona(bot, state));
    if (directive != WorldDirective::Fish)
        RestoreWeaponAfterFishing(bot, state);
    bool started = false;
    switch (directive)
    {
        case WorldDirective::Busy:
            // The brain is walking the bot around for a task: whatever grind anchor existed from
            // before is somewhere else now, and must not pull the bot back later.
            state.hasGrindAnchor = false;
            return;
        case WorldDirective::Gather:
            started = TryStartGathering(bot, diff, state, 0);
            break;
        case WorldDirective::Fish:
            started = TryStartFishing(bot, diff, state);
            break;
        case WorldDirective::Grind:
            started = TryGrindWhenSolo(bot, diff, state);
            break;
        case WorldDirective::Idle:
            return;
        default:
            break;
    }

    if (directive != WorldDirective::Ambient)
        WorldBrain::ReportActivity(bot, directive, started);

    // Cosmetic errands (town services, wandering, a trip to a gathering or grinding area) only
    // start when the chosen activity found nothing to do.
    BotWorldBehavior::UpdateAfterSolo(bot, ambientProfile, started);
}

// combatRole drives movement/positioning/taunt-eligibility behavior; profileRole is what's
// looked up in the Data-Driven profile registry (item 12, Phase 2 fixup) -- normally the same
// value, except for Support, which fights like Dps (combatRole) but must still find its own
// Support-tagged profile (profileRole), not silently fail profile lookup and fall back to the
// generic spellbook chain forever.
// Idle watchdog for bots living their own open-world life (ungrouped, or leading a temporary
// bot party). Every layer above has its own timeouts, but each one only knows about itself: a
// quest task whose target never shows up waits out its phase budget, a town break lasts minutes,
// an ambient layer whose every option is on cooldown just stands, and a bot with no work on its
// map can't be relocated while a real player stands next to it. Taken together that is a bot
// standing in one spot for minutes on end. This only looks at the result: a bot that has not
// moved IDLE_WATCHDOG_MOVE_YARDS for IDLE_WATCHDOG_STILL_MS while nothing else had it (no fight,
// rest, loot, cast, errand, maintenance trip, guild order or encounter) gets pushed, harder each
// time it happens again soon after:
//   1. stale gather/fish/grind leftovers are cleared, and the brain lets go of whatever it was
//      holding the bot on and sends it grinding with an immediate re-plan (WorldBrain::Nudge);
//   2. still standing: zone progression moves it to a hub for its level (by flight if it can);
//   3. still standing: the same, forced -- a teleport even with a player close by.
constexpr uint32 IDLE_WATCHDOG_STILL_MS = 75 * IN_MILLISECONDS;
constexpr float IDLE_WATCHDOG_MOVE_YARDS = 4.0f;
constexpr uint32 IDLE_WATCHDOG_GAP_MS = 5 * IN_MILLISECONDS;
constexpr uint32 IDLE_WATCHDOG_STRIKE_RESET_MS = 6 * MINUTE * IN_MILLISECONDS;
// Teleports touch the character DB (homebind); a crowd of idle bots is moved a few at a time.
constexpr uint32 IDLE_WATCHDOG_RELOCATE_SPACING_MS = 250;

void ResetIdleWatch(Player* bot, BotAIState& state, uint32 now)
{
    state.idleMapId = bot->GetMapId();
    state.idleAnchorX = bot->GetPositionX();
    state.idleAnchorY = bot->GetPositionY();
    state.idleSinceMs = now;
}

// What, if anything, legitimately owns a still bot right now; nullptr when nothing does.
char const* IdleWatchdogExemption(Player* bot, BotAIState const& state)
{
    if (!bot->IsAlive())
        return "dead";
    if (bot->IsInCombat())
        return "in combat";
    if (bot->IsInFlight() || bot->IsBeingTeleported())
        return "flying or teleporting";
    if (Map* map = bot->GetMap(); !map || map->Instanceable())
        return "in an instance";
    if (bot->IsNonMeleeSpellCast(false))
        return "casting";
    if (!state.gatherTargetGuid.IsEmpty() || !state.fishingBobberGuid.IsEmpty() || state.fishingCastInProgress)
        return "gathering or fishing";
    // Errands include the repair/ammo maintenance trips; each errand has its own deadline.
    if (BotWorldBehavior::HasActiveErrand(bot->GetGUID()))
        return "on an errand or maintenance trip";
    if (BotEconomy::HasSaleTrip(bot))
        return "on an economy sale trip";
    if (sBotMgr->GetGuildGatherOrder(bot->GetGUID()))
        return "on a guild gather order";
    if (WorldEncounterDirector::IsBotInEncounter(bot->GetGUID()))
        return "in an encounter";
    return nullptr;
}

void ClearStaleIdleState(Player* bot, BotAIState& state)
{
    state.gatherWalkTargetGuid = ObjectGuid::Empty;
    state.gatherWalkTimeoutMs = 0;
    state.huntSkinGuid = ObjectGuid::Empty;
    state.hasGrindAnchor = false;
    BotMovement::ForceStopOwner(bot, MoveOwner::Gather);
    BotMovement::ForceStopOwner(bot, MoveOwner::Fish);
    BotMovement::ForceStopOwner(bot, MoveOwner::Grind);
}

// Called once per solo-life tick (see UpdateOffensive); anything else that has the bot simply
// stops calling it, and the gap restarts the clock.
void UpdateIdleWatchdog(Player* bot, BotAIState& state)
{
    uint32 now = uint32(GameTime::GetGameTimeMS().count());
    bool gap = !state.idleLastSeenMs || now - state.idleLastSeenMs > IDLE_WATCHDOG_GAP_MS;
    state.idleLastSeenMs = now;

    if (gap || IdleWatchdogExemption(bot, state) || bot->GetMapId() != state.idleMapId ||
        std::hypot(bot->GetPositionX() - state.idleAnchorX, bot->GetPositionY() - state.idleAnchorY) > IDLE_WATCHDOG_MOVE_YARDS)
    {
        ResetIdleWatch(bot, state, now);
        return;
    }
    if (now - state.idleSinceMs < IDLE_WATCHDOG_STILL_MS)
        return;

    if (now - state.idleLastActionMs > IDLE_WATCHDOG_STRIKE_RESET_MS)
        state.idleStrikes = 0;

    uint8 strike = std::min<uint8>(uint8(state.idleStrikes + 1), 3);
    if (strike >= 2)
    {
        static uint32 lastRelocateMs = 0;
        if (lastRelocateMs && now - lastRelocateMs < IDLE_WATCHDOG_RELOCATE_SPACING_MS)
            return; // next tick
        lastRelocateMs = now;
    }

    uint32 stillSec = (now - state.idleSinceMs) / IN_MILLISECONDS;
    ClearStaleIdleState(bot, state);
    std::string what = WorldBrain::Nudge(bot);
    if (strike >= 2)
    {
        bool const forced = strike >= 3;
        if (BotZoneProgression::RelocateBot(bot, forced))
            what += forced ? "; teleported to a hub for its level" : "; sent to a hub for its level";
        else
            what += forced ? "; forced relocation refused" : "; relocation refused (player close by, quest work here, or no hub)";
    }

    state.idleStrikes = strike;
    state.idleLastActionMs = now;
    state.idleLastReason = Acore::StringFormat("strike {} after {}s still: {}", uint32(strike), stillSec, what);
    LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotAI: idle watchdog: bot '{}' stood still {}s at ({:.0f} {:.0f}) map {} -- strike {}: {}.",
        bot->GetName(), stillSec, bot->GetPositionX(), bot->GetPositionY(), bot->GetMapId(), uint32(strike), what);
    ResetIdleWatch(bot, state, now);
}

// A Stay or Follow is an order for the group the bot was in. Nothing used to clear it when the bot
// left that group, and an ungrouped bot on Stay never runs its own life again -- it stood where it
// was told to until the next restart.
// Collect order (BotAI::StartCollect): walk to one chest-type object, open it the way a client
// does (the lock's Opening spell, or a plain use when it has none), take everything and close
// the loot window so the object resets for the next character.
constexpr uint32 COLLECT_TIMEOUT_MS = 45000;
constexpr float COLLECT_MIN_RADIUS = 5.0f;
constexpr float COLLECT_MAX_RADIUS = 80.0f;

bool IsWorldforgedPickup(GameObject const* go)
{
    static uint32 const scriptId = sObjectMgr->GetScriptId("worldforged_pickup");
    return scriptId && go->GetScriptId() == scriptId;
}

bool HasProfessionOrKeyLock(GameObjectTemplate const* info)
{
    LockEntry const* lock = sLockStore.LookupEntry(info->GetLockId());
    if (!lock)
        return false;
    for (uint8 i = 0; i < MAX_LOCK_CASE; ++i)
    {
        if (lock->Type[i] == LOCK_KEY_ITEM && lock->Index[i])
            return true;
        if (lock->Type[i] == LOCK_KEY_SKILL && (lock->Index[i] == LOCKTYPE_HERBALISM || lock->Index[i] == LOCKTYPE_MINING ||
                lock->Index[i] == LOCKTYPE_WOODCUTTING || lock->Index[i] == LOCKTYPE_PICKLOCK ||
                lock->Index[i] == LOCKTYPE_FISHING))
            return true;
    }
    return false;
}

// A pickup or chest this bot may open right now: spawned, closed, not spent for this bot (the
// object's own AI hides spent worldforged pickups per viewer), not a gathering node and not a
// quest-only container. Worldforged pickups win over other chests; the nearest wins otherwise.
bool IsCollectableFor(Player const* bot, GameObject* go)
{
    if (!go->isSpawned() || go->GetGoType() != GAMEOBJECT_TYPE_CHEST || go->getLootState() != GO_READY)
        return false;
    GameObjectTemplate const* info = go->GetGOInfo();
    if (!info || go->HasGameObjectFlag(GO_FLAG_NOT_SELECTABLE))
        return false;
    if (GameObjectAI* ai = go->AI())
    {
        uint16 dynFlags = 0;
        uint32 goFlags = 0;
        ai->BuildClientFlags(bot, dynFlags, goFlags);
        if (goFlags & (GO_FLAG_NOT_SELECTABLE | GO_FLAG_LOCKED))
            return false;
    }
    if (IsWorldforgedPickup(go))
        return true;
    if (go->HasGameObjectFlag(GO_FLAG_INTERACT_COND) || HasProfessionOrKeyLock(info) || BotAI::IsQuestOnlyGameObjectLoot(info->GetLootId()))
        return false;
    return !info->GetLockId() || QuestKB::OpeningSpellFor(info);
}

class CollectableObjectCheck
{
public:
    CollectableObjectCheck(Player const* bot, WorldObject const* center, float range)
        : _bot(bot), _center(center), _range(range) { }

    bool operator()(GameObject* go)
    {
        if (!_center->IsWithinDistInMap(go, _range) || !IsCollectableFor(_bot, go))
            return false;
        bool const pickup = IsWorldforgedPickup(go);
        if (_foundPickup && !pickup)
            return false;
        if (pickup && !_foundPickup)
            _range = _center->GetDistance(go) + 0.01f;
        _foundPickup = _foundPickup || pickup;
        _range = std::min(_range, _center->GetDistance(go) + 0.01f);
        return true;
    }

private:
    Player const* _bot;
    WorldObject const* _center;
    float _range;
    bool _foundPickup = false;
};

void ClearCollectState(Player* bot, BotAIState& state)
{
    state.collectTargetGuid = ObjectGuid::Empty;
    state.collectCommanderGuid = ObjectGuid::Empty;
    state.collectDeadlineMs = 0;
    state.collectWaitUntilMs = 0;
    state.collectOpening = false;
    if (bot)
        BotMovement::ForceReleaseOwner(bot, MoveOwner::Loot);
}

void TellCollectResult(Player* bot, BotAIState const& state, std::string const& token, std::string const& text)
{
    Player* commander = ObjectAccessor::FindPlayer(state.collectCommanderGuid);
    if (!commander || !commander->GetSession())
        return;
    ChatHandler(commander->GetSession()).PSendSysMessage("|cff33ccffAltBots:|r {} {}", bot->GetName(), text);
    CoaBotSendAddonReply(commander, "ORDER:" + std::to_string(bot->GetGUID().GetCounter()) + ":collect:" + token);
}

// Runs before farm mode in the idle branch; true while the collect order owns the bot.
bool TryCollect(Player* bot, BotAIState& state)
{
    if (state.collectTargetGuid.IsEmpty())
        return false;

    uint32 const now = getMSTime();
    GameObject* go = ObjectAccessor::GetGameObject(*bot, state.collectTargetGuid);
    if (!go || go->GetMap() != bot->GetMap() || int32(now - state.collectDeadlineMs) >= 0)
    {
        TellCollectResult(bot, state, "failed", go ? "could not reach it in time." : "lost sight of the object.");
        ClearCollectState(bot, state);
        return false;
    }

    WorldBrain::Suspend(bot, SuspendReason::ManualCommand);
    if (state.collectWaitUntilMs && int32(now - state.collectWaitUntilMs) < 0)
        return true;
    if (bot->IsNonMeleeSpellCast(false))
        return true;

    if (state.collectOpening)
    {
        state.collectOpening = false;
        if (bot->GetLootGUID() != go->GetGUID())
        {
            TellCollectResult(bot, state, "failed", Acore::StringFormat("could not open {}.", go->GetName()));
            ClearCollectState(bot, state);
            return false;
        }
        BotAI::TakeAllLoot(bot, go->loot);
        WorldPacket releasePacket;
        releasePacket << go->GetGUID();
        bot->GetSession()->HandleLootReleaseOpcode(releasePacket);
        TellCollectResult(bot, state, "ok", Acore::StringFormat("collected {}.", go->GetName()));
        ClearCollectState(bot, state);
        return false;
    }

    if (go->getLootState() != GO_READY)
        return true;

    uint32 const spellId = QuestKB::OpeningSpellFor(go->GetGOInfo());
    SpellInfo const* spellInfo = spellId ? sSpellMgr->GetSpellInfo(spellId) : nullptr;
    if (!go->IsAtInteractDistance(bot, spellInfo))
    {
        if (!MoveBotToPoint(bot, MoveOwner::Loot, go->GetPositionX(), go->GetPositionY(), go->GetPositionZ()) &&
            BotMovement::CurrentOwner(bot) == MoveOwner::Travel)
            ClearActiveFollow(bot);
        return true;
    }

    BotMovement::ForceReleaseOwner(bot, MoveOwner::Loot);
    if (bot->isMoving())
    {
        BotMovement::ForceStopOwner(bot, MoveOwner::Loot);
        return true;
    }

    uint32 castMs = 0;
    if (spellInfo && bot->CastSpell(go, spellId, false) == SPELL_CAST_OK)
        castMs = spellInfo->CalcCastTime(bot);
    else
    {
        WorldPacket packet(CMSG_GAMEOBJ_USE, 8);
        packet << go->GetGUID();
        bot->GetSession()->HandleGameObjectUseOpcode(packet);
    }
    state.collectOpening = true;
    state.collectWaitUntilMs = now + castMs + 500;
    return true;
}

void DropGroupOrdersOnLeave(Player* bot, BotAIState& state)
{
    bool const grouped = bot->GetGroup() != nullptr;
    if (!grouped && state.idleWasGrouped &&
        (state.manualCommand == BotManualCommand::Stay || state.manualCommand == BotManualCommand::Follow))
    {
        LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotAI: bot '{}' left its group; dropping its {} order.",
            bot->GetName(), state.manualCommand == BotManualCommand::Stay ? "Stay" : "Follow");
        state.manualCommand = BotManualCommand::None;
        state.idleLastReason = "left its group: dropped the Stay/Follow order it had";
        ClearActiveFollow(bot);
    }
    state.idleWasGrouped = grouped;
}

void UpdateOffensive(Player* bot, uint32 diff, BotRole combatRole, BotRole profileRole, BotAIState& state)
{
    CoaBotPerf::Scope perfScope(CoaBotPerf::Metric::Offensive);
    bool groupedFollower = bot->GetGroup() && !WorldParties::IsLeader(bot->GetGUID());
    if (bot->IsInCombat() || groupedFollower || state.manualCommand == BotManualCommand::Stay)
    {
        Spell* fishingSpell = bot->GetCurrentSpell(CURRENT_CHANNELED_SPELL);
        if (fishingSpell && fishingSpell->GetSpellInfo()->Id == SPELL_FISHING)
            bot->InterruptSpell(CURRENT_CHANNELED_SPELL);
        state.fishingCastInProgress = false;
        state.fishingBobberGuid = ObjectGuid::Empty;
        RestoreWeaponAfterFishing(bot, state);
    }

    // Open-world flee response (BotFlee.h): checked unconditionally, before target
    // acquisition, so an already-fleeing bot keeps being driven to safety and gets its movement
    // claim released properly (Drive() itself decides when the flee is over) even on a tick
    // where the old target has died/despawned and the target-finding logic below would otherwise
    // never reach the (target-gated) trigger-evaluation copy of this hook further down.
    if (state.flee.fleeing)
    {
        if (BotFlee::Drive(bot, state.flee, state.flee.reason, getMSTime()))
            return;
    }

    Unit* target = bot->GetVictim();
    // Stay means "don't go looking for a fight" -- skip inheriting the leader's target, but
    // an existing victim (e.g. a Pull that just fired) and the attacker-retaliation fallback
    // below both still apply, since Stay is about not *initiating*, not about refusing to
    // fight at all.
    if (!target && state.manualCommand != BotManualCommand::Stay)
    {
        target = FindGroupCombatTarget(bot, bot->GetGroup());
        // A farming bot joins group fights at its farm, not ones across the zone.
        if (target && state.farmActive && (target->GetMapId() != state.farmMapId ||
            target->GetDistance(state.farmAnchorX, state.farmAnchorY, state.farmAnchorZ) > state.farmRadius + 10.0f))
            target = nullptr;
    }

    if (!target && bot->InBattleground())
        target = BotBattlegroundAI::FindHostilePvPTarget(bot, 40.0f);

    // Being attacked does not, by itself, make a Player "have a victim" -- Unit::GetVictim()
    // tracks who *this* unit is attacking, not who's attacking it (this matches how a real
    // client behaves too: nothing auto-retaliates without an explicit attack action). Without
    // this, a bot with no group/leader (or whose leader isn't fighting) would just stand there
    // and take free hits from anything that aggroes it with no retaliation at all.
    if (!target)
    {
        for (Unit* attacker : bot->getAttackers())
        {
            if (attacker && attacker->IsAlive() && bot->IsValidAttackTarget(attacker))
            {
                target = attacker;
                break;
            }
        }
    }

    // Comprehensive combat reference check: casters, channelers, and ranged enemies that do not
    // register in melee getAttackers() are captured directly from the unit's active CombatReferences.
    if (!target && bot->IsInCombat())
    {
        for (auto const& pair : bot->GetCombatManager().GetPvECombatRefs())
        {
            if (CombatReference* ref = pair.second)
            {
                if (!ref->IsSuppressedFor(bot))
                {
                    if (Unit* enemy = ref->GetOther(bot))
                    {
                        if (enemy->IsAlive() && bot->IsValidAttackTarget(enemy))
                        {
                            target = enemy;
                            break;
                        }
                    }
                }
            }
        }
        if (!target)
        {
            for (auto const& pair : bot->GetCombatManager().GetPvPCombatRefs())
            {
                if (CombatReference* ref = pair.second)
                {
                    if (!ref->IsSuppressedFor(bot))
                    {
                        if (Unit* enemy = ref->GetOther(bot))
                        {
                            if (enemy->IsAlive() && bot->IsValidAttackTarget(enemy))
                            {
                                target = enemy;
                                break;
                            }
                        }
                    }
                }
            }
        }
    }

    // Tank-only, checked before positioning/casting settle on anything: a teammate being
    // free-hit by a loose add outranks whatever this tank was already doing, including having
    // no target at all. Scored (item 9/#3, Phase 2) instead of "first match" so a tank doesn't
    // drop a boss for a loose add that barely tapped a full-HP DPS -- see ThreatEvaluator. Old
    // FindAllyThreatenedTarget kept as-is (item 23) in case this ever needs a plain fallback.
    bool threatOverride = false;
    if (combatRole == BotRole::Tank && state.manualCommand != BotManualCommand::Stay)
    {
        // ThreatDecision distinguishes "no real candidates at all" from "found candidates, none
        // warrant switching" (item 8, Phase 2 fixup) -- the plain first-match legacy fallback
        // only makes sense for the former; falling back to it after the latter would silently
        // overrule a deliberate, already-scored decision with an unscored first match.
        ThreatDecision threatDecision = ThreatEvaluator::SelectThreatDecision(bot);
        Unit* allyThreat = threatDecision.target;
        if (!threatDecision.hadCandidates)
            allyThreat = FindAllyThreatenedTarget(bot); // plain first-match fallback, item 23
        if (allyThreat && allyThreat != target)
        {
            LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "CombatAI: bot '{}' picked up threat target '{}', reason=ally_threatened.",
                bot->GetName(), allyThreat->GetName());
        }
        if (allyThreat)
        {
            target = allyThreat;
            threatOverride = true;
        }
    }

    // General target refinement (item 1/#8, Phase 2): among nearby hostiles, prefer whichever
    // actually matters most right now (attacking the healer, mid-cast, low HP, the tank's/
    // leader's own target) over whatever was simply acquired first, with a stickiness margin so
    // the bot doesn't ping-pong between similarly-threatening enemies every tick -- see
    // TargetEvaluator. Skipped when ThreatEvaluator just picked this tick's target for a Tank:
    // that's a higher-priority, already-scored decision this shouldn't immediately second-guess.
    if (target && !threatOverride)
    {
        if (Unit* refined = TargetEvaluator::RefineTarget(bot, target))
        {
            if (refined != target)
                LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "CombatAI: bot '{}' switched target '{}' -> '{}', reason=target_score.",
                    bot->GetName(), target->GetName(), refined->GetName());
            target = refined;
        }
    }

    // A creature given up on (see IgnoreTargetFor) is not fought again unless it is the one hitting us.
    if (target && IsIgnoredTarget(bot->GetGUID(), target->GetGUID()) && target->GetVictim() != bot && !bot->getAttackers().count(target))
        target = nullptr;

    if (target && !target->IsAlive())
    {
        BotAI::EnqueuePendingLoot(bot, target->GetGUID());
    }
    else if (target && target->IsAlive() && bot->IsValidAttackTarget(target))
    {
        if (bot->IsMounted() && !bot->IsInTinkerMechsuit())
            BotMovement::RequestDismount(bot, MoveOwner::Combat, DismountReason::Combat);
        state.lastCombatTargetGuid = target->GetGUID();
    }

    if (!target || !target->IsAlive() || !bot->IsValidAttackTarget(target))
    {
        MoveOwner activeOwner = BotMovement::CurrentOwner(bot);
        if (activeOwner == MoveOwner::Combat
            || (activeOwner == MoveOwner::None && bot->GetMotionMaster()->GetCurrentMovementGeneratorType() == CHASE_MOTION_TYPE))
            BotMovement::ForceStopOwner(bot, MoveOwner::Combat);
        if (activeOwner == MoveOwner::Avoidance && !state.flee.fleeing)
            BotMovement::ForceStopOwner(bot, MoveOwner::Avoidance);

        if (!bot->IsInCombat())
        {
            if (TryProcessPendingLoot(bot, diff, state))
                return;

            if (TryRestIfNeeded(bot, diff, combatRole, state))
                return;

            DropGroupOrdersOnLeave(bot, state);

            if (TryCollect(bot, state))
                return;

            // Farm mode outranks following the leader and the open-world layer below.
            if (TryFarm(bot, state))
                return;

            bool inEncounter = WorldEncounterDirector::IsBotInEncounter(bot->GetGUID());
            bool inEncounterGroup = bot->GetGroup() &&
                WorldEncounterDirector::IsEncounterTemporaryGroup(bot->GetGroup()->GetGUID().GetCounter());

            // Opportunistic herb/ore gathering while following a real player. Farm already
            // returned above, so a farm order is never interrupted. Travel outranks Gather,
            // so follow is skipped while this returns true.
            bool followGathering = false;
            if (bot->GetGroup() && !WorldParties::IsLeader(bot->GetGUID()) && !inEncounter
                && state.manualCommand != BotManualCommand::Stay && !bot->InBattleground())
                followGathering = TryGatherWhileFollowing(bot, diff, state);

            if (!bot->InBattleground() && !inEncounter && !followGathering)
                ResumeFollowingLeader(bot, state);

            // Ungrouped means no leader to fight alongside or follow -- ResumeFollowingLeader
            // above already reduces to a no-op for that case (nothing to clear), so this is
            // purely additive: give a solo bot something of its own to do instead of standing
            // wherever it was spawned forever. Stay still means "don't go looking for a fight,"
            // same as it already means for inheriting a leader's target above. Peaceful
            // activities take priority over grinding (a real player would rather quest/gather/
            // fish than start a fight) -- an in-progress one is always continued/finished first;
            // otherwise a fresh scan runs in the order the user asked for these features
            // (quests, then gathering, then fishing) before falling back to looking for
            // something to kill.
            // The leader of a temporary bot-only party (WorldParties) keeps living its own open-world
            // life while grouped; the other members are ordinary grouped bots that follow it.
            // Bots owned by an active Dynamic Encounter (including members of a temporary encounter
            // group) always route through UpdateSoloWorld so WorldEncounterDirector maintains ownership.
            bool worldPartyLeader = bot->GetGroup() && WorldParties::IsLeader(bot->GetGUID());
            if ((!bot->GetGroup() || worldPartyLeader || (inEncounter && inEncounterGroup)) && state.manualCommand != BotManualCommand::Stay)
            {
                if (inEncounter)
                {
                    state.gatherTargetGuid = ObjectGuid::Empty;
                    state.gatherWalkTargetGuid = ObjectGuid::Empty;
                    state.fishingBobberGuid = ObjectGuid::Empty;
                    state.fishingCastInProgress = false;
                    UpdateSoloWorld(bot, diff, state);
                }
                // An in-flight gathering or fishing action finishes before anything else is
                // decided; everything else goes through the open-world layer (UpdateSoloWorld).
                else if (!state.gatherTargetGuid.IsEmpty())
                    TryFinishGathering(bot, state);
                else if (!state.gatherWalkTargetGuid.IsEmpty())
                    TryContinueGatherWalk(bot, diff, state);
                else if (!state.fishingBobberGuid.IsEmpty() || (bot->GetCurrentSpell(CURRENT_CHANNELED_SPELL) && bot->GetCurrentSpell(CURRENT_CHANNELED_SPELL)->GetSpellInfo()->Id == SPELL_FISHING))
                    TryFinishFishing(bot, diff, state);
                else if (state.fishingCastInProgress)
                    TryWaitForFishingCast(bot, diff, state);
                else
                    UpdateSoloWorld(bot, diff, state);
                UpdateIdleWatchdog(bot, state);
            }
            else
            {
                // A group or a manual Stay owns the bot now: the open-world layer steps back and
                // drops every claim it holds (movement, reserved mobs, area occupancy) until the
                // bot is solo and free again.
                WorldBrain::Suspend(bot, bot->GetGroup() ? SuspendReason::Grouped : SuspendReason::ManualCommand);
                // A guild gather order can't be worked from here; say why on the Task Board
                // (BotMgr pauses a grouped bot's order and later hands it on).
                if (state.manualCommand == BotManualCommand::Stay && sBotMgr->GetGuildGatherOrder(bot->GetGUID()))
                    sBotMgr->SetGatherOrderStatus(bot->GetGUID(), "paused - told to stay (use Follow or dismiss to resume)");
                if (combatRole == BotRole::Tank && state.manualCommand != BotManualCommand::Stay)
                    TryAutoPullInInstance(bot);
            }
        }
        return;
    }

    bool reactionGated = state.nextCastAllowedMs > diff;
    if (reactionGated)
        state.nextCastAllowedMs -= diff;
    else
        state.nextCastAllowedMs = 0;

    // Generic combat watchdog: sampled once per tick against a live target, whatever branch below
    // ends up running. Catches any way this loop could end up doing nothing -- not just the
    // CastGuard phantom-cast case right below that prompted adding it -- since it only cares
    // whether HP/position/cast/target actually changed, not why they didn't.
    {
        StuckDetectorSnapshot snap;
        snap.castSpellId = CastGuard::CurrentSpellId(bot);
        snap.targetGuid = target->GetGUID();
        snap.selfHpPct = bot->GetHealthPct();
        snap.targetHpPct = target->GetHealthPct();
        snap.x = bot->GetPositionX();
        snap.y = bot->GetPositionY();
        snap.z = bot->GetPositionZ();
        if (state.stuckDetector.Update(snap, getMSTime()))
        {
            LOG_ERROR(BotAI::BotDebugLog::LoggerName(bot->GetGUID()),
                "STUCK-DETECTOR: bot '{}' made no progress against '{}' for {}ms (self {:.1f}% HP, target {:.1f}% HP, "
                "holding spell {}) -- possible AI deadlock.",
                bot->GetName(), target->GetName(), StuckDetectorRules{}.stallMs, snap.selfHpPct, snap.targetHpPct, snap.castSpellId);

            // A mob nobody is hurting and that is not hurting us (an attacker would have changed one of the two numbers): give it up for a
            // minute and a half instead of standing in front of it for good.
            if (snap.targetHpPct >= 99.0f && target->GetVictim() != bot && !bot->getAttackers().count(target))
            {
                IgnoreTargetFor(bot->GetGUID(), target->GetGUID(), 90000);
                bot->AttackStop();
                BotMovement::ForceStopOwner(bot, MoveOwner::Combat);
                BotMovement::ForceReleaseOwner(bot, MoveOwner::AutoDungeon);
                state.lastCombatTargetGuid = ObjectGuid::Empty;
                LOG_INFO("module.coa-playerbots", "STUCK-DETECTOR: bot '{}' gives up '{}' (entry {}) for 90 s.", bot->GetName(), target->GetName(), target->GetEntry());
                return;
            }
        }
    }

    // Open-world flee response (BotFlee.h), new-trigger half: the "already fleeing" case was
    // handled unconditionally at the top of this function, before target acquisition, so
    // state.flee.fleeing is always false by this point -- this only evaluates fresh triggers
    // against this tick's live target and starts a new flee on one firing.
    // Skip panic-fleeing when the bot is in a duel so duelists fight to the duel threshold.
    if (!bot->duel)
    {
        CombatContext fleeCtx = CombatContext::Build(bot, target);
        FleeReason reason = BotFlee::Evaluate(bot, target, fleeCtx, state.flee, getMSTime());
        if (reason != FleeReason::None)
        {
            BotFlee::Drive(bot, state.flee, reason, getMSTime());
            return;
        }
    }

    // -------------------------------------------------------------
    // Cast Ownership & Preemption Guard (Atomic Cast Protection)
    // -------------------------------------------------------------
    if (CastGuard::IsCurrentlyCasting(bot))
    {
        CombatContext ctx;
        CastInterruptReason reason = CastInterruptReason::None;
        if (state.castPreemptionCheckMs <= diff)
        {
            ctx = CombatContext::Build(bot, target);
            reason = CastGuard::EvaluatePreemption(bot, ctx);
            state.castPreemptionCheckMs = 100;
        }
        else
            state.castPreemptionCheckMs -= diff;
        if (reason != CastInterruptReason::None)
        {
            CastGuard::InterruptCurrentCast(bot, reason);
            state.nextCastAllowedMs = 0;
            reactionGated = false;
            state.castHoldLogMs = 0;
            state.heldCastSpellId = 0;
            state.castPreemptionCheckMs = 0;

            if (reason == CastInterruptReason::LethalGroundHazard)
            {
                BotAvoidance::TryAvoidGroundHazards(bot);
                return;
            }
            if (reason == CastInterruptReason::LethalBossMechanic)
            {
                BotAvoidance::TryAvoidBossTelegraphedAttacks(bot, target);
                return;
            }
            if (reason == CastInterruptReason::EmergencyTankSave)
                return; // let the healer role select the emergency heal on its next update

            // Critical interrupt/taunt goes directly to the utility layer before any movement.
            if (CombatUtility::Execute(bot, ctx, diff, state.nextCastAllowedMs))
                return;
            return; // failed critical action: reassess next tick; never turn it into reposition
        }
        else
        {
            uint32 spellId = CastGuard::CurrentSpellId(bot);
            uint32 remainingMs = CastGuard::CurrentSpellRemainingMs(bot);
            if (state.heldCastSpellId != spellId)
                state.heldCastZeroMs = 0;
            if (state.heldCastSpellId != spellId || state.castHoldLogMs <= diff)
            {
                LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "CastGuard: bot '{}' holding spell {} with {}ms remaining.",
                    bot->GetName(), spellId, remainingMs);
                state.heldCastSpellId = spellId;
                state.castHoldLogMs = 2000;
            }
            else
                state.castHoldLogMs -= diff;

            // A cast the core never finished (see CastGuard::ForceClearIfStaleCast) would otherwise
            // hold this branch -- and the whole engage loop -- forever: no attack, no movement,
            // nothing, every tick. Track how long it's sat at 0ms remaining and force-clear it.
            if (remainingMs == 0)
            {
                state.heldCastZeroMs += diff;
                if (CastGuard::ForceClearIfStaleCast(bot, state.heldCastZeroMs))
                {
                    state.heldCastZeroMs = 0;
                    state.heldCastSpellId = 0;
                    state.castHoldLogMs = 0;
                    // Fall through to normal action selection this same tick instead of returning.
                }
                else
                    return;
            }
            else
            {
                state.heldCastZeroMs = 0;
                return;
            }
        }
    }
    state.castHoldLogMs = 0;
    state.heldCastZeroMs = 0;
    state.heldCastSpellId = 0;
    state.castPreemptionCheckMs = 0;

    if (reactionGated)
        return;

    // A genuinely stunned bot cannot cast or move -- confirmed live (21-bot fleet, 2026-09-25/26)
    // that without this, action selection ran anyway, picked a spell, and failed
    // SPELL_FAILED_STUNNED every tick until the stun wore off (Finding 3 in
    // docs/research/bot-fleet-combat-findings.md). This is the top-level gate covering every
    // downstream path (data-driven, legacy fallback, class-specific rotation selectors) in one
    // place; DpsEngine/ActionEvaluator and the legacy SelectKnownSpell path also check this
    // individually as a second line of defense for anything that reaches them another way.
    if (bot->HasUnitState(UNIT_STATE_STUNNED))
        return;

    BotEngageProfile engageProfile = GetOrComputeBotEngageProfile(bot, profileRole, state);
    // Mechanics is ranged DPS in both its builder and Mechsuit windows.
    if (bot->getClass() == CLASS_TINKER && bot->GetPlayerSetting("core.ascension_active_spec", 0).value == 50 &&
        profileRole == BotRole::Dps)
        engageProfile.preferredDist = 20.0f;
    float preferredDist = engageProfile.preferredDist;
    // A boss that hurts more the FARTHER a player stands from him (Loken's Pulsing Shockwave): everybody fights on him, casters and healers too.
    if (DungeonRuntime::Enabled() && target->GetTypeId() == TYPEID_UNIT && target->GetEntry() == 28923)
        preferredDist = std::min(preferredDist, 8.0f);
    float distance = bot->GetDistance(target);

    // Positioning is handled once, up front, independent of whatever ends up castable this
    // tick -- a real engine chase range band (MotionMaster::ChaseRange) so ranged/caster bots
    // actually retreat if the target closes in on them (kiting), not just approach when too
    // far. Previously this only ran from inside the "found a spell to cast" branch, and only
    // ever chased *closer*: (a) any bot whose chosen spell happened to target the enemy
    // directly (not itself) skipped the movement adjustment entirely -- confirmed live: a
    // melee bot with even one longer-range utility spell in its kit would cast that from afar
    // and never close in for its actual melee attacks, because only the self-cast branch
    // touched movement; and (b) nothing ever moved a ranged bot *away* once its target closed
    // the gap, so ranged bots never kited, they just stood there eating melee hits. Letting a
    // persistent ChaseMovementGenerator run does both jobs on its own from here on: it's a
    // no-op whenever already inside its band, and the engine itself decides whether to
    // approach or retreat as the target moves.
    // Ground hazard avoidance (void zones, death and decay, rain of fire, poison clouds)
    if (BotAvoidance::TryAvoidGroundHazards(bot))
        return;

    if (RunToTankIfTargeted(bot))
        return;

    // Boss avoidance (frontal cleaves, point-blank AoE / whirlwind)
    if (BotAvoidance::TryAvoidBossTelegraphedAttacks(bot, target))
        return;

    // Release completed hazard/telegraph Avoidance claim once out of danger so Combat can resume
    if (!state.flee.fleeing && BotMovement::CurrentOwner(bot) == MoveOwner::Avoidance && !bot->isMoving())
        BotMovement::ForceReleaseOwner(bot, MoveOwner::Avoidance);

    // CC protection policy (item 6, Phase 2 fixup): damaging a target under breakable crowd
    // control -- even via auto-attack -- breaks it. TargetEvaluator's own scoring already tries
    // to steer away from a CC'd target (see ScoreTarget's penalty and RefineTarget's forced-
    // switch handling), but when there's no other engaged target at all, it has nothing better
    // to offer and returns the CC'd one anyway as "best of what's left." This is the backstop for
    // that case: never stun-lock into a groupmate's sheep/fear/sap just because it's still
    // technically "the target." A hard stun/root is deliberately NOT covered here (see
    // IsUnitUnderBreakableCrowdControl's own comment) -- only mechanics that actually break on
    // damage warrant holding off.
    if (IsUnitUnderBreakableCrowdControl(target))
    {
        if (Unit* alternative = TargetEvaluator::FindEngagedAlternative(bot, target))
        {
            LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "CombatAI: bot '{}' switched off breakable-CC'd target '{}' onto '{}'.",
                bot->GetName(), target->GetName(), alternative->GetName());
            target = alternative;
        }
        else
        {
            if (bot->GetVictim())
                bot->AttackStop();
            LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "CombatAI: bot '{}' holding damage -- target '{}' is breakable-CC'd and no other engaged target exists.",
                bot->GetName(), target->GetName());
            return;
        }
    }

    // A null-client bot must issue the same pet attack command a player would.
    // Native passive pets intentionally ignore owner attacks without this command.
    // Preserve an explicit pet Stay command and any existing living pet target.
    if (Pet* pet = bot->GetPet())
        if (pet->IsAlive() && pet->IsInWorld() && pet->IsAIEnabled &&
            pet->GetOwnerGUID() == bot->GetGUID() && pet->GetMap() == bot->GetMap() &&
            pet->InSamePhase(bot) && (!pet->GetVictim() || !pet->GetVictim()->IsAlive()))
            if (CharmInfo* charm = pet->GetCharmInfo())
                if (!charm->HasCommandState(COMMAND_STAY) && bot->GetSession())
                    bot->GetSession()->HandlePetActionHelper(pet, pet->GetGUID(), COMMAND_ATTACK,
                        ACT_COMMAND, target->GetGUID());

    if (preferredDist > MELEE_ENGAGE_RANGE)
    {
        if (!bot->IsWithinLOSInMap(target))
        {
            // Target is obstructed by terrain, wall, or pillar: ChaseRange(preferredDist * 0.7f, preferredDist)
            // treats distance <= preferredDist as already positioned and never moves to clear LOS.
            // Close in along the navmesh until line of sight is restored.
            BotMovement::Chase(bot, MoveOwner::Combat, target, ChaseRange(0.0f, MELEE_ENGAGE_RANGE));
        }
        else
        {
            // This core's ChaseMovementGenerator::PositionOkay only enforces a maximum
            // distance. ChaseRange alone cannot retreat a ranged bot out of its dead zone.
            // Leave hysteresis below the chase stopping band: collision-distance rounding
            // can otherwise leave the bot just below 70% forever, skipping every action.
            if (distance < preferredDist * 0.6f)
            {
                float x, y, z;
                target->GetNearPoint(bot, x, y, z, 0.0f, preferredDist, target->GetAngle(bot));
                // Finish repositioning before a stationary filler stops the move -- but only if a move was issued: a refused one (no path to the
                // point, another movement owner) used to end the tick here every tick and a bot cornered in a dead end never cast again.
                if (BotMovement::MoveTo(bot, MoveOwner::Combat, x, y, z).IsValid())
                    return;
            }
            // A comfortable band, not a razor-thin one -- retreats once the enemy closes past
            // ~70% of preferredDist, holds anywhere between that and preferredDist itself.
            BotMovement::Chase(bot, MoveOwner::Combat, target, ChaseRange(preferredDist * 0.7f, preferredDist));
        }
    }
    else
    {
        BotMovement::Chase(bot, MoveOwner::Combat, target);
    }

    // Auto-attack and facing run once a valid combat target is acquired, independent of
    // ability/spell selection -- a real player starts auto-attacking immediately while casting
    // abilities in parallel.
    bot->SetInFront(target);
    bot->SetFacingToObject(target);

    if (preferredDist > MELEE_ENGAGE_RANGE)
    {
        if (engageProfile.useRangedAutoRepeat)
        {
            if (uint32 autoRepeatSpell = FindKnownAutoRepeatRangedSpell(bot))
            {
                if (!bot->GetCurrentSpell(CURRENT_AUTOREPEAT_SPELL))
                    bot->CastSpell(target, autoRepeatSpell, false);
            }
        }
        else if (bot->GetCurrentSpell(CURRENT_AUTOREPEAT_SPELL))
        {
            bot->InterruptSpell(CURRENT_AUTOREPEAT_SPELL);
        }

        if (bot->GetVictim() != target)
            bot->Attack(target, false);
    }
    else
    {
        if (bot->GetCurrentSpell(CURRENT_AUTOREPEAT_SPELL))
            bot->InterruptSpell(CURRENT_AUTOREPEAT_SPELL);

        if (bot->GetVictim() != target || !bot->HasUnitState(UNIT_STATE_MELEE_ATTACKING))
            bot->Attack(target, true);
    }

    // Global Combat Utility Layer: emergency taunt/interrupt/cleanse ahead of role rotation --
    // see engine/CombatUtility.h's own comment and item 3/22 of the combat-engine rework. Runs
    // off the bot's real spellbook shape, so it covers every class regardless of whether its
    // profile (if any) bothers to tag Interrupt/Cleanse -- most don't yet (see ProfileRegistry
    // audit notes), and this is the generic floor under all of them, not a replacement for a
    // profile's own hand-tuned Taunt/Interrupt entries where those do exist.
    //
    // Built once and shared with RoleEngine below (item 14, Phase 2 fixup) -- Build() itself
    // does a group scan, HealUrgency pass, DamageTracker sample, and nearby-enemy scan, all of
    // which were previously repeated a second time inside DpsEngine/TankEngine::Execute.
    CombatContext ctx = CombatContext::Build(bot, target);
    if (BotAI::CombatUtility::Execute(bot, ctx, diff, state.nextCastAllowedMs))
        return;

    // Data-Driven Combat AI Framework. CombatResult::NoAction means the profile (if any) found
    // nothing castable this tick -- unlike the old bool return, that specifically falls through
    // to the legacy taunt/interrupt/AoE/burst/rotation/fallback chain below instead of eating the
    // tick silently (see item 2 of the combat-engine rework: DataDrivenAI must not swallow
    // fallback logic just because a profile happens to exist for this class/spec/role).
    // profileRole (item 12) is the profile-registry lookup role -- a Support bot fights like Dps
    // (combatRole) but must still find its own Support-tagged profile.
    BotAI::CombatResult ddResult = (combatRole == BotRole::Tank)
        ? BotAI::TankEngine::Execute(bot, ctx, profileRole, diff, state.nextCastAllowedMs)
        : BotAI::DpsEngine::Execute(bot, ctx, profileRole, diff, state.nextCastAllowedMs);
    if (ddResult == BotAI::CombatResult::Cast && profileRole != combatRole)
    {
        // Item 12/#25: makes it possible to confirm via logs alone that a Support bot's own
        // Support-tagged profile was actually used, not a silent Dps-role lookup failure that
        // happened to still produce a cast via the generic fallback further down.
        LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "CombatAI: bot '{}' used its {} profile (fighting as {}).",
            bot->GetName(), profileRole == BotRole::Support ? "Support" : "non-combat-role", combatRole == BotRole::Tank ? "Tank" : "Dps");
    }
    if (ddResult != BotAI::CombatResult::NoAction)
        return;

    // GLOBAL GATE (item 8 & 41): if spec has a strategy and denies legacy fallback
    // (e.g. missing mandatory baseline form, in setup phase, or critical recovery),
    // legacy combat fallback MUST NOT execute -- doing so would blindly cast out-of-form spells!
    uint32 activeSpec = bot->GetPlayerSetting("core.ascension_active_spec", 0).value;
    if (BotAI::SpecStrategy const* strategy = BotAI::SpecStrategyRegistry::FindStrategy(bot->getClass(), activeSpec, profileRole))
    {
        if (!strategy->CanUseLegacyFallback(ctx))
            return;
    }

    // GLOBAL GATE: Legacy fallback MUST NOT execute if currently casting
    if (CastGuard::IsCurrentlyCasting(bot))
        return;

    uint32 spellId = 0;
    char const* castVerb = "cast";

    // 1. Tank priority: taunt if not holding aggro
    if (combatRole == BotRole::Tank && target->GetVictim() != bot)
    {
        spellId = SelectTauntSpell(bot, target);
        if (spellId)
            castVerb = "cast taunt";
    }

    // 2. Interrupt priority: target is actively casting an interruptible spell, and no other bot
    // already has a reservation on interrupting this specific cast (see CombatReservations --
    // the Utility Layer above already tried and reserves on success, so this only still fires
    // when it declined for some other reason, e.g. this bot's own interrupt spell didn't match
    // the generic shape check).
    if (!spellId && IsTargetCastingInterruptibleSpell(target) &&
        !BotAI::CombatReservations::IsInterruptReserved(target->GetGUID(), bot->GetGUID()))
    {
        spellId = SelectInterruptSpell(bot, target);
        if (spellId)
            castVerb = "cast interrupt";
    }

    // 3. AoE priority: 3+ engaged hostile enemies around target (item 42 AoE safety)
    uint32 nearbyEnemies = ctx.engagedEnemyCount;
    if (!spellId && nearbyEnemies >= 3)
    {
        spellId = SelectAoeSpell(bot, target);
        if (spellId)
            castVerb = "cast aoe";
    }

    // 4. Boss / Elite Burst: target is boss or elite
    if (!spellId && IsBossOrEliteTarget(target))
    {
        spellId = SelectBurstSpell(bot, target);
        if (spellId)
            castVerb = "cast burst";
    }

    // 5. Normal class rotation
    if (!spellId)
    {
        uint32 activeSpec = bot->GetPlayerSetting("core.ascension_active_spec", 0).value;
        spellId = BotAI::SelectClassRotationSpell(bot, target, bot->getClass(), activeSpec);
    }
    // Older class adapters may return a raw root or inactive lower rank.
    // Normalize at their shared boundary, then validate the actual cast target.
    auto legacyCandidate = [&](uint32 selected) -> uint32
    {
        if (!selected) return 0;
        uint32 first = sSpellMgr->GetFirstSpellInChain(selected);
        uint32 resolved = BotAI::SpellResolver::ResolveCastSpell(bot, first ? first : selected);
        SpellInfo const* info = sSpellMgr->GetSpellInfo(resolved);
        if (!info) return 0;
        Unit* recipient = (info->IsPositive() || !info->NeedsExplicitUnitTarget()) ? bot : target;
        return BotAI::IsKnownSpellCastable(bot, resolved, recipient, info->IsPositive()) ? resolved : 0;
    };
    if (!spellId)
        spellId = legacyCandidate(BotAI::SelectReaperRotationSpell(bot, target));
    if (!spellId)
        spellId = legacyCandidate(BotAI::SelectFelswornRotationSpell(bot, target));
    if (!spellId)
        spellId = legacyCandidate(BotAI::SelectBloodmageRotationSpell(bot, target));
    if (!spellId)
        spellId = legacyCandidate(BotAI::SelectStormbringerRotationSpell(bot, target));
    if (!spellId)
        spellId = legacyCandidate(BotAI::SelectPrimalistRotationSpell(bot, target));
    if (!spellId)
        spellId = legacyCandidate(BotAI::SelectRunemasterRotationSpell(bot, target));
    if (!spellId)
        spellId = legacyCandidate(BotAI::SelectXorothRotationSpell(bot, target));
    if (!spellId)
        spellId = legacyCandidate(BotAI::SelectChronomancerRotationSpell(bot, target));
    if (!spellId)
        spellId = legacyCandidate(BotAI::SelectNecromancerRotationSpell(bot, target));

    // 6. Single-target offensive spell (when not in AoE condition, focus single-target without wasting AoE)
    if (!spellId && nearbyEnemies < 3)
        spellId = SelectSingleTargetSpell(bot, target);

    // 7. General offensive spell fallback
    if (!spellId)
        spellId = SelectSpell(bot, target);

    if (spellId)
    {
        SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(spellId);
        Unit* castTarget = target;
        if (spellInfo && (spellInfo->IsPositive() || !spellInfo->NeedsExplicitUnitTarget()))
            castTarget = bot;

        // Positioning (chase/kite) was already handled unconditionally above -- this only gates
        // the cast itself: a cast-time spell needs the bot actually stationary first (see
        // CombatMovement::ReadyToCast), or it's a guaranteed SPELL_FAILED_MOVING. Instant spells
        // and auto-attack/auto-repeat (already engaged up front) are untouched either way.
        if (!BotAI::CombatMovement::ReadyToCast(bot, spellInfo))
        {
            state.nextCastAllowedMs = AI_REACTION_GATE_MS;
            return;
        }

        // LogCastAttempt already records the failure itself (with the range/facing-aware backoff
        // -- see HandleSpellCastFailure) on any non-OK result; no separate call needed here.
        SpellCastResult result = LogCastAttempt(bot, spellId, castTarget, castVerb);
        state.nextCastAllowedMs = (result == SPELL_CAST_OK) ? AI_REACTION_GATE_MS : NO_CANDIDATE_RETRY_MS;
        return;
    }

    // Nothing usable right now (everything on cooldown/unaffordable/out of range, or a
    // pure-melee kit with no spell-based attacks at all). Auto-attack, auto-repeat, and
    // positioning were already engaged up front.
    state.nextCastAllowedMs = NO_CANDIDATE_RETRY_MS;

    // Throttled, not per-attempt -- this branch is expected to hit constantly for a
    // spellbook with nothing usable (e.g. a pure-melee kit with no spell-based
    // attacks at all), so only log it occasionally as a "still no candidate" signal.
    if (state.noCandidateLogMs <= diff)
    {
        LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotAI: bot '{}' has no usable offensive spell ready right now (target '{}').",
            bot->GetName(), target->GetName());
        state.noCandidateLogMs = 4000;
    }
    else
    {
        state.noCandidateLogMs -= diff;
    }
}

void UpdateHealer(Player* bot, uint32 diff, BotAIState& state)
{
    CoaBotPerf::Scope perfScope(CoaBotPerf::Metric::Healer);
    if (!bot || !bot->IsAlive() || !bot->IsInWorld())
        return;

    bool reactionGated = state.nextCastAllowedMs > diff;
    if (reactionGated)
        state.nextCastAllowedMs -= diff;
    else
        state.nextCastAllowedMs = 0;

    // Open-world flee response (BotFlee.h): checked unconditionally, even outside combat, so an
    // already-fleeing healer keeps being driven to safety and gets its movement claim released
    // properly (Drive() itself decides when the flee is over) even if combat happens to end
    // mid-retreat rather than only on the bot's next combat tick.
    {
        uint32 nowMs = getMSTime();
        if (state.flee.fleeing)
        {
            if (BotFlee::Drive(bot, state.flee, state.flee.reason, nowMs))
                return;
        }
    }

    // Generic combat watchdog -- see UpdateOffensive's own copy of this comment. A healer has no
    // single "victim," so progress here is just its own HP (taking damage or being healed both
    // count), position, and whatever it's casting. Gated to combat only: an idle healer standing
    // in town not moving or casting for 9s is normal, not stuck.
    if (bot->IsInCombat())
    {
        StuckDetectorSnapshot snap;
        snap.castSpellId = CastGuard::CurrentSpellId(bot);
        snap.selfHpPct = bot->GetHealthPct();
        snap.targetHpPct = snap.selfHpPct;
        snap.x = bot->GetPositionX();
        snap.y = bot->GetPositionY();
        snap.z = bot->GetPositionZ();
        if (state.stuckDetector.Update(snap, getMSTime()))
            LOG_ERROR(BotAI::BotDebugLog::LoggerName(bot->GetGUID()),
                "STUCK-DETECTOR: healer bot '{}' made no progress for {}ms (self {:.1f}% HP, holding spell {}) -- "
                "possible AI deadlock.", bot->GetName(), StuckDetectorRules{}.stallMs, snap.selfHpPct, snap.castSpellId);

        // New-trigger detection is self-danger only (IsLethal): a healer has no single enemy
        // "victim" to judge a Stalemate against, but "about to die" is exactly as real a signal
        // here as it is for Dps/Tank. See UpdateOffensive's copy of this hook for the full
        // trigger design (state.flee.fleeing == false here, already handled above otherwise).
        uint32 nowMs = getMSTime();
        CombatContext fleeCtx = CombatContext::Build(bot, nullptr);
        if (BotFlee::IsLethal(bot, fleeCtx, state.flee, nowMs))
        {
            BotFlee::Drive(bot, state.flee, FleeReason::Lethal, nowMs);
            return;
        }
    }

    // -------------------------------------------------------------
    // Cast Ownership & Preemption Guard (Atomic Cast Protection)
    // -------------------------------------------------------------
    if (CastGuard::IsCurrentlyCasting(bot))
    {
        Unit* threat = nullptr;
        CombatContext ctx;
        CastInterruptReason reason = CastInterruptReason::None;
        if (state.castPreemptionCheckMs <= diff)
        {
            threat = FindGroupCombatTarget(bot, bot->GetGroup());
            ctx = CombatContext::Build(bot, threat);
            reason = CastGuard::EvaluatePreemption(bot, ctx);
            state.castPreemptionCheckMs = 100;
        }
        else
            state.castPreemptionCheckMs -= diff;
        if (reason != CastInterruptReason::None)
        {
            CastGuard::InterruptCurrentCast(bot, reason);
            state.nextCastAllowedMs = 0;
            reactionGated = false;
            state.castHoldLogMs = 0;
            state.heldCastSpellId = 0;
            state.castPreemptionCheckMs = 0;

            if (reason == CastInterruptReason::LethalGroundHazard)
            {
                BotAvoidance::TryAvoidGroundHazards(bot);
                return;
            }
            if (reason == CastInterruptReason::LethalBossMechanic)
            {
                BotAvoidance::TryAvoidBossTelegraphedAttacks(bot, ctx.victim);
                return;
            }
            if (reason == CastInterruptReason::HighPriorityInterrupt || reason == CastInterruptReason::CriticalTaunt)
            {
                if (CombatUtility::Execute(bot, ctx, diff, state.nextCastAllowedMs))
                    return;
                return;
            }
            // Emergency healing continues below and selects a replacement heal normally.
        }
        else
        {
            uint32 spellId = CastGuard::CurrentSpellId(bot);
            uint32 remainingMs = CastGuard::CurrentSpellRemainingMs(bot);
            if (state.heldCastSpellId != spellId)
                state.heldCastZeroMs = 0;
            if (state.heldCastSpellId != spellId || state.castHoldLogMs <= diff)
            {
                LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "CastGuard: bot '{}' holding spell {} with {}ms remaining.",
                    bot->GetName(), spellId, remainingMs);
                state.heldCastSpellId = spellId;
                state.castHoldLogMs = 2000;
            }
            else
                state.castHoldLogMs -= diff;

            // A cast the core never finished (see CastGuard::ForceClearIfStaleCast) would otherwise
            // hold this branch -- and the whole engage loop -- forever: no attack, no movement,
            // nothing, every tick. Track how long it's sat at 0ms remaining and force-clear it.
            if (remainingMs == 0)
            {
                state.heldCastZeroMs += diff;
                if (CastGuard::ForceClearIfStaleCast(bot, state.heldCastZeroMs))
                {
                    state.heldCastZeroMs = 0;
                    state.heldCastSpellId = 0;
                    state.castHoldLogMs = 0;
                    // Fall through to normal action selection this same tick instead of returning.
                }
                else
                    return;
            }
            else
            {
                state.heldCastZeroMs = 0;
                return;
            }
        }
    }
    state.castHoldLogMs = 0;
    state.heldCastZeroMs = 0;
    state.heldCastSpellId = 0;
    state.castPreemptionCheckMs = 0;

    if (reactionGated)
        return;

    // See UpdateOffensive's own copy of this comment -- a genuinely stunned bot cannot cast or
    // move, so don't waste a tick selecting and failing a heal.
    if (bot->HasUnitState(UNIT_STATE_STUNNED))
        return;

    if (BotAvoidance::TryAvoidGroundHazards(bot))
        return;

    if (!state.flee.fleeing && BotMovement::CurrentOwner(bot) == MoveOwner::Avoidance && !bot->isMoving())
        BotMovement::ForceReleaseOwner(bot, MoveOwner::Avoidance);

    if (RunToTankIfTargeted(bot))
        return;

    // HealUrgencyScore (item 10/#4, Phase 2): missing HP, incoming-damage trend, role, whether
    // an enemy is actively on them, and other healers' already-reserved incoming heals -- not
    // just lowest HP%. See HealEvaluator. Old FindHealTarget kept as-is (item 23) as a plain
    // lowest-HP% fallback for the rare case urgency scoring finds nobody worth healing.
    Player* healTarget = HealEvaluator::SelectBestHealTarget(bot);
    if (!healTarget)
        healTarget = FindHealTarget(bot);
    Unit* threat = FindGroupCombatTarget(bot, bot->GetGroup());
    if (!threat && healTarget && healTarget->IsInCombat())
        threat = healTarget->GetVictim();

    // Real spell range (item 12, Phase 2) instead of a fixed 25/35yd -- a healer whose best known
    // heal reaches 40yd shouldn't be forced to approach any closer than that.
    float healRange = HealEvaluator::BestKnownHealRange(bot, HEAL_ENGAGE_RANGE);

    // Confirmed live -- explicit user feedback: outside any real fight, chasing a groupmate who
    // merely dipped under FindHealTarget's 95% "worth healing" threshold (incidental chip/fall
    // damage, natural regen not caught up yet) used to override normal group movement entirely,
    // since this function never called ResumeFollowingLeader as long as ANY healTarget existed.
    // That left a healer stuck well behind the group at a dungeon doorway, walking toward
    // wherever a groupmate happened to be standing instead of following through like everyone
    // else. Still reacts immediately to a real fight (threat != null) or a genuinely dangerous
    // dip (below CRITICAL_HEAL_PCT) regardless of combat state -- this is about not breaking
    // formation for a routine top-off, not about ignoring real danger.
    float criticalHealPct = sConfigMgr->GetOption<float>("CoaBots.Healer.CriticalHealPct", 50.0f);
    bool worthBreakingFormationFor = threat || (healTarget && healTarget->GetHealthPct() < criticalHealPct);
    if (!healTarget || !worthBreakingFormationFor)
    {
        // Group utility still matters after a fight, including native resurrection
        // spells that cannot be used in combat. Do not require a hostile victim.
        CombatContext utilityContext = CombatContext::Build(bot, threat);
        if (BotAI::CombatUtility::Execute(bot, utilityContext, diff, state.nextCastAllowedMs))
            return;
        // Nobody needs healing right now -- a real healer doesn't stand idle with a full
        // group, they contribute damage. Dps, not Tank: a Healer bot has no business trying
        // to hold aggro just because there's nothing to heal this tick. profileRole is also
        // Dps here (not Healer) -- a Healer-role bot generally has no separate Dps-tagged
        // profile of its own, so this correctly falls through to the generic spellbook chain.
        UpdateOffensive(bot, diff, BotRole::Dps, BotRole::Dps, state);
        return;
    }

    // Confirmed live: this used to position purely relative to the ally being healed --
    // approach until within HEAL_ENGAGE_RANGE, otherwise hold. That has no concept of "the
    // enemy is dangerous," so a healer walking up to a tank standing in melee with a boss
    // just walked itself into the boss's own melee range too, and stood there getting hit in
    // the face for the rest of the fight. A real healer's first priority is staying out of
    // danger; healing from max range is normal and expected, not a compromise. Reuses the
    // exact same ChaseRange kiting band UpdateOffensive already uses for ranged DPS, just
    // anchored on the group's current combat threat instead of the ally -- naturally keeps
    // the healer at a safe standoff distance while still close enough to the fight (the
    // threat and the allies fighting it are normally near each other) to heal most targets.
    // Only falls back to chasing the ally directly when no hostile threat is identifiable at
    // all (e.g. topping someone off between pulls, or healing a target that's run off alone).

    // Closing the distance to the ally comes first: a standoff from the enemy is no use when the person who needs the heal is out of the healer's
    // range or out of its line of sight (the group fighting down a stair or round a corner), and a healer that keeps its distance from the enemy
    // then never heals and the group dies. Stays well inside heal range (80%) so the healer does not walk into melee reach of the boss.
    bool allyOutOfReach = healTarget != bot &&
        (bot->GetDistance(healTarget) > healRange || !bot->IsWithinLOSInMap(healTarget));
    if (allyOutOfReach)
    {
        BotMovement::Chase(bot, MoveOwner::Combat, healTarget, ChaseRange(0.0f, healRange * 0.8f));
        return;
    }
    if (threat && threat->IsAlive() && bot->IsValidAttackTarget(threat))
    {
        BotMovement::Chase(bot, MoveOwner::Combat, threat, ChaseRange(RANGED_ENGAGE_DISTANCE * 0.7f, RANGED_ENGAGE_DISTANCE));
    }
    else if (bot->GetDistance(healTarget) > healRange)
    {
        BotMovement::Chase(bot, MoveOwner::Combat, healTarget, ChaseRange(0.0f, healRange - 5.0f));
        return;
    }
    else if (BotMovement::CurrentOwner(bot) == MoveOwner::Combat ||
             bot->GetMotionMaster()->GetCurrentMovementGeneratorType() == CHASE_MOTION_TYPE)
        BotMovement::ForceStopOwner(bot, MoveOwner::Combat);

    // The heal cast itself always targets the ally, regardless of which anchor positioning
    // used above -- being out of heal range of healTarget after prioritizing safety from the
    // threat is the correct, honest outcome of that tradeoff (matches a real healer choosing
    // not to facetank a boss just to keep someone topped off), not a bug to paper over here.
    if (bot->GetDistance(healTarget) > healRange)
        return;

    // Global Combat Utility Layer: emergency taunt/interrupt/cleanse, ahead of role rotation --
    // see engine/CombatUtility.h. Built off the bot's real spellbook shape, so it covers every
    // class regardless of whether its profile (if any) has bothered to tag Interrupt/Cleanse.
    // Shared with HealerEngine below (item 14, Phase 2 fixup) instead of each building its own.
    CombatContext ctx = CombatContext::Build(bot, threat);
    if (BotAI::CombatUtility::Execute(bot, ctx, diff, state.nextCastAllowedMs))
        return;

    // Data-Driven Combat AI Framework
    BotAI::CombatResult ddResult = BotAI::HealerEngine::Execute(bot, ctx, diff, state.nextCastAllowedMs);
    if (ddResult != BotAI::CombatResult::NoAction)
        return;

    if (state.nextCastAllowedMs > diff)
    {
        state.nextCastAllowedMs -= diff;
        return;
    }
    state.nextCastAllowedMs = 0;

    uint32 spellId = 0;
    uint32 activeSpec = bot->GetPlayerSetting("core.ascension_active_spec", 0).value;

    BotAI::SpecStrategy const* strategy = BotAI::SpecStrategyRegistry::FindStrategy(bot->getClass(), activeSpec, BotRole::Healer);
    if (!strategy)
        strategy = BotAI::SpecStrategyRegistry::FindStrategy(bot->getClass(), activeSpec);

    if (strategy && !strategy->CanUseLegacyFallback(ctx))
        return;

    // GLOBAL GATE: Legacy heal fallback MUST NOT execute if currently casting
    if (CastGuard::IsCurrentlyCasting(bot))
        return;

    spellId = BotAI::SelectClassHealRotationSpell(bot, healTarget, bot->getClass(), activeSpec);
    if (!spellId)
        spellId = SelectHealSpell(bot, healTarget);

    if (spellId)
    {
        SpellInfo const* healSpellInfo = sSpellMgr->GetSpellInfo(spellId);
        if (!BotAI::CombatMovement::ReadyToCast(bot, healSpellInfo))
        {
            state.nextCastAllowedMs = AI_REACTION_GATE_MS;
            return;
        }

        // Heal reservation (items 2/11, Phase 2): a rough 20%-of-max-health estimate is all this
        // legacy fallback has to go on (no AbilityTag here to size it more precisely the way
        // HealerEngine's Data-Driven path does). Tied to the spell's real cast time (item 2) --
        // not a fixed duration -- so the reservation's lazy liveness check (see
        // CombatReservations::ReserveHeal's own comment) tracks how long this specific heal is
        // actually in flight, dropping it as soon as the cast lands/fails/is interrupted rather
        // than holding a stale reservation for a fixed several seconds regardless.
        uint32 healCastTimeMs = healSpellInfo ? healSpellInfo->CalcCastTime(bot) : 0;
        uint32 expectedLegacyHeal = uint32(healTarget->GetMaxHealth() * 0.20f);
        CombatReservations::ReserveHeal(bot->GetGUID(), healTarget->GetGUID(), spellId, expectedLegacyHeal, healCastTimeMs);
        LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "CombatAI: bot '{}' reserved ~{} heal on '{}' (spell {}, cast {}ms).",
            bot->GetName(), expectedLegacyHeal, healTarget->GetName(), spellId, healCastTimeMs);

        // LogCastAttempt already records the failure itself (with the range/facing-aware backoff
        // -- see HandleSpellCastFailure) on any non-OK result; no separate call needed here.
        SpellCastResult result = LogCastAttempt(bot, spellId, healTarget, "cast heal");
        if (result != SPELL_CAST_OK)
        {
            // Didn't actually go out -- no real heal is coming, so don't hold the reservation.
            CombatReservations::ClearHealReservation(bot->GetGUID());
        }
        state.nextCastAllowedMs = (result == SPELL_CAST_OK) ? AI_REACTION_GATE_MS : NO_CANDIDATE_RETRY_MS;
        return;
    }

    state.nextCastAllowedMs = NO_CANDIDATE_RETRY_MS;

    if (state.noCandidateLogMs <= diff)
    {
        LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotAI: bot '{}' has no usable heal spell ready right now (target '{}' at {:.0f}% health).",
            bot->GetName(), healTarget->GetName(), healTarget->GetHealthPct());
        state.noCandidateLogMs = 4000;
    }
    else
    {
        state.noCandidateLogMs -= diff;
    }
}

// Support: maintain the party/raid buff, then fight exactly like Dps (a real Support player
// still pulls their weight on damage -- see docs/roles.md's role taxonomy: every Support spec
// but one is a DPS-hybrid, not a backline-only role). No taunt priority (that's Tank's job).
void UpdateSupport(Player* bot, uint32 diff, BotAIState& state)
{
    TryMaintainBuff(bot, diff, state);
    // Item 12, Phase 2 fixup: combatRole is Dps (fights like one -- taunt/threat logic must not
    // apply), but profileRole stays Support so a registered "*_Support" Data-Driven profile is
    // actually found instead of silently failing lookup under BotRole::Dps forever and falling
    // back to the generic spellbook chain for every Support-role class/spec.
    UpdateOffensive(bot, diff, BotRole::Dps, BotRole::Support, state);
}

// Awake hostile creatures of some weight within range of a point: what a ghost would wake up next to.
class GhostThreatCheck
{
public:
    GhostThreatCheck(Player const* me, float x, float y, float range) : _me(me), _x(x), _y(y), _range(range) { }
    bool operator()(Creature* c) const
    {
        if (!c->IsAlive() || c->IsInEvadeMode() || c->IsCivilian() || c->IsTotem() || c->IsPet() || c->IsGuardian())
            return false;
        if (CreatureTemplate const* t = c->GetCreatureTemplate(); t && t->type == CREATURE_TYPE_CRITTER)
            return false;
        if (c->GetLevel() + 6 < _me->GetLevel() || !c->IsWithinDist2d(_x, _y, _range))
            return false;
        return c->IsHostileTo(_me);
    }

private:
    Player const* _me;
    float _x, _y, _range;
};

// True when a ghost coming back at `corpse` would wake up among creatures it cannot beat: one much above its level or
// a pack. Open world only; in a dungeon the group is fighting right there and the ordinary rules apply.
bool CorpseIsCamped(Player* bot, Corpse const* corpse, float range, bool* any = nullptr)
{
    if (Map const* map = bot->GetMap(); !map || map->IsDungeon() || map->IsRaid() || bot->InBattleground())
        return false;
    std::list<Creature*> threats;
    GhostThreatCheck check(bot, corpse->GetPositionX(), corpse->GetPositionY(), range);
    Acore::CreatureListSearcher<GhostThreatCheck> searcher(bot, threats, check);
    Cell::VisitObjects(corpse, searcher, range + 5.0f);
    if (any)
        *any = !threats.empty();
    if (threats.size() >= 3)
        return true;
    for (Creature const* c : threats)
        if (c->GetLevel() >= bot->GetLevel() + 5)
            return true;
    return false;
}

// Called every tick a bot is dead, instead of the normal role update -- see BotAI::Update.
// Mirrors what a real player does on death, in three phases:
//  1. Body not yet released: a real player who sees a healer coming waits instead of
//     instantly giving up -- so this waits DEATH_REZ_GRACE_MS, accepting a resurrect
//     immediately if one lands (Player::isResurrectRequested() -- set by EffectResurrect
//     when a real resurrection spell is cast on this corpse, the same check
//     WorldSession::HandleResurrectResponseOpcode itself makes), then gives up and releases
//     spirit itself the same way HandleRepopRequestOpcode does for a real client.
//  2. Ghost, not in a battleground: corpse-run -- chase the bot's own corpse, then reclaim it
//     once in range, the same two steps a real player's clicks (repop, walk, reclaim) cause.
//  3. Ghost, in a battleground: real WotLK battlegrounds auto-resurrect every ghost at a
//     graveyard on their own periodic timer -- corpses can be arena-lengths away across a
//     contested map, and running back would fight the BG's own flow. Just wait where
//     RepopAtGraveyard already placed the bot (see docs/roles.md's death-handling notes for
//     what's confirmed vs. still-to-verify here).
void UpdateDeathHandling(Player* bot, uint32 diff, BotAIState& state)
{
    // The open-world task survives death: the brain drops its live target and area claims and
    // re-evaluates the area once the bot is back on its feet.
    WorldBrain::OnDeath(bot);
    state.wasDead = true;

    if (bot->HasPlayerFlag(PLAYER_FLAGS_GHOST))
    {
        state.awaitingRezGrace = false;
        state.ghostDurationMs += diff;

        // Failsafe: if a ghost has been unable to reach its corpse for > 3 minutes (e.g. unreachable terrain),
        // accept spirit resurrection instead of being permanently stuck.
        if (state.ghostDurationMs > GHOST_FAILSAFE_MS)
        {
            bot->ResurrectPlayer(0.5f, false);
            bot->SpawnCorpseBones();
            state.ghostDurationMs = 0;
            return;
        }

        if (bot->InBattleground())
            return;

        // GetCorpse() only finds a body on the ghost's own map: a body in a dungeon the ghost was released out of is
        // reached through BotMgr::TryReturnGhostToCorpseMap, which goes by the corpse location instead.
        Corpse* corpse = bot->GetCorpse();
        if (!corpse)
            return;

        // A dungeon's nearest graveyard can be outside the instance entirely (confirmed live
        // in Deadmines: RepopAtGraveyard() sent the ghost to a Westfall graveyard on the
        // Eastern Kingdoms continent map while the corpse stayed on the instance map) --
        // walking toward the corpse's raw x/y/z would just wander the wrong map forever since
        // they're not even in the same coordinate space. BotMgr::TryReturnGhostToCorpseMap
        // handles getting the bot onto the corpse's map first (a real client would walk back
        // through the dungeon entrance themselves; a bot has nothing to walk through, same
        // reasoning as the leader-follow teleport) -- nothing to do here until that lands.
        if (corpse->GetMapId() != bot->GetMapId())
            return;

        if (bot->IsBeingTeleported())
            return;

        if (bot->GetDistance(corpse) > CORPSE_RECLAIM_RADIUS)
        {
            // Whatever the bot was doing when it died (a fight, a quest walk) still holds the movement slot, and
            // a combat or quest claim outranks the corpse run: without this the ghost could not start walking.
            MoveOwner const holder = BotMovement::CurrentOwner(bot);
            if (holder != MoveOwner::None && holder != MoveOwner::Corpse)
                BotMovement::ForceReleaseOwner(bot, holder);

            // A body lying among creatures the bot cannot beat (a level 45 mob over a level 20 bot, a pack) is given up on
            // while it is still a long way off: coming back there only gets the bot killed again at once, over and over.
            if (bot->GetDistance(corpse) < GHOST_ABANDON_RANGE && CorpseIsCamped(bot, corpse, GHOST_CAMP_RANGE))
            {
                LOG_INFO(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotAI: ghost '{}' gives up its body ({:.0f} yd away): creatures it cannot beat stand over it; coming back where it stands.",
                    bot->GetName(), bot->GetDistance(corpse));
                BotMovement::ForceReleaseOwner(bot, MoveOwner::Corpse);
                bot->ResurrectPlayer(0.5f, false);
                bot->SpawnCorpseBones();
                state.ghostMoveFailMs = 0;
                state.ghostDurationMs = 0;
                return;
            }

            // The last stretch is being walked in a straight line (see below): do not plan over it.
            if (state.ghostStraightUntilMs && int32(getMSTime() - state.ghostStraightUntilMs) < 0)
                return;
            state.ghostStraightUntilMs = 0;

            // Legs, not one path: a single path request fails ("no path") beyond some 250 yards, and a graveyard is
            // often farther than that from the body.
            NavStatus const nav = BotMovement::Navigate(bot, MoveOwner::Corpse, uint64(bot->GetGUID().GetCounter()) << 8 | 0xC0,
                corpse->GetPositionX(), corpse->GetPositionY(), corpse->GetPositionZ(), CORPSE_RECLAIM_RADIUS * 0.8f, nullptr, /*allowMount=*/false);
            if (nav == NavStatus::Moving)
            {
                state.ghostMoveFailMs = 0;
            }
            else if (state.ghostMoveFailMs += diff; state.ghostMoveFailMs > GHOST_STRAIGHT_AFTER_MS && bot->GetDistance(corpse) < GHOST_STRAIGHT_RANGE &&
                BotMovement::MoveTo(bot, MoveOwner::Corpse, corpse->GetPositionX(), corpse->GetPositionY(), corpse->GetPositionZ(), /*forceDestination=*/true).IsValid())
            {
                // The mesh has no path to a body that lies close (in water, on a ledge, behind a fence): a ghost may as well walk there straight.
                state.ghostStraightUntilMs = getMSTime() + uint32(bot->GetDistance(corpse) / 7.0f * 1000.0f) + 1500;
                state.ghostMoveFailMs = 0;
                LOG_INFO("module.coa-playerbots", "CorpseRun: ghost '{}' walks the last {:.0f} yd to its corpse in a straight line (no navigation path).",
                    bot->GetName(), bot->GetDistance(corpse));
            }
            else if (state.ghostMoveFailMs > (nav == NavStatus::Stuck ? GHOST_STUCK_GIVE_UP_MS : GHOST_MOVE_GIVE_UP_MS))
            {
                LOG_INFO("module.coa-playerbots", "CorpseRun: ghost '{}' cannot walk to its corpse ({:.0f} yd away, map {}, navigation {}); coming back where it stands.",
                    bot->GetName(), bot->GetDistance(corpse), bot->GetMapId(), nav == NavStatus::Stuck ? "stuck" : "refused");
                BotMovement::ForceReleaseOwner(bot, MoveOwner::Corpse);
                bot->ResurrectPlayer(0.5f, false);
                bot->SpawnCorpseBones();
                state.ghostMoveFailMs = 0;
                state.ghostDurationMs = 0;
            }
            return;
        }

        // Administrative release: bot arrived in reclaim radius of corpse
        BotMovement::ForceReleaseOwner(bot, MoveOwner::Corpse);

        // Hostile creatures standing at the body usually killed the bot. Ghosts cannot be attacked, so it waits for them
        // to go (patrols, leashing) for a while instead of coming back among them at half health.
        if (state.ghostHoldMs < GHOST_HOLD_MAX_MS)
        {
            bool anyThreat = false;
            CorpseIsCamped(bot, corpse, GHOST_HOLD_RANGE, &anyThreat);
            if (anyThreat)
            {
                state.ghostHoldMs += diff;
                return;
            }
        }

        // Still creatures it cannot beat over the body after waiting (a graveyard inside a camp, guards that attack on sight): the
        // bot comes back and is moved to a level-appropriate hub at once, before they act. Reclaiming here killed it again, over
        // and over, on the same spot.
        if (CorpseIsCamped(bot, corpse, GHOST_HOLD_RANGE))
        {
            LOG_INFO(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotAI: ghost '{}' leaves its body on map {} at ({:.0f} {:.0f}): creatures it cannot beat stand over it; moving to a hub.",
                bot->GetName(), bot->GetMapId(), corpse->GetPositionX(), corpse->GetPositionY());
            bot->ResurrectPlayer(0.5f, false);
            bot->SpawnCorpseBones();
            state.ghostDurationMs = 0;
            BotZoneProgression::RelocateBot(bot, true);
            return;
        }

        // The reclaim delay (30, 60, then 120 seconds with every recent death) is there to keep players from
        // spamming deaths; a bot that keeps dying in the open world stood at its body for two minutes each time.
        // Standing on the body, it comes back at once, exactly what a reclaim does.
        if (time_t(corpse->GetGhostTime() + bot->GetCorpseReclaimDelay(corpse->GetType() == CORPSE_RESURRECTABLE_PVP)) >
            GameTime::GetGameTime().count())
        {
            bot->ResurrectPlayer(0.5f, false);
            bot->SpawnCorpseBones();
            state.ghostDurationMs = 0;
            return;
        }

        // The handler itself enforces the exact-range recheck -- harmless (and expected) to call this every tick
        // until it actually lands.
        WorldPacket reclaimPacket;
        reclaimPacket << bot->GetGUID();
        bot->GetSession()->HandleReclaimCorpseOpcode(reclaimPacket);
        return;
    }

    // Confirmed live user report: bots accepted a pending resurrection the instant one landed,
    // regardless of whether the fight that killed them was still going -- a dead bot could get
    // battle-rezzed, immediately die to the same ongoing AoE/boss mechanic, get rezzed again, and
    // so on, effectively giving the group infinite lives during a single pull (trivializing
    // enrage timers and attrition mechanics a real, mortal group has to respect). A real player
    // can technically accept an in-combat rez too, but doing so while the fight that just killed
    // them is still raging is a judgment call a bot shouldn't make automatically -- hold the
    // request (it isn't consumed or cleared, just not acted on yet) until no one left in the
    // bot's own group is still in combat, then accept it exactly as before. If the request
    // expires first, that's the same risk a real player who waits too long runs.
    if (bot->isResurrectRequested())
    {
        bool groupInCombat = false;
        if (Group* group = bot->GetGroup())
        {
            for (GroupReference const* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
            {
                Player* member = itr->GetSource();
                if (member && member != bot && member->IsInCombat())
                {
                    groupInCombat = true;
                    break;
                }
            }
        }

        if (!groupInCombat)
        {
            bot->ResurectUsingRequestData();
            state.awaitingRezGrace = false;
            return;
        }
        // Still fighting -- leave the ghost waiting exactly where the grace-period path below
        // already parks it (released at the graveyard or standing over the corpse); re-checked
        // every tick until either combat ends or the request expires on its own.
    }

    if (!state.awaitingRezGrace)
    {
        state.awaitingRezGrace = true;
        state.deathReleaseGraceMs = DEATH_REZ_GRACE_MS;
        return;
    }

    if (state.deathReleaseGraceMs > diff)
    {
        state.deathReleaseGraceMs -= diff;
        return;
    }

    float const deathX = bot->GetPositionX(), deathY = bot->GetPositionY(), deathZ = bot->GetPositionZ();
    uint32 const deathMap = bot->GetMapId();
    WorldPacket repopPacket;
    repopPacket << uint8(0);
    bot->GetSession()->HandleRepopRequestOpcode(repopPacket);
    LOG_INFO(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotAI: bot '{}' released its spirit on map {} at ({:.0f} {:.0f} {:.0f}); alive={} ghost={} map={} at ({:.0f} {:.0f} {:.0f}) teleportPending={}.",
        bot->GetName(), deathMap, deathX, deathY, deathZ, bot->IsAlive(), bot->HasPlayerFlag(PLAYER_FLAGS_GHOST), bot->GetMapId(),
        bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), bot->IsBeingTeleportedNear() || bot->IsBeingTeleportedFar());

    // HandleRepopRequestOpcode -> Player::RepopAtGraveyard() calls TeleportTo() internally to
    // move the released ghost to its graveyard -- exactly like the module's own explicit
    // teleports elsewhere (DoAcceptInvite, TryFollowLeaderAcrossMaps, TryReturnGhostToCorpseMap),
    // this needs its ack synthesized next tick or the bot is stuck with IsBeingTeleportedNear/
    // Far() == true forever (nothing else ever clears it for a null-socket session). Confirmed
    // live: bots that died stopped cross-map-following their leader afterward, permanently,
    // while a bot that never died kept working -- this was the missing piece.
    if (bot->IsBeingTeleportedNear() || bot->IsBeingTeleportedFar())
        sBotMgr->QueueTeleportAck(bot->GetSession());
}
}

void AddSC_coa_bot_petition_script()
{
    new coa_bot_petition_offer_script();
}

namespace BotAI
{
// Training dungeon probe: how many bosses the map has and how many are down, by the rule the auto-dungeon checklist uses.
void DungeonProgress(Map* map, Player* leader, uint32& total, uint32& done)
{
    total = done = 0;
    if (!map || !leader)
        return;
    if (DungeonRuntime::Enabled())
    {
        // The roster knows the wing the group is in; bosses and objectives together are what the run has to get through (a dungeon whose
        // encounters are all events, like the Culling of Stratholme, has no boss row at all).
        // Same rule as the run's own "cleared" test (DungeonRoster::Remaining): an anchor left out on purpose (Maraudon's Rotgrip) or whose gate creature
        // already stands (an objective that turned into its boss) is not part of the clear, so a finished run reads N/N.
        for (DungeonBossInfo const& anchor : DungeonRoster::Full(map, leader))
            if (!anchor.skipByDesign)
                ++total;
        if (total)
        {
            uint32 const left = uint32(DungeonRoster::Remaining(map, leader, ObjectGuid::Empty).size());
            done = total > left ? total - left : 0;
            return;
        }
    }
    for (auto const& [spawnId, data] : sObjectMgr->GetAllCreatureData())
    {
        if (data.mapid != map->GetId())
            continue;
        CreatureTemplate const* cinfo = sObjectMgr->GetCreatureTemplate(data.id);
        if (!cinfo || !(cinfo->HasFlagsExtra(CREATURE_FLAG_EXTRA_DUNGEON_BOSS) || cinfo->rank == CREATURE_ELITE_WORLDBOSS))
            continue;
        ++total;
        bool const cleared = BotDungeonEncounters::HasEncounterData(map, data.id)
            ? BotDungeonEncounters::IsEncounterCompleted(map, data.id)
            : sBotMgr->IsBossCleared(leader->GetGUID(), data.id);
        if (cleared)
            ++done;
    }
}

// Training dungeon probe: one line of what the bot AI is currently holding on to, for stuck-bot diagnosis.
std::string DebugState(Player* bot)
{
    auto it = states.find(bot->GetGUID());
    if (it == states.end())
        return "no-state";
    BotAIState const& st = it->second;
    std::string out = "susp=" + std::to_string(st.suspended) + " rest=" + std::to_string(st.isResting) + " wait=" + std::to_string(st.followWaitingReaction) +
        " loot=" + std::to_string(st.pendingLootGuids.size()) + " cmd=" + std::to_string(int(st.manualCommand)) +
        " mode=" + std::to_string(int(BotMovement::CurrentMode(bot))) + " owner=" + std::to_string(int(BotMovement::CurrentOwner(bot))) +
        " gen=" + std::to_string(int(bot->GetMotionMaster()->GetCurrentMovementGeneratorType())) +
        " cmb=" + std::to_string(bot->IsInCombat()) + " cast=" + std::to_string(bot->IsNonMeleeSpellCast(false)) +
        " stand=" + std::to_string(int(bot->getStandState())) + " mnt=" + std::to_string(bot->IsMounted());
    if (auto note = _autoDungeonLastNote.find(bot->GetGUID()); note != _autoDungeonLastNote.end())
        out += " note='" + note->second + "'";
    if (Group* group = bot->GetGroup(); group && bot->GetMap() && (bot->GetMap()->IsDungeon() || bot->GetMap()->IsRaid()))
        out += " " + DungeonRuntime::Describe(bot, group);
    // The nearest live creatures and why the pull scan would take them or not (a boss the tank stands next to and never attacks).
    if (bot->GetMap() && (bot->GetMap()->IsDungeon() || bot->GetMap()->IsRaid()))
    {
        std::list<Creature*> closeBy;
        bot->GetDeadCreatureListInGrid(closeBy, 60.0f, false);
        closeBy.remove_if([bot](Creature* c) { return !c || !c->IsAlive(); });
        closeBy.sort([bot](Creature* a, Creature* b) { return bot->GetExactDist(a) < bot->GetExactDist(b); });
        uint32 shown = 0;
        for (Creature* c : closeBy)
        {
            if (shown++ >= 4)
                break;
            out += " | near '" + c->GetName() + "'(" + std::to_string(c->GetEntry()) + ") d=" + std::to_string(int(bot->GetExactDist(c))) +
                " valid=" + std::to_string(bot->IsValidAttackTarget(c)) + " ign=" + std::to_string(IsIgnoredTarget(bot->GetGUID(), c->GetGUID())) +
                " never=" + std::to_string(DcNeverTargetRegistry::IsNeverTarget(c->GetMapId(), c->GetEntry(), c->GetPositionX(), c->GetPositionY())) +
                " los=" + std::to_string(bot->IsWithinLOSInMap(c)) + " uf=" + std::to_string(c->GetUInt32Value(UNIT_FIELD_FLAGS)) +
                " cmb=" + std::to_string(c->IsInCombat()) + " evade=" + std::to_string(c->IsInEvadeMode()) + " z=" + std::to_string(int(c->GetPositionZ())) +
                " mv=" + std::to_string(c->isMoving()) + " npcf=" + std::to_string(c->GetUInt32Value(UNIT_NPC_FLAGS));
        }
    }
    // Who keeps a bot in combat, and what hurts it: combat references, attackers and harmful auras.
    if (bot->IsInCombat())
    {
        out += " | combat with:";
        uint32 listed = 0;
        for (auto const& pair : bot->GetCombatManager().GetPvECombatRefs())
            if (Unit* other = pair.second->GetOther(bot); other && listed++ < 6)
                out += " '" + other->GetName() + "'(" + std::to_string(other->GetEntry()) + ")" + (other->IsAlive() ? "" : "dead");
        out += " attackers=" + std::to_string(bot->getAttackers().size()) + " victim=" + (bot->GetVictim() ? bot->GetVictim()->GetName() : std::string("-"));
        out += " auras:";
        uint32 shownAuras = 0;
        for (auto const& pair : bot->GetAppliedAuras())
        {
            Aura const* aura = pair.second->GetBase();
            if (aura && !pair.second->IsPositive() && shownAuras++ < 6)
                out += " " + std::to_string(aura->GetId()) + (aura->GetCaster() ? "<" + aura->GetCaster()->GetName() + ">" : std::string());
        }
    }
    return out;
}

void Update(Player* bot, uint32 diff)
{
    CoaBotPerf::Scope perfScope(CoaBotPerf::Metric::AI);
    if (bot) CoaBotPerf::MarkDispatch(bot->GetGUID().GetRawValue());
    if (!bot || !bot->IsInWorld())
        return;

    BotAIState& state = states[bot->GetGUID()];

    if (state.suspended)
        return;

    // A taxi flight is a server-driven spline; anything that touches the MotionMaster now -- a
    // follow, a grind walk-back, an ambient leg -- would pull the bot off its gryphon mid-air.
    if (bot->IsInFlight())
        return;

    if (CoaTraining::Owns(bot->GetGUID()))
    {
        if (!CoaTraining::Running(bot->GetGUID()) || !bot->IsAlive()) return;
        BotMovement::Update(bot, diff);
        TryMaintainClassPet(bot, diff, state);
        state.role = GetRoleForClassSpec(bot->getClass(), bot->GetPlayerSetting("core.ascension_active_spec", 0).value);
        if (state.role == BotRole::Healer) UpdateHealer(bot, diff, state);
        else if (state.role == BotRole::Support) UpdateSupport(bot, diff, state);
        else UpdateOffensive(bot, diff, state.role, state.role, state);
        return;
    }

    // Dedicated training actors wait for their next arena instead of starting
    // open-world tasks after a reset clears their transient suspended state.
    if (BotGear::TrainingLocked(bot))
        return;

    BotMovement::Update(bot, diff);

    // "In combat" with nobody: a dungeon creature that cannot be attacked (Utgarde Pinnacle's Flame Breath Triggers, flagged not attackable, hostile
    // and aggressive) keeps the whole party in combat for as long as it is near, and a tank in combat never goes on with the run. When nobody of the
    // group has a victim or an attacker for ten seconds, the combat is ended; a creature that really fights the group is not affected.
    // A bot that drops far below where it stood a moment ago has fallen through the floor or off a ledge: log where, and what drove it.
    if (DungeonRuntime::Enabled() && bot->GetMap() && (bot->GetMap()->IsDungeon() || bot->GetMap()->IsRaid()))
    {
        static std::unordered_map<ObjectGuid, std::pair<uint32, float>> zSamples;
        uint32 const sampleNow = getMSTime();
        auto& sample = zSamples[bot->GetGUID()];
        if (sampleNow - sample.first >= 1000)
        {
            if (sample.first && sampleNow - sample.first < 4000 && sample.second - bot->GetPositionZ() > 25.0f)
                LOG_WARN("module.coa-playerbots.dungeon", "Fall: '{}' went from z {:.0f} to z {:.0f} within {} ms at ({:.0f}, {:.0f}), owner {}, mode {}, in combat {}, falling {}.", bot->GetName(),
                    sample.second, bot->GetPositionZ(), sampleNow - sample.first, bot->GetPositionX(), bot->GetPositionY(), int(BotMovement::CurrentOwner(bot)),
                    int(BotMovement::CurrentMode(bot)), bot->IsInCombat() ? 1 : 0, bot->IsFalling() ? 1 : 0);
            if (sample.first && sampleNow - sample.first < 4000 && sample.second - bot->GetPositionZ() > 25.0f)
                if (Group* fallGroup = bot->GetGroup())
                    DungeonRuntime::NoteFall(fallGroup);
            sample = { sampleNow, bot->GetPositionZ() };
        }
    }

    // Skadi's gauntlet (data 2 of Utgarde Pinnacle in progress) is the exception: the party's combat with Skadi and his adds is what keeps the
    // encounter alive, and ending it makes him evade and reset the whole fight.
    bool const skadiRunning = bot->GetMapId() == 575 && bot->GetInstanceScript() && bot->GetInstanceScript()->GetData(2) == IN_PROGRESS;
    if (DungeonRuntime::Enabled() && !skadiRunning && bot->IsInCombat() && !bot->GetVictim() && bot->getAttackers().empty() && bot->GetMap() && (bot->GetMap()->IsDungeon() || bot->GetMap()->IsRaid()))
    {
        static std::unordered_map<ObjectGuid, uint32> idleCombatSince;
        uint32& since = idleCombatSince[bot->GetGUID()];
        bool fighting = false;
        if (Group* staleGroup = bot->GetGroup())
            for (GroupReference const* ref = staleGroup->GetFirstMember(); ref && !fighting; ref = ref->next())
                if (Player* member = ref->GetSource(); member && member->IsAlive() && member->GetMapId() == bot->GetMapId() &&
                    (member->GetVictim() || !member->getAttackers().empty()))
                    fighting = true;
        uint32 const nowMs = getMSTime();
        if (fighting)
            since = 0;
        else if (!since)
            since = nowMs;
        else if (nowMs - since > 10000)
        {
            since = 0;
            bot->GetCombatManager().EndAllPvECombat();
        }
    }

    uint8 currentLevel = bot->GetLevel();
    if (state.lastLevel == 0)
    {
        state.lastLevel = currentLevel;
        if (!BotZoneProgression::IsZoneAppropriateForLevel(bot->GetZoneId(), currentLevel) || BotZoneProgression::ExpansionBlocked(bot))
            BotZoneProgression::QueueRelocation(bot);
        // Gear that does not suit the bot (empty slots, pieces above its level, the weapon type its spells need missing) is
        // fixed once per login, through the same throttled queue the gear repair command uses.
        if (BotSpawn::NeedsGearRefit(bot))
            BotGear::Queue(bot);
        // Bots made before potions were handed out have none; this tops the bags up once per login (it gives nothing to a bot that has them).
        BotProgression::ProvisionPotions(bot, 5);
    }
    else if (currentLevel > state.lastLevel)
    {
        state.lastLevel = currentLevel;
        state.nextProgressionCheckMs = 0;
        // Abilities first: this realm hands them out through the Book of Ascension rather than on
        // level-up, and a talent pick can depend on an ability the book only just taught.
        BotProgression::OnLevelUp(bot, currentLevel);
        BotTalentBuilds::ApplyBuildForLevel(bot, currentLevel);
        if (BotSpawn::NeedsGearRefit(bot))
            BotGear::Queue(bot);
        SpellResolver::Invalidate(bot->GetGUID());
        if (!BotZoneProgression::IsZoneAppropriateForLevel(bot->GetZoneId(), currentLevel) || BotZoneProgression::ExpansionBlocked(bot))
            BotZoneProgression::QueueRelocation(bot);
    }

    if (!bot->IsAlive())
    {
        UpdateDeathHandling(bot, diff, state);
        return;
    }
    state.ghostDurationMs = 0;
    state.ghostMoveFailMs = 0;
    state.ghostHoldMs = 0;
    if (state.wasDead)
    {
        state.wasDead = false;
        state.recoverAfterDeath = true;
        state.recoverAfterDeathMs = 0;
        BotMovement::ForceReleaseOwner(bot, MoveOwner::Corpse);
        Player* lead = bot->GetGroup() ? ObjectAccessor::FindPlayer(bot->GetGroup()->GetLeaderGUID()) : nullptr;
        LOG_INFO(BotAI::BotDebugLog::LoggerName(bot->GetGUID()), "BotAI: bot '{}' is alive again on map {} at ({:.0f} {:.0f} {:.0f}), {:.0f} yd from its leader.",
            bot->GetName(), bot->GetMapId(), bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(),
            lead && lead->GetMapId() == bot->GetMapId() ? bot->GetDistance(lead) : -1.0f);
    }

    // Resolve any completed or interrupted mount cast
    ResolvePendingMountCast(bot, state);

    if (state.followWaitingReaction)
    {
        if (state.followReactionDelayMs > diff)
            state.followReactionDelayMs -= diff;
        else
        {
            state.followReactionDelayMs = 0;
            state.followWaitingReaction = false;
            state.followReactionElapsed = true;
        }
    }

    // Mount ownership and gear upgrades matter regardless of role/combat/group state -- same
    // reasoning as TryMaintainBuff running independent of combat state.
    TryMaintainProgression(bot, diff, state);

    TryMaintainClassPet(bot, diff, state);

    // Checked every tick, not throttled -- mounting is something the player expects to see
    // react immediately, and this is cheap (a couple of aura/state lookups, no scans). Safe to
    // call unconditionally: CastSpell's own real checks (in combat, indoors, etc.) already
    // silently no-op a mount attempt exactly like a real player's would fail client-side.
    TryMatchLeaderMountState(bot, state);

    // Pull is one-shot: force the engage now, then fall through to normal role logic for the
    // resulting fight (UpdateOffensive/UpdateHealer/UpdateSupport all start from
    // bot->GetVictim(), which Attack() below just set) -- nothing else needs to know a Pull
    // ever happened.
    if (state.manualCommand == BotManualCommand::Pull)
    {
        if (Unit* target = ObjectAccessor::GetUnit(*bot, state.pullTargetGuid);
            target && target->IsAlive() && bot->IsValidAttackTarget(target))
            bot->Attack(target, true);
        state.manualCommand = BotManualCommand::None;
    }

    // If role has not been manually assigned, resolve automatically from active Ascension spec
    if (!state.manualRoleOverride)
    {
        uint32 activeSpec = bot->GetPlayerSetting("core.ascension_active_spec", 0).value;
        state.role = GetRoleForClassSpec(bot->getClass(), activeSpec);
    }

    // Battleground AI: handles objectives, gates, mount travel, and proactive targeting
    if (bot->InBattleground())
    {
        if (BotBattlegroundAI::Update(bot, diff))
            return;
    }

    if (state.role == BotRole::Healer)
        UpdateHealer(bot, diff, state);
    else if (state.role == BotRole::Support)
        UpdateSupport(bot, diff, state);
    else
        UpdateOffensive(bot, diff, state.role, state.role, state);
}

void LoadGatherLootData()
{
    _questOnlyGameObjectLoot.clear();

    // A reference row stands for loot defined in another template, so it counts as non-quest:
    // letting a bot occasionally open an empty node is better than hiding a real one.
    QueryResult result = WorldDatabase.Query("SELECT Entry FROM gameobject_loot_template GROUP BY Entry "
        "HAVING SUM(QuestRequired = 0 OR Reference <> 0) = 0");
    if (result)
    {
        do
            _questOnlyGameObjectLoot.insert(result->Fetch()[0].Get<uint32>());
        while (result->NextRow());
    }

    LOG_INFO("module.coa-playerbots", ">> Loaded {} quest-only gameobject loot templates for bot gathering.",
        _questOnlyGameObjectLoot.size());
}

void Forget(ObjectGuid botGuid)
{
    CoaBotScheduling::Forget(botGuid);
    CoaBotScheduling::CancelWork(botGuid);
    ReleaseGatherClaim(botGuid);
    states.erase(botGuid);
    BotAI::ForgetRotationState(botGuid);
    SpellResolver::Invalidate(botGuid);
    ActionEvaluator::ClearThrottles(botGuid);
    CombatReservations::ForgetBot(botGuid);
    GroupDirector::ForgetBot(botGuid);
    BotProgression::ForgetSpellbook(botGuid);
    DamageTracker::Forget(botGuid);
    HealEvaluator::ForgetBot(botGuid);
    TargetEvaluator::ForgetBot(botGuid);
    DpsEngine::ForgetBot(botGuid);
    TankEngine::ForgetBot(botGuid);
    HealerEngine::ForgetBot(botGuid);
    SpecStrategyRegistry::ForgetBot(botGuid);
    BotBattlegroundAI::Forget(botGuid);
    BotMovement::Forget(botGuid);
    BotEconomy::Forget(botGuid);
    BotWorldBehavior::Forget(botGuid);
    WorldBrain::Forget(botGuid);
}

void ResetMemory(ObjectGuid botGuid)
{
    bool roleOverride = false;
    BotRole role = BotRole::Dps;
    uint32 equipLocks = 0;
    bool suspended = false;
    if (auto itr = states.find(botGuid); itr != states.end())
    {
        roleOverride = itr->second.manualRoleOverride;
        role = itr->second.role;
        equipLocks = itr->second.manualEquipLockMask;
        suspended = itr->second.suspended;
    }
    Forget(botGuid);
    BotAIState& state = states[botGuid];
    if (roleOverride)
    {
        state.role = role;
        state.manualRoleOverride = true;
    }
    state.manualEquipLockMask = equipLocks;
    state.suspended = suspended;
}

bool IsQuestOnlyGameObjectLoot(uint32 lootId)
{
    return _questOnlyGameObjectLoot.count(lootId) != 0;
}

bool NeedsRepair(Player* bot)
{
    return BotMaintenance::NeedsRepair(bot);
}

bool NeedsVendor(Player* bot)
{
    if (BotMaintenance::NeedsSellTrip(bot))
        return true;
    return bot->GetFreeInventorySpace() <= BAG_CLEANUP_FREE_SLOT_THRESHOLD && HasSellableJunk(bot, GetRole(bot->GetGUID()));
}

uint32 FreeBagSlots(Player* bot, uint32 wanted)
{
    if (!bot)
        return 0;
    if (bot->GetFreeInventorySpace() >= wanted)
        return bot->GetFreeInventorySpace();

    TryMaintainEquipment(bot, GetRole(bot->GetGUID()), true);
    uint32 orderItem = 0;
    bool const onOrder = sBotMgr->GetGatherOrderItem(bot->GetGUID(), &orderItem);
    KeptUpgradeSet const kept = KeptUpgrades(bot);

    struct Candidate
    {
        Item* item;
        uint64 value;
    };
    std::vector<Candidate> stacks;
    auto consider = [&](Item* item)
    {
        if (!item || item->IsNotEmptyBag() || item->IsRefundable() || bot->GetLootGUID() == item->GetGUID() || BotGear::Archived(item))
            return;
        ItemTemplate const* proto = item->GetTemplate();
        if (!proto || proto->Class == ITEM_CLASS_QUEST || proto->StartQuest || proto->Class == ITEM_CLASS_CONTAINER ||
            proto->Class == ITEM_CLASS_CONSUMABLE || proto->Quality >= ITEM_QUALITY_EPIC || IsProfessionTool(proto) ||
            bot->HasQuestForItem(proto->ItemId, 0, true))
            return;
        // A bot on a gather order keeps its materials: the order item and every Trade Good
        // (BotMgr banks or mails those to make room instead of destroying them).
        if (onOrder && (proto->ItemId == orderItem || proto->Class == ITEM_CLASS_TRADE_GOODS))
            return;
        if (BotEconomy::IsReservedItem(bot, item) || IsKeptUpgrade(kept, item))
            return;
        stacks.push_back({ item, uint64(proto->SellPrice) * item->GetCount() });
    };
    for (uint8 slot = INVENTORY_SLOT_ITEM_START; slot < INVENTORY_SLOT_ITEM_END; ++slot)
        consider(bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot));
    for (uint8 bag = INVENTORY_SLOT_BAG_START; bag < INVENTORY_SLOT_BAG_END; ++bag)
        if (Bag* pBag = bot->GetBagByPos(bag))
            for (uint32 j = 0; j < pBag->GetBagSize(); ++j)
                consider(pBag->GetItemByPos(j));

    std::sort(stacks.begin(), stacks.end(), [](Candidate const& a, Candidate const& b) { return a.value < b.value; });
    uint32 destroyed = 0;
    for (Candidate const& stack : stacks)
    {
        if (bot->GetFreeInventorySpace() >= wanted)
            break;
        bot->DestroyItem(stack.item->GetBagSlot(), stack.item->GetSlot(), true);
        ++destroyed;
    }
    if (destroyed)
        LOG_INFO("module.coa-playerbots.quests", "BagRoom: '{}' (level {}) destroyed {} stack(s) to get {} free slots (now {}).", bot->GetName(),
            uint32(bot->GetLevel()), destroyed, wanted, bot->GetFreeInventorySpace());
    return bot->GetFreeInventorySpace();
}

void MaintainEquipmentNow(Player* bot)
{
    TryMaintainEquipment(bot, GetRole(bot->GetGUID()), false);
}

void PrepareBagsForTask(Player* bot)
{
    TryMaintainEquipment(bot, GetRole(bot->GetGUID()), true, true);
}

InventorySweepResult SweepInventory(Player* bot, bool force, bool allowDestroy)
{
    InventorySweepResult result;
    if (!bot)
        return result;
    return TryMaintainEquipment(bot, GetRole(bot->GetGUID()), force, allowDestroy);
}

std::string DescribeInventorySweep(Player const* bot, InventorySweepResult const& result)
{
    if (!bot)
        return "BotMgr: no bot.";
    if (!result.stacksSold && !result.stacksDestroyed)
        return Acore::StringFormat("BotMgr: bot '{}' had nothing to sell.", bot->GetName());
    return Acore::StringFormat("BotMgr: bot '{}' sold {} stack(s) for {}g {}s {}c and destroyed {} stack(s).",
        bot->GetName(), result.stacksSold, result.copperEarned / 10000, (result.copperEarned / 100) % 100,
        result.copperEarned % 100, result.stacksDestroyed);
}

void OnPlayerOpenedVendor(Player* player, Creature* vendor)
{
    if (!player || !vendor || !player->GetSession() || !sBotMgr->InventorySellOnLeaderVendor())
        return;
    // BotMaintenance::OnPlayerOpenedNpc sells for the same visit and reports each item; a sweep here first
    // would sell greys and old gear unreported and ignore the economy's auction plan.
    if (BotMaintenance::CleanupEnabled())
        return;
    if (BotMgr::IsBotAccountId(player->GetSession()->GetAccountId()))
        return;
    if (!vendor->IsAlive() || !vendor->IsVendor())
        return;
    Group* group = player->GetGroup();
    if (!group)
        return;

    // Gossip hello and SendListInventory can fire back-to-back for the same NPC; don't sweep twice.
    uint32 const now = getMSTime();
    static std::unordered_map<ObjectGuid, uint32> lastSweepAt;

    for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
    {
        Player* member = ref->GetSource();
        if (!member || member == player || !sBotMgr->FindBotPlayer(member->GetGUID().GetCounter()))
            continue;
        if (member->GetMap() != vendor->GetMap() || !member->IsWithinDistInMap(vendor, 20.0f))
            continue;
        uint32& lastAt = lastSweepAt[member->GetGUID()];
        if (lastAt && getMSTimeDiff(lastAt, now) < 2000)
            continue;
        lastAt = now;
        TryMaintainEquipment(member, GetRole(member->GetGUID()), true, false);
    }
}

bool IsInCity(Player const* bot)
{
    return IsCityOrSanctuary(bot);
}

bool IsProfessionTool(ItemTemplate const* proto)
{
    if (!proto)
        return false;
    return proto->TotemCategory || (proto->Class == ITEM_CLASS_WEAPON &&
        (proto->SubClass == ITEM_SUBCLASS_WEAPON_MISC || proto->SubClass == ITEM_SUBCLASS_WEAPON_FISHING_POLE));
}

bool MoveEquippedToolToBags(Player* bot, uint8 slot)
{
    Item* tool = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot);
    if (!tool)
        return true;

    ItemPosCountVec dest;
    if (bot->CanStoreItem(NULL_BAG, NULL_SLOT, dest, tool, false) != EQUIP_ERR_OK)
        return false;

    bot->RemoveItem(INVENTORY_SLOT_BAG_0, slot, true);
    bot->StoreItem(dest, tool, true);
    return true;
}

void GetProfessionLeans(Player* bot, uint8& gathering, uint8& fishing)
{
    BotAIState& state = states[bot->GetGUID()];
    EnsurePersonality(bot, state);
    gathering = state.personality.gathering;
    fishing = state.personality.fishing;
}

void ReportProfile(Player* bot, ChatHandler* handler)
{
    if (!bot || !handler)
        return;
    BotAIState& state = states[bot->GetGUID()];
    EnsurePersonality(bot, state);
    BotPersonality const& p = state.personality;
    handler->PSendSysMessage("Bot profile for '{}': {} (seed {}).", bot->GetName(), ArchetypeName(p.archetype), p.seed);
    handler->PSendSysMessage("  quest {}, gather {}, fish {}, grind {}, patience {}, social {}.", uint32(p.questing),
        uint32(p.gathering), uint32(p.fishing), uint32(p.grinding), uint32(p.patience), uint32(p.sociability));
    handler->PSendSysMessage("  current solo intent: {} ({} sec remaining).", IntentName(state.soloIntent),
        state.soloIntentRemainingMs / IN_MILLISECONDS);
    handler->PSendSysMessage("  {}.", BotWorldBehavior::Describe(bot->GetGUID()));
}

void ReportResources(Player* bot, ChatHandler* handler)
{
    if (!bot || !handler)
        return;

    CombatResourceSnapshot snapshot = CombatResourceEvaluator::BuildSnapshot(bot);
    handler->PSendSysMessage("Resource snapshot for '{}' (class {}):", bot->GetName(), uint32(bot->getClass()));
    for (uint8 i = 0; i < snapshot.count; ++i)
    {
        CombatResourceState const& r = snapshot.resources[i];
        if (r.maximumKnown)
            handler->PSendSysMessage("  {}: {}/{}", r.name, r.current, r.maximum);
        else
            handler->PSendSysMessage("  {}: {} (max unknown)", r.name, r.current);
    }
    if (snapshot.count == 0)
        handler->SendSysMessage("  (no resource channels found -- this should never happen, native power is always present)");
}

void ReportSpellResources(Player* bot, uint32 resolvedSpellId, ChatHandler* handler)
{
    if (!bot || !handler)
        return;

    handler->PSendSysMessage("Resource requirements for '{}', spell {}:", bot->GetName(), resolvedSpellId);
    // Resolved ONCE (item: diagnostic consistency) -- SpellInfo::CalcPowerCost is not guaranteed
    // side-effect-free (charge-based spell mods can be consumed by ApplySpellMod on each call), so
    // calling it a second time for a separate CanAfford() verdict could show a different, already-
    // mutated cost than what's printed above it. The verdict below is derived purely from this one
    // resolved list, never from a second CombatResourceEvaluator::CanAfford() call.
    auto requirements = CombatResourceEvaluator::ResolveRequirements(bot, resolvedSpellId);
    if (requirements.empty())
        handler->SendSysMessage("  (no requirements -- either a free ability or an unknown spell id)");

    CombatResourceSnapshot snapshot = CombatResourceEvaluator::BuildSnapshot(bot);
    bool canAfford = true;
    for (CombatResourceEvaluator::Requirement const& req : requirements)
    {
        char const* kindName = req.key.kind == CombatResourceKind::NativePower ? "Native" :
            req.key.kind == CombatResourceKind::MinionCapacity ? "Minion capacity" : "Custom";
        uint32 resourceId = req.key.kind == CombatResourceKind::NativePower ? uint32(req.key.powerType) : req.key.auraSpellId;

        if (!req.activeForBot)
        {
            char const* reason = req.forbiddenAuraSpellId ? "forbidden aura is present" : "required aura is absent";
            handler->PSendSysMessage("  {} {}: not currently active (condition: {}).", kindName, resourceId, reason);
            continue;
        }

        CombatResourceState const* state = snapshot.Find(req.key);
        bool ok;
        int32 have;
        if (req.key.kind == CombatResourceKind::MinionCapacity)
        {
            // Inverted semantics vs. every other resource kind: `current` is USED capacity (lower
            // is better), so affordability is about REMAINING capacity (maximum - current), not
            // current itself.
            int32 remaining = state ? (state->maximum - state->current) : 0;
            have = remaining;
            ok = remaining >= req.amount;
        }
        else
        {
            have = state ? state->current : 0;
            ok = have >= req.amount;
        }
        if (!ok)
            canAfford = false;

        handler->PSendSysMessage("  {} {}: need {}, have {} ({}). {}", kindName, resourceId, req.amount, have,
            ok ? "OK" : "SHORT",
            req.consumption == AscensionCompatData::ResourceConsumption::Fixed ? "Consumption: Fixed" :
            req.consumption == AscensionCompatData::ResourceConsumption::All ? "Consumption: All" : "Consumption: None");
    }

    handler->PSendSysMessage("CanAfford: {}", canAfford ? "true" : "false");
}

void ReportStrategy(Player* bot, ChatHandler* handler)
{
    if (!bot || !handler)
        return;

    uint8 classId = bot->getClass();
    uint32 specId = bot->GetPlayerSetting("core.ascension_active_spec", 0).value;
    BotRole role = GetRole(bot->GetGUID());
    char const* roleStr = "DPS";
    if (role == BotRole::Tank) roleStr = "Tank";
    else if (role == BotRole::Healer) roleStr = "Healer";
    else if (role == BotRole::Support) roleStr = "Support";

    SpecStrategy const* strategy = SpecStrategyRegistry::FindStrategy(classId, specId, role);
    SpecStrategyRuntime& runtime = SpecStrategyRegistry::GetRuntime(bot->GetGUID());

    CombatContext ctx = CombatContext::Build(bot, bot->GetVictim());
    PullReadinessInfo pullInfo = SpecStrategyRegistry::EvaluatePullReadiness(bot, &ctx);

    handler->PSendSysMessage("Strategy status for '{}' (class {}, spec {}, role {}):", bot->GetName(), classId, specId, roleStr);
    handler->PSendSysMessage("  Strategy: {}", strategy ? strategy->strategyName : "None (Fallback)");

    char const* phaseStr = "SingleTarget";
    switch (runtime.phase)
    {
        case CombatPhase::Opener: phaseStr = "Opener"; break;
        case CombatPhase::Burst: phaseStr = "Burst"; break;
        case CombatPhase::Execute: phaseStr = "Execute"; break;
        case CombatPhase::AoE: phaseStr = "AoE"; break;
        case CombatPhase::Recovery: phaseStr = "Recovery"; break;
        case CombatPhase::Emergency: phaseStr = "Emergency"; break;
        default: break;
    }
    handler->PSendSysMessage("  Phase: {} (OpenerCompleted: {})", phaseStr, runtime.openerCompleted ? "Yes" : "No");

    uint32 baselineAura = (strategy && strategy->requiredState.formAuraId) ? strategy->requiredState.formAuraId : (strategy ? strategy->requiredState.formSpellId : 0);
    bool inBaseline = (baselineAura == 0) || bot->HasAura(baselineAura);
    handler->PSendSysMessage("  Baseline Form Aura: {} (Active: {})", baselineAura, inBaseline ? "Yes" : "No");

    char const* stateStatusStr = "Ready";
    switch (runtime.lastStateStatus)
    {
        case CombatStateStatus::NeedEnterBaseline: stateStatusStr = "NeedEnterBaseline"; break;
        case CombatStateStatus::TemporaryAlternate: stateStatusStr = "TemporaryAlternate"; break;
        case CombatStateStatus::ReturningToBaseline: stateStatusStr = "ReturningToBaseline"; break;
        case CombatStateStatus::CannotEnter: stateStatusStr = "CannotEnter"; break;
        case CombatStateStatus::SetupRequired: stateStatusStr = "SetupRequired"; break;
        default: break;
    }
    handler->PSendSysMessage("  Form State Status: {}", stateStatusStr);
    handler->PSendSysMessage("  Pull Readiness: {} (reason: {})", pullInfo.IsReady() ? "READY" : "NOT READY", pullInfo.reason);
    handler->PSendSysMessage("  TankReady: {} | HealerReady: {}", pullInfo.tankReady ? "Yes" : "No", pullInfo.healerReady ? "Yes" : "No");

    if (strategy && !strategy->resourcePolicies.empty())
    {
        handler->PSendSysMessage("  Resource Policies ({}):", strategy->resourcePolicies.size());
        for (auto const& pol : strategy->resourcePolicies)
        {
            char const* kindStr = "Custom";
            uint32 resourceId = 0;
            if (pol.key.kind == BotAI::CombatResourceKind::NativePower)
            {
                kindStr = "NativePower";
                resourceId = pol.key.powerType;
            }
            else if (pol.key.kind == BotAI::CombatResourceKind::AuraStack)
            {
                kindStr = "AuraStack";
                resourceId = pol.key.auraSpellId;
            }
            else if (pol.key.kind == BotAI::CombatResourceKind::MinionCapacity)
            {
                kindStr = "MinionCapacity";
            }

            handler->PSendSysMessage("    [{}] id:{} | minToEngage:{} | defensiveReserve:{} | overcapThresh:{} | reserveForDef:{} | allowDumpBurst:{}",
                kindStr, resourceId, pol.minToEngage, pol.defensiveReserve, pol.overcapThreshold,
                pol.reserveForDefensive ? "Yes" : "No", pol.allowDumpDuringBurst ? "Yes" : "No");
        }
    }
}

void SetRole(ObjectGuid botGuid, BotRole role)
{
    BotAIState& state = states[botGuid];
    state.role = role;
    state.manualRoleOverride = true;
    SpecStrategyRegistry::ForgetBot(botGuid);
    ActionEvaluator::ClearThrottles(botGuid);
}

void ClearRoleOverride(ObjectGuid botGuid)
{
    auto itr = states.find(botGuid);
    if (itr != states.end())
    {
        itr->second.manualRoleOverride = false;
        if (Player* bot = ObjectAccessor::FindPlayer(botGuid))
        {
            uint32 activeSpec = bot->GetPlayerSetting("core.ascension_active_spec", 0).value;
            itr->second.role = GetRoleForClassSpec(bot->getClass(), activeSpec);
        }
        SpecStrategyRegistry::ForgetBot(botGuid);
        ActionEvaluator::ClearThrottles(botGuid);
    }
}

void SetManualCommand(ObjectGuid botGuid, BotManualCommand command, ObjectGuid pullTarget)
{
    CoaBotPerf::MarkCommand(botGuid.GetRawValue());
    CoaBotScheduling::Notify(botGuid);
    BotAIState& state = states[botGuid];
    state.nextFollowCheckAtMs = 0;
    state.manualCommand = command;
    state.pullTargetGuid = (command == BotManualCommand::Pull) ? pullTarget : ObjectGuid::Empty;

    if (command == BotManualCommand::Follow || command == BotManualCommand::Stay)
        ClearCollectState(ObjectAccessor::FindPlayer(botGuid), state);

    // Follow and Stay are explicit movement orders and end farm mode; a one-shot Pull does not.
    if ((command == BotManualCommand::Follow || command == BotManualCommand::Stay) && state.farmActive)
    {
        ClearFarmState(state);
        if (Player* bot = ObjectAccessor::FindPlayer(botGuid))
            BotMovement::ForceStopOwner(bot, MoveOwner::Grind);
    }

    if (command == BotManualCommand::Follow)
    {
        state.followWaitingReaction = false;
        state.followReactionDelayMs = 0;

        if (Player* bot = ObjectAccessor::FindPlayer(botGuid))
        {
            if (!bot->IsNonMeleeSpellCast(false))
            {
                if (Group* group = bot->GetGroup())
                {
                    if (Player* leader = ObjectAccessor::FindPlayer(group->GetLeaderGUID()))
                    {
                        if (leader != bot && leader->GetMap() == bot->GetMap())
                        {
                            float followDist = BotAI::ComputeFollowDistance(bot);
                            float followAngle = BotAI::ComputeFollowAngle(bot);
                            BotMovement::Follow(bot, MoveOwner::Travel, leader, followDist, followAngle);
                        }
                    }
                }
            }
        }
    }
    else if (command == BotManualCommand::Stay)
    {
        if (Player* bot = ObjectAccessor::FindPlayer(botGuid))
            ClearActiveFollow(bot);
    }
}

void StopAttack(ObjectGuid botGuid)
{
    BotAIState& state = states[botGuid];
    state.manualCommand = BotManualCommand::None;
    state.pullTargetGuid = ObjectGuid::Empty;
    bool wasFarming = state.farmActive;
    ClearFarmState(state); // otherwise the next farm scan would pick the fight straight back up

    if (Player* bot = ObjectAccessor::FindPlayer(botGuid))
    {
        if (!state.collectTargetGuid.IsEmpty())
            ClearCollectState(bot, state);
        bot->AttackStop();
        if (wasFarming)
            BotMovement::ForceStopOwner(bot, MoveOwner::Grind);
    }
}

namespace
{
    char const* ManualCommandName(BotManualCommand command)
    {
        switch (command)
        {
            case BotManualCommand::Stay:   return "Stay";
            case BotManualCommand::Follow: return "Follow";
            case BotManualCommand::None:   return "none";
            default:                       return "Pull";
        }
    }

    // Who decides what the bot does right now, in a few words.
    std::string IdleOwner(Player* bot, BotAIState const& state)
    {
        if (Group* group = bot->GetGroup())
        {
            if (WorldParties::IsLeader(bot->GetGUID()))
                return "leads a temporary bot party";
            if (WorldParties::IsInParty(bot->GetGUID()))
                return "member of a temporary bot party (follows its bot leader)";
            if (WorldEncounterDirector::IsBotInEncounter(bot->GetGUID()))
                return "in an encounter group";
            Player* leader = ObjectAccessor::FindConnectedPlayer(group->GetLeaderGUID());
            if (!leader)
                return "grouped, leader offline";
            bool realLeader = !BotMgr::IsBotAccountId(leader->GetSession()->GetAccountId());
            return Acore::StringFormat("grouped with {} ({})", leader->GetName(), realLeader ? "player" : "bot");
        }
        if (state.manualCommand == BotManualCommand::Stay)
            return "ungrouped but told to Stay (own life paused)";
        if (state.farmActive)
            return "farm order";
        return "own life";
    }
}

std::string IdleSummary(Player* bot)
{
    if (!bot)
        return "";
    auto itr = states.find(bot->GetGUID());
    if (itr == states.end())
        return "no AI state yet";
    BotAIState const& state = itr->second;
    uint32 now = uint32(GameTime::GetGameTimeMS().count());

    std::string brain = "brain: none";
    WorldGoal goal = WorldGoal::None;
    WorldTaskType taskType = WorldTaskType::None;
    TaskPhase phase = TaskPhase::Planning;
    bool isBreak = false;
    if (WorldBrain::GetBrainActivity(bot->GetGUID(), goal, taskType, phase, isBreak))
        brain = taskType != WorldTaskType::None
            ? Acore::StringFormat("brain: {} {} ({})", WorldGoalName(goal), WorldTaskTypeName(taskType), TaskPhaseName(phase))
            : Acore::StringFormat("brain: {}{}", WorldGoalName(goal), isBreak ? " (break)" : "");

    char const* exempt = IdleWatchdogExemption(bot, state);
    bool watched = state.idleLastSeenMs && now - state.idleLastSeenMs <= IDLE_WATCHDOG_GAP_MS;
    std::string still = exempt ? std::string(exempt)
        : watched ? Acore::StringFormat("still {}s", (now - state.idleSinceMs) / IN_MILLISECONDS)
        : std::string("not on its own life");

    return Acore::StringFormat("{} | order {} | {} | {} | watchdog strikes {}", IdleOwner(bot, state),
        ManualCommandName(state.manualCommand), brain, still, uint32(state.idleStrikes));
}

std::vector<std::string> ExplainIdle(Player* bot)
{
    std::vector<std::string> lines;
    if (!bot)
        return lines;
    lines.push_back(Acore::StringFormat("Bot '{}' (guid {}, level {}) map {} zone {} at ({:.0f}, {:.0f}, {:.0f}).", bot->GetName(),
        bot->GetGUID().GetCounter(), uint32(bot->GetLevel()), bot->GetMapId(), bot->GetZoneId(), bot->GetPositionX(),
        bot->GetPositionY(), bot->GetPositionZ()));
    lines.push_back("  " + IdleSummary(bot));

    auto itr = states.find(bot->GetGUID());
    if (itr != states.end())
    {
        BotAIState const& state = itr->second;
        uint32 now = uint32(GameTime::GetGameTimeMS().count());
        if (!state.idleLastReason.empty())
            lines.push_back(Acore::StringFormat("  watchdog: {} ({}s ago)", state.idleLastReason,
                state.idleLastActionMs ? (now - state.idleLastActionMs) / IN_MILLISECONDS : 0));
        else
            lines.push_back("  watchdog: has not had to step in");
        if (!bot->GetGroup() && state.manualCommand == BotManualCommand::Stay)
            lines.push_back("  hint: `.botcmd follow` or `.botcmd stopattack` with its guid clears the Stay.");
    }

    std::string errand = BotWorldBehavior::Describe(bot->GetGUID());
    if (!errand.empty())
        lines.push_back("  ambient: " + errand);
    std::string party = WorldParties::Describe(bot->GetGUID());
    if (!party.empty())
        lines.push_back("  party: " + party);
    if (BotMgr::GuildGatherOrder const* order = sBotMgr->GetGuildGatherOrder(bot->GetGUID()))
        lines.push_back(Acore::StringFormat("  guild gather order: {} left{}", order->remainingCount,
            order->status.empty() ? "" : " - " + order->status));
    if (std::string bags = BotMaintenance::DescribeBags(bot); !bags.empty())
        lines.push_back("  " + bags);
    lines.push_back("  (`.botcmd brain <guid>` has the full open-world state.)");
    return lines;
}

bool StartFarm(Player* bot, uint32 creatureEntry, float radius)
{
    if (!bot || !bot->IsInWorld() || !creatureEntry)
        return false;

    ObjectGuid botGuid = bot->GetGUID();
    CoaBotPerf::MarkCommand(botGuid.GetRawValue());
    CoaBotScheduling::Notify(botGuid);
    BotAIState& state = states[botGuid];
    state.farmActive = true;
    state.farmEntry = creatureEntry;
    state.farmRadius = std::clamp(radius, FARM_MIN_RADIUS, FARM_MAX_RADIUS);
    state.farmMapId = bot->GetMapId();
    state.farmInstanceId = bot->GetInstanceId();
    state.farmLoginTime = bot->m_logintime;
    state.farmAnchorX = bot->GetPositionX();
    state.farmAnchorY = bot->GetPositionY();
    state.farmAnchorZ = bot->GetPositionZ();
    state.farmNextScanAtMs = 0;

    // Stay/Follow would contradict the order; a pending one-shot Pull is left to fire.
    if (state.manualCommand == BotManualCommand::Stay || state.manualCommand == BotManualCommand::Follow)
        state.manualCommand = BotManualCommand::None;
    state.nextFollowCheckAtMs = 0;
    ClearActiveFollow(bot);
    WorldBrain::Suspend(bot, SuspendReason::ManualCommand);

    LOG_INFO("module.coa-playerbots", "BotAI: bot '{}' farms entry {} within {:.0f} yd of ({:.0f} {:.0f} {:.0f}) on map {}.",
        bot->GetName(), creatureEntry, state.farmRadius, state.farmAnchorX, state.farmAnchorY, state.farmAnchorZ, state.farmMapId);
    return true;
}

CollectStart StartCollect(Player* bot, Player* commander, float radius, std::string* objectName)
{
    if (!bot || !bot->IsInWorld() || !commander || commander->GetMap() != bot->GetMap())
        return CollectStart::TooFar;
    if (!bot->IsAlive())
        return CollectStart::Dead;
    if (bot->IsInCombat())
        return CollectStart::Combat;

    float const range = std::clamp(radius, COLLECT_MIN_RADIUS, COLLECT_MAX_RADIUS);
    GameObject* target = nullptr;
    CollectableObjectCheck check(bot, commander, range);
    Acore::GameObjectLastSearcher<CollectableObjectCheck> searcher(commander, target, check);
    Cell::VisitObjects(commander, searcher, range);
    if (!target)
        return CollectStart::NoObject;

    ObjectGuid const botGuid = bot->GetGUID();
    CoaBotPerf::MarkCommand(botGuid.GetRawValue());
    CoaBotScheduling::Notify(botGuid);
    BotAIState& state = states[botGuid];
    state.collectTargetGuid = target->GetGUID();
    state.collectCommanderGuid = commander->GetGUID();
    state.collectDeadlineMs = getMSTime() + COLLECT_TIMEOUT_MS;
    state.collectWaitUntilMs = 0;
    state.collectOpening = false;
    state.nextFollowCheckAtMs = 0;
    ClearActiveFollow(bot);
    if (objectName)
        *objectName = target->GetName();
    LOG_INFO("module.coa-playerbots", "BotAI: bot '{}' collects '{}' (entry {}) for '{}'.", bot->GetName(), target->GetName(),
        target->GetEntry(), commander->GetName());
    return CollectStart::Started;
}

void StopFarm(ObjectGuid botGuid)
{
    auto itr = states.find(botGuid);
    if (itr == states.end() || !itr->second.farmActive)
        return;

    ClearFarmState(itr->second);
    CoaBotScheduling::Notify(botGuid);
    if (Player* bot = ObjectAccessor::FindPlayer(botGuid))
        BotMovement::ForceStopOwner(bot, MoveOwner::Grind);
}

bool GetFarm(ObjectGuid botGuid, uint32& creatureEntry, float& radius, uint32& mapId)
{
    auto itr = states.find(botGuid);
    if (itr == states.end() || !itr->second.farmActive)
        return false;

    creatureEntry = itr->second.farmEntry;
    radius = itr->second.farmRadius;
    mapId = itr->second.farmMapId;
    return true;
}

char const* GearActionToken(GearActionResult result)
{
    switch (result)
    {
        case GearActionResult::Ok:       return "ok";
        case GearActionResult::Combat:   return "combat";
        case GearActionResult::Trade:    return "trade";
        case GearActionResult::Teleport: return "teleport";
        case GearActionResult::Dead:     return "dead";
        case GearActionResult::Empty:    return "empty";
        case GearActionResult::Invalid:  return "invalid";
        case GearActionResult::Cannot:   return "cannot";
        case GearActionResult::NoSpace:  return "nospace";
    }
    return "invalid";
}

void LockEquipSlot(ObjectGuid botGuid, uint8 slot)
{
    if (slot >= EQUIPMENT_SLOT_END)
        return;
    states[botGuid].manualEquipLockMask |= (1u << slot);
}

void UnlockEquipSlot(ObjectGuid botGuid, uint8 slot)
{
    if (slot >= EQUIPMENT_SLOT_END)
        return;
    auto itr = states.find(botGuid);
    if (itr == states.end())
        return;
    itr->second.manualEquipLockMask &= ~(1u << slot);
}

void UnlockAllEquipSlots(ObjectGuid botGuid)
{
    auto itr = states.find(botGuid);
    if (itr == states.end())
        return;
    itr->second.manualEquipLockMask = 0;
}

bool IsEquipSlotLocked(ObjectGuid botGuid, uint8 slot)
{
    if (slot >= EQUIPMENT_SLOT_END)
        return false;
    auto itr = states.find(botGuid);
    if (itr == states.end())
        return false;
    return (itr->second.manualEquipLockMask & (1u << slot)) != 0;
}

uint32 GetLockedEquipMask(ObjectGuid botGuid)
{
    auto itr = states.find(botGuid);
    if (itr == states.end())
        return 0;
    return itr->second.manualEquipLockMask;
}

namespace
{
GearActionResult CheckGearActionAllowed(Player* bot)
{
    if (!bot)
        return GearActionResult::Invalid;
    if (!bot->IsAlive())
        return GearActionResult::Dead;
    if (bot->IsInCombat())
        return GearActionResult::Combat;
    if (bot->GetTrader())
        return GearActionResult::Trade;
    if (bot->IsBeingTeleported())
        return GearActionResult::Teleport;
    return GearActionResult::Ok;
}

bool IsBackpackItemSlot(uint8 bag, uint8 slot)
{
    return bag == INVENTORY_SLOT_BAG_0
        && slot >= INVENTORY_SLOT_ITEM_START
        && slot < INVENTORY_SLOT_ITEM_END;
}

bool IsWornBagItemSlot(Player* bot, uint8 bag, uint8 slot)
{
    if (bag < INVENTORY_SLOT_BAG_START || bag >= INVENTORY_SLOT_BAG_END)
        return false;
    Bag* worn = bot->GetBagByPos(bag);
    return worn && slot < worn->GetBagSize();
}
} // namespace

GearActionResult EquipBagItem(Player* bot, uint8 bag, uint8 slot, uint8* outDestSlot)
{
    if (outDestSlot)
        *outDestSlot = NULL_SLOT;

    GearActionResult allowed = CheckGearActionAllowed(bot);
    if (allowed != GearActionResult::Ok)
        return allowed;

    if (!IsBackpackItemSlot(bag, slot) && !IsWornBagItemSlot(bot, bag, slot))
        return GearActionResult::Invalid;

    Item* item = bot->GetItemByPos(bag, slot);
    if (!item)
        return GearActionResult::Empty;

    ItemTemplate const* proto = item->GetTemplate();
    if (!proto)
        return GearActionResult::Invalid;

    uint8 eslot = bot->FindEquipSlot(proto, NULL_SLOT, true);
    if (eslot == NULL_SLOT)
        return GearActionResult::Cannot;

    uint16 dest = uint16(eslot) | (uint16(INVENTORY_SLOT_BAG_0) << 8);
    if (bot->CanEquipItem(NULL_SLOT, dest, item, true) != EQUIP_ERR_OK)
        return GearActionResult::Cannot;

    bot->SwapItem(item->GetPos(), dest);
    LockEquipSlot(bot->GetGUID(), eslot);
    if (outDestSlot)
        *outDestSlot = eslot;
    return GearActionResult::Ok;
}

GearActionResult UnequipToBags(Player* bot, uint8 equipSlot)
{
    GearActionResult allowed = CheckGearActionAllowed(bot);
    if (allowed != GearActionResult::Ok)
        return allowed;

    if (equipSlot >= EQUIPMENT_SLOT_END)
        return GearActionResult::Invalid;

    Item* item = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, equipSlot);
    if (!item)
        return GearActionResult::Empty;

    ItemPosCountVec dest;
    if (bot->CanStoreItem(NULL_BAG, NULL_SLOT, dest, item, false) != EQUIP_ERR_OK)
        return GearActionResult::NoSpace;

    bot->RemoveItem(INVENTORY_SLOT_BAG_0, equipSlot, true);
    bot->StoreItem(dest, item, true);
    LockEquipSlot(bot->GetGUID(), equipSlot);
    return GearActionResult::Ok;
}

void CollectBagSlots(Player* bot, std::vector<BagSlotInfo>& out)
{
    out.clear();
    if (!bot)
        return;

    for (uint8 slot = INVENTORY_SLOT_ITEM_START; slot < INVENTORY_SLOT_ITEM_END; ++slot)
    {
        if (Item* item = bot->GetItemByPos(INVENTORY_SLOT_BAG_0, slot))
            out.push_back({ INVENTORY_SLOT_BAG_0, slot, item->GetEntry(), item->GetCount() });
    }

    for (uint8 bag = INVENTORY_SLOT_BAG_START; bag < INVENTORY_SLOT_BAG_END; ++bag)
    {
        Bag* worn = bot->GetBagByPos(bag);
        if (!worn)
            continue;
        for (uint32 i = 0; i < worn->GetBagSize(); ++i)
        {
            if (Item* item = worn->GetItemByPos(uint8(i)))
                out.push_back({ bag, uint8(i), item->GetEntry(), item->GetCount() });
        }
    }
}

void CollectBagSizes(Player* bot, uint8& backpackSlots, uint8 bagSizes[4])
{
    backpackSlots = INVENTORY_SLOT_ITEM_END - INVENTORY_SLOT_ITEM_START;
    for (uint8 i = 0; i < 4; ++i)
        bagSizes[i] = 0;
    if (!bot)
        return;
    for (uint8 bag = INVENTORY_SLOT_BAG_START; bag < INVENTORY_SLOT_BAG_END; ++bag)
    {
        if (Bag* worn = bot->GetBagByPos(bag))
            bagSizes[bag - INVENTORY_SLOT_BAG_START] = uint8(worn->GetBagSize());
    }
}

void SetSuspended(ObjectGuid botGuid, bool suspended)
{
    BotAIState& state = states[botGuid];
    state.suspended = suspended;
    if (suspended)
    {
        if (Player* bot = ObjectAccessor::FindPlayer(botGuid))
        {
            bot->AttackStop();
            // The open-world task lets go of everything and stops its clocks, like for any other
            // manual command; it resumes (or re-plans, after a long hold) on the next idle tick.
            WorldBrain::Suspend(bot, SuspendReason::ManualCommand);
        }
    }
}

BotRole GetRole(ObjectGuid botGuid)
{
    auto itr = states.find(botGuid);
    if (itr != states.end() && itr->second.manualRoleOverride)
        return itr->second.role;

    if (Player* bot = ObjectAccessor::FindPlayer(botGuid))
    {
        uint32 activeSpec = bot->GetPlayerSetting("core.ascension_active_spec", 0).value;
        return GetRoleForClassSpec(bot->getClass(), activeSpec);
    }

    return itr != states.end() ? itr->second.role : BotRole::Dps;
}

void ReportSpellbookRoleSignals(Player* bot, ChatHandler* handler)
{
    if (!bot)
        return;

    uint32 offensive = 0, taunt = 0, heal = 0, buff = 0;
    uint32 exampleOffensive = 0, exampleTaunt = 0, exampleHeal = 0, exampleBuff = 0;
    uint32 interrupt = 0, aoe = 0, burst = 0;
    uint32 exampleInterrupt = 0, exampleAoe = 0, exampleBurst = 0;

    for (auto const& [spellId, playerSpell] : bot->GetSpellMap())
    {
        if (!playerSpell || playerSpell->State == PLAYERSPELL_REMOVED || !playerSpell->Active)
            continue;

        SpellInfo const* spellInfo = sSpellMgr->GetSpellInfo(spellId);
        if (IsUsableOffensiveSpell(spellInfo))
        {
            ++offensive;
            if (!exampleOffensive)
                exampleOffensive = spellId;
        }
        if (IsUsableTauntSpell(spellInfo))
        {
            ++taunt;
            if (!exampleTaunt)
                exampleTaunt = spellId;
        }
        if (IsUsableHealSpell(spellInfo))
        {
            ++heal;
            if (!exampleHeal)
                exampleHeal = spellId;
        }
        if (IsUsableBuffSpell(spellInfo))
        {
            ++buff;
            if (!exampleBuff)
                exampleBuff = spellId;
        }
        if (IsUsableInterruptSpell(spellInfo))
        {
            ++interrupt;
            if (!exampleInterrupt)
                exampleInterrupt = spellId;
        }
        if (IsUsableAoeSpell(spellInfo))
        {
            ++aoe;
            if (!exampleAoe)
                exampleAoe = spellId;
        }
        if (IsUsableBurstSpell(spellInfo))
        {
            ++burst;
            if (!exampleBurst)
                exampleBurst = spellId;
        }
    }

    float preferredDist = GetBotPreferredEngageDistance(bot, GetRole(bot->GetGUID()));

    if (handler)
        handler->PSendSysMessage(
            "BotAI: '{}' role signals -- off={} (e.g. {}), taunt={} (e.g. {}), heal={} (e.g. {}), buff={} (e.g. {}), int={} (e.g. {}), aoe={} (e.g. {}), burst={} (e.g. {}), dist={:.1f}yd.",
            bot->GetName(), offensive, exampleOffensive, taunt, exampleTaunt, heal, exampleHeal, buff, exampleBuff,
            interrupt, exampleInterrupt, aoe, exampleAoe, burst, exampleBurst, preferredDist);
    LOG_DEBUG(BotAI::BotDebugLog::LoggerName(bot->GetGUID()),
        "BotAI: '{}' (class {}) spellbook role signals -- off={} taunt={} heal={} buff={} int={} aoe={} burst={} dist={:.1f}yd.",
        bot->GetName(), uint32(bot->getClass()), offensive, taunt, heal, buff, interrupt, aoe, burst, preferredDist);
}

// Spreads followers around the leader instead of every bot converging on the exact same spot
// -- Unit::GetFollowAngle() defaults to a single fixed angle (M_PI/2) for everyone, so a
// leader with multiple bots got them all trying to stand in the same relative position at
// once, confirmed live as bots visibly walking into/through each other. Stable per bot (keyed
// off guid, not bot count or join order), so a given bot always claims the same slot instead
// of the whole group's angles reshuffling whenever someone else joins or leaves. Exported (not
// anonymous-namespace-local) so both BotAI.cpp's own resume-following and BotMgr.cpp's
// post-teleport re-follow use the same slot assignment.
float ComputeFollowAngle(Player* bot)
{
    Group const* group = bot->GetGroup();
    if (!group)
        return 0.0f;

    BotGroupFormation formation = sBotMgr->GetGroupFormation(group->GetLeaderGUID());

    uint32 memberIndex = 0;
    uint32 totalFollowers = 0;
    for (GroupReference const* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
    {
        Player const* member = itr->GetSource();
        if (!member || member->GetGUID() == group->GetLeaderGUID())
            continue;
        if (member == bot)
            memberIndex = totalFollowers;
        ++totalFollowers;
    }

    float baseAngle = 0.0f;

    switch (formation)
    {
        case BotGroupFormation::Shieldwall:
        {
            BotRole role = GetRole(bot->GetGUID());
            if (role == BotRole::Tank)
                baseAngle = 0.0f;
            else if (role == BotRole::Healer)
                baseAngle = static_cast<float>(M_PI);
            else
            {
                bool left = (memberIndex % 2 == 0);
                baseAngle = left ? (static_cast<float>(M_PI) * 0.35f) : (-static_cast<float>(M_PI) * 0.35f);
            }
            break;
        }
        case BotGroupFormation::Arrow:
        {
            bool left = (memberIndex % 2 == 0);
            baseAngle = left ? (static_cast<float>(M_PI) * 0.75f) : (-static_cast<float>(M_PI) * 0.75f);
            break;
        }
        case BotGroupFormation::Circle:
        {
            if (totalFollowers > 0)
                baseAngle = (2.0f * static_cast<float>(M_PI) * memberIndex) / float(totalFollowers);
            break;
        }
        case BotGroupFormation::Line:
        {
            bool left = (memberIndex % 2 == 0);
            baseAngle = left ? (static_cast<float>(M_PI) * 0.5f) : (-static_cast<float>(M_PI) * 0.5f);
            break;
        }
        case BotGroupFormation::Chaos:
        {
            baseAngle = (float(bot->GetGUID().GetCounter() % 360)) * (static_cast<float>(M_PI) / 180.0f);
            break;
        }
        case BotGroupFormation::RoleBased:
        default:
        {
            BotRole role = GetRole(bot->GetGUID());
            uint32 sameRoleIndex = 0;
            uint32 sameRoleSeen = 0;
            for (GroupReference const* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
            {
                Player const* member = itr->GetSource();
                if (!member || member->GetGUID() == group->GetLeaderGUID())
                    continue;
                BotRole memberRole = sBotMgr->FindBotPlayer(member->GetGUID().GetCounter()) ? GetRole(member->GetGUID()) : BotRole::Dps;
                if (memberRole != role)
                    continue;
                if (member == bot)
                    sameRoleIndex = sameRoleSeen;
                ++sameRoleSeen;
            }

            constexpr float FRONT = 0.0f;
            constexpr float BEHIND = static_cast<float>(M_PI);
            constexpr float SIDE_START = static_cast<float>(M_PI) / 2.0f;
            constexpr float SIDE_STEP = static_cast<float>(M_PI) / 6.0f;  // 30° instead of 60° to avoid repeats with large DPS groups

            switch (role)
            {
                case BotRole::Tank:
                    baseAngle = FRONT;
                    break;
                case BotRole::Healer:
                    baseAngle = BEHIND;
                    break;
                default:
                    baseAngle = SIDE_START + float(sameRoleIndex) * SIDE_STEP;
                    break;
            }
            break;
        }
    }

    float jitter = (float(bot->GetGUID().GetCounter() % 21) - 10.0f) * (static_cast<float>(M_PI) / 180.0f);
    return baseAngle + jitter;
}

float ComputeFollowDistance(Player* bot)
{
    Group const* group = bot->GetGroup();
    if (!group)
        return BOT_FOLLOW_DIST;

    BotGroupFormation formation = sBotMgr->GetGroupFormation(group->GetLeaderGUID());
    float baseDist = BOT_FOLLOW_DIST;

    switch (formation)
    {
        case BotGroupFormation::Shieldwall:
        {
            BotRole role = GetRole(bot->GetGUID());
            if (role == BotRole::Tank)
                baseDist = 2.5f;
            else if (role == BotRole::Healer)
                baseDist = 6.0f;
            else
                baseDist = 4.0f;
            break;
        }
        case BotGroupFormation::Arrow:
        {
            uint32 rank = 1;
            for (GroupReference const* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
            {
                if (itr->GetSource() == bot)
                    break;
                if (itr->GetSource()->GetGUID() != group->GetLeaderGUID())
                    ++rank;
            }
            baseDist = 2.0f + float((rank + 1) / 2) * 2.0f;
            break;
        }
        case BotGroupFormation::Line:
        {
            uint32 rank = 1;
            for (GroupReference const* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
            {
                if (itr->GetSource() == bot)
                    break;
                if (itr->GetSource()->GetGUID() != group->GetLeaderGUID())
                    ++rank;
            }
            baseDist = float((rank + 1) / 2) * 2.5f;
            break;
        }
        case BotGroupFormation::Chaos:
            baseDist = 3.0f + float(bot->GetGUID().GetCounter() % 8);
            break;
        default:
            baseDist = BOT_FOLLOW_DIST;
            break;
    }

    float jitter = (float(bot->GetGUID().GetCounter() % 15) - 7.0f) * 0.15f;
    return std::max(1.5f, baseDist + jitter);
}

void TakeAllLoot(Player* bot, Loot& loot)
{
    // A quest/gather/kill drop landing on a completely full bot is not "the loot roll didn't
    // include anything" -- HandleAutostoreLootItemOpcode below just silently fails to store it,
    // corpse or node loses the item anyway (autoloot consumes the slot regardless of outcome), and
    // whatever the bot needed never arrives. Confirmed live 2026-09-29 as the actual reason several
    // guild-gather orders sat at zero progress despite the bot visibly gathering the right node
    // over and over: 4 bags plus backpack completely full from unrelated months of leveling.
    // Force a clutter sweep first so there's at least one slot free for what's about to be handed
    // to the bot -- the only thing this ever throws away is grey vendor trash or gear already
    // superseded in its own slot (see IsClutterItem), never anything actually needed.
    // GetFreeInventorySpace also counts quiver and profession-bag slots, which most loot can
    // never use, so "== 0" missed most full bots: test whether each item actually fits.
    uint32 orderItem = 0;
    bool const onOrder = sBotMgr->GetGatherOrderItem(bot->GetGUID(), &orderItem);
    std::vector<std::pair<uint32, uint32>> offered;
    bool needRoom = bot->GetFreeInventorySpace() == 0;
    for (LootItem const& li : loot.items)
    {
        if (li.is_looted)
            continue;
        offered.emplace_back(li.itemid, uint32(li.count));
        ItemPosCountVec dest;
        if (!needRoom && bot->CanStoreNewItem(NULL_BAG, NULL_SLOT, dest, li.itemid, li.count) != EQUIP_ERR_OK)
            needRoom = true;
    }
    if (needRoom)
        TryMaintainEquipment(bot, GetRole(bot->GetGUID()), true);
    uint32 const orderBefore = onOrder ? bot->GetItemCount(orderItem, false) : 0;

    // Quest-only drops are not in loot.items: Loot::AddItem files them under quest_items, and a
    // client reaches them through slots numbered after the regular items, one per entry of this
    // player's own quest item list (Loot::LootItemInSlot). Looting only loot.items -- what every
    // loot path here did before -- silently left every "collect N" quest drop on the corpse.
    // Loot::GetMaxSlotInLootFor is the same per-player slot count the core itself uses (see its
    // callers in Player.cpp/Group.cpp) -- use it instead of re-deriving the same items+quest_items
    // sum here, so this stays correct if the core ever changes how conditional/FFA items factor in.
    uint32 slots = loot.GetMaxSlotInLootFor(bot);

    for (uint32 slot = 0; slot < slots; ++slot)
    {
        WorldPacket storePacket;
        storePacket << uint8(slot);
        bot->GetSession()->HandleAutostoreLootItemOpcode(storePacket);
    }

    // A gather-order bot reports what it got: orderstatus shows it, and loot left behind (bags
    // full) makes BotMgr clear room right away. What did not fit stays in the node (DoLootRelease
    // leaves a partly looted node GO_ACTIVATED), it is not destroyed.
    if (onOrder)
    {
        bool leftBehind = false;
        for (LootItem const& li : loot.items)
            if (!li.is_looted && !li.freeforall)
                leftBehind = true;
        uint32 const orderAfter = bot->GetItemCount(orderItem, false);
        sBotMgr->NoteGatherLoot(bot, offered, orderAfter > orderBefore ? orderAfter - orderBefore : 0, leftBehind);
    }
}

void EnqueuePendingLoot(Player* player, ObjectGuid creatureGuid)
{
    if (!player || creatureGuid.IsEmpty())
        return;

    auto enqueueForBot = [](Player* b, ObjectGuid guid)
    {
        auto itr = states.find(b->GetGUID());
        if (itr == states.end())
            return;
        BotAIState& st = itr->second;
        for (auto const& g : st.pendingLootGuids)
            if (g == guid)
                return;
        if (st.pendingLootGuids.size() >= 15)
            st.pendingLootGuids.pop_front();
        st.pendingLootGuids.push_back(guid);
    };

    if (sBotMgr->FindBotPlayer(player->GetGUID().GetCounter()))
        enqueueForBot(player, creatureGuid);

    if (Group* group = player->GetGroup())
    {
        for (GroupReference* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
        {
            if (Player* member = itr->GetSource())
            {
                if (member != player && sBotMgr->FindBotPlayer(member->GetGUID().GetCounter()))
                    enqueueForBot(member, creatureGuid);
            }
        }
    }
}
}
