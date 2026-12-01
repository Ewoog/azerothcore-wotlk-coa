import struct
import unittest

from merge_custom_race_dbcs import Dbc, merge, parse_custom_races


def dbc(rows, fields, strings=b'\0'):
    records = [struct.pack(f'<{fields}I', *row) for row in rows]
    return struct.pack('<4sIIII', b'WDBC', len(records), fields, fields * 4, len(strings)) + b''.join(records) + strings


def rows(data):
    table = Dbc(data)
    return {table.field(record, 0): (struct.unpack(f'<{table.fields}I', record), table) for record in table.records}


def text(row_and_table, index):
    row, table = row_and_table
    return table.text(row[index]).decode()


class MergeTest(unittest.TestCase):
    def test_pack_rows_replace_race_rows_and_keep_their_strings(self):
        ours = dbc([(1, 7, 22), (2, 8, 28)], 3, b'\0Interface\\Glues\\Race\0Human\0Orc\0')
        pack = dbc([(2, 9, 22), (30, 4, 29)], 3, b'\0Interface\\Glues\\Race\0OrcNew\0Murloc\0')
        merged, report = merge('ChrRaces.dbc', ours, pack, {})
        result = rows(merged)
        self.assertEqual(report['policy'], 'pack wins')
        self.assertEqual(report['string_fields'], [2])
        self.assertEqual(sorted(result), [1, 2, 30])
        self.assertEqual(result[2][0][1], 9)
        self.assertEqual(text(result[2], 2), 'OrcNew')
        self.assertEqual(text(result[30], 2), 'Murloc')
        self.assertEqual(text(result[1], 2), 'Human')

    def test_unlisted_tables_keep_only_our_rows(self):
        ours = dbc([(1, 5), (2, 6)], 2)
        pack = dbc([(1, 9), (3, 7)], 2)
        merged, report = merge('Talent.dbc', ours, pack, {})
        self.assertEqual(report['policy'], 'ours only')
        self.assertEqual({key: value[0] for key, value in rows(merged).items()}, {1: (1, 5), 2: (2, 6)})

    def test_display_tables_gain_pack_only_rows_without_losing_ours(self):
        ours = dbc([(1, 5)], 2)
        pack = dbc([(1, 9), (977437, 7)], 2)
        merged, _ = merge('CreatureDisplayInfo.dbc', ours, pack, {})
        self.assertEqual({key: value[0] for key, value in rows(merged).items()}, {1: (1, 5), 977437: (977437, 7)})

    def test_custom_races_get_their_base_race_outfits(self):
        def outfit(record_id, race, cls, sex, item):
            return (record_id, race | cls << 8 | sex << 16, item)
        ours = dbc([outfit(1, 6, 13, 0, 100), outfit(2, 6, 13, 1, 101)], 3)
        pack = dbc([outfit(1, 6, 13, 0, 100), outfit(50, 20, 1, 0, 200)], 3)
        merged, report = merge('CharStartOutfit.dbc', ours, pack, {20: 6})
        outfits = {(row[1] & 0xff, row[1] >> 8 & 0xff, row[1] >> 16 & 0xff): row[2]
                   for row, _ in rows(merged).values()}
        self.assertEqual(report['generated'], 2)
        self.assertEqual(outfits[(20, 13, 0)], 100)
        self.assertEqual(outfits[(20, 13, 1)], 101)
        self.assertEqual(outfits[(20, 1, 0)], 200)

    def test_custom_races_get_every_base_race_class(self):
        ours = struct.pack('<4sIIII', b'WDBC', 2, 2, 2, 1) + bytes((2, 1, 2, 15)) + b'\0'
        pack = struct.pack('<4sIIII', b'WDBC', 1, 2, 2, 1) + bytes((74, 1)) + b'\0'
        merged, _ = merge('CharBaseInfo.dbc', ours, pack, {74: 2})
        table = Dbc(merged)
        self.assertEqual(sorted(tuple(record) for record in table.records), [(2, 1), (2, 15), (74, 1), (74, 15)])

    def test_layout_mismatch_is_refused(self):
        with self.assertRaises(ValueError):
            merge('Talent.dbc', dbc([(1, 2)], 2), dbc([(1, 2, 3)], 3), {})

    def test_race_rules_come_from_the_world_migration(self):
        races = parse_custom_races()
        self.assertEqual(races[29], 1)
        self.assertEqual(races[74], 2)
        self.assertEqual(len(races), 82)


if __name__ == '__main__':
    unittest.main()
