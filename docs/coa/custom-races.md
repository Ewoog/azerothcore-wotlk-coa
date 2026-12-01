# Playable custom races

The playable custom races come from the CoA Custom Races pack
([ilusixn/CustomRacesCoa](https://github.com/ilusixn/CustomRacesCoa), release `coa-custom-2.0.6`). It replaces the
six races this fork opened earlier (Goblin, Zandalari Troll, Worgen, Kul Tiran, Vulpera and Pandaren); the pack
carries those races too, under the same ids, except that Pandaren 20 is now the Horde Pandaren and Alliance
Pandaren is race 29. Vulpera 19 is hidden on the create screen; the pack's Vulpera is race 74.

The pack is installed from its own release files. Its prebuilt `worldserver.exe`, its `patch-T.MPQ` and its
`patch-ZG.MPQ` are never installed: they come from an older CoA data set and would replace this fork's core,
talents and spells.

## Server

`RaceMgr` accepts race ids up to 255. Race masks stay 32 bits, so a race above 32 has no bit of its own:
`RaceMgr::GetRuleRaceMask` returns its base race's bit, and races up to 32 keep their own bit as well.
Playable and side checks read a per-race table built from `ChrRaces.dbc` (`RaceMgr::IsPlayableRace`,
`IsAllianceRace`, `IsHordeRace`). A playable race above 32 without a `coa_custom_race` row logs an error at
startup, because every race-restricted quest, item and skill would refuse it.

`rev_20261201_01_custom_races_pack.sql` lists every playable pack race in `coa_custom_race` with its base race (the
stock race whose start area it shares in the pack) and its racial race, drops the old `chrraces_dbc` overrides so
the pack's `ChrRaces.dbc` decides sides and factions, and copies the base race's `playercreateinfo` start,
`player_race_stats`, `ascension_race_class_stats`, starter items and action bars. The six earlier races keep their
racial kits; every other race uses its base race's kit until the pack's own racials are ported.

`rev_20261201_01_alliance_pandaren_race.sql` moves existing Pandaren characters from race 20 to race 29 so they
stay Alliance.

Helms show on every race again: the pack ships helm models for its playable races.

Murloc (races 30 and 31) has no dressable player body. `coa_custom_race_display` gives it a creature look in game,
chosen by hair style * 32 + skin colour, then by skin colour (`RaceMgr::GetCustomDisplay`), and the character screen
lists only its weapons. The looks come from the pack core's `custom_race_display`.

Classic classes (1 to 9 and 11) have no CoA starting kit. On a CoA realm they learn the level-1 spells of the pack's
vanilla class book (trainer 900100) on their first login, and the Book of Ascension creatures teach the rest of it.

Companion bots need `CoACustomRaces.Enable = 1` and `CoACustomRaces.BotsEnable = 1` in `mod_coa_playerbots.conf`.

## DBCs

`tools/merge_custom_race_dbcs.py` merges the pack's DBCs into this fork's current ones, one folder against another:

```powershell
python tools/merge_custom_race_dbcs.py --ours <current dbc folder> --pack <pack dbc folder> --out <output folder>
```

Run it twice: with the server's `Data\dbc` and the pack's `files\dbc` for the server, and with the client's
effective DBCs (extracted from the current archives) and the pack archives' DBCs for the client.

- Race presentation tables (`ChrRaces`, `CharBaseInfo`, `CharSections`, hair, facial hair, name generation,
  create-screen cameras and details) take the pack's rows.
- Display, model, sound and item display tables keep this fork's rows and gain the pack's new rows.
- `CharStartOutfit` keeps this fork's rows, gains the pack's new rows, and gives every custom race its base race's
  outfit for any class and sex it lacks. `CharBaseInfo` gives every custom race its base race's classes.
- Every other table keeps this fork's rows only, which shields `Talent`, `Spell` and the rest from the pack's older
  copies.

`merge-report.json` lists each table's policy, detected string fields and row counts. The client output goes into
one archive that loads after every pack archive.

## Pack art outside the merged tables

The pack's `patch-T.MPQ` and `patch-ZG.MPQ` stay out of the client, but some of their files exist nowhere else:
the original custom races' create-screen icons (`Interface\Icons\CoA_Race_*`), the Murloc player skins and
textures, Fel Orc, Skeleton and Naga player models, and the Undead Gnome textures. Those files, and only those, go
into `patch-ZZZZZZZX.MPQ`, which shares no file with any other archive.
