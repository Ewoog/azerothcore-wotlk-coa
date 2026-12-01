-- Auction house seller: 2000 listings per house (twice the live 1000) and trade goods as the larger share of the stock.
UPDATE `mod_auctionhousebot` SET
  `minitems` = 2000, `maxitems` = 2000,
  `percentgreytradegoods` = 0, `percentwhitetradegoods` = 50, `percentgreentradegoods` = 12,
  `percentbluetradegoods` = 9, `percentpurpletradegoods` = 1, `percentorangetradegoods` = 0, `percentyellowtradegoods` = 0,
  `percentgreyitems` = 0, `percentwhiteitems` = 4, `percentgreenitems` = 18,
  `percentblueitems` = 4, `percentpurpleitems` = 2, `percentorangeitems` = 0, `percentyellowitems` = 0
WHERE `auctionhouse` IN (2, 6, 7);
