import argparse
import json
from pathlib import Path
import re
import struct


ROOT = Path(__file__).resolve().parents[1]
RACE_SQL = ROOT / 'data/sql/updates/pending_db_world/rev_20261201_01_custom_races_pack.sql'

PACK_WINS = {
    'chrraces', 'charbaseinfo', 'charsections', 'hdcharsections', 'charhairgeosets', 'charhairtextures',
    'characterfacialhairstyles', 'uicameraappearancechrraces', 'namegen', 'charactercreationarchetypedetails',
    'charactercreationclassdetails', 'charactercreationpetdetails', 'charactercreationshapeshiftdetails',
    'charvariations', 'barbershopstyle',
}
APPEND_PACK_ONLY = {
    'creaturedisplayinfo', 'creaturedisplayinfoextra', 'creaturedisplayinfogeosetdata', 'creaturemodeldata',
    'creaturesounddata', 'itemdisplayinfo', 'soundentries', 'emotestextsound', 'vocaluisounds', 'animationdata',
}
START_OUTFITS = 'charstartoutfit'
WHOLE_RECORD_KEY = {'charbaseinfo'}
OUTFIT_RACE_OFFSET = 4


class Dbc:
    def __init__(self, data):
        magic, count, fields, size, string_size = struct.unpack_from('<4sIIII', data)
        if magic != b'WDBC':
            raise ValueError('not a WDBC file')
        if len(data) != 20 + count * size + string_size:
            raise ValueError('size does not match header')
        self.fields, self.size = fields, size
        self.records = [bytes(data[20 + i * size:20 + (i + 1) * size]) for i in range(count)]
        self.strings = bytes(data[20 + count * size:])

    def pack(self, records, strings):
        header = struct.pack('<4sIIII', b'WDBC', len(records), self.fields, self.size, len(strings))
        return header + b''.join(records) + strings

    def field(self, record, index):
        return struct.unpack_from('<I', record, index * 4)[0]

    def is_string_start(self, offset):
        return offset == 0 or (offset < len(self.strings) and self.strings[offset - 1] == 0)

    def text(self, offset):
        return self.strings[offset:self.strings.index(b'\0', offset)]


