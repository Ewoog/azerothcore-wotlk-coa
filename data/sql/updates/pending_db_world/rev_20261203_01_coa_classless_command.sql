DELETE FROM `command` WHERE `name` = 'classless';
INSERT INTO `command` (`name`, `security`, `help`) VALUES
('classless', 0, 'Syntax: .classless [on|off]. On a realm with CoA.ClasslessHero, choose whether character creation offers the classless Hero or the Conquest of Azeroth classes after you log out. Without an argument it switches between them.');
