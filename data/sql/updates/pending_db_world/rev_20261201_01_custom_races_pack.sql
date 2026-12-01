-- The CoA Custom Races pack replaces the six earlier custom races: every playable race of its ChrRaces.dbc
-- plays by the rules of a stock base race (start area, stats, starter kit, action bar, quests, items and
-- reputations) and borrows the racial kit of RacialRace. Race and faction data come from the pack's
-- ChrRaces.dbc, so the earlier chrraces_dbc overrides go.
DELETE FROM `chrraces_dbc` WHERE `ID` IN (9, 12, 13, 16, 19, 20);

DELETE FROM `coa_custom_race`;
INSERT INTO `coa_custom_race` (`Race`, `BaseRace`, `RacialRace`) VALUES
(9, 2, 7),
(12, 8, 8),
(13, 1, 5),
(14, 4, 4),
(15, 3, 3),
(16, 1, 6),
(17, 6, 6),
(18, 3, 3),
(19, 2, 4),
(20, 6, 11),
(21, 5, 5),
(22, 11, 11),
(23, 2, 2),
(24, 8, 8),
(25, 8, 8),
(26, 5, 5),
(28, 8, 8),
(29, 1, 11),
(30, 3, 3),
(31, 6, 6),
(32, 1, 1),
(47, 1, 1),
(48, 3, 3),
(49, 2, 2),
(50, 4, 4),
(51, 5, 5),
(53, 6, 6),
(54, 4, 4),
(55, 5, 5),
(56, 6, 6),
(57, 2, 2),
(58, 5, 5),
(59, 4, 4),
(60, 10, 10),
(61, 4, 4),
(62, 11, 11),
(63, 10, 10),
(66, 6, 6),
(67, 7, 7),
(68, 3, 3),
(69, 6, 6),
(70, 6, 6),
(71, 4, 4),
(74, 2, 4),
(75, 4, 4),
(78, 1, 1),
(79, 1, 1),
(82, 1, 1),
(83, 2, 2),
(85, 6, 6),
(86, 4, 4),
(87, 2, 2),
(88, 8, 8),
(89, 5, 5),
(90, 5, 5),
(91, 3, 3),
(92, 10, 10),
(93, 4, 4),
(94, 7, 7),
(96, 1, 1),
(97, 4, 4),
(98, 2, 2),
(99, 4, 4),
(100, 4, 4),
(101, 5, 5),
(102, 6, 6),
(103, 1, 1),
(104, 2, 2),
(105, 2, 2),
(106, 6, 6),
(107, 4, 4),
(109, 4, 4),
(110, 4, 4),
(111, 11, 11),
(112, 6, 6),
(114, 1, 1),
(118, 4, 4),
(119, 2, 2),
(120, 8, 8),
(122, 5, 5),
(123, 1, 1),
(125, 11, 11);

DELETE FROM `playercreateinfo` WHERE `race` IN (
    9, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 28, 29, 30, 31,
    32, 47, 48, 49, 50, 51, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63, 66, 67, 68,
    69, 70, 71, 74, 75, 78, 79, 82, 83, 85, 86, 87, 88, 89, 90, 91, 92, 93, 94, 96,
    97, 98, 99, 100, 101, 102, 103, 104, 105, 106, 107, 109, 110, 111, 112, 114, 118, 119, 120, 122,
    123, 125);
INSERT INTO `playercreateinfo` (`race`, `class`, `map`, `zone`, `position_x`, `position_y`, `position_z`, `orientation`)
SELECT `custom`.`Race`, `base`.`class`, `base`.`map`, `base`.`zone`,
    `base`.`position_x`, `base`.`position_y`, `base`.`position_z`, `base`.`orientation`
FROM `coa_custom_race` AS `custom`
INNER JOIN `playercreateinfo` AS `base` ON `base`.`race` = `custom`.`BaseRace`;

