/* Copyright (C) 2016+ AzerothCore, GNU AGPL v3. */

#include "AscensionHeroClasses.h"

void AddSC_AscensionHeroClasses()
{
    Unit::SetHeroClassResolver(&AscensionHeroClasses::PlaysLearnedClass);
}
