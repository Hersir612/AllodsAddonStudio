#!/usr/bin/env python3
"""Build the embedded Allods API docs database (resources/apidocs/api.json).

Input: the Markdown API corpus from the Allods Lua API repository:
allods-lua-api, docs/api

Output: one compact JSON consumed by src/io/api_docs.h:
  functions / events / enums / types  — symbol cards (name, brief, full md)
  widgetPages                         — full md of the widget resource pages
  widgetFields                        — per (declaring type, field) docs for
                                        the inspector tooltips

Usage: scripts/build-api-db.py <api-md-dir> <out.json>
Example with a sibling checkout:
    python3 scripts/build-api-db.py ../allods-lua-api/docs/api resources/apidocs/api.json
"""

from __future__ import annotations

import json
import re
import sys
from pathlib import Path

FIELD_RE = re.compile(
    r"^[-*]\s+([A-Za-z_]\w*(?:\s*,\s*[A-Za-z_]\w*)*)\s*:\s*([^-—]+?)\s*[-—]\s*(.+)$"
)
# a bullet like "- sizingWidget - Виджет, по которому..." (no type signature);
# lowercase-first only, so type-catalog bullets ("- WidgetButton - кнопка") stay out
BARE_FIELD_RE = re.compile(r"^[-*]\s+([a-z_]\w*)\s+[-—]\s+(.+)$")
ENUM_VALUE_RE = re.compile(r"^[-*]\s+([A-Z][A-Z0-9_]{3,})\s*(?:[-—].*)?$")
TYPE_SWITCH_RE = re.compile(r"^[-*]\s+(Widget\w*)\s*[-—]\s*(.+)$")
FIELDS_HEADING_RE = re.compile(r"^#{2,4}\s+Поля\s+([A-Za-z]\w*)")
TITLE_RE = re.compile(r"^#\s+(.+)$")
KIND_LINE_RE = re.compile(r"^`\w+` · `@api/")
DEFAULT_RE = re.compile(r"[Пп]о умолчанию[ :-]*([^,.;]+)")
FUNC_TITLE_RE = re.compile(r"^(?:([A-Za-z_]\w*)([.:]))?([A-Za-z_]\w*)\s*(\(.*\))?\s*$")


def read_card(path: Path) -> tuple[str, str, list[str]]:
    """Return (title, body-md, categories). Body keeps the title, drops the
    kind/footer boilerplate."""
    text = path.read_text(encoding="utf-8")
    lines = text.splitlines()
    title = next((match[1].strip() for line in lines if (match := TITLE_RE.match(line))), "")
    body: list[str] = []
    cats: list[str] = []
    for line in lines:
        if line.startswith("## page was renamed from "):
            continue
        if KIND_LINE_RE.match(line.strip()):
            continue
        if line.startswith("Категории:"):
            cats = [c.strip() for c in line[len("Категории:"):].split(",") if c.strip()]
            continue
        if line.startswith("## BlurpSearch:"):
            continue
        body.append(line)
    # collapse a trailing --- separator left before the categories footer
    while body and body[-1].strip() in ("", "---"):
        body.pop()
    return title, "\n".join(body).strip() + "\n", cats


def first_paragraph(body: str) -> str:
    for line in body.splitlines()[1:]:
        s = line.strip()
        if s and not s.startswith(("#", "```", "-", "*", "|")):
            return s
    return ""


