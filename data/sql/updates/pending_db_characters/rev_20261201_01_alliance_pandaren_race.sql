-- The CoA Custom Races pack makes race 20 the Horde Pandaren and adds race 29 as the Alliance Pandaren with
-- the same models. Earlier Pandaren characters were Alliance race 20.
UPDATE `characters` SET `race` = 29 WHERE `race` = 20;
