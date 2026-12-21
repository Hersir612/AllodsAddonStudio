#!/usr/bin/env bash
# The clang-tidy gate: BINARY — zero diagnostics or a non-zero exit. There is
# no baseline to drift against (the simulacrum lesson: while a baseline stood,
# the layout crept in both directions and nobody caught it).
#
# clang cannot parse -freflection/-fcontracts, so the gate runs on a COPY of
# compile_commands.json with those flags stripped; TUs whose code needs the
# reflective syntax itself (^^ / [[=…]] / template for) are skipped by the
# direct-include heuristic below and are guarded by -Werror and review only.
#
# Known traps, all inherited from simulacrum's tools/run_tidy.sh:
#   * git pathspec 'src/*.cpp' already crosses '/'; the '**' form silently
#     drops TUs living directly in src/.
#   * the TU list comes from git ls-files — an untracked new file is NOT
#     measured until `git add`.
#   * headers repeat per including TU and note: lines carry paths too, so
#     diagnostics are counted as unique file:line:col of ' error: ' lines.
#   * measure only on a BUILT tree: missing generated headers abort parses
#     and quietly undercount.
set -u
cd "$(dirname "$0")/.."

BUILD_DIR="${1:-build}"
built_only=0
if [[ "${2:-}" == "--built-only" ]]; then
    built_only=1
elif [[ -n "${2:-}" ]]; then
    echo "run_tidy: unknown argument '$2' (usage: run_tidy.sh [build-dir] [--built-only])" >&2
    exit 2
fi
if [[ ! -f "$BUILD_DIR/compile_commands.json" ]]; then
    echo "run_tidy: $BUILD_DIR/compile_commands.json not found (configure with CMAKE_EXPORT_COMPILE_COMMANDS=ON)" >&2
    exit 2
fi

TIDY_DIR="$BUILD_DIR/tidy"
mkdir -p "$TIDY_DIR"
sed -e 's/ -freflection//g' \
    -e 's/ -fcontracts//g' \
    -e 's/ -fcontract-evaluation-semantic=[a-z_]*//g' \
    -e 's/ -DAOUI_USE_CONTRACTS//g' \
    -e 's/ -mno-direct-extern-access//g' \
    -e 's/ -Wno-sfinae-incomplete//g' \
    "$BUILD_DIR/compile_commands.json" >"$TIDY_DIR/compile_commands.json"

