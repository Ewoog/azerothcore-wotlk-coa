/*
 * Copyright (C) 2016+ AzerothCore <www.azerothcore.org>, released under GNU AGPL v3 license:
 * https://github.com/azerothcore/azerothcore-wotlk/blob/master/LICENSE-AGPL3
 */

#include "AscensionFreepick.h"
#include "DBCStores.h"
#include "ObjectMgr.h"
#include "Player.h"
#include "PlayerScript.h"
#include "ScriptMgr.h"
#include "Trainer.h"
#include "WorldSession.h"

namespace
{
constexpr uint32 CLASSIC_CLASS_BOOK_TRAINER = 900100;
constexpr uint32 REBORN_SPELL_OFFSET = 1100000;
constexpr uint8 TEACHING_PASSES = 8;

bool IsClassicClass(uint8 classId)
{
    return (classId >= CLASS_WARRIOR && classId <= CLASS_WARLOCK) || classId == CLASS_DRUID;
}

bool IsTalent(uint32 spellId)
{
    uint32 const stockId = spellId >= REBORN_SPELL_OFFSET ? spellId - REBORN_SPELL_OFFSET : spellId;
    return GetTalentSpellPos(stockId) || GetTalentSpellPos(spellId);
}

Trainer::Trainer const* ClassicClassBook()
{
    auto const& trainers = sObjectMgr->GetTrainers();
    auto const book = trainers.find(CLASSIC_CLASS_BOOK_TRAINER);
    return book == trainers.end() ? nullptr : &book->second;
}

void TeachStartingSpells(Player* player, Trainer::Trainer const& book)
{
    for (uint8 pass = 0; pass < TEACHING_PASSES; ++pass)
    {
        bool learned = false;
        for (Trainer::Spell const& spell : book.GetSpells())
        {
            if (spell.ReqLevel > 1 || IsTalent(spell.SpellId) || !book.CanTeachSpell(player, &spell))
                continue;

            if (spell.IsCastable())
                player->CastSpell(player, spell.SpellId, true);
            else
                player->learnSpell(spell.SpellId);
            learned = true;
        }

        if (!learned)
            return;
    }
}
}

class AscensionClassicClassBook final : public PlayerScript
{
public:
    AscensionClassicClassBook() : PlayerScript("AscensionClassicClassBook", { PLAYERHOOK_ON_FIRST_LOGIN }) { }

    void OnPlayerFirstLogin(Player* player) override
    {
        if (!player->GetSession() || player->GetSession()->IsBot() || !IsClassicClass(player->getClass())
            || AscensionFreepick::ReadRealm().WarcraftReborn)
            return;

        if (Trainer::Trainer const* book = ClassicClassBook())
            TeachStartingSpells(player, *book);
    }
};

void AddSC_AscensionClassicClassBook()
{
    new AscensionClassicClassBook();
}
