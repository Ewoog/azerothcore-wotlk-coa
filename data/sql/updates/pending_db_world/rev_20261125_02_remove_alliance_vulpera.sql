-- Alliance Vulpera (race 21) are withdrawn: the client draws male race 21 bodies without skin.
DELETE FROM `coa_custom_race` WHERE `Race` = 21;
DELETE FROM `chrraces_dbc` WHERE `ID` = 21;
DELETE FROM `playercreateinfo` WHERE `race` = 21;
DELETE FROM `player_race_stats` WHERE `Race` = 21;
DELETE FROM `ascension_race_class_stats` WHERE `Race` = 21;
DELETE FROM `playercreateinfo_item` WHERE `race` = 21;
DELETE FROM `playercreateinfo_action` WHERE `race` = 21;