def parse_function(path: Path) -> dict | None:
    title, body, cats = read_card(path)
    # Missing headings and owners in the 18.0 archive. Keep the original
    # Markdown as evidence; repair only the signature used by consumers.
    overrides = {
        "RaidMapVarsSaveResponse": "raid.MapVarsSaveResponse( value )",
        "ItemLibGetDressConditions": "itemLib.GetDressConditions( itemId [, ignoredConditions] )",
        "ItemLibGetDressToSlotConditions": "itemLib.GetDressToSlotConditions( itemId, dressSlot [, ignoredConditions] )",
        "TextContainerPopFront": "TextContainerSafe:PopFront( self )",
        "WidgetRotateWithChildren": "WidgetSafe:RotateWithChildren( self, angle )",
    }
    title = overrides.get(path.stem, title)
    if path.stem == "AvatarGetItemClassList" and title.startswith("GetItemClassList("):
        title = "avatar." + title
    if path.stem == "ObjectSetControl3DForProjected" and title.startswith("SetControl"):
        title = "object." + title
    if path.stem.startswith("UserMods") and "ConfigSection(" in title and "." not in title:
        title = "userMods." + title
    if not title:  # a couple of cards lack the "# ..." heading — use the stem
        title = path.stem
        body = f"# {title}\n\n{body}"
    m = FUNC_TITLE_RE.match(title.replace(": ", ":").replace("<ReactionName>", ""))
    if not m:
        return None
    owner, sep, name, args = m.group(1), m.group(2), m.group(3), m.group(4) or "()"
    # This control-3D card drops the owner from its title; the declaration
    # section and the usage example agree that it belongs to object.
    if not owner and path.stem == "ObjectDetachAllWidgets3D" and "object.DetachAllWidgets3D(" in body:
        owner, sep = "object", "."
    qual = f"{owner}{sep}{name}" if owner else name
    entry = {
        "name": name,
        "qual": qual,
        "sig": f"{qual}{args}",
        "brief": first_paragraph(body),
        "md": body,
        "file": path.stem,
    }
    if owner and sep == ".":
        entry["lib"] = owner
    if cats:
        entry["cats"] = cats
    return entry


def parse_symbol(path: Path, name_override: str | None = None) -> dict:
    title, body, cats = read_card(path)
    name = name_override or title.split("(")[0].split(".")[0].strip().strip('"').rstrip(":")
    entry = {
        "name": name,
        "brief": first_paragraph(body),
        "md": body,
        "file": path.stem,
    }
    if cats:
        entry["cats"] = cats
    return entry


def apply_player_id_errata(db: dict) -> None:
    """Keep the corrected 18.0 identity types in cards with stale declarations."""
    source = next((card["md"] for card in db["types"] if card["file"] == "UniqueId"), "")
    if "18.0" not in source:
        return
    for card in db["functions"]:
        if card["qual"] == "unit.GetPlayerValuedObject":
            card["md"] = card["md"].replace("\nuniqueId: WString -", "\nuniqueId: UniqueId -")
        elif card["qual"] == "loot.SelectWinnerForLoot":
            card["md"] = card["md"].replace("\nwinnerId: ObjectId (not nil) -",
                                            "\nwinnerId: ObjectId or UniqueId -")

def apply_runtime_errata(db: dict) -> None:
    version = next((card["md"] for card in db["types"] if card["file"] == "UniqueId"), "")
    if "18.0" not in version:
        return
    for card in db["types"]:
        if card["file"] != "LuaApiRuntime" or "luajit-2.0.5" not in card["md"]:
            continue
        card["md"] = card["md"].replace("'" * 3 + "luajit-2.0.5" + "'" * 3, "LuaJIT 2.1-rolling")
        card["md"] += (
            "\n## Синтаксис LuaJIT в 18.0\n\n"
            "Клиент основан на августовской ревизии LuaJIT 2.1. "
            "Бэкпорт добавил битовые и логические операторы, тернарное выражение, "
            "операторы `?.` и `??`, составные присваивания, `continue`, `const`, "
            "короткие функции и подчёркивания в числовых литералах. "
            "[Перечень и совместимость байткода](https://github.com/LuaJIT/LuaJIT/issues/1476).\n"
        )



def parse_enum(path: Path) -> dict:
    entry = parse_symbol(path, name_override=path.stem)
    values = re.findall(r'^"([^"]+)",?[ \t]*(?:[-—].*)?$', entry["md"], flags=re.M)
    if values:
        entry["values"] = values
    return entry


def canonical_widget_type(name: str) -> str:
    """Page titles drop the Widget prefix ("Button", "TextView") — restore it
    so keys match the XDB tags the model uses."""
    return name if name.startswith("Widget") else "Widget" + name


