# Usage requirements shared by every first-party target. Vendored code under
# third_party/ builds its own targets and stays exempt by simply not linking
# these (house rule: vendored code is not edited, and its warnings are not
# ours to fix).

# --- warnings-as-errors baseline ----------------------------------------
# The flag set mirrors simulacrum's cmake/Warnings.cmake so both projects hold
# the same line. Everything is gated to C++: aoui_audio compiles vendored C
# (shine/stb_vorbis/ogg/vorbis) in the same target, and those files keep their
# own settings. AOUI_WERROR exists for toolchains whose Qt headers leak
# warnings through the SYSTEM boundary (seen on MinGW Qt builds); the Linux
# lane keeps it ON.
option(AOUI_WERROR "Treat first-party warnings as errors" ON)
add_library(aoui_warnings INTERFACE)
target_compile_options(aoui_warnings INTERFACE
    $<$<COMPILE_LANGUAGE:CXX>:-Wall>
    $<$<COMPILE_LANGUAGE:CXX>:-Wextra>
    $<$<COMPILE_LANGUAGE:CXX>:-Wshadow>
    $<$<COMPILE_LANGUAGE:CXX>:-Wconversion>
    $<$<COMPILE_LANGUAGE:CXX>:-Wsign-conversion>
    $<$<COMPILE_LANGUAGE:CXX>:-Wnon-virtual-dtor>
    $<$<COMPILE_LANGUAGE:CXX>:-Wold-style-cast>
    $<$<COMPILE_LANGUAGE:CXX>:-Wcast-align>
    $<$<COMPILE_LANGUAGE:CXX>:-Woverloaded-virtual>
    $<$<COMPILE_LANGUAGE:CXX>:-Wdouble-promotion>
    $<$<COMPILE_LANGUAGE:CXX>:-Wformat=2>
    $<$<COMPILE_LANGUAGE:CXX>:-Wimplicit-fallthrough>
    # Qt's qmetatype.h SFINAE-probes sizeof(T) on pointees that are forward
    # declarations at moc time and complete later — a supported Qt idiom
    # (metatypes of pointers to incomplete types), reported at OUR class
    # definition. Nothing first-party to fix.
    $<$<COMPILE_LANGUAGE:CXX>:-Wno-sfinae-incomplete>
    $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<BOOL:${AOUI_WERROR}>>:-Werror>)

# --- the C++26 contract every first-party target links ------------------
# One place for the language level, the reflection flag and the src/ include
# root; before this target existed the same three lines were pasted ~50 times.
add_library(aoui_cxx26 INTERFACE)
target_compile_features(aoui_cxx26 INTERFACE cxx_std_26)
target_compile_options(aoui_cxx26 INTERFACE
    $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CXX_COMPILER_ID:GNU>>:-freflection>)
