/*
 * mod-coa-playerbots
 *
 * Talking to quest givers the way a player does: walk up to the NPC (or the wanted poster), hand
 * in whatever is finished -- picking the reward that is actually an upgrade instead of always the
 * first one -- and take the quests worth taking. "Worth taking" is where most of the old stuck
 * bots came from: everything on offer was accepted, including escorts, scripted events and quests
 * on another continent. Now a quest is only accepted when the knowledge base says a bot can do
 * every objective, its level fits, its objectives and its ender are reachable on this map, and the
 * quest log has room.
 *
 * All real Player APIs, the same calls the client's quest dialog ends in (CanTakeQuest,
 * AddQuestAndCheckCompletion, CanRewardQuest, RewardQuest). Report/deliver quests complete through
 * the ender exactly as the client's dialog makes them complete; nothing else is ever completed
 * without being done.
 */

#ifndef COA_PLAYERBOTS_QUEST_INTERACTION_H
#define COA_PLAYERBOTS_QUEST_INTERACTION_H

#include <string>
#include "ObjectGuid.h"
#include "WorldBrainState.h"
#include "WorldExecutor.h"

class Object;
class Player;
class Quest;
struct QuestKnowledge;

namespace QuestInteraction
{
    struct GiverResult
    {
        uint32 turnedIn = 0;
        uint32 accepted = 0;
        uint32 rewardBlocked = 0; // finished but not rewardable (bags full, money short)
        std::string why;          // for the log: what kept a quest in the bot's log from being handed in here
    };

    // Hands in everything finished at this giver, then accepts what the bot would do.
    GiverResult ProcessGiver(Player* bot, BrainState& state, Object* giver);

    // Would the bot take this quest from this spot? `reason` explains a refusal. Every objective
    // must be one the knowledge base supports *and* this build executes.
    bool WouldAccept(Player* bot, BrainState& state, Quest const* quest, char const*& reason);

    // The bot-independent half of WouldAccept: the quest is one bots take, and every objective
    // is KB-supported and executable by this build. Hub selection counts quests with it.
    bool TakeableByThisBuild(QuestKnowledge const& info);

    // Can the bot still finish this quest it has: completable at all, and every objective still
    // open is one this build executes (ObjectiveHandlers::CanExecute). The planner only works on
    // workable quests, HasQuestWork only counts them, and the log cleanup treats every other
    // incomplete quest as a dead end (QuestPolicy.h). `why` names the reason when it is not.
    bool Workable(Player* bot, uint32 questId, QuestKnowledge const& info, char const** why = nullptr);

    // Best reward choice: an upgrade the bot can use, else the most valuable to sell.
    uint32 PickRewardIndex(Player* bot, Quest const* quest);

    uint32 ActiveQuestCount(Player* bot);

    // Removes a quest from the log, through the same handler the quest log's Abandon button uses.
    // Only the log cleanup calls it, only for dead ends, and only when the log is full (see
    // QuestPolicy.h): a transient failure never abandons anything.
    void Abandon(Player* bot, uint32 questId);

    // Executes QuestAccept / QuestTurnIn tasks: travel to the giver's spawn, find the live NPC,
    // walk up, interact.
    ExecResult UpdateNpcTask(Player* bot, BrainState& state);

    // The time budget of an NPC task's current phase, as UpdateNpcTask enforces it (0: none).
    uint32 PhaseBudgetMs(BrainState const& state);

    // A real player in a group accepted or turned in a quest. Nearby grouped bots (40 yards)
    // take or hand in the same quest when CoaBots.Quest.ShareAccept / ShareTurnIn is on.
    // The commander's own alts (same account) get an accepted quest at any range, skip the
    // eligibility check when CoaBots.Quest.ShareIgnoreEligibility is on, and are summed up in one
    // chat line; other bots still need CanTakeQuest and the 40-yard range.
    // Turn-in uses PickRewardIndex, CanRewardQuest and RewardQuest; accept uses CanTakeQuest,
    // CanAddQuest and AddQuestAndCheckCompletion. Bots as the source are ignored so a bot's
    // own turn-in cannot recurse or reward the player a second time.
    // Turn-in reaches every grouped bot within 80 yards of the player on the same map (no 5-yard
    // NPC range: RewardQuest is called directly) and tells the player in chat who turned in
    // what, or why not (too far, dead, not finished, bags full).
    void OnCompanionLeaderAccepted(Player* player, Quest const* quest, Object* giver);
    void OnCompanionLeaderTurnedIn(Player* player, Quest const* quest, Object* giver);

    // AltBots "Share quests": every quest in the commander's log goes to each grouped own alt
    // (same account), skipping eligibility like OnCompanionLeaderAccepted does for them. The
    // commander gets one chat line per alt with what was taken and what was not.
    void ShareQuestLogWithAlts(Player* player);

    // AltBots "Sync quests": each grouped own alt (same account, a bot) abandons every quest the
    // commander does not have, keeps the ones both have with its own progress, then takes the
    // commander's missing quests as Share does. Other players and their bots are never touched.
    void SyncQuestLogWithAlts(Player* player);

    // The commander looted an item from a gameobject (chest, crate, herb-like quest object).
    // Each grouped own alt within 80 yards whose quests still need that item gets a copy,
    // capped at what its quests still need (CoaBots.Quest.ShareObjectLoot).
    void OnCompanionLeaderLootedItem(Player* player, uint32 itemId, uint32 count, ObjectGuid lootGuid);

    // A real player opened a quest giver (creature or gameobject). Grouped bots hand in every
    // finished quest that giver ends, including ones the player already turned in earlier.
    void OnCompanionLeaderTalkedTo(Player* player, Object* giver);
}

#endif // COA_PLAYERBOTS_QUEST_INTERACTION_H
