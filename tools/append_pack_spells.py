import argparse
import json
from pathlib import Path

from merge_custom_race_dbcs import Dbc, StringBlock, find, keyed, relocate


LOCALES = 16
SPELL_FIELDS = 234
SPELL_STRINGS = [*range(136, 136 + LOCALES), *range(153, 153 + LOCALES),
                 *range(170, 170 + LOCALES), *range(187, 187 + LOCALES)]
TRIGGER_SPELL_FIELDS = (116, 117, 118)
DEPENDENCIES = {
    'SpellCastTimes.dbc': ((28,), []),
    'SpellDuration.dbc': ((40,), []),
    'SpellRange.dbc': ((46,), [*range(6, 6 + LOCALES), *range(23, 23 + LOCALES)]),
    'SpellRadius.dbc': ((92, 93, 94), []),
    'SpellVisual.dbc': ((131, 132), []),
    'SpellIcon.dbc': ((133, 134), [1]),
}


def append_rows(ours, pack, wanted, string_fields, replace=frozenset()):
    block = StringBlock(ours.strings)
    our_rows, pack_rows = keyed(ours, False), keyed(pack, False)
    if our_rows is None or pack_rows is None:
        raise ValueError('table has duplicate ids')
    replaced = {key for key in replace if key in pack_rows and key in our_rows}
    added = sorted(key for key in wanted if key in pack_rows and key not in our_rows)
    records = [relocate(pack_rows[ours.field(record, 0)], pack, string_fields, block)
               if ours.field(record, 0) in replaced else record for record in ours.records]
    records += [relocate(pack_rows[key], pack, string_fields, block) for key in added]
    return ours.pack(records, bytes(block.data)), sorted(replaced | set(added))


def spell_closure(pack, ours, ids, replace=frozenset()):
    pack_rows, our_rows = keyed(pack, False), keyed(ours, False)
    wanted, queue = set(), [spell for spell in ids if spell in pack_rows]
    while queue:
        spell = queue.pop()
        if spell in wanted or (spell in our_rows and spell not in replace):
            continue
        wanted.add(spell)
        queue.extend(trigger for trigger in (pack.field(pack_rows[spell], index) for index in TRIGGER_SPELL_FIELDS)
                     if trigger and trigger in pack_rows)
    return wanted


def append_spells(tables_ours, tables_pack, ids, replace=frozenset()):
    ours, pack = Dbc(tables_ours['Spell.dbc']), Dbc(tables_pack['Spell.dbc'])
    for side in (ours, pack):
        if side.fields != SPELL_FIELDS or side.size != SPELL_FIELDS * 4:
            raise ValueError(f'Spell.dbc layout {side.fields}x{side.size} is not the 3.3.5 layout')
    wanted = spell_closure(pack, ours, ids, replace)
    spell_data, added = append_rows(ours, pack, wanted, SPELL_STRINGS, replace & wanted)
    output = {'Spell.dbc': spell_data}
    pack_rows = keyed(pack, False)
    report = {'Spell.dbc': added, 'missing': sorted(spell for spell in ids if spell not in pack_rows
                                                      and spell not in keyed(ours, False))}
    for name, (fields, strings) in DEPENDENCIES.items():
        if name not in tables_ours or name not in tables_pack:
            continue
        references = {pack.field(pack_rows[spell], index) for spell in added for index in fields} - {0}
        output[name], report[name] = append_rows(Dbc(tables_ours[name]), Dbc(tables_pack[name]), references, strings)
    return output, report


def read_ids(path):
    return {int(token) for token in Path(path).read_text(encoding='utf-8').split() if token.isdigit()}


def main():
    parser = argparse.ArgumentParser(description='Append the pack spells named in a list to our client spell tables.')
    parser.add_argument('--ours', type=Path, required=True)
    parser.add_argument('--pack', type=Path, required=True)
    parser.add_argument('--ids', type=Path, required=True)
    parser.add_argument('--out', type=Path, required=True)
    parser.add_argument('--replace', type=Path)
    args = parser.parse_args()
    names = ['Spell.dbc', *DEPENDENCIES]
    tables_ours, tables_pack = {}, {}
    for name in names:
        ours_file, pack_file = find(args.ours, name), find(args.pack, name)
        if ours_file and pack_file:
            tables_ours[name], tables_pack[name] = ours_file.read_bytes(), pack_file.read_bytes()
    output, report = append_spells(tables_ours, tables_pack, read_ids(args.ids),
                                   read_ids(args.replace) if args.replace else frozenset())
    args.out.mkdir(parents=True, exist_ok=True)
    for name, data in output.items():
        (args.out / name).write_bytes(data)
    (args.out / 'append-report.json').write_text(json.dumps(report, indent=2), encoding='utf-8')
    print(json.dumps({name: len(rows) for name, rows in report.items()}))
    return 0


if __name__ == '__main__':
    raise SystemExit(main())
