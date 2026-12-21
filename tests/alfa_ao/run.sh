#!/usr/bin/env bash
# Separate from offline CTest. Only the revision fetches use the network.
set -euo pipefail
editor=$(realpath "${1:?usage: run.sh EDITOR SAMPLE_COMMON [GAME_ROOT]}")
common=$(realpath "${2:?expected the SampleCommon directory}")
here=$(realpath "$(dirname "$0")")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
[[ -f "$common/CoreScripts/ClassesImplementation.lua" ]]
sandbox=(bwrap --unshare-all --die-with-parent --clearenv --setenv PATH /usr/bin
    --setenv HOME /tmp --setenv LANG C.UTF-8 --setenv QT_QPA_PLATFORM offscreen
    --ro-bind /usr /usr --symlink usr/bin /bin --symlink usr/lib /lib
    --symlink usr/lib /lib64 --ro-bind /etc/fonts /etc/fonts
    --tmpfs /tmp --dev /dev --proc /proc --chdir /tmp
    --ro-bind "$editor" /aas --ro-bind "$common" /common
    --ro-bind "$here" /tests --ro-bind "$here/../../resources/emu/scenario_dummy.json" /dummy.json)
if [[ -n ${3:-} ]]; then
    sandbox+=(--ro-bind "$3/data/Packs" /game/data/Packs
        --ro-bind "$common" /game/data/Mods/SampleCommon)
fi

# Avoid exporting the user's game configuration or any addon besides the one under test.
run() {
    local expected=$1 status=0
    shift
    "${sandbox[@]}" --ro-bind "$work/$name" "/addons/$name" /aas --emulate "/addons/$name" \
        --common /common "$@" --json </dev/null >"$work/report.json" || status=$?
    cat "$work/report.json"
    [[ $status == "$expected" ]]
    python3 - "$work/report.json" "$name" "$@" <<'PY'
import json
import sys
with open(sys.argv[1], encoding="utf-8") as report:
    data = json.load(report)
if sys.argv[2] == "TestTextContainer" and "--test" not in sys.argv:
    assert data["scriptsMissing"] == 1
    missing, dependent = data["loadErrors"]
    assert missing["chunk"].endswith("DnDManager.lua")
    assert dependent["chunk"].endswith("/test.lua") and "DnDManager" in dependent["message"]
    assert data["unimplemented"] == ["DnDManager"] and not data["handlerErrors"]
else:
    assert not data["scriptsMissing"] and not data["handlerErrors"] and not data["loadErrors"]
    if sys.argv[2] == "TestTextContainer":
        assert data["dndRegistrations"] == 1 and data["scriptsRun"] == 4
        assert not data["unimplemented"]
    if "--test" in sys.argv:
        assert data["test"]["passed"]
    if "--scenario" in sys.argv:
        assert data["scenario"]["done"] == data["scenario"]["steps"] == 89
        assert data["personalClaims"] == 0
    if "--stock-ui" in sys.argv:
        assert not data["standIns"]
        name = "ContextStable" if sys.argv[2] == "EasyMountFeed" else "AlchemyV2"
        assert name in data["stockForms"]
PY
}

while read -r sha name; do
    echo "$name ($sha)"
    archive="$work/$sha.tar.gz"
    curl -fsSL --retry 2 "https://codeload.github.com/Alfa-ao/$name/tar.gz/$sha" -o "$archive"
    python3 - "$archive" "$sha" "$work/$name" <<'PY'
from pathlib import Path
import sys
import tarfile

root = Path(sys.argv[3])
with tarfile.open(sys.argv[1]) as archive:
    if archive.pax_headers.get("comment") != sys.argv[2]:
        sys.exit("Archive does not match the pinned commit")
    for item in archive:
        if item.isdir():
            continue
        parts = Path(item.name).parts
        if not item.isfile() or Path(item.name).is_absolute() or ".." in parts or len(parts) < 2:
            sys.exit("Unexpected archive member: " + item.name)
        destination = root.joinpath(*parts[1:])
        destination.parent.mkdir(exist_ok=True, parents=True)
        with destination.open("xb") as file:
            file.write(archive.extractfile(item).read())
PY
    case "$name" in
        TestTextContainer|var_dump) ;; # No addon manifest.
        *) "${sandbox[@]}" --ro-bind "$work/$name" /addon /aas --deps check /addon ;;
    esac
    case "$name" in
        AA_AvatarDamageAlert)
            run 0 --test /tests/damage.lua --scenario /dummy.json --ticks 1200
            run 0 --test /tests/drag.lua --ticks 6 ;;
        Console) run 0 --test /tests/console.lua --ticks 90 ;;
        var_dump)
            run 0 --test /tests/common.lua --ticks 90
            python3 "$here/probes.py" "$work/$name" "${sandbox[@]}" ;;
        TestTextContainer)
            run 1 --ticks 90
            # 1.1.0 uses the native event API. Later releases expect advEvent,
            # which is not imported by the sample's descriptor.
            dnd=70cf59c12ea617c02ff1475a62b5cdb3394fd9fc
            curl -fsSL --retry 2 \
                "https://raw.githubusercontent.com/Alfa-ao/DnDManager/$dnd/src/DnDManager.lua" \
                -o "$work/$name/DnDManager.lua"
            python3 - "$work/$name/DnDManager.lua" <<'PYDND'
import hashlib
from pathlib import Path
import sys
if hashlib.sha256(Path(sys.argv[1]).read_bytes()).hexdigest() != (
        "16bd5ec560099e9baf22461928d4fbce6c910f96d3b43198b39bc08df18462fc"):
    sys.exit("Unexpected DnDManager source")
PYDND
            for screen in 1920x1080 1280x720; do
                run 0 --test /tests/container.lua --ticks 90 --screen "$screen"
            done ;;
        EasyMountFeed|LibreAlchemyV2)
            run 0 --ticks 90
            if [[ -n ${3:-} ]]; then
                run 0 --game-root /game --stock-ui client --ticks 90
            fi ;;
        Test) run 0 --ticks 90 ;;
        *) echo "Unexpected case: $name" >&2; exit 1 ;;
    esac
done < "$here/revisions.txt"
