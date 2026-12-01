local CUSTOM_RACES = {
    { id = 9, file = "Goblin", base = "Orc" },
    { id = 12, file = "Zandalari Troll", base = "Troll" },
    { id = 13, file = "Worgen", base = "Human" },
    { id = 15, file = "Tuskarr", base = "Dwarf" },
    { id = 16, file = "KulTiran", base = "Human" },
    { id = 17, file = "Taunka", base = "Tauren" },
    { id = 18, file = "Vrykul", base = "Dwarf" },
    { id = 19, file = "Vulpera", base = "Orc" },
    { id = 20, file = "Pandaren", base = "Tauren" },
    { id = 21, file = "Naga_", base = "Scourge" },
    { id = 22, file = "Broken", base = "Draenei" },
    { id = 23, file = "FelOrc", base = "Orc" },
    { id = 24, file = "ForestTroll", base = "Troll" },
    { id = 25, file = "IceTroll", base = "Troll" },
    { id = 26, file = "Skeleton", base = "Scourge" },
    { id = 28, file = "DrakkariTroll", base = "Troll" },
    { id = 29, file = "Pandaren_A", base = "Human" },
    { id = 30, file = "Troglodyte", base = "Dwarf" },
    { id = 32, file = "ThinHuman", base = "Human" },
    { id = 47, file = "WorgenA", base = "Human" },
    { id = 48, file = "DarkIronDwarf", base = "Dwarf" },
    { id = 49, file = "Maghar", base = "Orc" },
    { id = 50, file = "ReforgedFurbolg", base = "NightElf" },
    { id = 51, file = "GnomeUndead", base = "Scourge" },
    { id = 53, file = "Ogre", base = "Tauren" },
    { id = 54, file = "Dracthyr", base = "NightElf" },
    { id = 55, file = "Eredar", base = "Scourge" },
    { id = 56, file = "Harpy", base = "Tauren" },
    { id = 57, file = "GoblinA", base = "Orc" },
    { id = 59, file = "Voidelf", base = "NightElf" },
    { id = 60, file = "BloodElf_DH", base = "BloodElf" },
    { id = 61, file = "NightElf_DH", base = "NightElf" },
    { id = 62, file = "Lightforged", base = "Draenei" },
    { id = 63, file = "Nightborne", base = "BloodElf" },
    { id = 66, file = "HighmountainTauren", base = "Tauren" },
    { id = 67, file = "Mechagnome", base = "Gnome" },
    { id = 68, file = "Earthen", base = "Dwarf" },
    { id = 69, file = "EarthenHorde", base = "Tauren" },
    { id = 70, file = "HaranirHorde", base = "Tauren" },
    { id = 71, file = "Haranir", base = "NightElf" },
    { id = 74, file = "VulperaEsteria", base = "Orc" },
    { id = 75, file = "CentaurAlliance", base = "NightElf" },
    { id = 78, file = "Jinyu", base = "Human" },
    { id = 79, file = "Arakkoa", base = "Human" },
    { id = 82, file = "SethrakAlliance", base = "Human" },
    { id = 83, file = "GnollHorde", base = "Orc" },
    { id = 86, file = "SurekiAlliance", base = "NightElf" },
    { id = 87, file = "FacelessHorde", base = "Orc" },
    { id = 88, file = "QirajiHorde", base = "Troll" },
    { id = 89, file = "DreadlordHorde", base = "Scourge" },
    { id = 90, file = "BansheeHorde", base = "Scourge" },
    { id = 91, file = "TitanAlliance", base = "Dwarf" },
    { id = 92, file = "WretchedHorde", base = "BloodElf" },
    { id = 93, file = "FungarianAlliance", base = "NightElf" },
    { id = 94, file = "Snagtooth", base = "Gnome" },
    { id = 97, file = "SaberonHorde", base = "NightElf" },
    { id = 98, file = "DrakonidHorde", base = "Orc" },
    { id = 99, file = "DrakkinAlliance", base = "NightElf" },
    { id = 100, file = "DrakonidAlliance", base = "NightElf" },
    { id = 101, file = "VenthyrHorde", base = "Scourge" },
    { id = 102, file = "CentaurHorde", base = "Tauren" },
    { id = 103, file = "Grummle", base = "Human" },
    { id = 104, file = "SlimeGiantHorde", base = "Orc" },
    { id = 105, file = "Unshackled", base = "Orc" },
    { id = 106, file = "MantidHorde", base = "Tauren" },
    { id = 107, file = "KyrianAlliance", base = "NightElf" },
    { id = 109, file = "EtherealAlliance", base = "NightElf" },
    { id = 110, file = "SylvariAlliance", base = "NightElf" },
    { id = 111, file = "SporelingAlliance", base = "Draenei" },
    { id = 112, file = "HozenAlliance", base = "Tauren" },
    { id = 114, file = "StormforgedAlliance", base = "Human" },
    { id = 118, file = "EluneAlliance", base = "NightElf" },
    { id = 119, file = "MoargHorde", base = "Orc" },
    { id = 120, file = "NerubianHorde", base = "Troll" },
    { id = 122, file = "LichHorde", base = "Scourge" },
    { id = 123, file = "MoguAlliance", base = "Human" },
    { id = 125, file = "LostOneAlliance", base = "Draenei" },
}

local BACKGROUND_PREFIXES = { "DressUpBackground-", "transmog-background-race-" }

local baseByFile = {}
for _, race in ipairs(CUSTOM_RACES) do
    baseByFile[race.file] = baseByFile[race.file] or race.base
    baseByFile[strlower(race.file)] = baseByFile[strlower(race.file)] or strlower(race.base)
    if Enum and Enum.Race then
        Enum.Race[race.file] = Enum.Race[race.file] or race.id
    end
    if Enum and Enum.RaceFile then
        Enum.RaceFile[race.id] = Enum.RaceFile[race.id] or race.file
    end
end

local function FactionBase(lower)
    local base = UnitFactionGroup("player") == "Horde" and "Orc" or "Human"
    return lower and strlower(base) or base
end

local atlases = AtlasInfo
local stockIndex = getmetatable(atlases) and getmetatable(atlases).__index
setmetatable(atlases, { __index = function(info, key)
    if stockIndex then
        local value = type(stockIndex) == "function" and stockIndex(info, key) or
            type(stockIndex) == "table" and stockIndex[key] or nil
        if value then
            return value
        end
    end
    if type(key) ~= "string" then
        return nil
    end
    for _, prefix in ipairs(BACKGROUND_PREFIXES) do
        if strsub(key, 1, #prefix) == prefix then
            local raceFile = strsub(key, #prefix + 1)
            local lower = raceFile == strlower(raceFile)
            local base = baseByFile[raceFile] or FactionBase(lower)
            return rawget(info, prefix .. base)
        end
    end
    return nil
end })

local stockDressUpTexturePath = DressUpTexturePath
if stockDressUpTexturePath then
    function DressUpTexturePath(fileName, atlas)
        fileName = fileName or select(2, UnitRace("player"))
        return stockDressUpTexturePath(fileName and baseByFile[fileName] or fileName, atlas)
    end
end