def string_fields(ours, pack):
    if ours.size != ours.fields * 4:
        return []
    found = []
    for index in range(ours.fields):
        values = []
        valid = True
        for dbc in (ours, pack):
            for record in dbc.records:
                value = dbc.field(record, index)
                if not dbc.is_string_start(value):
                    valid = False
                    break
                values.append(value)
            if not valid:
                break
        nonzero = sorted(value for value in values if value)
        if valid and len(set(nonzero)) >= 2 and nonzero[len(nonzero) // 2] >= 16:
            found.append(index)
    return found


def keyed(dbc, whole_record):
    if whole_record or dbc.size < 4:
        return {record: record for record in dbc.records}
    rows = {}
    for record in dbc.records:
        key = dbc.field(record, 0)
        if key in rows:
            return {record: record for record in dbc.records}
        rows[key] = record
    return rows


class StringBlock:
    def __init__(self, base):
        self.data = bytearray(base)
        self.offsets = {}
        position = 0
        while position < len(base):
            end = base.index(b'\0', position)
            self.offsets.setdefault(base[position:end], position)
            position = end + 1

    def offset(self, text):
        if not text:
            return 0
        if text not in self.offsets:
            self.offsets[text] = len(self.data)
            self.data += text + b'\0'
        return self.offsets[text]


def relocate(record, source, fields, block):
    record = bytearray(record)
    for index in fields:
        value = source.field(record, index)
        struct.pack_into('<I', record, index * 4, block.offset(source.text(value)))
    return bytes(record)


def parse_custom_races(sql=RACE_SQL):
    text = sql.read_text(encoding='utf-8')
    body = text.split('INSERT INTO `coa_custom_race`', 1)[1].split(';', 1)[0]
    return {int(race): int(base) for race, base, _ in re.findall(r'\((\d+), (\d+), (\d+)\)', body)}


def extend_start_outfits(ours, records, block, custom_races):
    present = {tuple(record[OUTFIT_RACE_OFFSET:OUTFIT_RACE_OFFSET + 3]) for record in records}
    next_id = max(ours.field(record, 0) for record in records) + 1
    added = []
    for race, base in sorted(custom_races.items()):
        for record in records:
            source_race, cls, sex = record[OUTFIT_RACE_OFFSET:OUTFIT_RACE_OFFSET + 3]
            if source_race != base or (race, cls, sex) in present:
                continue
            copy = bytearray(record)
            struct.pack_into('<I', copy, 0, next_id)
            copy[OUTFIT_RACE_OFFSET] = race
            added.append(bytes(copy))
            present.add((race, cls, sex))
            next_id += 1
    return records + added, len(added)


def extend_char_base_info(records, custom_races):
    present = set(records)
    classes = {}
    for record in records:
        classes.setdefault(record[0], set()).add(record[1])
    added = [bytes((race, cls)) for race, base in sorted(custom_races.items())
             for cls in sorted(classes.get(base, ())) if bytes((race, cls)) not in present]
    return records + added, len(added)


def merge(name, ours_data, pack_data, custom_races):
    table = name.lower().removesuffix('.dbc')
    ours, pack = Dbc(ours_data), Dbc(pack_data)
    if (ours.fields, ours.size) != (pack.fields, pack.size):
        raise ValueError(f'{name}: layout {ours.fields}x{ours.size} differs from pack {pack.fields}x{pack.size}')
    fields = string_fields(ours, pack)
    whole = table in WHOLE_RECORD_KEY
    our_rows, pack_rows = keyed(ours, whole), keyed(pack, whole)
    block = StringBlock(ours.strings)
    report = dict(table=name, string_fields=fields, ours=len(our_rows), pack=len(pack_rows),
                  pack_only=len(pack_rows.keys() - our_rows.keys()), ours_only=len(our_rows.keys() - pack_rows.keys()),
                  differing=sum(1 for key in our_rows.keys() & pack_rows.keys() if our_rows[key] != pack_rows[key]))
    if table in PACK_WINS:
        report['policy'] = 'pack wins'
        rows = dict(our_rows)
        for key, record in pack_rows.items():
            rows[key] = relocate(record, pack, fields, block)
    elif table in APPEND_PACK_ONLY or table == START_OUTFITS:
        report['policy'] = 'ours plus pack-only rows'
        rows = dict(our_rows)
        for key in pack_rows.keys() - our_rows.keys():
            rows[key] = relocate(pack_rows[key], pack, fields, block)
    else:
        report['policy'] = 'ours only'
        rows = our_rows
    records = [rows[key] for key in sorted(rows)]
    if table == START_OUTFITS:
        records, report['generated'] = extend_start_outfits(ours, records, block, custom_races)
    if table == 'charbaseinfo':
        records, report['generated'] = extend_char_base_info(records, custom_races)
    return ours.pack(records, bytes(block.data)), report


def find(directory, name):
    matches = [path for path in directory.iterdir() if path.name.lower() == name.lower()]
    return matches[0] if matches else None


def main():
    parser = argparse.ArgumentParser(description='Merge the CoA Custom Races pack DBCs into our current DBCs.')
    parser.add_argument('--ours', type=Path, required=True)
    parser.add_argument('--pack', type=Path, required=True)
    parser.add_argument('--out', type=Path, required=True)
    args = parser.parse_args()
    custom_races = parse_custom_races()
    args.out.mkdir(parents=True, exist_ok=True)
    reports = []
    for pack_file in sorted(args.pack.glob('*.dbc'), key=lambda path: path.name.lower()):
        ours_file = find(args.ours, pack_file.name)
        table = pack_file.stem.lower()
        if ours_file is None:
            if table in PACK_WINS or table in APPEND_PACK_ONLY:
                (args.out / pack_file.name).write_bytes(pack_file.read_bytes())
                reports.append(dict(table=pack_file.name, policy='pack only file'))
            else:
                reports.append(dict(table=pack_file.name, policy='skipped: not in ours'))
            continue
        try:
            data, report = merge(ours_file.name, ours_file.read_bytes(), pack_file.read_bytes(), custom_races)
        except ValueError as error:
            reports.append(dict(table=pack_file.name, policy='error', error=str(error)))
            continue
        (args.out / ours_file.name).write_bytes(data)
        reports.append(report)
    (args.out / 'merge-report.json').write_text(json.dumps(reports, indent=2), encoding='utf-8')
    for report in reports:
        print(json.dumps(report))
    return 1 if any(report['policy'] == 'error' for report in reports) else 0


if __name__ == '__main__':
    raise SystemExit(main())
