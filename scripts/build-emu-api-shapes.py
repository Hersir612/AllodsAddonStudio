#!/usr/bin/env python3
"""Build the emulator's return-shape list (resources/emu/api_shapes.txt).

Input: resources/apidocs/api.json (built by scripts/build-api-db.py).
Output: one line per documented function that returns a table with named fields:

    avatar.GetMoney<TAB>
    unit.GetSex<TAB>sex,name,raceSexName

Why this exists: implementing a function so it "runs" is not the same as
implementing it so it ANSWERS. A sweep of the 192 functions that were real
before this list existed found 15 that dropped documented fields, and the worst
of them (unit.GetSex) killed any addon written to the documentation's own
example. The names are in the docs; nothing but effort stopped the emulator from
being checked against them, so this puts them where a test can read them.

What it does NOT capture: nested tables (only the top level of the returned
record), and the difference between a field the docs mark "or nil" and one they
require -- an optional field that is absent is correct, so the check the
emulator runs is "every documented name is known", not "every name is present".

Usage: scripts/build-emu-api-shapes.py <api.json> <out.txt>
"""

from __future__ import annotations

import json
import re
import sys
from pathlib import Path

# A field line inside the "-- возвращаемые значения:" block. The cards indent
# record fields under the table they belong to; the top level is one to six
# spaces in, which is what separates "  name: WString" from a prose line.
FIELD_RE = re.compile(r"^\s{1,6}([A-Za-z][A-Za-z0-9_]*)\s*:\s*\S")

# The same, from column zero. A good few cards write their record's top level
# unindented ("buffId: BuffId - Id ресурса буфа"), and requiring an indent
# dropped them from the audit altogether -- object.GetBuffInfo,
# spellLib.GetProperties and avatar.GetQuestInfo among them. But column zero is
# ALSO how a card names a single scalar answer ("isMob: boolean - ..."), so
# these lines count only for a card that says, before its first field, that it
# returns a table (TABLE_WORD_RE) -- and only when no indented field exists.
COLUMN0_FIELD_RE = re.compile(r"^\s{0,6}([A-Za-z][A-Za-z0-9_]*)\s*:\s*\S")
TABLE_WORD_RE = re.compile(r"\b(table|таблиц)", re.IGNORECASE)

# A "--" section comment that fences off fields only a special client build
# answers ("-- Только для DEVELOPER_CLIENT"): what follows is not the record a
# player's client returns, so it ends the required list.
# Only that build: "-- Только для пользовательских аддонов" (common.GetAddonInfo)
# names fields a user addon -- the very thing the audit runs -- does get.
SPECIAL_BUILD_RE = re.compile(r"^\s*--\s*Только\s+для\s+DEVELOPER")

# Lines that look like fields but are the RETURN ITSELF rather than one of its
# members ("table - таблица с полями:", "sex: Table / nil- содержит поля").
# Keeping them would make the record claim a field named after itself.
CONTAINER_RE = re.compile(r":\s*(Table|table)\b")

RETURNS_MARKER = "-- возвращ"

# A field the docs allow to be absent. Absence IS its documented answer, so a
# record without it is correct and reporting one would drown the real findings.
#
# "nil or number" as well as "number or nil": the cards write the union both
# ways round, and reading only one of them made every field of
# avatar.GetMetaUpgradeResults look required when the card says in the same
# breath "если возможности улучшить нет, то nil". The trailing "то nil" is that
# same sentence's other half, and is read too.
OPTIONAL_RE = re.compile(
    r"(or\s+nil|или\s+nil|/\s*nil|nil\s*or\s|nil\s*или\s|nil\s*,\s*если|nil\s+если|то\s+nil)",
    re.IGNORECASE)

# A prose line inside the returns block that makes everything AFTER it
# conditional: "Если настраиваем слот в личном приключении, то ещё поля:". The
# fields below such a line are present only in a case the emulator may not be
# in, so requiring them would report a correct answer as incomplete -- which is
# exactly what it did for customizationLib.GetActiveSlotInfo, whose beast fields
# exist only inside a personal adventure.
CONDITIONAL_RE = re.compile(r"^\s*Если\b.*(:|поля)\s*$", re.IGNORECASE)

# A return that is a LIST or a key/value map rather than one record. Their field
# lines describe an ELEMENT, so hoisting them to the top level would claim the
# container carries fields it never had -- which is how the first run of this
# tool "found" nine missing fields on group.GetMembers.
# NB the Russian participle is matched by STEM. Successive cards have written it
# "индексированный", "индексирована", "индексируемый" and (with a typo)
# "интексированная"; matching whole words meant a new spelling slipped through
# and the audit reported a list's ELEMENT fields as missing from the container.
LIST_RE = re.compile(
    r"(список|table of|индексирован|индексиру|индексация|интексирован|набор\s*\(|"
    r"\[\s*1\s*\.\.|\[\s*0\s*,)",
    re.IGNORECASE,
)