target_include_directories(aoui_cxx26 INTERFACE ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(aoui_cxx26 INTERFACE aoui_warnings)

# --- Qt strict mode ------------------------------------------------------
# QT_ENABLE_STRICT_MODE_UP_TO turns on every opt-in strictness macro Qt has
# grown up to that version (no context-less connect, [[nodiscard]] on
# QFile::open, no implicit QByteArray -> const char*, ...), so a newer Qt
# cannot quietly bring a looser habit back.
#
# The level is 6.11, one release under the Qt this tree requires, and the 6.12
# batch is spelled out by hand below -- minus what vendored headers cannot
# survive. Strict mode at 6.12 would also (a) remove Q_ENUMS, which the
# vendored ADS spells in ads_globals.h, and (b) define QT_NO_QPAIR, while both
# ADS and the vendored KSyntaxHighlighting say QPair in headers our own TUs
# include. Vendored code is not edited (guideline-exceptions.md#9); first-party
# code holds the QPair line through tools/check_conventions.sh instead.
target_compile_definitions(aoui_cxx26 INTERFACE
    QT_ENABLE_STRICT_MODE_UP_TO=0x060B00
    QT_LEAN_HEADERS=2
    QT_NO_DISCONNECT_CONST_CONNECTION
    QT_NO_SINGLE_ARGUMENT_QHASH_OVERLOAD)

# --- C++26 contracts (P2900, GCC 16+) -----------------------------------
# AOUI_EXPECTS/AOUI_PRE/... (src/base/contracts.h) lower to contract_assert.
# Dev configs enforce (rich violation report + terminate); Release ignores —
# not even the predicate is evaluated. Off on toolchains without the feature;
# the macros then fall back to the classic checker.
option(AOUI_CONTRACTS "Lower contract macros to C++26 contract_assert" ON)
if(AOUI_CONTRACTS AND (NOT CMAKE_CXX_COMPILER_ID STREQUAL "GNU"
                       OR CMAKE_CXX_COMPILER_VERSION VERSION_LESS 16))
    message(STATUS "aoui: C++26 contracts need GCC >= 16 — classic fallback")
    set(AOUI_CONTRACTS OFF)
endif()
# The compiler is only half the requirement: the violation handler
# (handle_contract_violation) lives in the target's libstdc++, and the mingw
# runtime does not carry it — -fcontracts compiles there and then fails to
# link. The cross band therefore takes the classic checker, exactly as
# guideline-exceptions.md#10 describes.
if(AOUI_CONTRACTS AND MINGW)
    message(STATUS "aoui: mingw libstdc++ has no contract violation handler — classic fallback")
    set(AOUI_CONTRACTS OFF)
endif()
if(AOUI_CONTRACTS)
    target_compile_options(aoui_cxx26 INTERFACE
        $<$<COMPILE_LANGUAGE:CXX>:-fcontracts>
        $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<CONFIG:Release>>:-fcontract-evaluation-semantic=ignore>
        $<$<AND:$<COMPILE_LANGUAGE:CXX>,$<NOT:$<CONFIG:Release>>>:-fcontract-evaluation-semantic=enforce>)
    # The driver links the violation-handler runtime only when it sees the flag.
    target_link_options(aoui_cxx26 INTERFACE -fcontracts)
    target_compile_definitions(aoui_cxx26 INTERFACE AOUI_USE_CONTRACTS)
endif()

# --- sanitizers ---------------------------------------------------------
# A reproducible spelling of the ASan/UBSan lane: before this option the
# configuration lived only in a hand-typed build-asan/CMakeCache.txt. Applied
# globally on purpose — a sanitizer that skips the vendored half of the
# process sees only half the bugs.
#
# `undefined` is widened by float-cast-overflow: GCC leaves that check out of
# the group (proved 2026-09-05 by a probe with and without it), and a double out
# of range narrowed to an integer -- math.huge from an addon -- is exactly the
# UB the Lua boundary's saturating readers exist for. Without it the lane is
# blind to that whole class.
set(AOUI_SANITIZE "" CACHE STRING "Comma-separated -fsanitize= list (e.g. address,undefined)")
if(AOUI_SANITIZE)
    set(_aoui_sanitize "${AOUI_SANITIZE}")
    if(_aoui_sanitize MATCHES "(^|,)undefined(,|$)" AND NOT _aoui_sanitize MATCHES "float-cast-overflow")
        string(APPEND _aoui_sanitize ",float-cast-overflow")
    endif()
    add_compile_options(-fsanitize=${_aoui_sanitize} -fno-omit-frame-pointer)
    add_link_options(-fsanitize=${_aoui_sanitize})
endif()

# --- one test = one line ------------------------------------------------
# aoui_add_test(<name> [SOURCES <extra…>] [LIBS <extra…>] [DEFINES <d…>]
#               [ENV <var=val…>] [PASS_REGEX <re>])
# Builds test_<name> from tests/test_<name>.cpp plus SOURCES, links the house
# default (aoui_cxx26 + QtCore/Gui/Xml/Test) plus LIBS, and registers ctest
# entry <name> running under the offscreen platform plus ENV. The app-level
# smoke tests (gui_boot and friends) run the editor binary itself and are
# registered by hand below — they are commands, not test executables.
function(aoui_add_test name)
    cmake_parse_arguments(AT "" "PASS_REGEX" "SOURCES;LIBS;DEFINES;ENV" ${ARGN})
    set(target test_${name})
    add_executable(${target} tests/test_${name}.cpp ${AT_SOURCES})
    target_link_libraries(${target} PRIVATE
        aoui_cxx26 Qt6::Core Qt6::Gui Qt6::Xml Qt6::Test ${AT_LIBS})
    if(AT_DEFINES)
        target_compile_definitions(${target} PRIVATE ${AT_DEFINES})
    endif()
    add_test(NAME ${name} COMMAND ${target})
    set(env "QT_QPA_PLATFORM=offscreen" ${AT_ENV})
    set_tests_properties(${name} PROPERTIES ENVIRONMENT "${env}")
    if(AT_PASS_REGEX)
        set_tests_properties(${name} PROPERTIES PASS_REGULAR_EXPRESSION "${AT_PASS_REGEX}")
    endif()
endfunction()

# --- reproducible addon runs ------------------------------------------------
# LuaJIT seeds its string hash from the OS on every process (lj_str_init:
# g->str.seed = lj_prng_u64), so `pairs()` over string keys walks in a different
# order each run -- and an addon that decides anything while walking a table
# decides it differently. Measured on the corpus: ModernUI's dndRegistrations
# wanders between 34 and 36, everything else byte-stable.
#
# OFF by default on purpose: shipped builds keep upstream's hash-flooding
# defence. Turn it ON for the build you compare corpus runs with, and pair it
# with `setarch -R` -- the flag fixes the string-key order, ASLR fixes the
# address-keyed order, and NEITHER ALONE IS ENOUGH (each was measured over
# eight runs and still wandered; both together give the same byte for byte).
# The deviation is recorded in docs/THIRD_PARTY.md.
option(AOUI_DETERMINISTIC_LUA
       "Build LuaJIT with a fixed PRNG seed so addon runs repeat across processes" OFF)
