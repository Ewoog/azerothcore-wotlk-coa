/* Copyright (C) 2016+ AzerothCore, GNU AGPL v3. */

#ifndef ASCENSION_HERO_CLASSES_H
#define ASCENSION_HERO_CLASSES_H

#include "AscensionCustomClassData.h"
#include "DataMap.h"
#include "GameTime.h"
#include "Player.h"
#include "SharedDefines.h"
#include <array>
#include <cstdint>
#include <vector>

namespace AscensionHeroClasses
{
inline constexpr std::uint8_t SHARED_SPELL_CLASS_LIMIT = 4;

using ClassSpellIndex = std::array<std::vector<std::uint32_t>, MAX_CLASSES>;

inline ClassSpellIndex BuildClassSpellIndex()
{
    ClassSpellIndex index;
    for (AscensionCompatData::ClassSpell const& spell : AscensionCompatData::ClassSpells)
    {
        std::uint8_t sharing = 0;
        for (AscensionCompatData::ClassSpell const& other : AscensionCompatData::ClassSpells)
            if (other.SpellId == spell.SpellId)
                ++sharing;

        if (sharing < SHARED_SPELL_CLASS_LIMIT && spell.ClassId < MAX_CLASSES)
            index[spell.ClassId].push_back(spell.SpellId);
    }
    return index;
}

inline ClassSpellIndex const& SignatureSpells()
{
    static ClassSpellIndex const index = BuildClassSpellIndex();
    return index;
}

inline constexpr Milliseconds LEARNED_CLASSES_REFRESH = 1s;

struct LearnedClasses : DataMap::Base
{
    std::uint32_t Mask = 0;
    Milliseconds RefreshedAt = Milliseconds::zero();
    bool Known = false;
};

inline std::uint32_t ScanLearnedClasses(Player const* player)
{
    std::uint32_t mask = 0;
    for (std::uint8_t classId = CLASS_BARBARIAN; classId <= CLASS_SPIRIT_MAGE; ++classId)
        for (std::uint32_t spellId : SignatureSpells()[classId])
            if (player->HasSpell(spellId))
            {
                mask |= 1u << classId;
                break;
            }
    return mask;
}

inline std::uint32_t LearnedClassMask(Player const* player)
{
    LearnedClasses* learned =
        const_cast<Player*>(player)->CustomData.GetDefault<LearnedClasses>("AscensionHeroLearnedClasses");
    Milliseconds const now = GameTime::GetGameTimeMS();
    if (!learned->Known || now - learned->RefreshedAt >= LEARNED_CLASSES_REFRESH || now < learned->RefreshedAt)
    {
        learned->Mask = ScanLearnedClasses(player);
        learned->RefreshedAt = now;
        learned->Known = true;
    }
    return learned->Mask;
}

inline bool PlaysLearnedClass(Player const* player, std::uint8_t classId)
{
    return (LearnedClassMask(player) & (1u << classId)) != 0;
}
}

inline bool PlaysClass(Unit const* unit, std::uint8_t classId)
{
    return unit && unit->PlaysClass(classId);
}

inline bool PlaysAscensionClass(Player const* player)
{
    if (!player)
        return false;

    std::uint8_t const actual = player->getClass();
    if (IsAscensionClass(actual))
        return true;

    if (actual != CLASS_HERO)
        return false;

    return AscensionHeroClasses::LearnedClassMask(player) != 0;
}

#endif