def parse_widget_page(path: Path) -> tuple[str, str, list[dict]]:
    """Return (canonical type of the page, full md, field entries)."""
    title, body, _cats = read_card(path)
    page_type = canonical_widget_type(title.split(".")[0].split()[0].strip())
    # Both pages are titled ET_... despite covering distinct families.
    if page_type == "WidgetET_":
        page_type = canonical_widget_type(path.stem)
    fields: list[dict] = []
    ctx = page_type
    last_field: dict | None = None
    in_code = False
    enum_field: dict | None = None

    def emit(names: str, sig: str, doc: str) -> None:
        nonlocal last_field
        for name in (n.strip() for n in names.split(",")):
            entry = {"type": ctx, "name": name, "doc": doc, "page": page_type}
            if sig:
                entry["sig"] = sig
            dm = DEFAULT_RE.search(doc)
            if dm:
                entry["default"] = dm.group(1).strip()
            fields.append(entry)
            last_field = entry

    for raw in body.splitlines():
        line = raw.strip()
        if line.startswith("```"):
            in_code = not in_code
            if not in_code:
                enum_field = None
            continue
        if variants := re.fullmatch(r"Варианты (\w+):", line):
            enum_field = next((f for f in reversed(fields)
                               if f["name"].casefold() == variants[1].casefold()), None)
            continue
        if in_code and enum_field is not None:
            if value := ENUM_VALUE_RE.match("- " + line):
                enum_field.setdefault("values", []).append(value[1])
            continue
        m = FIELDS_HEADING_RE.match(line)
        if m:
            ctx = canonical_widget_type(m.group(1))
            last_field = None
            continue
        m = FIELD_RE.match(line)
        if m is None and in_code:
            m = FIELD_RE.match("- " + line)
        if m:
            names, sig, doc = m.group(1), m.group(2).strip(), m.group(3).strip()
            emit(names, sig, doc)
            # "X, Y: WidgetPlacement - ... Поля:" — the bullets that follow
            # describe the nested type's own fields
            if doc.rstrip().endswith("оля:") and re.fullmatch(r"Widget\w+", sig):
                ctx = sig
                last_field = None
            continue
        m = TYPE_SWITCH_RE.match(line)
        if m and ("оля:" in m.group(2) or m.group(2).rstrip().endswith(":")):
            ctx = m.group(1)
            last_field = None
            continue
        m = BARE_FIELD_RE.match(line)
        if m:
            emit(m.group(1), "", m.group(2).strip())
            continue
        m = ENUM_VALUE_RE.match(line)
        if m and last_field is not None:
            last_field.setdefault("values", []).append(m.group(1))
            continue
    return page_type, body, fields


def main() -> int:
    if len(sys.argv) != 3:
        print(__doc__, file=sys.stderr)
        return 2
    api_dir = Path(sys.argv[1])
    out_path = Path(sys.argv[2])
    for sub in ("functions", "events", "enums", "types", "widgets"):
        if not (api_dir / sub).is_dir():
            print(f"error: {api_dir}/{sub} not found", file=sys.stderr)
            return 2

    db: dict = {
        "functions": [],
        "events": [],
        "enums": [],
        "types": [],
        "widgetPages": {},
        "widgetFields": [],
    }
    skipped: list[str] = []
    for path in sorted((api_dir / "functions").glob("*.md")):
        entry = parse_function(path)
        if entry:
            db["functions"].append(entry)
        else:
            skipped.append(path.name)
    for path in sorted((api_dir / "events").glob("*.md")):
        db["events"].append(parse_symbol(path))
    for path in sorted((api_dir / "enums").glob("*.md")):
        db["enums"].append(parse_enum(path))
    for path in sorted((api_dir / "types").glob("*.md")):
        db["types"].append(parse_symbol(path, name_override=path.stem))
    apply_player_id_errata(db)
    apply_runtime_errata(db)
    for path in sorted((api_dir / "widgets").glob("*.md")):
        page_type, body, fields = parse_widget_page(path)
        if page_type in db["widgetPages"]:
            raise ValueError(f"duplicate widget key {page_type}: {path}")
        db["widgetPages"][page_type] = {"file": path.stem, "md": body}
        db["widgetFields"].extend(fields)

    if skipped:
        raise ValueError(f"unparsed functions: {skipped}")
    out_path.parent.mkdir(parents=True, exist_ok=True)
    out_path.write_text(
        json.dumps(db, ensure_ascii=False, separators=(",", ":")), encoding="utf-8"
    )

    n_fields = len(db["widgetFields"])
    n_types = len({f["type"] for f in db["widgetFields"]})
    print(
        f"functions={len(db['functions'])} events={len(db['events'])} "
        f"enums={len(db['enums'])} types={len(db['types'])} "
        f"widgetPages={len(db['widgetPages'])} widgetFields={n_fields} "
        f"(in {n_types} types) -> {out_path} "
        f"({out_path.stat().st_size // 1024} KiB)"
    )
    if skipped:
        print(f"skipped (unparsable titles): {skipped}", file=sys.stderr)
    return 0


if __name__ == "__main__":
    sys.exit(main())
