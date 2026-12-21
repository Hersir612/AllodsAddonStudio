#!/usr/bin/env python3
"""Build/check the offline card inventory and executable Lua contracts."""
import argparse
import collections
import hashlib
import json
from pathlib import Path
import re
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
OUT = ROOT / 'resources/emu/api_conformance.json'
SCRIPTS = ROOT / 'scripts'
CASES = ROOT / 'tests/api'
KINDS = ('functions', 'events', 'enums', 'types', 'widgets')
PROBES = {
    'functions/AvatarGetBuildSwitchSpell.md': 'The return type says QuestId but the example passes it to spellLib.GetRequirements. Verify apitype on 18.0.',
    'types/UniqueId.md': 'The type is userdata in 18.0. Verify type and tostring of GetInstanceId separately for MyContacts.',
    'functions/ObjectGetHealthInfo.md': 'Errata: verify visibility of exact health for a friendly player other than the avatar.',
    'functions/CommonCallTooltip.md': 'Errata: probe delivery of TOOLTIP_ITEM to the stock tooltip.',
    'functions/AvatarEquipItemById.md': 'Errata: verify equipping from a mouse reaction.',
    'functions/AvatarUseItem.md': 'Errata: verify behavior on equippable items.',
    'functions/AvatarArrangeContainerItems.md': 'Errata: verify consecutive rearrangements and compact with an explicit permutation.',
    'functions/CommonFormatInt.md': 'Verify %dK5 for 129876. The example says 13K, inconsistent with rounding to thousands.',
    'functions/CommonFormatFloat.md': 'Verify %f3K5 for 129876. The example says 13K, inconsistent with rounding to thousands.',
    'functions/ItemLibGetCategorySysName.md': 'The emulator stub returns nil even for an item with a category. Compare type and apitype with GetCategory on 18.0.',
    'functions/UnitGetSysRace.md': 'Compare the result type with ENUM_CreatureRace_HUMANOID on 18.0. The enum card says text and the function card says number.',
    'enums/CreatureRace.md': 'Resolve numeric versus textual representation alongside unit.GetSysRace.',
    'functions/ResourceIdGetPath.md': 'Check availability in a non-developer client.',
}


def binding(card, methods):
    name = card['name']
    if card.get('lib') or card['file'].startswith('ResourceId'):
        return card['qual']
    if card['file'] in ('CommonOnEvent', 'CommonOnFrame', 'CommonOnReaction'):
        return 'callback'
    for owner in methods.get(name, []):
        if card['file'] == owner.removesuffix('Safe') + name or card['qual'] == owner + ':' + name:
            return owner + ':' + name
    return card['qual']


def enum_check(text):
    # Quoted values are string literals, never look them up as globals.
    names = []
    for line in text.splitlines():
        match = re.fullmatch(r'(?:<[^>]+>\s*)*(?:-\s*)?`?([A-Z]\w{2,})`?\s*,?\s*(?:-.*)?', line.strip())
        if match and not match[1].endswith('_XXX') and match[1] not in names:
            names.append(match[1])
    if not names:
        return None
    return ("local seen = {}\nfor _,name in ipairs({" + ','.join(map(json.dumps, names)) +
            "}) do\n local n=_G[name]\n assert(type(n)=='number' and n%1==0,name)\n"
            " assert(not seen[n],name)\n seen[n]=true\nend")


# String-valued enumerations that only cross the client boundary as fields.
# They are not global integer constants. Sending every spelling verifies the
# payload and filter path, without claiming that the server generated it.
TEXT_EVENTS = {
    'AccessionResult': ('ChatNamedError', 'sysResult'),
    'ActionResultSpecial': ('ActionResultSpecialSpell', 'sysId'),
    'AuctionGetResultMsgResult': ('AuctionUpdateResult', 'sysResult'),
    'AvatarFriendIgnoreListsError': ('AvatarFriendIgnoreListsError', 'sysError'),
    'ChatFailedType': ('ChatMessageRejected', 'sysReason'),
    'CreateMailResult': ('MailBoxServerOperationResult', 'sysResult'),
    'CreateRevivalRollResultStatus': ('RevivalRollResult', 'status'),
    'CriticalMalfunctionType': ('TransportCriticalMalfunction', 'sysType'),
    'DisassemblingResult': ('DisassemblingResult', 'sysResult'),
    'RequestAddressByNameFailCause': ('AddresseeNotFound', 'sysCause'),
    'RequestAddressByNameType': ('AddresseeNotFound', 'sysRequestType'),
    'TakeItemActionType': ('AvatarItemTaken', 'actionType'),
    'TurnReason': ('DeviceOfflineReason', 'sysReason'),
}


