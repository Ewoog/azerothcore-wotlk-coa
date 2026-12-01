/*
 * This file is part of the AzerothCore Project. See AUTHORS file for Copyright information
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful, but WITHOUT
 * ANY WARRANTY; without even the implied warranty of MERCHANTABILITY or
 * FITNESS FOR A PARTICULAR PURPOSE. See the GNU General Public License for
 * more details.
 *
 * You should have received a copy of the GNU General Public License along
 * with this program. If not, see <http://www.gnu.org/licenses/>.
 */

#include "RaceMgr.h"
#include "AccountMgr.h"
#include "DatabaseEnv.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "Util.h"
#include "WorldPacket.h"
#include "WorldSession.h"

uint8  RaceMgr::_maxRaces = 0;

uint32 RaceMgr::_playableRaceMask = 0;
uint32 RaceMgr::_allianceRaceMask = 0;
uint32 RaceMgr::_hordeRaceMask = 0;

std::array<uint8, RaceMgr::RACE_ID_LIMIT> RaceMgr::_baseRace = {};
std::array<uint8, RaceMgr::RACE_ID_LIMIT> RaceMgr::_racialRace = {};
std::array<uint8, RaceMgr::RACE_ID_LIMIT> RaceMgr::_playableTeam = {};
std::unordered_set<uint32> RaceMgr::_racialSkillLines;
std::map<uint16, std::map<uint32, uint32>> RaceMgr::_customDisplays;

RaceMgr::RaceMgr()
{
}

RaceMgr::~RaceMgr()
{
}

RaceMgr* RaceMgr::instance()
{
    static RaceMgr instance;
    return &instance;
}

void RaceMgr::LoadRaces()
{
    SetMaxRaces(0 + 1);
    _playableRaceMask = 0;
    _hordeRaceMask    = 0;
    _allianceRaceMask = 0;
    _playableTeam.fill(0);

    LoadBaseRaces();
    LoadRacialSkillLines();
    LoadCustomDisplays();

    for (auto const& raceEntry : sChrRacesStore)
    {
        if (!raceEntry)
            continue;

        uint8 alliance = raceEntry->alliance;
        uint8 raceId = raceEntry->RaceID;

        if (raceEntry->Flags & CHRRACES_FLAGS_NOT_PLAYABLE)
            continue;

        if (GetMaxRaces() <= raceId)
            SetMaxRaces(raceId + 1);

        uint32 raceBit = RaceBit(raceId);

        _playableRaceMask |= raceBit;
        _playableTeam[raceId] = alliance + 1;

        if (alliance == ALLIANCE_HORDE)
            _hordeRaceMask |= raceBit;
        else if (alliance == ALLIANCE_ALLIANCE)
            _allianceRaceMask |= raceBit;
    }
}

void RaceMgr::LoadBaseRaces()
{
    _baseRace.fill(0);
    _racialRace.fill(0);

    QueryResult result = WorldDatabase.Query("SELECT Race, BaseRace, RacialRace FROM coa_custom_race");
    if (!result)
        return;

    do
    {
        Field* fields = result->Fetch();
        uint8 race = fields[0].Get<uint8>();
        uint8 baseRace = fields[1].Get<uint8>();
        if (!race || race >= _baseRace.size() || !baseRace || baseRace >= _baseRace.size() || race == baseRace
            || !sChrRacesStore.LookupEntry(race) || !sChrRacesStore.LookupEntry(baseRace))
        {
            LOG_ERROR("sql.sql", "coa_custom_race: invalid race {} or base race {}, ignoring.", race, baseRace);
            continue;
        }

        _baseRace[race] = baseRace;

        uint8 racialRace = fields[2].Get<uint8>();
        if (racialRace && (racialRace >= _racialRace.size() || !sChrRacesStore.LookupEntry(racialRace)))
        {
            LOG_ERROR("sql.sql", "coa_custom_race: invalid racial race {} for race {}, using base race {}.", racialRace,
                race, baseRace);
            racialRace = 0;
        }

        _racialRace[race] = racialRace ? racialRace : baseRace;
    } while (result->NextRow());

    for (auto const& raceEntry : sChrRacesStore)
        if (raceEntry && raceEntry->RaceID > 32 && !(raceEntry->Flags & CHRRACES_FLAGS_NOT_PLAYABLE)
            && !_baseRace[raceEntry->RaceID])
            LOG_ERROR("sql.sql", "coa_custom_race: playable race {} is above 32 and has no base race; quests, items "
                "and skills restricted by race will refuse it.", raceEntry->RaceID);
}

