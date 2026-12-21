#!/usr/bin/env bash
# Pin the emulator corpus: every addon of the live corpus (a folder of
# symlinks into working trees, ../emu-corpus) copied into a plain
# folder that nothing else moves. The corpus gates (cli_emulate_corpus{,_raid},
# the emu_addon ladder) compare against recorded baselines, and a working tree
# switched to a feature branch reds them without the emulator having changed.
#
# Git-backed addons come from their released branch (main, else master), not
# from whatever branch the tree is on, exported by `git archive` -- the files
# as committed, line endings included. What the addon's own build vendors and
# git ignores (a library copied in by a build script) is taken from the
# working tree, and only when the tree IS that revision: a tree on another
# branch built its artefacts for that branch, so the script refuses rather
# than pin an addon without them. Build folders stay out. Everything else is
# copied as it is. REVISIONS.txt beside the addons says where each came from.
#
# Usage: tools/pin-corpus.sh <live corpus> <new folder>
#
# Re-pinning is a deliberate step. The build guesses ONE fixed folder,
# ../emu-corpus-pinned, and keeps whatever folder its cache names
# while that folder exists -- a tree whose cached folder disappears falls back
# to the live farm. So: pin into a new folder; swap it into the fixed name
# (old one aside first); re-record the baselines with --write-baseline in a
# commit that names the revisions; prove the move came from the addons by
# running the previous release's binary over the same folder (its report must
# equal the current build's, _unstable fields aside); then drop the old one.
set -euo pipefail
if [[ $# -ne 2 ]]; then
    echo "usage: $0 <live corpus> <new folder>" >&2
    exit 2
fi
LIVE=$1
PIN=$2
if [[ -e "$PIN" ]]; then
    echo "refusing: $PIN exists" >&2
    exit 2
fi
mkdir -p "$PIN"
# A refusal half-way leaves nothing behind: a half-pinned folder would be
# refused on the next run, and worse, could be pointed at by mistake.
finished=0
trap '[[ $finished == 1 ]] || rm -rf "$PIN"' EXIT
REV="$PIN/REVISIONS.txt"
{
    echo "# Emulator corpus pinned $(date -u +%Y-%m-%dT%H:%MZ) from $LIVE"
    echo "# addon <TAB> source <TAB> revision"
} > "$REV"
for entry in "$LIVE"/*; do
    name=$(basename "$entry")
    target=$(readlink -f "$entry")
    top=$(git -C "$target" rev-parse --show-toplevel 2>/dev/null || true)
    if [[ -n "$top" ]]; then
        ref=""
        for candidate in main master; do
            if git -C "$top" rev-parse --verify -q "$candidate" > /dev/null; then
                ref=$candidate
                break
            fi
        done
        if [[ -z "$ref" ]]; then
            echo "refusing: $top has neither main nor master to pin $name from" >&2
            exit 1
        fi
        sha=$(git -C "$top" rev-parse --short=12 "$ref")
        sub=$(realpath --relative-to="$top" "$target")
        mkdir -p "$PIN/$name"
        if [[ "$sub" == "." ]]; then
            git -C "$top" archive "$ref" | tar -x -C "$PIN/$name"
        else
            git -C "$top" archive "$ref" "$sub" |
                tar -x -C "$PIN/$name" --strip-components="$(awk -F/ '{print NF}' <<< "$sub")"
        fi
        # The ignored files under the addon, NUL-separated: porcelain output
        # quotes a path with a space and escapes Cyrillic, -z does neither.
        ignored=()
        while IFS= read -r -d '' path; do
            path=${path%/}
            if [[ "$sub" == "." ]]; then rel=$path; else rel=${path#"$sub"/}; fi
            case "$rel" in build | build/*) continue ;; esac
            ignored+=("$rel")
        done < <(git -C "$top" ls-files --others --ignored --exclude-standard --directory -z -- "$sub")
        extra=""
        if ((${#ignored[@]} > 0)); then
            if [[ "$(git -C "$top" rev-parse HEAD)" != "$(git -C "$top" rev-parse "$ref")" ]]; then
                echo "refusing: $top is not at $ref, and $name needs files git ignores" \
                     "(${ignored[*]}) that only its own build puts in place -- check out $ref" \
                     "and build it, then pin again" >&2
                exit 1
            fi
            for rel in "${ignored[@]}"; do
                mkdir -p "$PIN/$name/$(dirname "$rel")"
                if [[ "$sub" == "." ]]; then
                    cp -rL "$top/$rel" "$PIN/$name/$rel"
                else
                    cp -rL "$top/$sub/$rel" "$PIN/$name/$rel"
                fi
                extra="$extra $rel"
            done
        fi
        printf '%s\t%s (%s)\t%s %s%s\n' "$name" "$top" "$sub" "$ref" "$sha" \
            "${extra:+ + ignored files from the tree:$extra}" >> "$REV"
    else
        cp -rL "$target" "$PIN/$name"
        printf '%s\t%s\tcopy (not under git)\n' "$name" "$target" >> "$REV"
    fi
done
finished=1
echo "pinned $(find "$PIN" -mindepth 1 -maxdepth 1 -type d | wc -l) addons into $PIN"