def text_event_check(text, event, field):
    values = re.findall(r'^\s*"?((?:ENUM_)\w+)"?,?', text, re.M)
    if not values or len(set(values)) != len(values):
        raise ValueError(f'no unique text values for {event}.{field}')
    literals = ','.join(map(json.dumps, values))
    return f"""local values = {{{literals}}}
local event = "{event}"
local count, matched = 0, 0
common.RegisterEventHandler(function(p)
    count = count + 1
    assert(p.{field} == values[count])
end, event)
common.RegisterEventHandler(function() matched = matched + 1 end, event, {{{field}=values[1]}})
for _, value in ipairs(values) do
    common.SendEvent(event, {{{field}=value}})
end
function AouiAfterStep() assert(count == #values and matched == 1) end"""


def delivery(card, header):
    """Check marshalling separately from the world transition that emits an event."""
    text = card['md']
    if 'DamageHealReceivedHeader.md' in text:
        text += '\n' + header
    fields = {}
    conditions = {'number': '== 17', 'string': '== "sample"', 'WString': '== userMods.ToWString("sample")',
                  'boolean': '== false', 'ObjectId': '== avatar.GetId()', 'UniqueId': '== avatar.GetUniqueId()'}
    for block in re.findall(r'```text\n(.*?)```', text, re.S):
        for key, kind in re.findall(r'^[ \t]*(\w+)\s*:\s*(number|int|String|string|WString|wstring|boolean|ObjectId|UniqueId)\b', block, re.M):
            fields[key] = {'String': 'string', 'wstring': 'WString', 'int': 'number'}.get(kind, kind)
    lines = ['Global("AouiDeliveries", 0)', f'local name = "{card["name"]}"',
             'local function removed() error("unregistered handler ran") end',
             'common.RegisterEventHandler(removed, name)',
             'common.UnRegisterEventHandler(removed, name)',
             'common.RegisterEventHandler(function() error("filter mismatch") end, name, {AouiMissing = 1})',
             'common.RegisterEventHandler(function(p)',
             ' AouiDeliveries = AouiDeliveries + 1', ' assert(type(p) == "table")']
    for key,kind in fields.items():
        lines.append(f' assert(p["{key}"] {conditions[kind]}, "{key}")')
    lines.append('end, name)')
    return dict(fixture='default', lua='\n'.join(lines), event=card['name'], fields=fields)


