import struct
import unittest

from merge_custom_race_dbcs import (APPEND_PACK_ONLY, PACK_WINS, START_OUTFITS, STRING_FIELDS, Dbc, merge,
                                    parse_custom_races)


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
        ours = dbc([(1, 1, 7), (2, 8, 8)], 3, b'\0Aldric\0Grom\0')
        pack = dbc([(2, 1, 9), (30, 7, 4)], 3, b'\0Gromm\0Mrrgl\0')
        merged, report = merge('NameGen.dbc', ours, pack, {})
        result = rows(merged)
        self.assertEqual(report['policy'], 'pack wins')
        self.assertEqual(report['string_fields'], [1])
        self.assertEqual(sorted(result), [1, 2, 30])
        self.assertEqual(result[2][0][2], 9)
        self.assertEqual(text(result[2], 1), 'Gromm')
        self.assertEqual(text(result[30], 1), 'Mrrgl')
        self.assertEqual(text(result[1], 1), 'Aldric')

    def test_empty_strings_without_a_leading_terminator_stay_empty(self):
        ours = dbc([(1, 0, 7), (2, 7, 8)], 3, b'Aldric\0Grom\0')
        pack = dbc([(30, 4, 4), (31, 0, 4)], 3, b'Mrrg\0')
        merged, _ = merge('NameGen.dbc', ours, pack, {})
        result = rows(merged)
        self.assertEqual(text(result[1], 1), 'Aldric')
        self.assertEqual(text(result[2], 1), 'Grom')
        self.assertEqual(text(result[30], 1), '')
        self.assertEqual(text(result[31], 1), 'Mrrg')

    def test_declared_string_fields_must_hold_strings(self):
        ours = dbc([(1, 1, 7)], 3, b'\0Aldric\0')
        pack = dbc([(2, 3, 9)], 3, b'\0Gromm\0')
        with self.assertRaises(ValueError):
            merge('NameGen.dbc', ours, pack, {})

    def test_every_table_that_takes_pack_rows_declares_its_strings(self):
        self.assertLessEqual(PACK_WINS | APPEND_PACK_ONLY | {START_OUTFITS}, STRING_FIELDS.keys())

    def test_unlisted_tables_keep_only_our_rows(self):
        ours = dbc([(1, 5), (2, 6)], 2)
        pack = dbc([(1, 9), (3, 7)], 2)
        merged, report = merge('Talent.dbc', ours, pack, {})
        self.assertEqual(report['policy'], 'ours only')
        self.assertEqual({key: value[0] for key, value in rows(merged).items()}, {1: (1, 5), 2: (2, 6)})

    def test_display_tables_gain_pack_only_rows_without_losing_ours(self):
        ours = dbc([(1, 5)], 2)
        pack = dbc([(1, 9), (977437, 7)], 2)
        merged, _ = merge('CreatureSoundData.dbc', ours, pack, {})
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
            merge('CreatureSoundData.dbc', dbc([(1, 2)], 2), dbc([(1, 2, 3)], 3), {})

    def test_tables_we_keep_are_written_byte_for_byte(self):
        ours = dbc([(1, 5), (1, 5), (0, 7), (1, 5)], 2)
        pack = dbc([(1, 9)], 2)
        merged, report = merge('gtChanceToMeleeCrit.dbc', ours, pack, {})
        self.assertEqual(report['policy'], 'ours only')
        self.assertEqual(merged, ours)

    def test_tables_without_unique_ids_keep_every_record_in_order(self):
        ours = dbc([(4, 1, 0), (4, 1, 0), (3, 1, 2)], 3)
        pack = dbc([(3, 1, 2), (30, 0, 1)], 3)
        merged, report = merge('CharacterFacialHairStyles.dbc', ours, pack, {})
        self.assertEqual(report['added'], 1)
        self.assertEqual([struct.unpack('<3I', record) for record in Dbc(merged).records],
                         [(4, 1, 0), (4, 1, 0), (3, 1, 2), (30, 0, 1)])

    def test_race_rules_come_from_the_world_migration(self):
        races = parse_custom_races()
        self.assertEqual(races[29], 1)
        self.assertEqual(races[74], 2)
        self.assertEqual(len(races), 82)


if __name__ == '__main__':
    unittest.main()
