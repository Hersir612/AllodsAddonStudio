"""Offline Forge CLI checks using temporary addons and local revision archives."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
import zipfile


EDITOR = Path(sys.argv[1]).resolve()
DESC = "AddonDesc.(UIAddon).xdb"
LOCK = "Packages/packages.json"
GITHUB = "github.com"
GITLAB = "gitlab.timurlyashev.su"
PROJECT = "Author/Logging"
VERSION = "v1.0.0"
RELEASE = "a" * 40
SCRIPT = "Packages/Author/Debug/lib.lua"


def save(path, data):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(json.dumps(data, ensure_ascii=False, indent=2), encoding="utf-8")


def load(path):
    return json.loads(path.read_text(encoding="utf-8"))


def snapshot(root):
    return {f.relative_to(root): f.read_bytes() for f in root.rglob("*") if f.is_file()}


def run(folder, command, *args, fail=False):
    """Treat an abort, a timeout and a missing JSON response as test failures."""
    environment = dict(os.environ, AAS_DEPS_CACHE=str(folder.parent / "cache"),
                       XDG_CACHE_HOME=str(folder.parent / "xdg-cache"),
                       XDG_CONFIG_HOME=str(folder.parent / "xdg-config"))
    before = snapshot(folder)
    result = subprocess.run([EDITOR, "--deps", command, folder, *args, "--json"],
                            env=environment, capture_output=True, timeout=20)
    assert result.returncode == (1 if fail else 0), result
    report = json.loads(result.stdout)
    assert report["ok"] == (not fail) and bool(report["errors"]) == fail, report
    if fail or command == "check" or "--dry-run" in args:
        assert snapshot(folder) == before, result


def addon(root, name):
    folder = root / name
    folder.mkdir()
    (folder / DESC).write_text(f"""<?xml version="1.0" encoding="UTF-8"?>
<UIAddon>
  <Name>{name}</Name>
  <userAddonInfo><author>Tester</author><version>1.0.0</version></userAddonInfo>
  <ScriptFileRefs><Item href="Z.lua"/><Item href="A.lua"/></ScriptFileRefs>
  <Custom><Item key="unrelated">сохранить</Item></Custom>