def generate(revision, errata, hashes):
    """Derive the same contracts from embedded documentation online and offline."""
    db = json.loads((ROOT / 'resources/apidocs/api.json').read_text())
    methods = collections.defaultdict(list)
    for line in (ROOT / 'resources/emu/api_names.txt').read_text().splitlines():
        if line.startswith('m\t'):
            owner, name = line[2:].split(':')
            methods[name].append(owner)
    rows, checks = {}, {}
    literals = collections.defaultdict(set)
    for path in sorted((ROOT / "src/emu").rglob("*")):
        if path.suffix in {".cpp", ".h", ".inc"}:
            code = re.sub(r'//[^\n]*|/\*.*?\*/', '', path.read_text(), flags=re.S)
            for literal in re.findall(r'"(EVENT_[A-Z0-9_]+)"', code):
                literals[literal].add(path.name)
    for kind in KINDS:
        cards = db[kind] if kind != 'widgets' else db['widgetPages'].values()
        entries = {c['file']: c for c in cards}
        if len(entries) != len(cards):
            raise ValueError(f'{kind}: duplicate card')
        for stem, card in sorted(entries.items()):
            key = f'{kind}/{stem}.md'
            if key not in hashes:
                raise ValueError(f'{key}: missing reference card')
            symbol = binding(card, methods) if kind == 'functions' else card.get('name', stem)
            subsystem = re.split('[.:]', symbol)[0] if kind == 'functions' else kind
            if kind == 'functions' and symbol == subsystem:
                subsystem = 'globals'
            row = dict(path=key, sha256=hashes[key],
                       symbol=symbol, subsystem=subsystem, tests=[], status='unverified')
            rows[key] = row
            if key in PROBES:
                row.update(status='needs-client-probe', reason=PROBES[key])
            if kind == 'events' and '*' not in symbol:
                test = 'delivery.' + stem
                checks[test] = delivery(card, entries['DamageHealReceivedHeader']['md'])
                row['delivery'] = test
                row['sourceMentions'] = sorted(literals[symbol])
            if kind == 'enums':
                if stem in TEXT_EVENTS:
                    event, field = TEXT_EVENTS[stem]
                    symbol = rows[f'events/{event}.md']['symbol']
                    test = 'text.' + stem
                    checks[test] = dict(fixture='default+step', lua=text_event_check(card['md'], symbol, field))
                    row['tests'].append(test)
                    row.update(status='delivery-only',
                               reason=f'Проверена передача строк из карточки через {symbol}.{field}. '
                                      'Выбор значения клиентом при операции не проверен.')
                    continue
                # These cards list unquoted tokens, but their values are strings.
                lua = None if stem in ('ItemSource',) else enum_check(card['md'])
                if lua and key not in PROBES:
                    test = 'enum.' + stem
                    checks[test] = dict(fixture='default', lua=lua)
                    row['tests'].append(test)
                    row['requirement'] = 'Distinct integer constants'
                    row['status'] = 'pending'
    if rows.keys() != hashes.keys() or len(rows) < 2910:
        raise ValueError('incomplete 18.0 inventory or obsolete reference hashes')
    if PROBES.keys() - rows.keys():
        raise ValueError(f'unknown probe cards: {PROBES.keys() - rows.keys()}')
    for path in sorted(CASES.glob('*.lua')):
        source = path.read_text(encoding='utf-8')
        starts = list(re.finditer(r'^-- case ', source, re.M))
        if not starts:
            raise ValueError(f'no cases in {path}')
        for index, start in enumerate(starts):
            end = starts[index+1].start() if index+1 < len(starts) else len(source)
            title, lua = source[start.end():end].strip().split('\n', 1)
            name, fixture, *keys = title.split()
            if name in checks or not keys or len(set(keys)) != len(keys) or 'assert(' not in lua:
                raise ValueError(f'bad contract {name}')
            base, *actions = fixture.split('+')
            if actions and ('AouiAfterStep' not in lua or len(actions) > 32):
                raise ValueError(f'{name} needs a post-action assertion and at most 32 actions')
            for action in actions:
                if not re.fullmatch(r'step(?:[1-9][0-9]{0,5})?|pressW|reaction|hit|heal|buff|stack|resize', action):
                    raise ValueError(f'unknown action {action}')
            world = ROOT / 'resources/emu' / f"world_{base}.json"
            if not world.is_file():
                raise ValueError(f'unknown fixture {fixture}')
            checks[name] = dict(fixture=fixture, lua=lua, file=path.relative_to(ROOT).as_posix(),
                                line=source.count('\n', 0, start.start())+2)
            for key in keys:
                row = rows[key + '.md']
                row['tests'].append(name)
                if name.startswith('reader.'):
                    row['requirement'] = 'Return type and listed fields on the supplied fixture'
                if row['status'] == 'unverified':
                    row['status'] = 'pending'
    # A host-driven assertion (renderer state, simulated keyboard input, combat
    # timeline) needs a QTest executable. The editor cannot certify it on its own.
    methods = set()
    for line in (CASES / 'native.txt').read_text().splitlines():
        if not line or line.startswith('#'):
            continue
        suite, method, *keys = line.split()
        if not re.fullmatch(r'[a-z0-9_]+', suite) or not re.fullmatch(r'\w+', method):
            raise ValueError(f'bad QTest selector {suite} {method}')
        source = ROOT / 'tests' / f'test_{suite}.cpp'
        if not keys or len(set(keys)) != len(keys) or (suite, method) in methods:
            raise ValueError(f'duplicate or empty QTest entry {line}')
        methods.add((suite, method))
        if not re.search(r'^void \w+::' + method + r'\(\)', source.read_text(), re.M):
            raise ValueError(f'missing QTest method {suite} {method}')
        for key in keys:
            row = rows[key + '.md']
            row.setdefault('native', []).append(f'{suite}.{method}')
            if row['status'] in {'pending', 'unverified'}:
                row['status'] = 'native-required'
    # A test can reproduce a limitation. Keep the finding even if the
    # regression test for today's behaviour succeeded.
    findings = set()
    for line in (CASES / 'findings.tsv').read_text(encoding='utf-8').splitlines():
        key, status, reason = line.split('\t')
        row = rows[key + '.md']
        if key in findings or not reason.strip() or row['status'] == 'needs-client-probe':
            raise ValueError(f'invalid finding: {line}')
        findings.add(key)
        tested = bool(row['tests'] or row.get('native'))
        if status in ('no-producer-found', 'delivery-only'):
            if not row.get('delivery') or tested or (status == 'no-producer-found' and row['sourceMentions']):
                raise ValueError(f'recheck event producer: {key}')
        elif status == 'partial':
            if not tested:
                raise ValueError(f'missing partial check: {key}')
        elif status not in ('unsupported', 'reference-only'):
            raise ValueError(f'unknown finding: {line}')
        row.update(status=status, reason=reason)
    unreviewed = [r['path'] for r in rows.values() if r['status'] == 'unverified']
    if unreviewed:
        raise ValueError(f'cards without tests or findings: {unreviewed}')
    for row in rows.values():
        if row['path'].startswith(('functions/', 'widgets/')) and not (row['tests'] or row.get('native')):
            raise ValueError(f'no executable check for {row["path"]}')
    if not checks:
        raise ValueError('empty contract suite')
    return dict(revision=revision, errata=errata, cases=checks, cards=list(rows.values()))