void RaceMgr::LoadRacialSkillLines()
{
    _racialSkillLines.clear();

    QueryResult result = WorldDatabase.Query("SELECT SkillId FROM coa_racial_skill_line");
    if (!result)
        return;

    do
    {
        uint32 skillId = result->Fetch()[0].Get<uint16>();
        if (!sSkillLineStore.LookupEntry(skillId))
        {
            LOG_ERROR("sql.sql", "coa_racial_skill_line: skill {} does not exist, ignoring.", skillId);
            continue;
        }

        _racialSkillLines.insert(skillId);
    } while (result->NextRow());
}

void RaceMgr::LoadCustomDisplays()
{
    _customDisplays.clear();

    QueryResult result = WorldDatabase.Query("SELECT Race, Gender, LookIndex, DisplayId FROM coa_custom_race_display");
    if (!result)
        return;

    do
    {
        Field* fields = result->Fetch();
        uint8 race = fields[0].Get<uint8>();
        uint8 gender = fields[1].Get<uint8>();
        uint32 displayId = fields[3].Get<uint32>();
        if (!sChrRacesStore.LookupEntry(race) || gender > GENDER_FEMALE
            || !sCreatureDisplayInfoStore.LookupEntry(displayId))
        {
            LOG_ERROR("sql.sql", "coa_custom_race_display: invalid race {}, gender {} or display {}, ignoring.", race,
                gender, displayId);
            continue;
        }

        _customDisplays[uint16(race) << 8 | gender][fields[2].Get<uint32>()] = displayId;
    } while (result->NextRow());
}

bool RaceMgr::HasCustomDisplay(uint8 race, uint8 gender)
{
    return _customDisplays.contains(uint16(race) << 8 | gender);
}

uint32 RaceMgr::GetCustomDisplay(uint8 race, uint8 gender, uint8 skin, uint8 hairStyle)
{
    auto const looks = _customDisplays.find(uint16(race) << 8 | gender);
    if (looks == _customDisplays.end())
        return 0;

    if (auto const look = looks->second.find(uint32(hairStyle) * 32 + skin); look != looks->second.end())
        return look->second;

    if (auto const look = looks->second.find(skin); look != looks->second.end())
        return look->second;

    return std::next(looks->second.begin(), skin % looks->second.size())->second;
}

uint32 RaceMgr::RaceBit(uint8 race)
{
    return race && race <= 32 ? uint32(1) << (race - 1) : 0;
}

bool RaceMgr::IsPlayableRace(uint8 race)
{
    return _playableTeam[race] != 0;
}

bool RaceMgr::IsAllianceRace(uint8 race)
{
    return _playableTeam[race] == ALLIANCE_ALLIANCE + 1;
}

bool RaceMgr::IsHordeRace(uint8 race)
{
    return _playableTeam[race] == ALLIANCE_HORDE + 1;
}

uint32 RaceMgr::GetRuleRaceMask(uint8 race)
{
    if (!race)
        return 0;

    return RaceBit(race) | RaceBit(_baseRace[race]);
}

bool RaceMgr::IsCustomRace(uint8 race)
{
    return race && race < _baseRace.size() && _baseRace[race];
}

uint8 RaceMgr::GetRacialRace(uint8 race)
{
    return IsCustomRace(race) ? _racialRace[race] : race;
}

uint32 RaceMgr::GetSkillRaceMask(uint8 race, uint32 skillId)
{
    if (!IsCustomRace(race) || !_racialSkillLines.contains(skillId))
        return GetRuleRaceMask(race);

    return RaceBit(race) | RaceBit(_racialRace[race]);
}