</UIAddon>""", encoding="utf-8")
    (folder / "Z.lua").write_text("local first = true\n", encoding="utf-8")
    (folder / "A.lua").write_text("local second = true\n", encoding="utf-8")
    return folder


def order(folder):
    root = ET.parse(folder / DESC)
    assert root.findtext("Custom/Item[@key='unrelated']") == "сохранить"
    return [item.attrib["href"] for item in root.findall("ScriptFileRefs/Item")]


def archive(folder, project, commit, forge, files, source=GITHUB):
    path = folder.parent / "cache" / source / project / f"{commit}.zip"
    path.parent.mkdir(parents=True, exist_ok=True)
    with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
        prefix = project.split("/")[-1] + "-" + commit + "/"
        z.writestr(prefix + "forge.json", json.dumps(forge))
        for filename, contents in files.items():
            z.writestr(prefix + filename, contents)


def manifest(folder, packages, legacy=False):
    data = {"type": "Addon", "name": folder.name, "version": "1.0.0" if legacy else "v2",
            "require": {"api": "18.0.00.30", "useCommonScripts": True},
            "files" if legacy else "ScriptFileRefs": {"Z.lua": 10, "A.lua": 10},
            "extra": {"label": "Пример"}}
    sources = {}
    for package in packages:
        data["require"][package["tag"]] = package["version"]
        if package.get("source"):
            sources[package["tag"]] = package["source"]
    if sources:
        data["aas"] = {"sources": sources}
    save(folder / "forge.json", data)
    save(folder / LOCK, {"version": "v2", "packages": packages})


def check_init(root):
    folder = addon(root, "Fresh")
    run(folder, "check", fail=True)
    original = (folder / DESC).read_bytes()
    run(folder, "init", "--dry-run")
    run(folder, "init")
    created = load(folder / "forge.json")
    assert created["version"] == "v2" and created["type"] == "Addon"
    assert set(created["ScriptFileRefs"]) == {"Z.lua", "A.lua"}
    assert (folder / DESC).read_bytes() == original
    run(folder, "check")
    (folder / "Z.lua").unlink()
    run(folder, "check", fail=True)
    (folder / "forge.json").write_text("{", encoding="utf-8")
    run(folder, "install", "--offline", fail=True)


def check_xdb_fragments(root):
    folder = addon(root, "Fragments")
    desc = folder / DESC
    resource = folder / "StockMarks.(UIRelatedTextures).xdb"
    resource.write_bytes(b"<UIRelatedTextures/>")
    href = resource.name + "#xpointer(/UIRelatedTextures)"
    group = (f'<texturesGroups><Item><groupName>Stock</groupName>'
             f'<textures href="{href}"/></Item></texturesGroups>')
    desc.write_text(desc.read_text(encoding="utf-8").replace("</UIAddon>", group + "</UIAddon>"),
                    encoding="utf-8")
    original = desc.read_bytes()
    run(folder, "init")
    assert load(folder / "forge.json")["texturesGroups"]["Stock"] == href
    run(folder, "check")
    run(folder, "install", "--offline")
    assert desc.read_bytes() == original
    resource.unlink()
    run(folder, "check", fail=True)


def check_encoding(root):
    for encoding in ("windows-1251", "UTF-16"):
        folder = addon(root, encoding)
        desc = folder / DESC
        original = desc.read_text(encoding="utf-8").replace("UTF-8", encoding)
        desc.write_bytes(original.replace("Tester", "Автор").encode(encoding))
        run(folder, "init")
        data = load(folder / "forge.json")
        assert data["userAddonInfo"]["author"] == "Автор"
        data["userAddonInfo"]["version"] = "2.0"
        save(folder / "forge.json", data)
        run(folder, "install", "--offline")
        run(folder, "check")
        assert ET.parse(desc).findtext("userAddonInfo/author") == "Автор"


def check_install(root, legacy):
    folder = addon(root, "Legacy" if legacy else "Current")
    library = {"type": "Library", "version": "v2", "name": "Debug",
               "files" if legacy else "ScriptFileRefs": {
                   "/Mods/SampleCommon/CoreScripts/AddonBase.lua": 100, "lib.lua": 20},
               "styleSheets": ["styles.xdb#xpointer(/WidgetCss)"],
               "textsGroups": {"rus": "ru.xdb"},
               "execute": {"unpack": ["lib.lua", "COPYING.txt"]}}
    locked = dict(library, tag=PROJECT, version=VERSION, sha=RELEASE)
    manifest(folder, [locked], legacy)
    contents = b"local log = true\r\n"
    archive(folder, PROJECT, RELEASE, library,
            {"lib.lua": contents, "COPYING.txt": "License", "unlisted.lua": "error()",
             "styles.xdb": "<WidgetCss/>", "ru.xdb": "<UIRelatedTexts/>"})
    run(folder, "check", fail=True)
    run(folder, "install", "--offline", "--dry-run")
    run(folder, "install", "--offline")
    assert order(folder) == [SCRIPT, "Z.lua", "A.lua"]
    desc = ET.parse(folder / DESC)
    assert '  <Custom><Item key="unrelated">сохранить</Item></Custom>' in (
        folder / DESC).read_text(encoding="utf-8")
    assert desc.findtext("userAddonInfo/useCommonScripts") == "true"
    assert desc.find("styleSheets/Item").get("href") == (
        "Packages/Author/Debug/styles.xdb#xpointer(/WidgetCss)")
    assert desc.findtext("textsGroups/Item/groupName") == "rus"
    assert desc.find("textsGroups/Item/texts").get("href") == "Packages/Author/Debug/ru.xdb"
    script = folder / SCRIPT
    assert script.read_bytes() == contents
    assert (script.parent / "COPYING.txt").read_bytes() == b"License"
    assert not (script.parent / "unlisted.lua").exists()
    assert load(folder / "forge.json")["extra"] == {"label": "Пример"}
    package, = load(folder / LOCK)["packages"]
    assert (package["tag"], package["version"], package["sha"]) == (PROJECT, VERSION, RELEASE)
    run(folder, "check")

    script.write_bytes(b"local hand_edit = true")
    run(folder, "check", fail=True)
    run(folder, "restore", "--offline", fail=True)
    run(folder, "remove", PROJECT, "--offline", fail=True)
    script.unlink()
    run(folder, "check", fail=True)
    run(folder, "restore", "--offline")
    assert script.read_bytes() == contents
    run(folder, "check")
    before = {path: (folder / path).read_bytes() for path in (DESC, "forge.json", LOCK, SCRIPT)}
    run(folder, "remove", PROJECT, "--offline")
    assert order(folder) == ["Z.lua", "A.lua"]
    assert not script.exists()
    assert PROJECT not in load(folder / "forge.json").get("require", {})
    unchanged = (folder / DESC).read_bytes()
    (folder / DESC).write_bytes(unchanged + b"\n")
    run(folder, "rollback", fail=True)
    (folder / DESC).write_bytes(unchanged)
    run(folder, "rollback")
    assert all((folder / path).read_bytes() == data for path, data in before.items())
    run(folder, "check")


def check_sources(root):
    folder = addon(root, "GitLab")
    project = "ltr/Bridge"
    commit = "b" * 40
    library = {"type": "Library", "name": "Bridge", "version": "v2",
               "ScriptFileRefs": {"base.lua": 25}}
    locked = dict(library, tag=project, source=GITLAB, version=VERSION, sha=commit)
    manifest(folder, [locked])
    archive(folder, project, commit, library, {"base.lua": "error()"})
    run(folder, "install", "--offline", fail=True)
    archive(folder, project, commit, library, {"base.lua": "local ok = true"}, GITLAB)
    run(folder, "install", "--offline")
    script = "Packages/ltr/Bridge/base.lua"
    assert order(folder) == [script, "Z.lua", "A.lua"]
    assert (folder / script).read_bytes() == b"local ok = true"
    assert load(folder / LOCK)["packages"][0]["source"] == GITLAB
    run(folder, "check")
    archive(folder, project, commit, library, {"base.lua": "modified"}, GITLAB)
    run(folder, "restore", "--offline", fail=True)
    data = load(folder / "forge.json")
    data["require"] = []
    save(folder / "forge.json", data)
    run(folder, "install", "--offline", fail=True)


def check_explicit_common(root):
    folder = addon(root, "Explicit")
    common = "/Mods/SampleCommon/CoreScripts/AddonBase.lua"
    library = {"type": "Library", "name": "Debug", "version": "v2",
               "ScriptFileRefs": {common: 100, "lib.lua": 20}}
    manifest(folder, [dict(library, tag=PROJECT, version=VERSION, sha=RELEASE)])
    data = load(folder / "forge.json")
    data["require"]["useCommonScripts"] = False
    save(folder / "forge.json", data)
    archive(folder, PROJECT, RELEASE, library, {"lib.lua": "local debug = true"})
    run(folder, "install", "--offline")
    assert order(folder) == [common, SCRIPT, "Z.lua", "A.lua"]
    run(folder, "check")
    data["ScriptFileRefs"][SCRIPT] = 20
    save(folder / "forge.json", data)
    run(folder, "remove", PROJECT, "--offline", fail=True)
    del data["ScriptFileRefs"][SCRIPT]
    save(folder / "forge.json", data)
    run(folder, "remove", PROJECT, "--offline")
    assert order(folder) == ["Z.lua", "A.lua"]
    run(folder, "check")


def check_graph(root):
    folder = addon(root, "Graph")
    base_id = "Author/Base"
    base_sha = "c" * 40
    base = {"type": "Library", "version": "v2", "name": "Base",
            "ScriptFileRefs": {"base.lua": 30}}
    child = {"type": "Library", "version": "v2", "name": "Debug",
             "require": {base_id: VERSION}, "ScriptFileRefs": {"lib.lua": 20}}
    manifest(folder, [dict(child, tag=PROJECT, version=VERSION, sha=RELEASE),
                      dict(base, tag=base_id, version=VERSION, sha=base_sha)])
    archive(folder, PROJECT, RELEASE, child, {"lib.lua": "local debug = true"})
    # The second archive is absent. Nothing from the first may be left in the project.
    run(folder, "install", "--offline", fail=True)
    archive(folder, base_id, base_sha, dict(base, require={PROJECT: VERSION}),
            {"base.lua": "local base = true"})
    run(folder, "install", "--offline", fail=True)
    archive(folder, base_id, base_sha, base, {"base.lua": "local base = true"})
    run(folder, "install", "--offline")
    assert order(folder) == ["Packages/Author/Base/base.lua", SCRIPT, "Z.lua", "A.lua"]
    run(folder, "check")


def check_paths(root):
    folder = addon(root, "Unsafe")
    outside = root / "outside.lua"
    outside.write_bytes(b"untouched")
    for path in ("../outside.lua", "/outside.lua", "C:/outside.lua", "sub/../../outside.lua"):
        library = {"type": "Library", "name": "Debug", "version": "v2",
                   "ScriptFileRefs": {"lib.lua": 20}, "execute": {"unpack": [path]}}
        manifest(folder, [dict(library, tag=PROJECT, version=VERSION, sha=RELEASE)])
        archive(folder, PROJECT, RELEASE, library, {"lib.lua": "", "outside.lua": ""})
        run(folder, "install", "--offline", fail=True)
        assert outside.read_bytes() == b"untouched"


def check_local_libraries(root, ace, ouf):
    """Optional integration with local library checkouts."""
    folder = addon(root, "LibraryTest")
    desc = folder / DESC
    desc.write_text(desc.read_text(encoding="utf-8").replace(
        "<ScriptFileRefs>", '<Form href="Main.(WidgetForm).xdb"/><ScriptFileRefs>'),
        encoding="utf-8")
    (folder / "Main.(WidgetForm).xdb").write_text(
        '<WidgetForm><Name>Main</Name><Children><Item href="Packages/ltr/LibAce-Allods/'
        'Libs/AceGUI-Allods/Widgets/AceGUIHost.(WidgetPanel).xdb"/></Children></WidgetForm>',
        encoding="utf-8")
    (folder / "A.lua").write_text("""