def verify_offline():
    """Only original Markdown hashes and Git metadata require a separate checkout."""
    data = json.loads(OUT.read_text(encoding="utf-8"))
    hashes = {row['path']: row['sha256'] for row in data['cards']}
    if not re.fullmatch('[a-f0-9]{40}', data['revision']) or not all(
            re.fullmatch('[a-f0-9]{64}', value) for value in [data['errata'], *hashes.values()]):
        raise ValueError('invalid reference metadata')
    if data != generate(data['revision'], data['errata'], hashes):
        raise ValueError('stale conformance registry, regenerate with the reference checkout')
    checked = {c['path'] for c in data['cards'] if c['tests'] or c.get('native')}
    floor = set((CASES / 'covered.txt').read_text().splitlines())
    if checked != floor:
        raise ValueError(f'coverage changed: lost {floor-checked}, added {checked-floor}')
    print(data['revision'], len(hashes), 'cards,', len(data['cases']), 'checks')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('repository', type=Path, nargs='?')
    parser.add_argument('--offline', action='store_true')
    parser.add_argument('--check', action='store_true')
    args = parser.parse_args()
    if args.offline:
        return verify_offline()
    if not args.repository:
        parser.error('specify the allods-lua-api checkout or --offline')
    api = args.repository.resolve() / 'docs/api'
    def git(*args):
        return subprocess.check_output(['git', '-C', api, *args], text=True).strip()
    if git('status', '--porcelain', '--', '..'):
        raise ValueError('commit or discard local changes to the reference documentation first')
    revision = git('rev-parse', 'HEAD')
    if revision != git('rev-parse', 'main'):
        raise ValueError('the reference must match main')
    with tempfile.TemporaryDirectory() as work:
        db = Path(work) / 'api.json'
        subprocess.run(['python3', SCRIPTS/'build-api-db.py', api, db], check=True)
        if db.read_bytes() != (ROOT/'resources/apidocs/api.json').read_bytes():
            raise ValueError('stale embedded documentation')
    hashes = {path.relative_to(api).as_posix(): hashlib.sha256(path.read_bytes()).hexdigest()
              for kind in KINDS for path in (api / kind).glob('*.md')}
    errata = hashlib.sha256((api.parent / 'api-errata.md').read_bytes()).hexdigest()
    registry = generate(revision, errata, hashes)
    # One row per line keeps changes reviewable.
    encode = lambda obj: json.dumps(obj, ensure_ascii=False, separators=(',', ':'))
    text = ('{"revision":"' + revision + '","errata":"' + registry['errata'] + '","cases":{\n' +
            ',\n'.join(encode(k)+':'+encode(v) for k,v in registry['cases'].items()) +
            '\n},"cards":[\n' + ',\n'.join(map(encode, registry['cards'])) + '\n]}\n')
    if args.check:
        if text != OUT.read_text():
            raise ValueError('stale conformance registry')
    else:
        snapshot = CASES / 'covered.txt'
        checked = {c['path'] for c in registry['cards'] if c['tests'] or c.get('native')}
        previous = set(snapshot.read_text().splitlines()) if snapshot.exists() else set()
        if previous - checked:
            raise ValueError(f'card lost its last check: {previous - checked}')
        snapshot.write_text(''.join(key + '\n' for key in sorted(checked)))
        OUT.write_text(text)
    print(revision, len(registry['cards']), 'cards,', len(registry['cases']), 'checks')


if __name__ == '__main__':
    main()
