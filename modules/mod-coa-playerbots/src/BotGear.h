#ifndef COA_BOT_GEAR_H
#define COA_BOT_GEAR_H

#include "Define.h"
#include <string>

class Player;
class Item;
class ChatHandler;
struct ItemTemplate;

namespace BotGear
{
bool Ready();
bool TrainingLocked(Player* bot);
// Dungeon probe (training server only): lets a dedicated bot act like a normal one until the probe ends, in memory only.
void SetProbeUnlock(Player* bot, bool unlocked);
void LockTraining(Player* bot);
bool Allowed(Player* bot, ItemTemplate const* item);
bool AllowedAtLevel(uint8 level, ItemTemplate const* item);
// The template an item instance's stats come from: its scaling row when the instance carries a level of its own.
ItemTemplate const* Effective(Item const* item);
// The template `bot` would receive for a dropped item: lifted to its loot level when its loot scales.
ItemTemplate const* DropTemplate(Player const* bot, ItemTemplate const* authored);
// Allowed, or would be once the bot gains up to `levelsAhead` levels (class, proficiency and gear
// rules still apply now).
bool AllowedSoon(Player* bot, ItemTemplate const* item, uint8 levelsAhead);
// Whether the bot can wear a piece it already holds or is offered, now or within `levelsAhead` levels: class, race,
// proficiency, level and the PvE/PvP power rule. Unlike Allowed it ignores the gear catalogue and the level-bracket
// caps, which decide what new gear a bot is handed, not whether a real drop or its worn gear is usable.
bool Wearable(Player* bot, ItemTemplate const* item, uint8 levelsAhead);
// The proficiency part of CanUseItem for an item whose only blocker is the bot's level.
bool ProficientIgnoringLevel(Player const* bot, ItemTemplate const* item);
float PowerScore(Player* bot, ItemTemplate const* item);
bool PreserveSlot(Player* bot, uint8 slot);
bool Archived(Item const* item);
void Queue(Player* bot);
void Command(ChatHandler* handler, std::string const& args);
void Update(uint32 diff);
}
#endif