DELETE FROM `player_race_stats` WHERE `Race` IN (
    9, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 28, 29, 30, 31,
    32, 47, 48, 49, 50, 51, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63, 66, 67, 68,
    69, 70, 71, 74, 75, 78, 79, 82, 83, 85, 86, 87, 88, 89, 90, 91, 92, 93, 94, 96,
    97, 98, 99, 100, 101, 102, 103, 104, 105, 106, 107, 109, 110, 111, 112, 114, 118, 119, 120, 122,
    123, 125);
INSERT INTO `player_race_stats` (`Race`, `Strength`, `Agility`, `Stamina`, `Intellect`, `Spirit`)
SELECT `custom`.`Race`, `base`.`Strength`, `base`.`Agility`, `base`.`Stamina`,
    `base`.`Intellect`, `base`.`Spirit`
FROM `coa_custom_race` AS `custom`
INNER JOIN `player_race_stats` AS `base` ON `base`.`Race` = `custom`.`BaseRace`;

DELETE FROM `ascension_race_class_stats` WHERE `Race` IN (
    9, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 28, 29, 30, 31,
    32, 47, 48, 49, 50, 51, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63, 66, 67, 68,
    69, 70, 71, 74, 75, 78, 79, 82, 83, 85, 86, 87, 88, 89, 90, 91, 92, 93, 94, 96,
    97, 98, 99, 100, 101, 102, 103, 104, 105, 106, 107, 109, 110, 111, 112, 114, 118, 119, 120, 122,
    123, 125);
INSERT INTO `ascension_race_class_stats` (`Race`, `Class`, `Level`, `Strength`, `Agility`, `Stamina`,
    `Intellect`, `Spirit`)
SELECT `custom`.`Race`, `base`.`Class`, `base`.`Level`, `base`.`Strength`, `base`.`Agility`, `base`.`Stamina`,
    `base`.`Intellect`, `base`.`Spirit`
FROM `coa_custom_race` AS `custom`
INNER JOIN `ascension_race_class_stats` AS `base` ON `base`.`Race` = `custom`.`BaseRace`;

DELETE FROM `playercreateinfo_item` WHERE `race` IN (
    9, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 28, 29, 30, 31,
    32, 47, 48, 49, 50, 51, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63, 66, 67, 68,
    69, 70, 71, 74, 75, 78, 79, 82, 83, 85, 86, 87, 88, 89, 90, 91, 92, 93, 94, 96,
    97, 98, 99, 100, 101, 102, 103, 104, 105, 106, 107, 109, 110, 111, 112, 114, 118, 119, 120, 122,
    123, 125);
INSERT INTO `playercreateinfo_item` (`race`, `class`, `itemid`, `amount`, `Note`)
SELECT `custom`.`Race`, `base`.`class`, `base`.`itemid`, `base`.`amount`, `base`.`Note`
FROM `coa_custom_race` AS `custom`
INNER JOIN `playercreateinfo_item` AS `base` ON `base`.`race` = `custom`.`BaseRace`;

DELETE FROM `playercreateinfo_action` WHERE `race` IN (
    9, 12, 13, 14, 15, 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 28, 29, 30, 31,
    32, 47, 48, 49, 50, 51, 53, 54, 55, 56, 57, 58, 59, 60, 61, 62, 63, 66, 67, 68,
    69, 70, 71, 74, 75, 78, 79, 82, 83, 85, 86, 87, 88, 89, 90, 91, 92, 93, 94, 96,
    97, 98, 99, 100, 101, 102, 103, 104, 105, 106, 107, 109, 110, 111, 112, 114, 118, 119, 120, 122,
    123, 125);
INSERT INTO `playercreateinfo_action` (`race`, `class`, `button`, `action`, `type`)
SELECT `custom`.`Race`, `base`.`class`, `base`.`button`, `base`.`action`, `base`.`type`
FROM `coa_custom_race` AS `custom`
INNER JOIN `playercreateinfo_action` AS `base` ON `base`.`race` = `custom`.`BaseRace`;
