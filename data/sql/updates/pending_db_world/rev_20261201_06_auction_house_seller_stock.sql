-- Auction house seller: twice the listings (500 per house) and trade goods as the larger share of the stock.
UPDATE `mod_auctionhousebot` SET
  `minitems` = 500, `maxitems` = 500,
  `percentgreytradegoods` = 0, `percentwhitetradegoods` = 50, `percentgreentradegoods` = 12,
  `percentbluetradegoods` = 9, `percentpurpletradegoods` = 1, `percentorangetradegoods` = 0, `percentyellowtradegoods` = 0,
  `percentgreyitems` = 0, `percentwhiteitems` = 4, `percentgreenitems` = 18,
  `percentblueitems` = 4, `percentpurpleitems` = 2, `percentorangeitems` = 0, `percentyellowitems` = 0
WHERE `auctionhouse` IN (2, 6, 7);
