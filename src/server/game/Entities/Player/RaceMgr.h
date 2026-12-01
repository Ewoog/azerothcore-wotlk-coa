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

#ifndef __ACORE_RACEMGR_H
#define __ACORE_RACEMGR_H

#include "DatabaseEnv.h"
#include "ObjectGuid.h"
#include "SharedDefines.h"
#include <array>
#include <map>
#include <unordered_set>

class Player;
class WorldPacket;

class RaceMgr
{
private:
    RaceMgr();
    ~RaceMgr();

public:
    static RaceMgr* instance();

    static void LoadRaces();
    static uint8 GetMaxRaces() { return _maxRaces; }
    static void SetMaxRaces(uint8 max) { _maxRaces = max; }
    static uint32 GetPlayableRaceMask() { return _playableRaceMask; }
    static uint32 GetAllianceRaceMask() { return _allianceRaceMask; }
    static uint32 GetHordeRaceMask() { return _hordeRaceMask; }
    static uint32 RaceBit(uint8 race);
    static bool IsPlayableRace(uint8 race);
    static bool IsAllianceRace(uint8 race);
    static bool IsHordeRace(uint8 race);
    static uint32 GetRuleRaceMask(uint8 race);
    static bool IsCustomRace(uint8 race);
    static uint8 GetRacialRace(uint8 race);
    static uint32 GetSkillRaceMask(uint8 race, uint32 skillId);
    static bool HasCustomDisplay(uint8 race, uint8 gender);
    static uint32 GetCustomDisplay(uint8 race, uint8 gender, uint8 skin, uint8 hairStyle);
private:
    static void LoadBaseRaces();
    static void LoadRacialSkillLines();
    static void LoadCustomDisplays();

    static constexpr std::size_t RACE_ID_LIMIT = 256;

    static std::array<uint8, RACE_ID_LIMIT> _baseRace;
    static std::array<uint8, RACE_ID_LIMIT> _racialRace;
    static std::array<uint8, RACE_ID_LIMIT> _playableTeam;
    static std::unordered_set<uint32> _racialSkillLines;
    static std::map<uint16, std::map<uint32, uint32>> _customDisplays;
    static uint8 _maxRaces; // Max playable race + 1

    static uint32 _playableRaceMask;
    static uint32 _allianceRaceMask;
    static uint32 _hordeRaceMask;
};

#define sRaceMgr RaceMgr::instance()

#endif
