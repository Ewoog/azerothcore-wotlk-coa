#include "training/TrainingArenaManager.h"
#include "BotGear.h"
#include "BotAI.h"
#include "BotMaintenance.h"
#include "BotPerformance.h"
#include "BotMovement.h"
#include "BotBattlegroundFill.h"
#include "BotEconomy.h"
#include "BotFormations.h"
#include "BotLfgFill.h"
#include "BotMgr.h"
#include "WorldBrain.h"
#include "DangerMap.h"
#include "StringFormat.h"
#include "world/encounters/WorldEncounterDirector.h"
#include "dialogue/BotDialogueManager.h"
#include "dialogue/EncounterPresentation.h"
#include "BotSpawnRandom.h"
#include "BotProgression.h"
#include "engine/CombatUtility.h"
#include "dungeon/DungeonEventRegistry.h"
#include "dungeon/DungeonRoster.h"
#include "SpellInfo.h"
#include "SpellMgr.h"
#include "BotTalentBuilds.h"
#include "Chat.h"
#include "CellImpl.h"
#include "GridNotifiers.h"
#include "GridNotifiersImpl.h"
#include "Creature.h"
#include "InstanceScript.h"
#include "Map.h"
#include "CommandScript.h"
#include "Creature.h"
#include "Group.h"
#include "GameTime.h"
#include "LFGMgr.h"
#include "ObjectAccessor.h"
#include "ObjectGuid.h"
#include "ObjectMgr.h"
#include "PathGenerator.h"
#include "Player.h"
#include "RBAC.h"
#include "ScriptMgr.h"
#include <algorithm>
#include <cstdlib>
#include <list>
#include <sstream>
#include <string>
#include <vector>

using namespace CoaDungeon;  // the scripted dungeon code, kept apart from mod-dungeon-clear

using namespace Acore::ChatCommands;

class botcmd_commandscript : public CommandScript
{
public:
    botcmd_commandscript() : CommandScript("botcmd_commandscript") { }

    ChatCommandTable GetCommands() const override
    {
        static ChatCommandTable botcmdCommandTable =
        {
            { "spawnbot",     HandleBotSpawnCommand,        rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "spawnrandom",  HandleBotSpawnRandomCommand,  rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "spawnleveled", HandleBotSpawnLeveledCommand, rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "spawnfleet",   HandleBotSpawnFleetCommand,   rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "spawncustom",  HandleBotSpawnCustomCommand,  rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "acceptinvite",      HandleBotAcceptInviteCommand,      rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "acceptguildinvite", HandleBotAcceptGuildInviteCommand, rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "invite",            HandleBotInviteCommand,            rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "guildinvite",       HandleBotGuildInviteCommand,       rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "guildcreate",       HandleBotGuildCreateCommand,       rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "guildgather",       HandleBotGuildGatherCommand,       rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "orderstatus",       HandleBotOrderStatusCommand,       rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "guilddeposit",      HandleBotGuildDepositCommand,      rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "guildwithdraw",     HandleBotGuildWithdrawCommand,     rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "guilddepositgold",  HandleBotGuildDepositGoldCommand,  rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "guildwithdrawgold", HandleBotGuildWithdrawGoldCommand, rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "despawn",      HandleBotDespawnCommand,      rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "despawnall",   HandleBotDespawnAllCommand,   rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "loginall",     HandleBotLoginAllCommand,     rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "spawncancel",  HandleBotSpawnCancelCommand,  rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "purgeall",     HandleBotPurgeAllCommand,     rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "purgecustomraces", HandleBotPurgeCustomRacesCommand, rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "listauras",    HandleBotListAurasCommand,    rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "runchat",      HandleBotRunChatCommand,      rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "hasspells",    HandleBotHasSpellsCommand,    rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "attack",       HandleBotAttackCommand,       rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "setrole",      HandleBotSetRoleCommand,      rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "checkrole",    HandleBotCheckRoleCommand,    rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "profile",      HandleBotProfileCommand,      rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "resources",    HandleBotResourcesCommand,    rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "strategy",     HandleBotStrategyCommand,     rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "brain",        HandleBotBrainCommand,        rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "perf", HandleBotPerfCommand, rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "worldstats",   HandleBotWorldStatsCommand,   rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "encounter",    HandleBotEncounterCommand,    rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "dialogue",     HandleBotDialogueCommand,     rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "learnspec",    HandleBotLearnSpecCommand,    rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "itemfit",      HandleBotItemFitCommand,      rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "follow",       HandleBotFollowCommand,       rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "stay",         HandleBotStayCommand,         rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "stopattack",   HandleBotStopAttackCommand,   rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "farm",         HandleBotFarmCommand,         rbac::RBAC_PERM_COMMAND_DEBUG, Console::No },
            { "farmstop",     HandleBotFarmStopCommand,     rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "inventory",    HandleBotInventoryCommand,    rbac::RBAC_PERM_COMMAND_DEBUG, Console::No },
            { "cleanbags",    HandleBotCleanBagsCommand,    rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "kill",         HandleBotKillCommand,         rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "suspend",      HandleBotSuspendCommand,      rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "resume",       HandleBotResumeCommand,       rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "joinbg",       HandleBotJoinBGCommand,       rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "joinlfg",      HandleBotJoinLfgCommand,      rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "manaspells",   HandleBotManaSpellsCommand,   rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "roster",       HandleBotRosterCommand,       rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "quickfill",    HandleBotQuickFillCommand,    rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "invitebot",    HandleBotInviteRoleCommand,   rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "botlist",      HandleBotListCommand,         rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "idle",         HandleBotIdleCommand,         rbac::RBAC_PERM_COMMAND_DEBUG, Console::No },
            { "why",          HandleBotWhyCommand,          rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "craftorder",   HandleBotCraftOrderCommand,   rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "recipecoverage", HandleBotRecipeCoverageCommand, rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "guildroster",  HandleBotGuildRosterCommand,  rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "formation",    HandleBotFormationCommand,    rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "geartrainer",  HandleBotGearTrainerCommand,  rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "professiontrainer", HandleBotProfessionTrainerCommand, rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "reroll",      HandleBotRerollCommand,        rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "profstats",   HandleBotProfStatsCommand,     rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "economy",      HandleBotEconomyCommand,      rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "movement",     HandleBotMovementCommand,     rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "pathtest",     HandleBotPathTestCommand,     rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "dangertest",   HandleBotDangerTestCommand,   rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "dangernote",   HandleBotDangerNoteCommand,   rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "talenttest",   HandleBotTalentTestCommand,   rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "train", HandleTrainingCommand, rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes },
            { "autodungeon",  HandleBotAutoDungeonCommand,  rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes }
        };

        static ChatCommandTable commandTable =
        {
            { "botcmd", botcmdCommandTable },
            { "fixbotgear", HandleFixBotGear, rbac::RBAC_PERM_COMMAND_DEBUG, Console::Yes }
        };

        return commandTable;
    }

    static bool HandleBotPerfCommand(ChatHandler* handler, Tail args)
    {
        std::string action(args);
        if (action == "reset") CoaBotPerf::Reset();
        else if (action == "dump")
            handler->SendSysMessage(CoaBotPerf::RequestDump() ? "CoaBotPerf dump queued" : "CoaBotPerf disabled or dump pending");
        else if (!action.empty() && action != "status") return false;
        handler->SendSysMessage(CoaBotPerf::Status());
        return true;
    }

    static bool HandleTrainingCommand(ChatHandler* handler, Tail args)
    {
        CoaTraining::Command(handler, std::string(args));
        return true;
    }

    static bool HandleFixBotGear(ChatHandler* handler, Tail args)
    {
        BotGear::Command(handler, std::string(args));
        return true;
    }

    // What bots would sell and why (plan only): see BotEconomy.h.
    static bool HandleBotEconomyCommand(ChatHandler* handler, Tail args)
    {
        BotEconomy::HandleCommand(handler, std::string(args));
        return true;
    }

