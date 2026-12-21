#!/usr/bin/env bash
# The rules of docs/conventions.md that neither the compiler nor clang-tidy
# holds: they are about WHICH spelling is allowed, and both tools accept every
# one of them. Each check names its rule, prints the offending lines and makes
# the script fail; a clean run prints one line per check with what it counted,
# so "nothing found" cannot be mistaken for "nothing looked at".
#
# These are spelling checks, and a spelling check has blind spots it is better
# to name than to forget: a cast of a NAMED double, a C-style or functional
# cast, a target type with a nested template, a call split across lines, and a
# name table that is not written `constexpr std::array<const char*, N> kXNames`
# beside `enum class X` all pass unseen. What they hold is the form the tree
# actually uses, so that it cannot come back by habit; the sanitizer band and
# review hold the rest.
#
# usage: tools/check_conventions.sh        (from anywhere; registered in CTest)
set -euo pipefail
cd "$(dirname "$0")/.."

mapfile -t src < <(find src -type f \( -name '*.cpp' -o -name '*.h' \) | sort)
mapfile -t tests < <(find tests -type f \( -name '*.cpp' -o -name '*.h' \) | sort)
if ((${#src[@]} == 0)); then
    echo "check_conventions: no sources under src/ -- nothing was checked" >&2
    exit 2
fi

fail=0
# check <rule> <matches>: prints and records a failure when anything matched.
check() {
    local rule=$1 matches=$2
    if [[ -n "$matches" ]]; then
        echo "check_conventions: $rule"
        sed 's/^/    /' <<<"$matches"
        fail=1
    else
        echo "ok: $rule"
    fi
}
# Lines that are a comment from their first character are prose, not code.
code_only() { grep -vE '^[^:]+:[0-9]+:\s*//' || true; }

check "a Lua number becomes an integer only through emu/host_common.h (no lua_tointeger / luaL_checkinteger / luaL_optinteger: LuaJIT ends them in the cast being avoided)" \
    "$(grep -nE '\b(lua_tointegerx?|luaL_(check|opt)(integer|int|long))\s*\(' "${src[@]}" | code_only)"

check "no raw cast of a Lua number (use the host_common.h readers, enumAt, base::saturateToFloat)" \
    "$(grep -nE 'static_cast<[^>]+>\(\s*(lua_tonumber|luaL_checknumber|luaL_optnumber)\b' "${src[@]}" |
        grep -vE 'static_cast<(void|double|lua_Number)>' | code_only)"

check "QPair is std::pair (Qt strict mode would say so itself, were it not for vendored headers -- guideline-exceptions.md#9)" \
    "$(grep -nE '\bQPair\b' "${src[@]}" "${tests[@]}" | code_only)"

# Every suppression names the registry item that allows it, in the comment that
# explains it: a NOLINT nobody can trace to a reason is one nobody dares remove.
# The reference may sit on the directive's own line or in the eight above it
# (the explanation is a short block); NOLINTEND closes a block its BEGIN opened.
nolint_without_reference() {
    # Two spellings are in use: the file name with its anchor, and "реестр #N".
    awk -v ref='(guideline-exceptions\\.md#|реестр #)[0-9]+' '
        FNR == 1 { for (i = 0; i < 8; ++i) recent[i] = "" }
        {
            # A directive with a check list, and the bare form with none (which
            # silences everything on the line); NOLINTEND only closes a block.
            if ($0 ~ /NOLINT(NEXTLINE|BEGIN)?\(/ ||
                $0 ~ /\/\/ *NOLINT(NEXTLINE|BEGIN)?( |$)/) {
                found = ($0 ~ ref)
                for (i = 0; i < 8 && !found; ++i)
                    if (recent[i] ~ ref) found = 1
                if (!found) printf "%s:%d:%s\n", FILENAME, FNR, $0
            }
            recent[FNR % 8] = $0
        }' "$@"
}
check "every NOLINT refers to its item of docs/guideline-exceptions.md (in its own comment block)" \
    "$(nolint_without_reference "${src[@]}" "${tests[@]}")"

# A name table written beside its enum (kLfgRoleNames beside LfgRole) is held
# to the enum by reflect::namesCoverEnum -- a table one row short used to
# compile and give the new enumerator no name. The pairing is by name, in the
# same file; a table of names with no enum of its own has nothing to cover.
tables_without_guard() {
    local file table enum
    for file in "$@"; do
        while IFS= read -r table; do
            enum=${table#k}
            enum=${enum%Names}
            [[ -n "$enum" ]] || continue
            grep -qE "enum class $enum\b" "$file" || continue
            grep -qF "namesCoverEnum<$enum>($table" "$file" || echo "$file: $table has no namesCoverEnum<$enum> beside it"
        done < <(grep -oE 'constexpr std::array<const char\*, [0-9]+> k[A-Za-z0-9]+' "$file" | grep -oE 'k[A-Za-z0-9]+$' || true)
    done
}
check "a name table beside its enum is checked against it (reflect/enum_count.h)" \
    "$(tables_without_guard "${src[@]}")"

# The layers of src/ (docs/conventions.md, "Слои"): a directory includes only
# the directories below it, so the include graph stays acyclic and a library
# never needs a symbol from one that links it. The table is the rule; a
# directory with no row fails, so a new one has to be placed before it is used.
# A file that is not in a directory (main.cpp) is the row ".".
declare -A layer_allows=(
    [base]="" [reflect]="base" [model]="base reflect" [io]="base model"
    [render]="base model io" [emu]="base reflect model io render"
    [plugin]="base io emu" [mcp]="base" [update]="" [updater]=""
    [app]="base reflect model io render emu plugin mcp update"
    [cli]="base model io render emu plugin update app"
    [.]="base model io render emu plugin update app cli")
# What the tree still owes the table, as "<file> -> <directory>". The list only
# shrinks: an entry nothing answers to any more fails as loudly as a new debt.
known_layer_debt=(
)
layer_edges() {
    local file to from
    while IFS=: read -r file to; do
        [[ -d "src/$to" ]] || continue # "vorbis/codec.h" and the like: not ours
        from=${file#src/}
        if [[ "$from" == */* ]]; then from=${from%%/*}; else from=.; fi
        [[ "$to" == "$from" ]] && continue
        if [[ ! -v "layer_allows[$from]" ]]; then
            echo "$file -> $to (src/$from/ has no row in the layer table)"
        elif [[ " ${layer_allows[$from]} " != *" $to "* ]]; then
            echo "$file -> $to"
        fi
    done < <(grep -HoE '^\s*#\s*include\s+"[a-z_]+/' "${src[@]}" |
        sed -E 's/^([^:]+):\s*#\s*include\s+"([a-z_]+)\/$/\1:\2/' | sort -u)
}
layer_debt_now=$(layer_edges)
check "a directory of src/ includes only the layers below it (docs/conventions.md, the layer table)" \
    "$(grep -vxFf <(printf '%s\n' "${known_layer_debt[@]}") <<<"$layer_debt_now" || true)"
check "the list of layer debts names only debts the tree still has" \
    "$(for debt in "${known_layer_debt[@]}"; do
        grep -qxF "$debt" <<<"$layer_debt_now" || echo "$debt is no longer a debt: take it off known_layer_debt"
    done)"

# A quoted include is written from src/ ("app/locator.h"): one that names a
# sibling by its bare file name is an edge the table above cannot see.
bare_sibling_includes() {
    local file name
    while IFS=: read -r file name; do
        compgen -G "src/*/$name" >/dev/null && echo "$file: \"$name\" -- write it from src/"
    done < <(grep -HoE '^\s*#\s*include\s+"[^"/]+"' "${src[@]}" |
        sed -E 's/^([^:]+):\s*#\s*include\s+"([^"]+)"$/\1:\2/')
}
check "a quoted include of a first-party header is written from src/, with its directory" \
    "$(bare_sibling_includes)"

# A library layer is compiled once: a .cpp of src/io, render, emu or plugin
# belongs to its library and to nothing else. A suite that lists one as its
# own source compiles it a second time and, the day the suite also links the
# library, defines everything in it twice.
check "a source of a library layer (io, render, emu, plugin) is listed in CMakeLists.txt exactly once" \
    "$(grep -oE '\bsrc/(io|render|emu|plugin)/[A-Za-z0-9_]+\.cpp\b' CMakeLists.txt | sort | uniq -c |
        awk '$1 != 1 { printf "%s is listed %d times\n", $2, $1 }')"
check "every source of a library layer is in a library (CMakeLists.txt names it)" \
    "$(for f in "${src[@]}"; do
        [[ "$f" =~ ^src/(io|render|emu|plugin)/.*\.cpp$ ]] || continue
        grep -qF "$f" CMakeLists.txt || echo "$f is in no target"
    done)"

# lupdate reads only the sources of the aouieditor target
# (qt6_add_translations): a tr() string in a header it is not shown turns
# "vanished" on the next update_translations, and the shipped catalogue
# silently drops its translation -- the Russian window speaks English there. A
# header-only tr() is listed among those sources for that. Blind spots:
# QT_TR_NOOP and QCoreApplication::translate (the tree uses neither), and a tr(
# that only a /* */ comment holds.
aouieditor_sources=$(sed -n '/^add_executable(aouieditor$/,/^)$/p' CMakeLists.txt)
if [[ -z "$aouieditor_sources" ]]; then
    echo "check_conventions: no add_executable(aouieditor ...) block in CMakeLists.txt" >&2
    exit 2
fi
check "a header with tr() strings is among aouieditor's sources, so lupdate sees them" \
    "$(for f in "${src[@]}"; do
        [[ "$f" == *.h ]] || continue
        grep -vE '^\s*//' "$f" | grep -qE '\btr\(' || continue
        grep -qF "$f" <<<"$aouieditor_sources" || echo "$f has tr() strings lupdate is not shown"
    done)"

# A function is short enough to be read as one thought, or it names its steps:
# past ~150 lines of body it is a list of phases nobody has named
# (docs/conventions.md, «Длина функции»). The measure is deliberately crude --
# a body runs from the line that opens it in column 0 to the `}` in column 0 --
# so it does not see a member defined inside a class body (indented), and it
# counts comments and blank lines. It finds the giants, which is the point.
#
# What the tree still owes the rule, as "<file>: <function>". The list only
# shrinks: an entry that is no longer long fails as loudly as a new giant.
long_function_limit=150
known_long_functions=(
    "src/app/MainWindow_stress.cpp: MainWindow::mcpAnswersOverTheSocket"
    "src/app/McpService.cpp: McpService::registerDebugTools"
    "src/app/McpService.cpp: McpService::registerRunTools"
    "src/app/RenderView.cpp: RenderView::mouseMoveEvent"
    "src/app/addondesc_generator.h: generateAddonDescFile"
    "src/app/demo_scenes.cpp: buildTexturedScene"
    "src/app/plugin_bridge.cpp: installPluginCommands"
    "src/app/startup_hooks.cpp: runStartupHooks"
    "src/cli/api_cli.cpp: apiCoverageCli"
    "src/emu/host_common.cpp: installCommonHost"
    "src/emu/input_journal.cpp: InputJournal::fromText"
    "src/emu/world_fixture.cpp: readChargenSoulAndCraft"
    "src/emu/world_fixture_parse_items.cpp: itemFrom"
    "src/emu/world_fixture_parse_social.cpp: guildEstateFrom"
    "src/emu/world_fixture_parse_units.cpp: sheetFrom"
    "src/io/luacats_stubs.cpp: renderLuaCatsStubs"
    "src/io/psd.h: readPsd"
    "src/io/texture_import.cpp: importImageAsTexture"
    "src/render/layout.cpp: layoutNode"
    "src/render/text.cpp: resolveFormatMarkup"
)
long_functions() {
    awk -v limit="$long_function_limit" '
        FNR == 1 { sig = ""; inblock = 0 }
        !inblock {
            if ($0 ~ /^[ \t]*$/ || $0 ~ /^}/) { sig = ""; next }
            if ($0 ~ /^[^ \t#\/]/ || sig != "") sig = sig " " $0
            if (sig == "") next
            if ($0 ~ /\{[ \t]*(\/\/.*)?$/) {
                if (sig ~ /\(/ && sig !~ /^ *(namespace|struct|class|enum|union|extern)[ \t]/) {
                    inblock = 1; start = FNR
                    name = "?"
                    if (match(sig, /[A-Za-z_~][A-Za-z0-9_:~]*[ \t]*\(/)) {
                        name = substr(sig, RSTART, RLENGTH - 1); sub(/[ \t]+$/, "", name)
                    }
                }
                sig = ""
            } else if ($0 ~ /[;}][ \t]*(\/\/.*)?$/ || $0 ~ /^[A-Za-z_ ]+:[ \t]*(\/\/.*)?$/) sig = ""
            next
        }
        /^}/ { if (FNR - start - 1 > limit) print FILENAME ": " name; inblock = 0; sig = "" }
    ' "${src[@]}" | sort -u
}
long_now=$(long_functions)
check "a function body is at most $long_function_limit lines, or it names its steps (docs/conventions.md)" \
    "$(grep -vxFf <(printf '%s\n' "${known_long_functions[@]}") <<<"$long_now" || true)"
check "the list of long functions names only functions that are still long" \
    "$(for known in "${known_long_functions[@]}"; do
        grep -qxF "$known" <<<"$long_now" || echo "$known is no longer long: take it off known_long_functions"
    done)"

echo "check_conventions: looked at ${#src[@]} file(s) under src/, ${#tests[@]} under tests/"
exit $fail