def fields_of(md: str) -> list[str]:
    """Required top-level field names of the record a card documents returning."""
    start = md.find(RETURNS_MARKER)
    if start < 0:
        return []
    # The block ends at the fenced-code terminator or at the example.
    end = min(
        (at for at in (md.find("```", start), md.find("-- пример", start)) if at > start),
        default=len(md),
    )
    block = md[start:end]
    # A container the prose calls a list, whatever its field lines look like.
    # Two lines, because the cards write the kind on the line after the marker
    # ("table or nil -- ... набор (индексируется с единицы) таблиц с полями:").
    header = block[: block.find("\n", block.find("\n") + 1) + 1]
    if LIST_RE.search(header):
        return []
    # The indented reading first, and whatever it finds stands: every card it
    # ever read keeps exactly its record. Column zero is asked only when it
    # found nothing AND the card's first field line is itself at column zero
    # (object.GetBuffInfo, whose only indented lines are its nested,
    # all-optional `producer`) -- a `key:` map, whose first field is indented,
    # stays the empty answer it always was.
    names = _collect(block, FIELD_RE)
    lines = block.split("\n")
    first = next((at for at, line in enumerate(lines[1:], 1) if COLUMN0_FIELD_RE.match(line)), None)
    if names or first is None or lines[first].startswith((" ", "\t")):
        return names
    if not TABLE_WORD_RE.search("\n".join(lines[:first])):
        return []
    return _collect(block, COLUMN0_FIELD_RE)


def _collect(block: str, field_re: re.Pattern[str]) -> list[str]:
    """The top-level field names `field_re` finds in one returns block."""
    # The TOP level is the shallowest indentation any field line in this block
    # uses -- not a fixed number of spaces. The cards are not consistent about
    # it (one writes the top level at one space and its nested records at three,
    # another at two and four), so an absolute rule hoisted a nested record's
    # fields onto its container and demanded that soulProgressLib.GetTalentGraph
    # answer `firstNodeId` at the top of the graph.
    depths = [
        len(line) - len(line.lstrip(" "))
        for line in block.split("\n")
        if field_re.match(line) and not CONTAINER_RE.search(line)
    ]
    top = min(depths) if depths else 0
    names: list[str] = []
    for line in block.split("\n"):
        if field_re.match(line) and len(line) - len(line.lstrip(" ")) > top:
            continue # a field of a nested record, not of this one
        # Only once fields have been seen: the same wording opens plenty of
        # blocks ("Если аддон не найден: false, если найден: table - таблица с
        # полями:"), and breaking there would drop the whole record. It is a
        # conditional APPENDIX that ends the required list, not a header.
        if names and (CONDITIONAL_RE.match(line) or SPECIAL_BUILD_RE.match(line)):
            break
        # A paragraph heading at column zero, after the record's own fields, is
        # the card moving on to describe a DIFFERENT table ("поля для таблиц с
        # количеством вариаций:"). Its fields are indented like the record's
        # own, so indentation alone cannot tell them apart -- and taking them
        # made the audit demand `skins` at the top of
        # remortCreation.GetAvatarTemplate.
        if names and line.rstrip().endswith(":") and not line.startswith((" ", "\t")):
            break
        matched = field_re.match(line)
        if matched is None or CONTAINER_RE.search(line):
            continue
        name = matched.group(1)
        # `key:` at the top level means the docs are describing the pairs of a
        # map, not the members of a record.
        if name == "key":
            return []
        # Only the TYPE half of the line decides, never the description: the
        # word "список" appears in plenty of prose about fields that are plain
        # booleans, and matching it there dropped ignoreAutoShard from the very
        # first record this tool was pointed at.
        typing = line.split(" - ", 1)[0]
        if LIST_RE.search(typing) or OPTIONAL_RE.search(typing):
            continue
        if name not in names:
            names.append(name)
    return names


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    cards = json.loads(Path(sys.argv[1]).read_text(encoding="utf-8"))["functions"]
    lines = [
        "# Generated by scripts/build-emu-api-shapes.py from resources/apidocs/api.json.",
        "# <qualified name><TAB><comma-separated top-level field names of the returned record>",
    ]
    # Containers and conditional fields which the flat parser cannot infer.
    # Their contents are checked by the nested Lua contracts in tests/api/.
    records = {
        "AvatarGetRecommendedStats": [],  # all three lists may be absent
        "BindingGetRebindConflict": ["isConflict"],
        "ChangeRoomGetPlayerIndexes": ["primary"],
        "ItemLibGetBonus": ["innateStats", "resistances", "miscStats", "specStats"],
        "ItemLibGetDressConditions": ["sysFirstCondition", "failedConditions"],
        "ItemLibGetDressToSlotConditions": ["sysFirstCondition", "failedConditions"],
    }
    for card in sorted(cards, key=lambda c: c["qual"]):
        names = records.get(card["file"], fields_of(card.get("md", "")))
        if names:
            lines.append(f"{card['qual']}\t{','.join(names)}")
    Path(sys.argv[2]).write_text("\n".join(lines) + "\n", encoding="utf-8")
    print(f"{len(lines) - 2} functions with a documented record shape")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