    static bool HandleBotSpawnCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        sBotMgr->SpawnBot(charLowGuid, handler);
        return true;
    }

    // Creates brand new bot characters on the fly (see BotSpawnRandom.cpp), instead of only
    // being able to spawn existing hand-made test characters. Omit count to use the
    // configured CoaBots.RandomSpawn.DefaultCount; always clamped to
    // CoaBots.RandomSpawn.MaxCount regardless of what's asked for.
    static bool HandleBotSpawnRandomCommand(ChatHandler* handler, Optional<uint32> count)
    {
        if (!sBotMgr->BotsEnabled())
        {
            if (handler)
                handler->SendSysMessage("BotMgr: companions are switched off (CoaBots.Enable = 0).");
            return true;
        }
        BotSpawn::SpawnRandomBots(count.value_or(0), handler);
        return true;
    }

    // Population batch: random levels (mostly 1-10), professions, bags, food/water, and
    // level-bracketed gear -- see BotSpawnRandom.h/.cpp's SpawnLeveledBots.
    // `.botcmd spawnleveled <count> [level] [alliance|horde|any]`: level 0 or left out keeps the rolled levels.
    static bool HandleBotSpawnLeveledCommand(ChatHandler* handler, uint32 count, Optional<uint8> level, Optional<std::string> faction)
    {
        if (!sBotMgr->BotsEnabled())
        {
            if (handler)
                handler->SendSysMessage("BotMgr: companions are switched off (CoaBots.Enable = 0).");
            return true;
        }
        int8 team = -1;
        if (faction)
        {
            std::string f = *faction;
            std::transform(f.begin(), f.end(), f.begin(), [](unsigned char c) { return char(std::tolower(c)); });
            if (f == "alliance" || f == "a")
                team = TEAM_ALLIANCE;
            else if (f == "horde" || f == "h")
                team = TEAM_HORDE;
            else if (f != "any" && f != "both")
            {
                if (handler)
                    handler->SendSysMessage("Usage: .botcmd spawnleveled <count> [level] [alliance|horde|any]");
                return true;
            }
        }
        BotSpawn::SpawnLeveledBots(count, level.value_or(0), team, handler);
        return true;
    }

    // Debugging population: one bot per custom class (21 total), same race and level, logged in
    // synchronously -- see BotSpawnRandom.h/.cpp's SpawnClassFleet. `.botcmd spawnfleet 1 1` for
    // 21 Human level-1 bots.
    static bool HandleBotSpawnFleetCommand(ChatHandler* handler, uint8 race, uint8 level)
    {
        if (!sBotMgr->BotsEnabled())
        {
            if (handler)
                handler->SendSysMessage("BotMgr: companions are switched off (CoaBots.Enable = 0).");
            return true;
        }
        BotSpawn::SpawnClassFleet(race, level, handler);
        return true;
    }

    static bool HandleBotSpawnCustomCommand(ChatHandler* handler, uint32 count, uint8 level, Optional<uint8> classId, Optional<uint32> specId, Optional<std::string> archetypeId)
    {
        if (!sBotMgr->BotsEnabled())
        {
            if (handler)
                handler->SendSysMessage("BotMgr: companions are switched off (CoaBots.Enable = 0).");
            return true;
        }
        BotSpawn::SpawnCustomBots(count, level, classId.value_or(0), specId.value_or(0), archetypeId.value_or(""), handler);
        return true;
    }

    // Debug/testing entry point: makes an online bot solo-join a real Battleground queue
    // (see BotBattlegroundFill.h) -- there's no other way to exercise that path or the
    // BotBattlegroundFill auto-fill hook it triggers without a real client driving a
    // battlemaster NPC's gossip menu.
    static bool HandleBotJoinBGCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, uint32 bgTypeId)
    {
        if (!sBotMgr->BotsEnabled())
        {
            if (handler)
                handler->SendSysMessage("BotMgr: companions are switched off (CoaBots.Enable = 0).");
            return true;
        }
        Player* bot = sBotMgr->FindBotPlayer(charLowGuid);
        if (!bot)
        {
            if (handler)
                handler->PSendSysMessage("BotMgr: no online bot with guid {}.", charLowGuid);
            return true;
        }
        BotBGFill::JoinBotToBattlegroundQueue(bot, bgTypeId, handler);
        return true;
    }

    // The dungeon roster the bot's group works through on its map: bosses and objectives in clear order, what is done, the events of the map.
    static bool HandleBotRosterCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        Player* bot = sBotMgr->FindBotPlayer(charLowGuid);
        if (!bot || !bot->GetMap())
        {
            handler->PSendSysMessage("BotMgr: no online bot with guid {}.", charLowGuid);
            return true;
        }
        Map* map = bot->GetMap();
        handler->PSendSysMessage("ROSTER map {} difficulty {}: {}", map->GetId(), uint32(map->GetDifficulty()), DungeonRoster::Describe(map, bot));
        std::string events;
        for (DungeonEvent const& ev : DungeonEventRegistry::AllEvents())
            if (ev.mapId == map->GetId())
                events += Acore::StringFormat("[{} #{} {} steps{}] ", ev.name, ev.id, ev.steps.size(), ev.activation == EventActivation::Conditional ? " cond" : "");
        handler->PSendSysMessage("EVENTS: {}", events.empty() ? "none" : events);
        // What the map's script and the surroundings look like right now: the first thing to read when a group stands still.
        if (InstanceMap* instanceMap = map->ToInstanceMap())
            if (InstanceScript* inst = instanceMap->GetInstanceScript())
            {
                std::string states, data;
                for (uint32 i = 0; i < 12; ++i)
                    states += Acore::StringFormat("{}:{} ", i, uint32(inst->GetBossState(i)));
                for (uint32 i = 0; i < 64; ++i)
                    if (uint32 v = inst->GetData(i))
                        data += Acore::StringFormat("{}={} ", i, v);
                handler->PSendSysMessage("STATE bosses {}| data {}", states, data.empty() ? "none" : data);
            }
        std::list<Unit*> units;
        {
            Acore::AnyUnitInObjectRangeCheck check(bot, 70.0f);
            Acore::UnitListSearcher<Acore::AnyUnitInObjectRangeCheck> searcher(bot, units, check);
            Cell::VisitObjects(bot, searcher, 70.0f);
        }
        std::list<Creature*> around;
        for (Unit* u : units)
            if (Creature* creature = u->ToCreature())
                around.push_back(creature);
        around.sort([&](Creature* a, Creature* b) { return bot->GetExactDist(a) < bot->GetExactDist(b); });
        std::string census;
        uint32 shown = 0;
        for (Creature* c : around)
        {
            if (!c || shown >= 22)
                break;
            census += Acore::StringFormat("[{} {} {:.0f}yd{}{} f{:x} h{}] ", c->GetEntry(), c->GetName(), bot->GetExactDist(c), c->IsAlive() ? "" : " dead",
                c->IsInCombat() ? " cmb" : "", c->GetUInt32Value(UNIT_FIELD_FLAGS), c->IsHostileTo(bot) ? 1 : 0);
            ++shown;
        }
        handler->PSendSysMessage("NEAR {}", census.empty() ? "none" : census);
        return true;
    }

    // Lists the spells of an online bot that the combat layer treats as mana restoration.
    static bool HandleBotManaSpellsCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        Player* bot = sBotMgr->FindBotPlayer(charLowGuid);
        if (!bot)
        {
            handler->PSendSysMessage("BotMgr: no online bot with guid {}.", charLowGuid);
            return true;
        }
        std::string line;
        for (uint32 id : BotAI::CombatUtility::ListManaRestoreSpells(bot))
        {
            SpellInfo const* info = sSpellMgr->GetSpellInfo(id);
            line += Acore::StringFormat(" {}({})", id, info ? info->SpellName[0] : "?");
        }
        handler->PSendSysMessage("MANASPELLS class {} power {}: {}", uint32(bot->getClass()), uint32(bot->getPowerType()), line.empty() ? " none" : line);
        return true;
    }

    // Debug/testing entry point: makes an online bot solo-join the real Dungeon Finder queue
    // (LFGMgr::JoinLfg -- the exact same call HandleLfgJoinOpcode itself makes for a real
    // client), which naturally triggers BotLfgFill's auto-fill hook (PLAYERHOOK_CAN_JOIN_LFG
    // fires from inside JoinLfg itself) the same way a real player's own queue click would.
    // roleBit: 2=Tank, 4=Healer, 8=Damage (lfg::PLAYER_ROLE_*).
    static bool HandleBotJoinLfgCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid,
        uint32 dungeonId, uint8 roleBit)
    {
        if (!sBotMgr->BotsEnabled())
        {
            if (handler)
                handler->SendSysMessage("BotMgr: companions are switched off (CoaBots.Enable = 0).");
            return true;
        }
        Player* bot = sBotMgr->FindBotPlayer(charLowGuid);
        if (!bot)
        {
            if (handler)
                handler->PSendSysMessage("BotMgr: no online bot with guid {}.", charLowGuid);
            return true;
        }
        lfg::LfgDungeonSet dungeons;
        dungeons.insert(dungeonId);
        lfg::LfgLockMap const locks = sLFGMgr->GetLockedDungeons(bot->GetGUID());
        auto lockItr = locks.find(dungeonId);
        lfg::LfgQueuePolicy policy;
        sScriptMgr->OnResolveLfgQueuePolicy(bot->GetGUID(), policy);
        sLFGMgr->JoinLfg(bot, roleBit, dungeons, "");
        if (handler)
            handler->PSendSysMessage("BotMgr: lfg state before {} after {}; lock status of dungeon {}: {}; queue mode {}; deserter aura {}; in group {}; options {}.",
                0, uint32(sLFGMgr->GetState(bot->GetGUID())), dungeonId, lockItr == locks.end() ? -1 : int32(lockItr->second), uint32(policy.compositionMode),
                bot->HasAura(lfg::LFG_SPELL_DUNGEON_DESERTER), bot->GetGroup() != nullptr, uint32(sLFGMgr->GetOptions()));
        BotLfgFill::WatchForProposal(bot);
        if (handler)
            handler->PSendSysMessage("BotMgr: bot '{}' asked to join LFG for dungeon {} as role {}.",
                bot->GetName(), dungeonId, roleBit);
        return true;
    }

    static bool HandleBotAcceptInviteCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        if (!sBotMgr->BotsEnabled())
        {
            if (handler)
                handler->SendSysMessage("BotMgr: companions are switched off (CoaBots.Enable = 0).");
            return true;
        }
        sBotMgr->AcceptInvite(charLowGuid, handler);
        return true;
    }

    // Debug/testing entry point for BotMgr::QuickFillGroup -- charLowGuid here is the
    // *commanding* player (real character or bot, resolved the same way ListAuras/HasSpells
    // resolve "any online player by low guid"), not a bot to act on.
    static bool HandleBotQuickFillCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        if (!sBotMgr->BotsEnabled())
        {
            if (handler)
                handler->SendSysMessage("BotMgr: companions are switched off (CoaBots.Enable = 0).");
            return true;
        }
        Player* commander = ObjectAccessor::FindPlayer(ObjectGuid::Create<HighGuid::Player>(charLowGuid));
        if (!commander)
        {
            if (handler)
                handler->PSendSysMessage("BotMgr: no online player with guid {} found.", charLowGuid);
            return true;
        }
        sBotMgr->QuickFillGroup(commander, handler);
        return true;
    }

    // `.botcmd botlist <player guid> [page] [role]`: what the addon's Browse tab would receive.
    static bool HandleBotListCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, Optional<uint32> page, Optional<std::string> role)
    {
        if (!sBotMgr->BotsEnabled())
        {
            if (handler)
                handler->SendSysMessage("BotMgr: companions are switched off (CoaBots.Enable = 0).");
            return true;
        }
        Player* commander = ObjectAccessor::FindPlayer(ObjectGuid::Create<HighGuid::Player>(charLowGuid));
        if (!commander)
        {
            handler->PSendSysMessage("BotMgr: no online player with guid {} found.", charLowGuid);
            return true;
        }
        BotMgr::BotListQuery query;
        query.page = page.value_or(0);
        if (role && *role == "tank")
            query.role = int32(BotRole::Tank);
        else if (role && *role == "healer")
            query.role = int32(BotRole::Healer);
        else if (role && *role == "dps")
            query.role = int32(BotRole::Dps);
        for (std::string const& line : sBotMgr->GetBotList(commander, query))
            handler->SendSysMessage(line);
        return true;
    }

    // `.botcmd idle [yards]`: every bot within `yards` (default 60, 5-500) of the GM, nearest
    // first, with what has it right now -- its group, standing order, open-world activity, how
    // long it has stood still and the idle watchdog's strikes. `.botcmd why <name>` explains one.
    static bool HandleBotIdleCommand(ChatHandler* handler, Optional<float> yards)
    {
        Player* gm = handler ? handler->GetPlayer() : nullptr;
        if (!gm)
        {
            if (handler)
                handler->SendSysMessage("BotMgr: .botcmd idle lists bots around you, so it needs an in-game character.");
            return true;
        }
        float radius = std::clamp(yards.value_or(60.0f), 5.0f, 500.0f);

        std::vector<std::pair<float, Player*>> nearby;
        for (auto const& [guid, player] : ObjectAccessor::GetPlayers())
        {
            if (!player || player == gm || !player->IsInWorld() || !player->GetSession() ||
                player->GetMapId() != gm->GetMapId() || player->GetInstanceId() != gm->GetInstanceId())
                continue;
            if (!BotMgr::IsBotAccountId(player->GetSession()->GetAccountId()))
                continue;
            float dist = gm->GetDistance(player);
            if (dist <= radius)
                nearby.emplace_back(dist, player);
        }
        std::sort(nearby.begin(), nearby.end(), [](auto const& lhs, auto const& rhs) { return lhs.first < rhs.first; });

        handler->PSendSysMessage("BotMgr: {} bot(s) within {:.0f} yd.", nearby.size(), radius);
        uint32 shown = 0;
        for (auto const& [dist, bot] : nearby)
        {
            if (++shown > 40)
            {
                handler->PSendSysMessage("  ... {} more; use a smaller radius.", nearby.size() - 40);
                break;
            }
            handler->PSendSysMessage("  {} (guid {}, lvl {}, {:.0f} yd): {}", bot->GetName(), bot->GetGUID().GetCounter(),
                uint32(bot->GetLevel()), dist, BotAI::IdleSummary(bot));
        }
        return true;
    }

    // `.botcmd why <bot name>`: why that bot is doing what it is doing (or nothing).
    static bool HandleBotWhyCommand(ChatHandler* handler, std::string name)
    {
        if (!handler)
            return true;
        if (!normalizePlayerName(name))
        {
            handler->SendSysMessage("BotMgr: usage: .botcmd why <bot name>");
            return true;
        }
        Player* bot = ObjectAccessor::FindPlayerByName(name, false);
        if (!bot || !bot->GetSession() || !BotMgr::IsBotAccountId(bot->GetSession()->GetAccountId()))
        {
            handler->PSendSysMessage("BotMgr: no online bot named {}.", name);
            return true;
        }
        for (std::string const& line : BotAI::ExplainIdle(bot))
            handler->SendSysMessage(line);
        return true;
    }

    // `.botcmd invitebot <player guid> <tank|healer|dps>`: what the addon's "Invite" button does for that player.
    static bool HandleBotInviteRoleCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, std::string role)
    {
        if (!sBotMgr->BotsEnabled())
        {
            if (handler)
                handler->SendSysMessage("BotMgr: companions are switched off (CoaBots.Enable = 0).");
            return true;
        }
        Player* commander = ObjectAccessor::FindPlayer(ObjectGuid::Create<HighGuid::Player>(charLowGuid));
        if (!commander)
        {
            handler->PSendSysMessage("BotMgr: no online player with guid {} found.", charLowGuid);
            return true;
        }
        BotRole parsed = BotRole::Dps;
        if (role == "tank")
            parsed = BotRole::Tank;
        else if (role == "healer")
            parsed = BotRole::Healer;
        else if (role != "dps")
        {
            handler->SendSysMessage("Usage: .botcmd invitebot <player guid> <tank|healer|dps>");
            return true;
        }
        sBotMgr->InviteBotForRole(commander, parsed, handler);
        return true;
    }

    // One-off bootstrap: tops up empty gear slots on one online bot (charLowGuid given) or
    // every currently online bot (omitted) with a modest ilvl-200 baseline -- see
    // BotMgr::GearUpBot for why (freshly spawnrandom'd bots start with almost no gear and
    // fail dungeon average-item-level gates like Halls of Stone heroic's 180).
    static bool HandleBotGearTrainerCommand(ChatHandler* handler, Optional<ObjectGuid::LowType> charLowGuid)
    {
        if (charLowGuid)
        {
            Player* bot = sBotMgr->FindBotPlayer(*charLowGuid);
            if (!bot)
            {
                if (handler)
                    handler->PSendSysMessage("BotMgr: no online bot with guid {}.", *charLowGuid);
                return true;
            }
            if (bot->IsInCombat() || bot->GetTradeData() || bot->IsBeingTeleported())
            {
                handler->SendSysMessage("Bot gear: this bot is busy; try again when idle.");
                return true;
            }
            sBotMgr->GearUpBot(bot, handler);
            return true;
        }

        BotGear::Command(handler, "");
        return true;
    }

    // Same one-off-bootstrap shape as geartrainer, but for professions -- backfills this
    // project's original hand-made test characters (and anything else that predates
    // ApplyFreshBotSetup), which have zero profession skills since they never went through it.
    static bool HandleBotProfessionTrainerCommand(ChatHandler* handler, Optional<ObjectGuid::LowType> charLowGuid)
    {
        if (charLowGuid)
        {
            Player* bot = sBotMgr->FindBotPlayer(*charLowGuid);
            if (!bot)
            {
                if (handler)
                    handler->PSendSysMessage("BotMgr: no online bot with guid {}.", *charLowGuid);
                return true;
            }
            BotSpawn::GrantAllProfessions(bot, bot->GetLevel());
            if (handler)
                handler->PSendSysMessage("BotMgr: granted all professions to '{}'.", bot->GetName());
            return true;
        }

        std::vector<Player*> bots = sBotMgr->GetOnlineBots();
        for (Player* bot : bots)
            BotSpawn::GrantAllProfessions(bot, bot->GetLevel());
        if (handler)
            handler->PSendSysMessage("BotMgr: profession-trainer pass done for {} online bot(s).", uint32(bots.size()));
        return true;
    }

    // `.botcmd reroll professions all` -- assign a guid-stable two-primary set to every
    // online bot-account bot that is not marked manual (SETPROF or professiontrainer).
    // `.botcmd reroll professions <name>` -- same for one bot, including a manual one.
    // Player-account alts are never touched.
    static bool HandleBotRerollCommand(ChatHandler* handler, Tail args)
    {
        std::string text(args);
        std::istringstream in(text);
        std::string kind;
        std::string who;
        in >> kind >> who;
        if (kind != "professions" || who.empty())
        {
            if (handler)
                handler->SendSysMessage("BotMgr: usage: .botcmd reroll professions all   or   .botcmd reroll professions <bot name>");
            return true;
        }

        auto applyOne = [](Player* bot, bool force) -> char const*
        {
            return BotProgression::AssignVariedProfessions(bot, force);
        };

        if (who == "all")
        {
            uint32 ok = 0;
            uint32 skippedManual = 0;
            uint32 skippedBusy = 0;
            uint32 failed = 0;
            for (Player* bot : sBotMgr->GetOnlineBots())
            {
                if (!bot)
                    continue;
                char const* token = applyOne(bot, false);
                if (token && std::string(token) == "ok")
                    ++ok;
                else if (token && std::string(token) == "manual")
                    ++skippedManual;
                else if (token && (std::string(token) == "combat" || std::string(token) == "trade" ||
                    std::string(token) == "dead" || std::string(token) == "teleport"))
                    ++skippedBusy;
                else
                    ++failed;
            }
            if (handler)
                handler->PSendSysMessage("BotMgr: rerolled professions for {} bot(s) ({} manual skipped, {} busy skipped, {} failed).",
                    ok, skippedManual, skippedBusy, failed);
            return true;
        }

        if (!normalizePlayerName(who))
        {
            if (handler)
                handler->SendSysMessage("BotMgr: usage: .botcmd reroll professions all   or   .botcmd reroll professions <bot name>");
            return true;
        }
        Player* bot = ObjectAccessor::FindPlayerByName(who, false);
        if (!bot || !bot->GetSession() || !BotMgr::IsBotAccountId(bot->GetSession()->GetAccountId()))
        {
            if (handler)
                handler->PSendSysMessage("BotMgr: no online bot named {}.", who);
            return true;
        }
        char const* token = applyOne(bot, true);
        if (handler)
        {
            if (token && std::string(token) == "ok")
                handler->PSendSysMessage("BotMgr: rerolled professions for '{}'.", bot->GetName());
            else
                handler->PSendSysMessage("BotMgr: could not reroll professions for '{}' ({}).", bot->GetName(), token ? token : "invalid");
        }
        return true;
    }

    // `.botcmd profstats`: how many online bot-account bots know each profession, plus
    // pairing counts and how many still have the old all-profession set.
    static bool HandleBotProfStatsCommand(ChatHandler* handler)
    {
        if (!handler)
            return true;
        std::vector<std::string> lines;
        BotProgression::AppendProfessionStats(lines);
        for (std::string const& line : lines)
            handler->SendSysMessage(line);
        return true;
    }

    // Debug/testing entry point for BotMgr::CraftOrder -- charLowGuid is the requester (any
    // online player, bot or real), same resolution style as quickfill above.
    static bool HandleBotCraftOrderCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid,
        uint32 itemEntry, Optional<uint32> count)
    {
        sBotMgr->CraftOrder(charLowGuid, itemEntry, count.value_or(1), handler);
        return true;
    }

    // Debug/testing entry point for BotMgr::DumpRecipeCoverage -- see its own header comment
    // for why this exists (the realm's spell_dbc SQL export can't be trusted to answer "does any
    // bot actually know a real crafting recipe").
    static bool HandleBotRecipeCoverageCommand(ChatHandler* handler)
    {
        sBotMgr->DumpRecipeCoverage(handler);
        return true;
    }

    // Debug/testing entry point for BotMgr::GetGuildRosterInfo -- prints what the addon's
    // GUILDROSTER query would receive, without needing a real client round-trip.
    static bool HandleBotGuildRosterCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        Player* commander = ObjectAccessor::FindPlayer(ObjectGuid::Create<HighGuid::Player>(charLowGuid));
        if (!commander)
        {
            if (handler)
                handler->PSendSysMessage("BotMgr: no online player with guid {} found.", charLowGuid);
            return true;
        }
        std::vector<std::string> lines = sBotMgr->GetGuildRosterInfo(commander);
        if (handler)
        {
            if (lines.empty())
                handler->PSendSysMessage("BotMgr: no online guild-mate bots found for '{}'.", commander->GetName());
            for (std::string const& line : lines)
                handler->PSendSysMessage("BotMgr: {}", line);
        }
        return true;
    }

    static bool HandleBotAcceptGuildInviteCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        sBotMgr->AcceptGuildInvite(charLowGuid, handler);
        return true;
    }

    static bool HandleBotInviteCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, std::string targetName)
    {
        sBotMgr->Invite(charLowGuid, targetName, handler);
        return true;
    }

    static bool HandleBotGuildInviteCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, std::string targetName)
    {
        sBotMgr->GuildInvite(charLowGuid, targetName, handler);
        return true;
    }

    static bool HandleBotGuildCreateCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, std::string guildName)
    {
        sBotMgr->GuildCreate(charLowGuid, guildName, handler);
        return true;
    }

    static bool HandleBotGuildGatherCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, uint32 itemEntry, Optional<uint32> count)
    {
        sBotMgr->GuildGather(charLowGuid, itemEntry, count.value_or(1), handler);
        return true;
    }

    // `.botcmd orderstatus`: every active and queued guild gather order with what its bot is doing,
    // how far it is from its spot, its gathering skill, bag space, guild-bank room and idle time.
    static bool HandleBotOrderStatusCommand(ChatHandler* handler)
    {
        sBotMgr->DescribeGatherOrders(handler);
        return true;
    }

    static bool HandleBotGuildDepositCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, uint32 itemEntry, Optional<uint32> count)
    {
        sBotMgr->GuildDepositItem(charLowGuid, itemEntry, count.value_or(0), handler);
        return true;
    }

    static bool HandleBotGuildWithdrawCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, uint32 itemEntry, Optional<uint32> count)
    {
        sBotMgr->GuildWithdrawItem(charLowGuid, itemEntry, count.value_or(1), handler);
        return true;
    }

    static bool HandleBotGuildDepositGoldCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, uint32 copper)
    {
        sBotMgr->GuildDepositMoney(charLowGuid, copper, handler);
        return true;
    }

    static bool HandleBotGuildWithdrawGoldCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, uint32 copper)
    {
        sBotMgr->GuildWithdrawMoney(charLowGuid, copper, handler);
        return true;
    }

    // Logs every online bot out; nothing is deleted (see BotMgr::DespawnAllBots).
    static bool HandleBotDespawnAllCommand(ChatHandler* handler)
    {
        uint32 n = sBotMgr->DespawnAllBots();
        handler->PSendSysMessage("BotMgr: {} bot(s) logged out; no bot character was deleted.", n);
        return true;
    }

    // Queues all offline bots to log in gradually (see BotMgr::QueueAllBotsForAutoLogin).
    static bool HandleBotLoginAllCommand(ChatHandler* handler, Optional<uint32> count)
    {
        if (!sBotMgr->BotsEnabled())
        {
            if (handler)
                handler->SendSysMessage("BotMgr: companions are switched off (CoaBots.Enable = 0).");
            return true;
        }
        uint32 queued = sBotMgr->QueueAllBotsForAutoLogin(count.value_or(0));
        if (handler)
            handler->PSendSysMessage("BotMgr: queued {} offline bot(s) for login.", queued);
        return true;
    }

    // Stops queued spawns; bots that already exist are left alone (see BotSpawn::CancelPendingSpawns).
    static bool HandleBotSpawnCancelCommand(ChatHandler* handler)
    {
        uint32 n = BotSpawn::CancelPendingSpawns();
        handler->PSendSysMessage("BotMgr: cancelled {} queued bot spawn(s).", n);
        return true;
    }

    static bool HandleBotDespawnCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        sBotMgr->DespawnBot(charLowGuid, handler);
        return true;
    }

    // Despawns every online bot and permanently deletes every bot character (see
    // BotMgr::PurgeAllBots) -- for clearing out an old population (e.g. one spawned before the
    // spawnrandom gear-up fix) before respawning a fresh one. Does not create replacement bots
    // itself; follow up with spawnrandom/spawnleveled.
    static bool HandleBotPurgeAllCommand(ChatHandler* handler)
    {
        sBotMgr->PurgeAllBots(handler);
        return true;
    }

    static bool HandleBotPurgeCustomRacesCommand(ChatHandler* handler)
    {
        sBotMgr->PurgeCustomRaceBots(handler);
        return true;
    }

    static bool HandleBotListAurasCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        sBotMgr->ListAuras(charLowGuid, handler);
        return true;
    }

    static bool HandleBotRunChatCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, Tail command)
    {
        sBotMgr->RunChatCommand(charLowGuid, std::string(command), handler);
        return true;
    }

    static bool HandleBotHasSpellsCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, Tail spellIdList)
    {
        std::vector<uint32> spellIds;
        std::string text(spellIdList);
        std::istringstream stream(text);
        uint32 spellId;
        while (stream >> spellId)
            spellIds.push_back(spellId);

        sBotMgr->HasSpells(charLowGuid, spellIds, handler);
        return true;
    }

    static bool HandleBotAttackCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, Optional<float> range)
    {
        sBotMgr->AttackNearestHostile(charLowGuid, range.value_or(0.0f), handler);
        return true;
    }

    static bool HandleBotSetRoleCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, std::string roleName)
    {
        sBotMgr->SetRole(charLowGuid, roleName, handler);
        return true;
    }

    static bool HandleBotCheckRoleCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        sBotMgr->CheckRole(charLowGuid, handler);
        return true;
    }

    // What the open-world layer is doing with this bot and why: goal, task, quest, objective,
    // progress, phase, area, crowd, reserved target, movement request, failure memory, route.
    static bool HandleBotBrainCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        Player* bot = sBotMgr->FindBotPlayer(charLowGuid);
        if (!bot)
        {
            if (handler)
                handler->PSendSysMessage("BotMgr: no online bot with guid {}.", charLowGuid);
            return true;
        }
        WorldBrain::Describe(bot, handler);
        return true;
    }

    // Which picks of the bot's talent build the talent budget refuses, and why.
    static bool HandleBotTalentTestCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        Player* bot = sBotMgr->FindBotPlayer(charLowGuid);
        if (!bot)
        {
            if (handler)
                handler->PSendSysMessage("BotMgr: no online bot with guid {}.", charLowGuid);
            return true;
        }
        if (handler)
            handler->PSendSysMessage("{}", BotTalentBuilds::DescribeBuildPicks(bot));
        return true;
    }

    // Navigation-mesh query from the bot's own position to a point: path type, point count, where the path really ends.
    static bool HandleBotPathTestCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, float x, float y, float z)
    {
        Player* bot = sBotMgr->FindBotPlayer(charLowGuid);
        if (!bot)
        {
            if (handler)
                handler->PSendSysMessage("BotMgr: no online bot with guid {}.", charLowGuid);
            return true;
        }
        for (bool force : { false, true })
        {
            PathGenerator path(bot);
            bool const ok = path.CalculatePath(x, y, z, force);
            auto const& pts = path.GetPath();
            G3D::Vector3 const end = path.GetActualEndPosition();
            if (handler)
                handler->PSendSysMessage("pathtest force={} ok={} type={} points={} length={:.0f} actualEnd=({:.0f}, {:.0f}, {:.0f}) from ({:.0f}, {:.0f}, {:.0f}) to ({:.0f}, {:.0f}, {:.0f})",
                    force, ok, uint32(path.GetPathType()), pts.size(), path.getPathLength(), end.x, end.y, end.z,
                    bot->GetPositionX(), bot->GetPositionY(), bot->GetPositionZ(), x, y, z);
        }
        return true;
    }

    // The danger map around a bot and the route it would take to a point: `.botcmd dangertest <guid> <x> <y>`.
    static bool HandleBotDangerTestCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, float x, float y)
    {
        Player* bot = sBotMgr->FindBotPlayer(charLowGuid);
        if (!bot)
        {
            if (handler)
                handler->PSendSysMessage("BotMgr: no online bot with guid {}.", charLowGuid);
            return true;
        }
        uint8 const level = bot->GetLevel();
        uint8 const team = uint8(bot->GetTeamId());
        handler->PSendSysMessage("{}", DangerMap::Summary());
        handler->PSendSysMessage("risk here {:.1f}, at the goal {:.1f} (level {}, team {})", DangerMap::Risk(bot->GetMapId(), bot->GetPositionX(), bot->GetPositionY(), level, team),
            DangerMap::Risk(bot->GetMapId(), x, y, level, team), uint32(level), uint32(team));
        std::vector<DangerMap::Waypoint> route = DangerMap::Plan(bot->GetMapId(), bot->GetPositionX(), bot->GetPositionY(), x, y, level, team);
        std::string line;
        for (int i = 0; i <= 10; ++i)
        {
            float t = float(i) / 10.0f;
            line += Acore::StringFormat(" {:.0f}", DangerMap::Risk(bot->GetMapId(), bot->GetPositionX() + (x - bot->GetPositionX()) * t, bot->GetPositionY() + (y - bot->GetPositionY()) * t, level, team));
        }
        handler->PSendSysMessage("risk along the straight line, every tenth:{}", line);
        handler->PSendSysMessage("route: {} waypoint(s)", route.size());
        for (DangerMap::Waypoint const& w : route)
            handler->PSendSysMessage("  ({:.0f}, {:.0f}) risk {:.1f}", w.x, w.y, DangerMap::Risk(bot->GetMapId(), w.x, w.y, level, team));
        return true;
    }

    // Marks a spot as one where bots died (test aid): `.botcmd dangernote <map> <x> <y> <times>`.
    static bool HandleBotDangerNoteCommand(ChatHandler* handler, uint32 mapId, float x, float y, uint32 times)
    {
        for (uint32 i = 0; i < std::min<uint32>(times, 10); ++i)
            DangerMap::NoteDeath(mapId, x, y);
        handler->PSendSysMessage("noted {} death(s) at map {} ({:.0f}, {:.0f})", std::min<uint32>(times, 10), mapId, x, y);
        return true;
    }

    static bool HandleBotMovementCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        Player* bot = sBotMgr->FindBotPlayer(charLowGuid);
        if (!bot)
        {
            if (handler)
                handler->PSendSysMessage("BotMgr: no online bot with guid {}.", charLowGuid);
            return true;
        }
        if (handler)
        {
            handler->PSendSysMessage("{}", BotMovement::Describe(bot));
            handler->PSendSysMessage("{}", BotMovement::DescribeHistory(bot));
        }
        return true;
    }

    // Population-wide counters of the open-world layer (quests, tasks, movement, reservations).
    static bool HandleBotWorldStatsCommand(ChatHandler* handler)
    {
        WorldBrain::DescribeGlobal(handler);
        return true;
    }

    static bool HandleBotProfileCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        Player* bot = sBotMgr->FindBotPlayer(charLowGuid);
        if (!bot)
        {
            if (handler)
                handler->PSendSysMessage("BotMgr: no online bot with guid {}.", charLowGuid);
            return true;
        }
        BotAI::ReportProfile(bot, handler);
        return true;
    }

    static bool HandleBotResourcesCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, Optional<uint32> spellId)
    {
        Player* bot = sBotMgr->FindBotPlayer(charLowGuid);
        if (!bot)
        {
            if (handler)
                handler->PSendSysMessage("BotMgr: no online bot with guid {}.", charLowGuid);
            return true;
        }
        if (spellId)
            BotAI::ReportSpellResources(bot, *spellId, handler);
        else
            BotAI::ReportResources(bot, handler);
        return true;
    }

    static bool HandleBotStrategyCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        Player* bot = sBotMgr->FindBotPlayer(charLowGuid);
        if (!bot)
        {
            if (handler)
                handler->PSendSysMessage("BotMgr: no online bot with guid {}.", charLowGuid);
            return true;
        }
        BotAI::ReportStrategy(bot, handler);
        return true;
    }

    // Read-only: score items for a bot, split into the kit-weapon part and the total.
    static bool HandleBotItemFitCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, Tail itemList)
    {
        Player* bot = sBotMgr->FindBotPlayer(charLowGuid);
        if (!bot)
        {
            handler->PSendSysMessage("itemfit: bot {} is not online.", charLowGuid);
            return true;
        }
        std::istringstream stream{std::string(itemList)};
        uint32 entry;
        BotRole const role = BotAI::GetRole(bot->GetGUID());
        while (stream >> entry)
        {
            ItemTemplate const* proto = sObjectMgr->GetItemTemplate(entry);
            if (!proto)
            {
                handler->PSendSysMessage("itemfit: item {} unknown.", entry);
                continue;
            }
            handler->PSendSysMessage("itemfit: item={} class={} sub={} inv={} kitFit={:.0f} total={:.0f}", entry, proto->Class,
                proto->SubClass, proto->InventoryType, BotAI::WeaponKitFit(bot, proto), BotAI::ScoreItemForBot(bot, proto, role));
        }
        return true;
    }

    static bool HandleBotLearnSpecCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, uint32 specId)
    {
        sBotMgr->LearnSpecialization(charLowGuid, specId, handler);
        return true;
    }

    // Debug/testing entry points for the manual movement commands the bot-control addon
    // drives via docs/addon-protocol.md's FOLLOW/STAY/STOPATTACK verbs -- no console/RA
    // equivalent existed to exercise BotAI::SetManualCommand/StopAttack without a real client
    // addon, same reasoning as .botcmd setrole/checkrole for the role system.
    static bool HandleBotFollowCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        BotAI::SetManualCommand(ObjectGuid::Create<HighGuid::Player>(charLowGuid), BotManualCommand::Follow);
        if (handler)
            handler->PSendSysMessage("BotMgr: guid {} set to manual command Follow.", charLowGuid);
        return true;
    }

    static bool HandleBotStayCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        BotAI::SetManualCommand(ObjectGuid::Create<HighGuid::Player>(charLowGuid), BotManualCommand::Stay);
        if (handler)
            handler->PSendSysMessage("BotMgr: guid {} set to manual command Stay.", charLowGuid);
        return true;
    }

    static bool HandleBotStopAttackCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        BotAI::StopAttack(ObjectGuid::Create<HighGuid::Player>(charLowGuid));
        if (handler)
            handler->PSendSysMessage("BotMgr: guid {} attack stopped, manual command reset.", charLowGuid);
        return true;
    }

    // Farm mode: the bot keeps killing the creature type the commanding player has selected,
    // within `radius` yards (default 40, clamped 10-100) of where the bot stands now, until
    // `.botcmd farmstop` (or Follow/Stay/stopattack, a map change, relog or despawn). In-game
    // only -- the target is read from the player's selection, like the addon's PULL verb.
    static bool HandleBotFarmCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid, Optional<float> radius)
    {
        Player* commander = handler->GetPlayer();
        if (!commander)
        {
            handler->SendSysMessage("BotMgr: .botcmd farm needs an in-game player with a creature selected.");
            return true;
        }

        Player* bot = sBotMgr->FindBotPlayer(charLowGuid);
        if (!bot)
        {
            handler->PSendSysMessage("BotMgr: no online bot with guid {}.", charLowGuid);
            return true;
        }

        Unit* selected = commander->GetSelectedUnit();
        Creature* creature = selected ? selected->ToCreature() : nullptr;
        if (!creature)
        {
            handler->SendSysMessage("BotMgr: select the creature to farm first (a creature, not a player).");
            return true;
        }

        if (creature->GetMap() != bot->GetMap())
        {
            handler->PSendSysMessage("BotMgr: bot '{}' is not on the same map as '{}'.", bot->GetName(), creature->GetName());
            return true;
        }

        float wanted = radius.value_or(40.0f);
        if (!BotAI::StartFarm(bot, creature->GetEntry(), wanted))
        {
            handler->PSendSysMessage("BotMgr: bot '{}' could not start farming.", bot->GetName());
            return true;
        }

        uint32 entry = 0, mapId = 0;
        float actualRadius = wanted;
        BotAI::GetFarm(bot->GetGUID(), entry, actualRadius, mapId);
        handler->PSendSysMessage("BotMgr: bot '{}' now farms '{}' (entry {}) within {:.0f} yards of its current spot. Stop with .botcmd farmstop {}.",
            bot->GetName(), creature->GetName(), entry, actualRadius, charLowGuid);
        return true;
    }

    static bool HandleBotFarmStopCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        BotAI::StopFarm(ObjectGuid::Create<HighGuid::Player>(charLowGuid));
        if (handler)
            handler->PSendSysMessage("BotMgr: guid {} farm mode stopped.", charLowGuid);
        return true;
    }

    // `.botcmd cleanbags [all|name]`: one-time bag cleanup for online bots. Sells to a
    // vendor within 80 yards if there is one; otherwise destroys leftover greys and stale
    // quest items. Equips or grants larger bags. `all` is every online bot; a name is one.
    static bool HandleBotCleanBagsCommand(ChatHandler* handler, Tail args)
    {
        if (!handler)
            return true;

        std::string raw(args);
        while (!raw.empty() && raw.front() == ' ')
            raw.erase(raw.begin());
        while (!raw.empty() && raw.back() == ' ')
            raw.pop_back();
        if (raw.empty())
        {
            handler->SendSysMessage("Usage: .botcmd cleanbags [all|name]");
            return true;
        }

        auto runOne = [&](Player* bot) -> BotMaintenance::BagCleanupResult
        {
            BotMaintenance::BagCleanupResult result = BotMaintenance::CleanBagsAround(
                bot, true, true, 80.0f, handler->GetPlayer());
            handler->PSendSysMessage("BotMgr: {} -- {} (sold {}, destroyed {}, bag upgrades {}).",
                bot->GetName(), BotMaintenance::DescribeBags(bot), result.stacksSold,
                result.stacksDestroyed, result.bagsEquipped + result.bagsBought + result.bagsGranted);
            return result;
        };

        if (raw == "all" || raw == "ALL")
        {
            uint32 bots = 0, sold = 0, destroyed = 0, bagUps = 0;
            for (Player* bot : sBotMgr->GetOnlineBots())
            {
                if (!bot || !bot->IsInWorld())
                    continue;
                BotMaintenance::BagCleanupResult const result = runOne(bot);
                ++bots;
                sold += result.stacksSold;
                destroyed += result.stacksDestroyed;
                bagUps += result.bagsEquipped + result.bagsBought + result.bagsGranted;
            }
            if (!bots)
                handler->SendSysMessage("BotMgr: no online bots to clean.");
            else
                handler->PSendSysMessage("BotMgr: cleaned {} bot(s): sold {} stack(s), destroyed {}, bag upgrades {}.",
                    bots, sold, destroyed, bagUps);
            return true;
        }

        if (!normalizePlayerName(raw))
        {
            handler->SendSysMessage("Usage: .botcmd cleanbags [all|name]");
            return true;
        }
        Player* bot = ObjectAccessor::FindPlayerByName(raw, false);
        if (!bot || !bot->GetSession() || !BotMgr::IsBotAccountId(bot->GetSession()->GetAccountId()))
        {
            handler->PSendSysMessage("BotMgr: no online bot named {}.", raw);
            return true;
        }
        runOne(bot);
        return true;
    }

    // `.botcmd inventory <guid|all>`: grouped bots sell junk to a vendor within 20 yards.
    // `all` is every online bot in the commanding player's group. In-game only (Console::No).
    // Never destroys items in the field -- see BotAI::SweepInventory.
    static bool HandleBotInventoryCommand(ChatHandler* handler, Tail args)
    {
        Player* commander = handler->GetPlayer();
        if (!commander)
        {
            handler->SendSysMessage("BotMgr: .botcmd inventory needs an in-game player.");
            return true;
        }

        std::string raw(args);
        while (!raw.empty() && raw.front() == ' ')
            raw.erase(raw.begin());
        while (!raw.empty() && raw.back() == ' ')
            raw.pop_back();
        if (raw.empty())
        {
            handler->SendSysMessage("Usage: .botcmd inventory <guid|all>");
            return true;
        }

        auto runOne = [&](Player* bot)
        {
            BotAI::InventorySweepResult const result = BotAI::SweepInventory(bot, true, false);
            handler->SendSysMessage(BotAI::DescribeInventorySweep(bot, result));
            return result;
        };

        if (raw == "all" || raw == "ALL")
        {
            Group* group = commander->GetGroup();
            if (!group)
            {
                handler->SendSysMessage("BotMgr: you are not in a group.");
                return true;
            }

            uint32 bots = 0, sold = 0, destroyed = 0, copper = 0;
            for (GroupReference* ref = group->GetFirstMember(); ref; ref = ref->next())
            {
                Player* member = ref->GetSource();
                if (!member || member == commander || !sBotMgr->FindBotPlayer(member->GetGUID().GetCounter()))
                    continue;
                BotAI::InventorySweepResult const result = runOne(member);
                ++bots;
                sold += result.stacksSold;
                destroyed += result.stacksDestroyed;
                copper += result.copperEarned;
            }
            if (!bots)
                handler->SendSysMessage("BotMgr: no online bots are in your group.");
            else if (bots > 1)
                handler->PSendSysMessage("BotMgr: {} bot(s) sold {} stack(s) for {}g {}s {}c and destroyed {} stack(s).",
                    bots, sold, copper / 10000, (copper / 100) % 100, copper % 100, destroyed);
            return true;
        }

        char* end = nullptr;
        unsigned long const guid = std::strtoul(raw.c_str(), &end, 10);
        if (!guid || (end && *end))
        {
            handler->SendSysMessage("Usage: .botcmd inventory <guid|all>");
            return true;
        }

        Player* bot = sBotMgr->FindBotPlayer(ObjectGuid::LowType(guid));
        if (!bot)
        {
            handler->PSendSysMessage("BotMgr: no online bot with guid {}.", guid);
            return true;
        }
        runOne(bot);
        return true;
    }

    static bool HandleBotKillCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        sBotMgr->Kill(charLowGuid, handler);
        return true;
    }

    static bool HandleBotFormationCommand(ChatHandler* handler, std::string const& formationName)
    {
        Player* player = handler->GetPlayer();
        if (!player)
        {
            handler->SendSysMessage("This command can only be used in-game.");
            return true;
        }

        Group* group = player->GetGroup();
        if (!group)
        {
            handler->SendSysMessage("You are not in a group.");
            return true;
        }

        if (group->GetLeaderGUID() != player->GetGUID())
        {
            handler->SendSysMessage("Only the group leader can set formation.");
            return true;
        }

        BotGroupFormation formation = ParseFormation(formationName);
        sBotMgr->SetGroupFormation(player->GetGUID(), formation);
        handler->PSendSysMessage("Bot formation set to: {}", FormationToString(formation));

        for (GroupReference* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
        {
            Player* member = itr->GetSource();
            if (member && member != player && sBotMgr->FindBotPlayer(member->GetGUID().GetCounter()))
            {
                if (member->GetMotionMaster()->GetCurrentMovementGeneratorType() == FOLLOW_MOTION_TYPE)
                {
                    BotMovement::Follow(member, MoveOwner::Travel, player, BotAI::ComputeFollowDistance(member), BotAI::ComputeFollowAngle(member));
                }
            }
        }

        return true;
    }

    static bool HandleBotAutoDungeonCommand(ChatHandler* handler, std::string const& stateStr)
    {
        Player* player = handler->GetPlayer();
        if (!player)
        {
            handler->SendSysMessage("Command only available in-game.");
            return true;
        }

        Group* group = player->GetGroup();
        if (!group)
        {
            handler->SendSysMessage("You are not in a group.");
            return true;
        }

        if (group->GetLeaderGUID() != player->GetGUID())
        {
            handler->SendSysMessage("Only the group leader can toggle auto-dungeon mode.");
            return true;
        }

        bool enable = (stateStr == "on" || stateStr == "1" || stateStr == "true" || stateStr == "enable");
        sBotMgr->SetAutoDungeonMode(player->GetGUID(), enable);
        handler->PSendSysMessage("Auto-dungeon mode: {}", enable ? "ENABLED" : "DISABLED");

        if (!enable)
        {
            for (GroupReference* itr = group->GetFirstMember(); itr != nullptr; itr = itr->next())
            {
                Player* member = itr->GetSource();
                if (member && member != player && sBotMgr->FindBotPlayer(member->GetGUID().GetCounter()))
                {
                    BotMovement::Follow(member, MoveOwner::Travel, player, BotAI::ComputeFollowDistance(member), BotAI::ComputeFollowAngle(member));
                }
            }
        }

        return true;
    }

    // Lets any external tool that spawns a character through .botcmd spawnbot (reusing this
    // module's chassis for convenience, not because it wants an autonomous bot) immediately
    // opt that guid out of BotAI's own combat AI, closing the race window between "character
    // finishes logging in" and "the caller gets around to taking manual control of it" --
    // see BotAI::SetSuspended's doc comment for why this matters (AscensionClassTester hit a
    // real crash from exactly this gap).
    static bool HandleBotSuspendCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        BotAI::SetSuspended(ObjectGuid::Create<HighGuid::Player>(charLowGuid), true);
        if (handler)
            handler->PSendSysMessage("BotMgr: guid {} BotAI suspended.", charLowGuid);
        return true;
    }

    static bool HandleBotResumeCommand(ChatHandler* handler, ObjectGuid::LowType charLowGuid)
    {
        BotAI::SetSuspended(ObjectGuid::Create<HighGuid::Player>(charLowGuid), false);
        if (handler)
            handler->PSendSysMessage("BotMgr: guid {} BotAI resumed.", charLowGuid);
        return true;
    }

    static bool HandleBotEncounterCommand(ChatHandler* handler, Tail args)
    {
        std::string text(args);
        std::istringstream iss(text);
        std::string subcmd;
        iss >> subcmd;

        if (subcmd.empty() || subcmd == "stats" || subcmd == "status")
        {
            if (handler)
                handler->PSendSysMessage("{}", WorldEncounterDirector::DescribeStats());
            return true;
        }

        if (subcmd == "list")
        {
            if (handler)
                handler->PSendSysMessage("{}", WorldEncounterDirector::DescribeActiveList());
            return true;
        }

        if (subcmd == "debug")
        {
            std::string toggle;
            iss >> toggle;
            bool enable = (toggle == "1" || toggle == "on" || toggle == "true" ||
                          (toggle.empty() && !WorldEncounterDirector::IsDebugLogging()));
            WorldEncounterDirector::SetDebugLogging(enable);
            if (handler)
                handler->PSendSysMessage("DynamicEncounters: debug logging {}.", enable ? "ON" : "OFF");
            return true;
        }

        if (subcmd == "cooldown")
        {
            std::string action;
            std::string playerToken;
            iss >> action >> playerToken;
            ObjectGuid playerGuid;
            if (!playerToken.empty())
            {
                uint32 guidLow = static_cast<uint32>(std::strtoul(playerToken.c_str(), nullptr, 10));
                if (guidLow != 0)
                    playerGuid = ObjectGuid::Create<HighGuid::Player>(guidLow);
                else if (Player* p = ObjectAccessor::FindPlayerByName(playerToken))
                    playerGuid = p->GetGUID();
            }
            WorldEncounterDirector::ResetCooldowns(playerGuid);
            if (handler)
                handler->SendSysMessage("DynamicEncounters: cooldowns reset.");
            return true;
        }

        if (subcmd == "validate")
        {
            uint32 guidLow = 0;
            iss >> guidLow;
            ObjectGuid botGuid;
            if (guidLow != 0)
                botGuid = ObjectGuid::Create<HighGuid::Player>(guidLow);
            else if (handler && handler->getSelectedPlayer())
                botGuid = handler->getSelectedPlayer()->GetGUID();

            if (botGuid.IsEmpty())
            {
                if (handler)
                    handler->SendSysMessage("Usage: .botcmd encounter validate <botGuidLow>");
                return true;
            }
            std::string summary;
            bool ok = WorldEncounterDirector::ValidateEncounterCleanup(botGuid, summary);
            if (handler)
                handler->PSendSysMessage("Bot {} cleanup validation: {} ({})", botGuid.GetCounter(), ok ? "PASS" : "FAIL", summary);
            return true;
        }

        if (subcmd == "reload")
        {
            WorldEncounterDirector::LoadConfig();
            if (handler)
                handler->SendSysMessage("DynamicEncounters: configuration reloaded.");
            return true;
        }

        if (subcmd == "bot")
        {
            uint32 guidLow = 0;
            iss >> guidLow;
            ObjectGuid botGuid;
            if (guidLow != 0)
                botGuid = ObjectGuid::Create<HighGuid::Player>(guidLow);
            else if (handler && handler->getSelectedPlayer())
                botGuid = handler->getSelectedPlayer()->GetGUID();

            if (botGuid.IsEmpty())
            {
                if (handler)
                    handler->SendSysMessage("Usage: .botcmd encounter bot <botGuidLow>");
                return true;
            }
            if (handler)
                handler->PSendSysMessage("Bot {}: {}", botGuid.GetCounter(), WorldEncounterDirector::DescribeBot(botGuid));
            return true;
        }

        if (subcmd == "memory" || subcmd == "bounty" || subcmd == "nemesis")
        {
            uint32 guidLow = 0;
            iss >> guidLow;
            ObjectGuid playerGuid;
            if (guidLow != 0)
                playerGuid = ObjectGuid::Create<HighGuid::Player>(guidLow);
            else if (handler && handler->getSelectedPlayer())
                playerGuid = handler->getSelectedPlayer()->GetGUID();
            else if (handler && handler->GetPlayer())
                playerGuid = handler->GetPlayer()->GetGUID();

            if (playerGuid.IsEmpty())
            {
                if (handler)
                    handler->SendSysMessage("Usage: .botcmd encounter memory [playerGuidLow]");
                return true;
            }
            if (handler)
                handler->PSendSysMessage("{}", WorldEncounterDirector::DescribeBountyAndNemesis(playerGuid));
            return true;
        }

        if (subcmd == "stop")
        {
            std::string targetToken;
            iss >> targetToken;
            if (targetToken == "all" || targetToken.empty())
            {
                uint32 stopped = WorldEncounterDirector::StopAllEncounters();
                if (handler)
                    handler->PSendSysMessage("DynamicEncounters: stopped {} active encounter(s).", stopped);
                return true;
            }

            uint64 id = std::strtoull(targetToken.c_str(), nullptr, 10);
            std::string msg;
            WorldEncounterDirector::StopEncounter(id, msg);
            if (handler)
                handler->PSendSysMessage("{}", msg);
            return true;
        }

        if (subcmd == "start")
        {
            std::string typeToken;
            std::string playerToken;
            iss >> typeToken >> playerToken;
            EncounterType type = ParseEncounterType(typeToken);
            if (type == EncounterType::None)
            {
                if (handler)
                    handler->SendSysMessage("Usage: .botcmd encounter start <assassin|watcher|skirmish|ambush|bounty|nemesis|duel|caravan|deserter|hunter_prey|rival_party|rare_hunter|mystery> [playerNameOrGuid]");
                return true;
            }

            Player* targetPlayer = nullptr;
            if (!playerToken.empty())
            {
                uint32 guidLow = static_cast<uint32>(std::strtoul(playerToken.c_str(), nullptr, 10));
                if (guidLow != 0)
                    targetPlayer = ObjectAccessor::FindConnectedPlayer(ObjectGuid::Create<HighGuid::Player>(guidLow));
                if (!targetPlayer)
                    targetPlayer = ObjectAccessor::FindPlayerByName(playerToken);
            }
            else if (handler)
            {
                targetPlayer = handler->getSelectedPlayer();
                if (!targetPlayer)
                    targetPlayer = handler->GetPlayer();
            }

            if (!targetPlayer)
            {
                if (handler)
                    handler->SendSysMessage("DynamicEncounters: target/anchor player not found online.");
                return true;
            }

            std::string msg;
            WorldEncounterDirector::ForceStartEncounter(type, targetPlayer, msg);
            if (handler)
                handler->PSendSysMessage("{}", msg);
            return true;
        }

        if (handler)
            handler->SendSysMessage("Usage: .botcmd encounter <status|list|bot|validate|memory|start|stop|debug|cooldown|reload>");
        return true;
    }

    static bool HandleBotDialogueCommand(ChatHandler* handler, Tail args)
    {
        std::string text(args);
        std::istringstream iss(text);
        std::string subcmd;
        iss >> subcmd;

        if (subcmd.empty() || subcmd == "help" || subcmd == "status")
        {
            if (handler)
            {
                handler->PSendSysMessage("BotDialogue: pools active beats={}, debug={}",
                    sBotDialogueMgr.GetPool().BeatCount(),
                    sBotDialogueMgr.IsDebugLogging() ? "ON" : "OFF");
                handler->SendSysMessage("Usage: .botcmd dialogue <reload|debug on/off|say <beat>|status>");
            }
            return true;
        }

        if (subcmd == "reload")
        {
            sBotDialogueMgr.LoadAllData();
            if (handler)
                handler->PSendSysMessage("BotDialogue: reloaded data pools. Total active beats: {}",
                    sBotDialogueMgr.GetPool().BeatCount());
            return true;
        }

        if (subcmd == "debug")
        {
            std::string toggle;
            iss >> toggle;
            bool enable = (toggle == "1" || toggle == "on" || toggle == "true");
            sBotDialogueMgr.SetDebugLogging(enable);
            if (handler)
                handler->PSendSysMessage("BotDialogue: debug logging {}", enable ? "ENABLED" : "DISABLED");
            return true;
        }

        if (subcmd == "say")
        {
            std::string beatStr;
            iss >> beatStr;
            DialogueBeat beat = DialogueUtils::StringToBeat(beatStr);
            if (beat == DialogueBeat::None)
            {
                if (handler)
                    handler->PSendSysMessage("BotDialogue: unknown beat '{}'", beatStr);
                return true;
            }

            Player* speaker = nullptr;
            if (handler)
                speaker = handler->getSelectedPlayer();
            if (!speaker && handler)
                speaker = handler->GetPlayer();

            if (!speaker)
            {
                if (handler)
                    handler->SendSysMessage("BotDialogue: select a bot or player first.");
                return true;
            }

            DialogueContext ctx;
            ctx.speaker = speaker;
            ctx.channel = DialogueChannel::Say;
            ctx.priority = DialoguePriority::High;

            bool ok = sBotDialogueMgr.Emit(beat, ctx, GameTime::GetGameTimeMS().count());
            if (handler)
                handler->PSendSysMessage("BotDialogue: emit beat '{}' -> {}", beatStr, ok ? "SUCCESS" : "SUPPRESSED");
            return true;
        }

        if (handler)
            handler->SendSysMessage("Usage: .botcmd dialogue <reload|debug on/off|say <beat>|status>");
        return true;
    }
};

void AddSC_botcmd_commandscript()
{
    new botcmd_commandscript();
}
