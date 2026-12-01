import struct
import unittest

from append_pack_spells import SPELL_FIELDS, append_spells, spell_closure
from merge_custom_race_dbcs import Dbc


def dbc(rows, fields, strings=b'\0'):
    records = [struct.pack(f'<{fields}I', *row) for row in rows]
    return struct.pack('<4sIIII', b'WDBC', len(records), fields, fields * 4, len(strings)) + b''.join(records) + strings


def spell(spell_id, name=0, trigger=0, icon=0):
    row = [0] * SPELL_FIELDS
    row[0], row[136], row[116], row[133] = spell_id, name, trigger, icon
    return row


def rows(data):
    table = Dbc(data)
    return {table.field(record, 0): (record, table) for record in table.records}


class AppendPackSpellsTest(unittest.TestCase):
    def test_listed_pack_spells_and_their_triggers_are_appended_with_their_names(self):
        ours = dbc([spell(133, 1)], SPELL_FIELDS, b'\0Fireball\0')
        pack = dbc([spell(133, 1), spell(110500, 1, 110501), spell(110501, 13), spell(999, 13)], SPELL_FIELDS,
                   b'\0Arcane Pulse\0Pulse Hit\0')
        output, report = append_spells({'Spell.dbc': ours}, {'Spell.dbc': pack}, {110500, 4242})
        result = rows(output['Spell.dbc'])
        self.assertEqual(sorted(result), [133, 110500, 110501])
        self.assertEqual(report['missing'], [4242])
        record, table = result[110500]
        self.assertEqual(table.text(table.field(record, 136)), b'Arcane Pulse')
        record, table = result[133]
        self.assertEqual(table.text(table.field(record, 136)), b'Fireball')

    def test_spells_we_already_have_are_not_replaced(self):
        ours = dbc([spell(110500, 0, 0, 7)], SPELL_FIELDS)
        pack = dbc([spell(110500, 0, 0, 9)], SPELL_FIELDS)
        output, report = append_spells({'Spell.dbc': ours}, {'Spell.dbc': pack}, {110500})
        self.assertEqual(report['Spell.dbc'], [])
        record, table = rows(output['Spell.dbc'])[110500]
        self.assertEqual(table.field(record, 133), 7)

    def test_new_icons_come_along_but_ours_stay(self):
        ours_spells = dbc([], SPELL_FIELDS)
        pack_spells = dbc([spell(110500, 0, 0, 5000), spell(110501, 0, 0, 1)], SPELL_FIELDS)
        ours_icons = dbc([(1, 1)], 2, b'\0Interface\\Icons\\Ours\0')
        pack_icons = dbc([(1, 1), (5000, 1)], 2, b'\0Interface\\Icons\\Pulse\0')
        output, report = append_spells({'Spell.dbc': ours_spells, 'SpellIcon.dbc': ours_icons},
                                       {'Spell.dbc': pack_spells, 'SpellIcon.dbc': pack_icons}, {110500, 110501})
        icons = rows(output['SpellIcon.dbc'])
        self.assertEqual(report['SpellIcon.dbc'], [5000])
        self.assertEqual(icons[1][1].text(icons[1][1].field(icons[1][0], 1)), b'Interface\\Icons\\Ours')
        self.assertEqual(icons[5000][1].text(icons[5000][1].field(icons[5000][0], 1)), b'Interface\\Icons\\Pulse')

    def test_listed_replacements_take_the_pack_row(self):
        ours = dbc([spell(111100, 1, 0, 7), spell(111101, 1, 0, 7)], SPELL_FIELDS, b'\0Option 1\0')
        pack = dbc([spell(111100, 1, 0, 9), spell(111101, 1, 0, 9)], SPELL_FIELDS, b'\0Ascended Hover\0')
        output, report = append_spells({'Spell.dbc': ours}, {'Spell.dbc': pack}, {111100, 111101}, {111100})
        result = rows(output['Spell.dbc'])
        self.assertEqual(report['Spell.dbc'], [111100])
        record, table = result[111100]
        self.assertEqual((table.field(record, 133), table.text(table.field(record, 136))), (9, b'Ascended Hover'))
        record, table = result[111101]
        self.assertEqual((table.field(record, 133), table.text(table.field(record, 136))), (7, b'Option 1'))

    def test_other_layouts_are_refused(self):
        with self.assertRaises(ValueError):
            append_spells({'Spell.dbc': dbc([], 3)}, {'Spell.dbc': dbc([], 3)}, set())

    def test_trigger_chains_stop_at_spells_we_have(self):
        ours = Dbc(dbc([spell(2)], SPELL_FIELDS))
        pack = Dbc(dbc([spell(1, 0, 2), spell(2, 0, 3), spell(3)], SPELL_FIELDS))
        self.assertEqual(spell_closure(pack, ours, {1}), {1})


if __name__ == '__main__':
    unittest.main()