assert(LibStub("AceEvent-3.0"))
assert(LibStub("oUF-Allods"))
local host = assert(mainForm:GetChildUnchecked("AceGUIHost", false))
assert(host:GetChildUnchecked("AceGUIButton", false))
local backend = assert(LibStub("AceGUI-Allods").AllodsBackend)
backend:SetHost(host)
backend:RegisterReactions()
""", encoding="utf-8")
    direct = "ltr/oUF-Allods"
    versions = {**load(ouf / "forge.json")["require"], direct: "v1.1.1"}
    save(folder / "forge.json", {
        "type": "Addon", "name": folder.name, "version": "v2",
        "require": {direct: versions[direct]}, "aas": {"sources": {direct: GITLAB}},
        "ScriptFileRefs": {"Z.lua": 10, "A.lua": 0},
    })
    packages = []
    expected = []
    # The revision IDs are synthetic, local to this temporary cache.
    for source, commit in ((ace, "d" * 40), (ouf, "e" * 40)):
        library = load(source / "forge.json")
        project = "ltr/" + library["name"]
        files = {path: (source / path).read_bytes() for path in library["execute"]["unpack"]}
        archive(folder, project, commit, library, files, GITLAB)
        packages.append(dict(library, tag=project, source=GITLAB,
                             version=versions[project], sha=commit))
        expected.extend("Packages/" + project + "/" + key for key in library["ScriptFileRefs"])
    save(folder / LOCK, {"version": "v2", "packages": packages})
    run(folder, "install", "--offline")
    run(folder, "check")
    assert order(folder) == [*expected, "Z.lua", "A.lua"]
    clean = load(folder / "forge.json")
    for path in ("Libs/LibStub/LibStub.lua", "Libs/oUF-Allods.lua"):
        vendored = folder / path
        vendored.parent.mkdir(parents=True, exist_ok=True)
        vendored.write_text("local duplicate = true", encoding="utf-8")
        data = load(folder / "forge.json")
        data["ScriptFileRefs"][path] = 50
        save(folder / "forge.json", data)
        run(folder, "install", "--offline", fail=True)
        save(folder / "forge.json", clean)
        vendored.unlink()
    result = subprocess.run([EDITOR, "--emulate", folder, "--ticks", "90", "--json"],
                            capture_output=True, timeout=30)
    assert result.returncode == 0, result
    report = json.loads(result.stdout)
    assert not report["handlerErrors"] and not report["loadErrors"], report
    assert report["scriptsMissing"] == 0 and report["scriptsRun"] == len(expected) + 2, report


with tempfile.TemporaryDirectory() as work:
    root = Path(work)
    check_init(root)
    check_xdb_fragments(root)
    check_encoding(root)
    check_install(root, legacy=False)
    check_install(root, legacy=True)
    check_sources(root)
    check_explicit_common(root)
    check_graph(root)
    check_paths(root)
    if len(sys.argv) > 2:
        check_local_libraries(root, *map(Path, sys.argv[2:]))