mapfile -t sources < <(git ls-files 'src/*.cpp' 'tests/*.cpp')
tidy_sources=()
# What the gate cannot see is counted out loud, so that the blind zone growing
# (a TU starting to include reflect/ or the model's engines directly) shows up in the gate's own
# output instead of in nobody's.
blind_tus=0
blind_lines=0
for f in "${sources[@]}"; do
    # Reflective TUs: anything that includes the P2996 machinery directly.
    # (Transitive reach through model/ headers is handled by the annotation
    # macro gate — see reflect/annotations.h.)
    # The engines that walk the model by reflection live beside it since the
    # layers were untangled (model/xml.h and friends): same machinery, so the
    # same band.
    if grep -qE '#include ["<](reflect/|meta>|model/(xml|inspect|diff|graph_diff)\.h")' "$f"; then
        echo "skip (reflection): $f"
        blind_tus=$((blind_tus + 1))
        blind_lines=$((blind_lines + $(wc -l <"$f")))
        continue
    fi
    # TUs the host build does not compile (aoui-updater is a WIN32 target, so
    # updater_win.cpp is Windows-only) have NO entry in compile_commands.json.
    # clang-tidy parses such a file anyway — with default flags, a fatal missing
    # <windows.h> and a recovery AST — and then reports diagnostics the real
    # (mingw) parse never produces: in a poisoned TU even `std::wstring + L"…"`
    # comes out as pointer arithmetic. Measuring them here is chasing phantoms;
    # -Werror on the cross band is what holds them. The test is membership in
    # the database, NOT "#include <windows.h>": ProgressToast/crash_handler
    # include it behind _WIN32 and ARE built (and measured) on the host.
    if ! grep -qF "\"$PWD/$f\"" "$TIDY_DIR/compile_commands.json"; then
        echo "skip (not built on this host): $f"
        continue
    fi
    # --built-only, for a tree that builds only some of its targets (the cross
    # band builds the two shipped ones): a test TU there has an entry in the
    # database and no object, or an object left over from months ago -- and no
    # current .moc either, which clang reports as an error the count below
    # would take for a diagnostic. An object newer than its source is the
    # evidence that THIS tree can parse the TU as it is now. The host gate
    # runs without the flag and skips nothing here: there an unbuilt TU must
    # stay a loud failure, not a quiet skip.
    if ((built_only == 1)); then
        current=0
        while IFS= read -r object; do
            # Makefile generators write the object path relative to the build
            # dir, Ninja writes it absolute; both name the same file.
            [[ "$object" == /* ]] || object="$BUILD_DIR/$object"
            if [[ "$object" -nt "$f" ]]; then
                current=1
                break
            fi
        done < <(grep -A1 -F "\"file\": \"$PWD/$f\"" "$TIDY_DIR/compile_commands.json" |
            sed -n 's/^ *"output": "\(.*\)"$/\1/p')
        if ((current == 0)); then
            echo "skip (no current object in $BUILD_DIR): $f"
            continue
        fi
    fi
    tidy_sources+=("$f")
done

echo "blind zone (reflective TUs clang cannot parse; held by -Werror and review): $blind_tus TU(s), $blind_lines line(s)"

# A gate that measured nothing has not passed. (A --built-only run over a tree
# whose objects it could not find used to end in "clean: 0 TU(s)".)
if ((${#tidy_sources[@]} == 0)); then
    echo "run_tidy: no translation unit left to measure in $BUILD_DIR -- nothing was checked" >&2
    exit 2
fi

# One clang-tidy per TU, fanned out over the box: the single-invocation form
# this was ported from is SEQUENTIAL, and ~180 Qt-heavy TUs take it half an
# hour on a machine with 72 idle cores. Per-file logs are concatenated after
# the fan-out, so the counting below is unchanged.
log="$TIDY_DIR/tidy.log"
outdir="$TIDY_DIR/out"
rm -rf "$outdir"
mkdir -p "$outdir"
jobs=${AOUI_TIDY_JOBS:-$(nproc)}
#
# A clang-tidy that CRASHES on a TU (killed by a signal: exit >= 128) wrote no
# diagnostics, and counting its log would call the TU clean without having
# measured it -- it happened on EmulatorSession.cpp on 2026-09-27 and the gate
# said "clean". Such a TU is named and fails the gate; the ordinary non-zero
# exit of a TU WITH diagnostics is what the counting below is for.
crashed="$outdir/crashed.list"
printf '%s\n' "${tidy_sources[@]}" |
    xargs -P "$jobs" -I{} bash -c \
        'clang-tidy -p "$1" --quiet "$2" >"$3/$(echo "$2" | tr "/" "_").log" 2>&1
         rc=$?
         if (( rc >= 128 )); then echo "$2 (exit $rc)" >>"$3/crashed.list"; fi
         true' \
        _ "$TIDY_DIR" {} "$outdir"
cat "$outdir"/*.log >"$log" 2>/dev/null || true
if [[ -s "$crashed" ]]; then
    echo "clang-tidy CRASHED on $(wc -l <"$crashed") TU(s) -- not measured, so not clean:"
    sed 's/^/  /' "$crashed"
    exit 1
fi

mapfile -t sites < <(grep -F ' error: ' "$log" | sed -E 's/^([^ ]+:[0-9]+:[0-9]+):.*/\1/' | sort -u)
# A site outside src/ and tests/ is not this project's code: the toolchain's
# own headers or a vendored library. GCC builds the tree and clang only
# measures it, so what clang says THERE is about the two compilers disagreeing
# -- libstdc++ 16's <inplace_vector> uses a trait clang calls deprecated, Qt
# 6.12 deprecates Q_ENUMS with a pragma GCC does not implement -- and no edit
# of ours can answer it. Such sites are PRINTED and not counted, the way the
# reflective TUs above are; the compiler is their oracle (GCC, -Werror, zero
# warnings) -- docs/guideline-exceptions.md#9.
hits=()
foreign=()
for site in "${sites[@]}"; do
    case "$(realpath -m "${site%%:*}")" in
        "$PWD"/src/* | "$PWD"/tests/*) hits+=("$site") ;;
        *) foreign+=("$site") ;;
    esac
done
for site in "${foreign[@]}"; do
    echo "ignored (not this project's code): $(realpath -m "${site%%:*}" | sed "s|^$PWD/||"):${site#*:}"
done
if [[ ${#hits[@]} -eq 0 ]]; then
    echo "clang-tidy clean: ${#tidy_sources[@]} TU(s)"
    exit 0
fi
echo "clang-tidy: ${#hits[@]} unique diagnostic site(s):"
printf '%s\n' "${hits[@]}" | sed -E 's#^.*/(src|tests)/#\1/#; s/:[0-9]+:[0-9]+$//' | sort | uniq -c | sort -rn
echo "full log: $log"
exit 1
