#!/usr/bin/env bash
# Build the seven pinned upstream releases in isolated, networkless namespaces.
set -euo pipefail
editor=$(realpath "${1:?usage: run.sh EDITOR [COMMON_SCRIPTS] [GAME_ROOT]}")
here=$(realpath "$(dirname "$0")")
pins=$here/revisions.txt
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
common=()
if [[ -n ${2:-} ]]; then common=(--common "$2"); fi
while read -r sha name tag; do
    src="$work/src/$name"
    git init -q "$src"
    git -C "$src" fetch -q --depth=1 "https://github.com/sbulatnikov/$name.git" "refs/tags/$tag"
    test "$(git -C "$src" rev-parse "FETCH_HEAD^{commit}")" = "$sha"
    git -C "$src" checkout -q --detach "$sha"
    test "$(git -C "$src" rev-parse HEAD)" = "$sha"
    dest="/build/$name"
    if [[ $name == MyLabs ]]; then dest=/build; fi
    sandbox=(bwrap --unshare-all --die-with-parent --clearenv --setenv PATH /usr/bin
        --setenv HOME /tmp --setenv LANG C.UTF-8 --setenv LUA luajit
        --ro-bind /usr /usr --symlink usr/bin /bin --symlink usr/lib /lib
        --symlink usr/lib /lib64 --ro-bind /etc/fonts /etc/fonts
        --tmpfs /tmp --dev /dev --proc /proc --bind "$src" /project --chdir /project)
    for mode in 0 1; do
        stage="$work/out"
        if [[ $mode == 1 ]]; then stage="$work/debug"; fi
        mkdir -p "$stage/$name"
        "${sandbox[@]}" --setenv ALLODS_DEBUG "$mode" --bind "$stage" /build \
            python3 gen/assemble.py "$dest" </dev/null
        cmp "$src/addon-manifest.json" "$stage/$name/addon-manifest.json"
        "$editor" --emulate "$stage/$name" "${common[@]}" --ticks 90 --json </dev/null
    done
    "${sandbox[@]}" sh test/run.sh </dev/null
    "$editor" --check-release "$work/out/$name" --source "$src" --tag "$tag" "${common[@]}" --json </dev/null
    if [[ $name == TrackLink ]]; then
        "$editor" --export-addon "$work/out/$name" "$work/TrackLink.pak" </dev/null
        "${sandbox[@]}" --ro-bind "$work/TrackLink.pak" /TrackLink.pak \
            sh -ec 'python3 -m zipfile -e /TrackLink.pak /tmp/pak
                    python3 test/background.py /tmp/pak/Mods/Addons/TrackLink' </dev/null
        "$editor" --emulate "$work/out/$name" "${common[@]}" --test "$here/links.lua" \
            --scenario "$here/chat.json" --ticks 12 --json </dev/null
    elif [[ $name == RaidPartyLeader ]]; then
        "$editor" --emulate "$work/out/$name" "${common[@]}" --fixture "$here/raid.json" \
            --test "$here/raid.lua" --ticks 20 --json </dev/null
    elif [[ $name == MyrrhAlert ]]; then
        "$editor" --emulate "$work/out/$name" "${common[@]}" --test "$here/clicks.lua" \
            --ticks 12 --json </dev/null
    elif [[ $name == BestAutoAccept ]]; then
        "$editor" --emulate "$work/out/$name" "${common[@]}" --scenario "$here/vote.json" \
            --test "$here/vote.lua" --ticks 70 --json </dev/null
        if [[ -n ${3:-} ]]; then
            "$editor" --emulate "$work/out/$name" "${common[@]}" --game-root "$3" \
                --fixture "$here/role-card-world.json" --scenario "$here/role-card-steps.json" \
                --test "$here/role-card.lua" --ticks 66 --json </dev/null
        fi
    elif [[ $name == MyContacts ]]; then
        "$editor" --emulate "$work/out/$name" "${common[@]}" --fixture "$here/contacts.json" \
            --test "$here/contacts.lua" --ticks 2 --json </dev/null
    elif [[ $name == MyLabs ]]; then
        "$editor" --emulate "$work/out/$name" "${common[@]}" --fixture "$here/chest.json" \
            --scenario "$here/chest-ready.json" --test "$here/chest.lua" --ticks 42 --json </dev/null
    fi
    if [[ $name == StatsCopy ]]; then
        "$editor" --emulate "$work/out/$name" "${common[@]}" --test "$here/drag.lua" --ticks 5 \
            --config-out "$work/positions.json" --json </dev/null
        "$editor" --emulate "$work/out/$name" "${common[@]}" --test "$here/restore.lua" --ticks 5 \
            --config-in "$work/positions.json" --json </dev/null
    fi
    if [[ $name != RaidPartyLeader ]]; then
        python3 "$here/../../tools/aopanel_matrix.py" "$editor" "$work/out/$name" "${common[@]}" </dev/null
    fi
    for size in 1280x1024 1920x1080; do
        "$editor" --emulate "$work/out/$name" --screen "$size" --ticks 90 "${common[@]}" --json </dev/null
    done
done < "$pins"
