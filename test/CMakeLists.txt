# Standalone HOST test project for the MIDI output interface feature.
#
# This project is intentionally SEPARATE from the firmware build. It compiles the
# SDK-free "emission logic" translation units of the sequencer against minimal host
# stubs (test/pico_stubs) that shadow the real Pico SDK headers, and links NONE of
# the Pico SDK hardware libraries (hardware_uart, hardware_gpio, pico_multicore,
# pico_stdlib). It uses RapidCheck for property-based testing (>=100 iterations by
# default).
#
# Build:
#   cmake -B test/build -S test
#   cmake --build test/build
#   ctest --test-dir test/build
#
cmake_minimum_required(VERSION 3.13)
project(genseq_tests CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

enable_testing()

# ---------------------------------------------------------------------------
# Sanitizer builds (performance-safe-foundation task 12.1, Req 11.4).
#
# Required host suites should run under AddressSanitizer + UndefinedBehavior-
# Sanitizer where the toolchain supports them, to catch ownership and payload
# lifetime bugs the fixed-capacity components rely on being absent. Opt in with
#   cmake -B test/build -S test -DGENSEQ_SANITIZE=ON
# and run ctest as usual; the flags apply to every target in this project. Off by
# default so the normal build stays fast and dependency-free. GCC and Clang both
# support these sanitizers; a toolchain that does not will simply reject the
# flags at configure/compile time, which is the signal to build without them.
# ---------------------------------------------------------------------------
option(GENSEQ_SANITIZE "Build host tests with ASan + UBSan (task 12.1)" OFF)
if(GENSEQ_SANITIZE)
    message(STATUS "GENSEQ_SANITIZE=ON: building with -fsanitize=address,undefined")
    add_compile_options(-fsanitize=address,undefined -fno-omit-frame-pointer -g)
    add_link_options(-fsanitize=address,undefined)
endif()

# ---------------------------------------------------------------------------
# Paths
# ---------------------------------------------------------------------------
set(REPO_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/..")
set(SRC_DIR   "${REPO_ROOT}/src")
set(TEST_DIR  "${CMAKE_CURRENT_SOURCE_DIR}")

# ---------------------------------------------------------------------------
# RapidCheck (property-based testing)
#
# Prefer FetchContent from the upstream GitHub repo. If the network is
# unavailable, a locally-provided RapidCheck can be supplied two ways:
#   1. -DRAPIDCHECK_LOCAL_DIR=/path/to/rapidcheck  (added via add_subdirectory)
#   2. an already-installed package discoverable by find_package(rapidcheck)
# The RAPIDCHECK_AVAILABLE flag gates whether the property-test executable and
# its CTest registration are created.
# ---------------------------------------------------------------------------
set(RAPIDCHECK_AVAILABLE FALSE)

if(DEFINED RAPIDCHECK_LOCAL_DIR AND EXISTS "${RAPIDCHECK_LOCAL_DIR}/CMakeLists.txt")
    message(STATUS "Using local RapidCheck from ${RAPIDCHECK_LOCAL_DIR}")
    add_subdirectory("${RAPIDCHECK_LOCAL_DIR}" "${CMAKE_BINARY_DIR}/rapidcheck-local")
    set(RAPIDCHECK_AVAILABLE TRUE)
else()
    include(FetchContent)
    FetchContent_Declare(
        rapidcheck
        GIT_REPOSITORY https://github.com/emil-e/rapidcheck.git
        GIT_TAG        master
    )
    # FetchContent_MakeAvailable errors hard on network failure. Wrap it so a
    # missing network degrades gracefully (RAPIDCHECK_AVAILABLE stays FALSE)
    # instead of aborting configuration — we still build the emission library to
    # validate the host stubs. On success, RapidCheck's own targets are defined.
    #
    # NOTE: This calls the modern FetchContent_MakeAvailable form (no deprecated
    # FetchContent_Populate(name)). Any fetch error is caught below via a marker.
    set(_rc_ok TRUE)
    if(COMMAND FetchContent_MakeAvailable)
        FetchContent_MakeAvailable(rapidcheck)
    else()
        set(_rc_ok FALSE)
    endif()
    if(_rc_ok AND TARGET rapidcheck)
        set(RAPIDCHECK_AVAILABLE TRUE)
    endif()
endif()

if(NOT RAPIDCHECK_AVAILABLE)
    message(WARNING
        "RapidCheck could not be fetched or located. Property-test targets will "
        "be skipped. Provide -DRAPIDCHECK_LOCAL_DIR=<path> for an offline build. "
        "The host-compilation smoke library (genseq_emission) is still built to "
        "validate the sequencer emission TU compiles against the host stubs.")
endif()

# ---------------------------------------------------------------------------
# Emission logic: the SDK-free translation units.
#
# Compiled host-side:
#   - src/sequencer/sequencer.cpp        (emission logic)
#   - src/common/{pattern,pitch_set,velocity_set,gate_set}.cpp
#
# NOT compiled host-side (Pico SDK dependent):
#   - src/sequencer/UartMidiOutput.cpp   (uart/gpio)
#   - src/sequencer/sequencer_task.cpp   (multicore, receiveCommand)
#   - src/commands/command.cpp           (multicore FIFO)
# ---------------------------------------------------------------------------
set(EMISSION_SOURCES
    "${SRC_DIR}/sequencer/sequencer.cpp"
    "${SRC_DIR}/common/pattern.cpp"
    "${SRC_DIR}/common/pitch_set.cpp"
    "${SRC_DIR}/common/velocity_set.cpp"
    "${SRC_DIR}/common/gate_set.cpp"
    "${SRC_DIR}/common/Scale.cpp"
)

# Include dirs, ORDER MATTERS: pico_stubs FIRST so it shadows the real SDK.
set(EMISSION_INCLUDE_DIRS
    "${TEST_DIR}/pico_stubs"
    "${SRC_DIR}"
    "${SRC_DIR}/sequencer"
    "${SRC_DIR}/common"
    "${SRC_DIR}/commands"
    "${TEST_DIR}"
)

# A static library carrying the emission logic. Building this at all is the
# host-compilation smoke check (Req 5.5): it proves the sequencer emission TU
# compiles with zero Pico SDK libraries.
add_library(genseq_emission STATIC ${EMISSION_SOURCES})
target_include_directories(genseq_emission PUBLIC ${EMISSION_INCLUDE_DIRS})
# Deliberately link NONE of hardware_uart, hardware_gpio, pico_multicore,
# pico_stdlib. Pure host build.

# ---------------------------------------------------------------------------
# Persistence codec + manager: the SDK-free persistence translation units
# (task 8.2).
#
# Compiled host-side:
#   - src/persistence/SaveRecord.cpp         (pure codec: serialize/deserialize/crc32)
#   - src/persistence/PersistenceManager.cpp (orchestration over IFlashStore)
#
# NOT compiled host-side (Pico SDK dependent, firmware-only):
#   - src/persistence/FlashStore.cpp         (hardware/flash.h, pico/multicore.h)
#
# These two TUs depend only on <cstdint>/<vector>/<array> and the header-only
# common::PlayingOrder enum (via "../common/pitch_set.h"); they need NO symbols
# from pitch_set.cpp, so common sources are intentionally NOT re-added here — that
# would duplicate the symbols already carried by genseq_emission. This is a
# separate library so the existing genseq_emission / example / smoke targets are
# left completely undisturbed.
#
# The persistence include dirs are exported PUBLIC so any target linking this
# library (e.g. genseq_property_tests) can resolve "persistence/IFlashStore.h",
# "persistence/PersistableConfig.h" and test/persistence/FakeFlashStore.h.
# ---------------------------------------------------------------------------
set(PERSISTENCE_SOURCES
    "${SRC_DIR}/persistence/SaveRecord.cpp"
    "${SRC_DIR}/persistence/PersistenceManager.cpp"
)

# Include dirs for the persistence codec, keeping pico_stubs FIRST so it shadows
# the real SDK for any transitively-included header.
set(PERSISTENCE_INCLUDE_DIRS
    "${TEST_DIR}/pico_stubs"
    "${SRC_DIR}"
    "${SRC_DIR}/persistence"
    "${SRC_DIR}/common"
    "${TEST_DIR}"
    "${TEST_DIR}/persistence"
)

message(STATUS
    "Persistence host build: compiling SaveRecord.cpp + PersistenceManager.cpp "
    "(SDK-free). src/persistence/FlashStore.cpp is intentionally EXCLUDED from "
    "the host build — it is the only SDK-dependent persistence TU (hardware/flash.h, "
    "pico/multicore.h) and is firmware-only.")

add_library(genseq_persistence STATIC ${PERSISTENCE_SOURCES})
target_include_directories(genseq_persistence PUBLIC ${PERSISTENCE_INCLUDE_DIRS})
# Pure host build: links NONE of the Pico SDK libraries.

# ---------------------------------------------------------------------------
# Example test: destruction through the base interface (task 2.3).
#
# A standalone example (not property-based) validating Requirement 1.2: deleting
# a derived IMidiOutput through an IMidiOutput* base pointer runs the derived
# destructor. It includes only the SDK-free IMidiOutput.h and links no Pico SDK
# libraries and no RapidCheck, so it builds host-side unconditionally.
#
# It has its own main(), so it MUST NOT be swept into the property-test glob
# below (two main()s would fail to link). It is excluded there explicitly.
# ---------------------------------------------------------------------------
set(EXAMPLE_DESTRUCTION_SRC "${TEST_DIR}/example_destruction_through_base.cpp")

add_executable(genseq_example_destruction "${EXAMPLE_DESTRUCTION_SRC}")
target_include_directories(genseq_example_destruction PRIVATE ${EMISSION_INCLUDE_DIRS})
add_test(NAME genseq_example_destruction COMMAND genseq_example_destruction)

# ---------------------------------------------------------------------------
# Example test: Save_Record header layout (task 2.7).
#
# A standalone example (not property-based) validating Requirement 3.1: a
# serialized Save_Record begins with the fixed 12-byte header (magic {'G','S'},
# version 1, reserved 0, little-endian payloadLength, little-endian crc32) with
# the payload starting at offset HEADER_SIZE.
#
# It includes only the SDK-free persistence codec headers and links the
# genseq_persistence library (for serialize/crc32); it links NO Pico SDK libs
# and NO RapidCheck, so it builds host-side unconditionally.
#
# It has its own main(), so it MUST NOT be swept into the property-test glob
# below (two main()s would fail to link). It is excluded there explicitly.
# ---------------------------------------------------------------------------
set(EXAMPLE_HEADER_LAYOUT_SRC "${TEST_DIR}/example_header_layout.cpp")

add_executable(genseq_example_header_layout "${EXAMPLE_HEADER_LAYOUT_SRC}")
target_include_directories(genseq_example_header_layout PRIVATE
    ${EMISSION_INCLUDE_DIRS}
    "${SRC_DIR}/persistence"
    "${TEST_DIR}/persistence"
)
# Link the persistence codec (serialize/crc32) but NONE of the Pico SDK libs and
# NO RapidCheck.
target_link_libraries(genseq_example_header_layout PRIVATE genseq_persistence)
add_test(NAME genseq_example_header_layout COMMAND genseq_example_header_layout)

# ---------------------------------------------------------------------------
# Example test: FlashResult -> SaveOutcome mapping (task 3.8).
#
# A standalone example (not property-based) validating Requirements 4.7 and 4.8:
# PersistenceManager::save maps the underlying IFlashStore result onto a
# SaveOutcome — an OK write -> SUCCESS; each injected flash failure
# (ERASE_FAILED / PROGRAM_FAILED / VERIFY_MISMATCH) -> FAIL_FLASH; and an
# oversized record vs a tiny capacity -> FAIL_CAPACITY (capacity guard runs
# before any flash access).
#
# It includes only the SDK-free persistence codec/manager headers plus the
# in-memory test/persistence/FakeFlashStore.h and links the genseq_persistence
# library (for serialize/PersistenceManager); it links NO Pico SDK libs and NO
# RapidCheck, so it builds host-side unconditionally.
#
# It has its own main(), so it MUST NOT be swept into the property-test glob
# below (two main()s would fail to link). It is excluded there explicitly.
# ---------------------------------------------------------------------------
set(EXAMPLE_OUTCOME_MAPPING_SRC "${TEST_DIR}/example_outcome_mapping.cpp")

add_executable(genseq_example_outcome_mapping "${EXAMPLE_OUTCOME_MAPPING_SRC}")
target_include_directories(genseq_example_outcome_mapping PRIVATE
    ${EMISSION_INCLUDE_DIRS}
    "${SRC_DIR}/persistence"
    "${TEST_DIR}/persistence"
)
# Link the persistence codec/manager (serialize/PersistenceManager) but NONE of
# the Pico SDK libs and NO RapidCheck.
target_link_libraries(genseq_example_outcome_mapping PRIVATE genseq_persistence)
add_test(NAME genseq_example_outcome_mapping COMMAND genseq_example_outcome_mapping)

# ---------------------------------------------------------------------------
# Example test: boot-banner policy — only CRC_MISMATCH warns.
#
# A standalone example (not property-based) validating the narrowed boot-time
# banner policy: persistence::shouldWarnOnBootLoad returns true ONLY for
# LoadStatus::CRC_MISMATCH (a well-formed GenSeq record whose payload failed CRC)
# and false for every other status (OK / ABSENT / BAD_MAGIC / BAD_VERSION /
# TRUNCATED), which fall back to defaults silently.
#
# It includes only the SDK-free persistence headers (BootBannerPolicy.h is
# header-only; the LoadStatus enum it uses is header-only in SaveRecord.h). It
# links genseq_persistence for consistency with the sibling persistence examples
# (harmless — no persistence symbols are actually referenced), and links NO Pico
# SDK libs and NO RapidCheck, so it builds host-side unconditionally.
#
# It has its own main(), so it MUST NOT be swept into the property-test glob
# below (two main()s would fail to link). It is excluded there explicitly.
# ---------------------------------------------------------------------------
set(EXAMPLE_BOOT_BANNER_POLICY_SRC "${TEST_DIR}/example_boot_banner_policy.cpp")

add_executable(genseq_example_boot_banner_policy "${EXAMPLE_BOOT_BANNER_POLICY_SRC}")
target_include_directories(genseq_example_boot_banner_policy PRIVATE
    ${EMISSION_INCLUDE_DIRS}
    "${SRC_DIR}/persistence"
    "${TEST_DIR}/persistence"
)
# Link the persistence codec for consistency with sibling examples but NONE of
# the Pico SDK libs and NO RapidCheck. BootBannerPolicy.h / LoadStatus are header-only.
target_link_libraries(genseq_example_boot_banner_policy PRIVATE genseq_persistence)
add_test(NAME genseq_example_boot_banner_policy COMMAND genseq_example_boot_banner_policy)

# ---------------------------------------------------------------------------
# Example test: banner distinctness + FlashResult -> SaveOutcome mapping (task 7.4).
#
# A standalone example (not property-based) validating Requirements 4.7, 4.8, 6.7, 7.2:
#   - Part 1 (7.2, 6.7): ui::state::SaveBanner SUCCESS / FAILURE / NOT_LOADED are mutually
#     distinct enum values (and distinct from NONE) — the host-testable proxy for "distinct
#     success / failure / not-loaded indications". HARDWARE DEVIATION: task 7.3 presents the
#     banners as distinct LED-matrix COLORS (no LCD is wired), so the concrete color
#     distinctness is asserted on-target; this host check guarantees the three enum states the
#     UI switches on are distinct so that color mapping is well-defined.
#   - Part 2 (4.7, 4.8): PersistenceManager::save maps OK -> SUCCESS, each flash failure ->
#     FAIL_FLASH, oversized -> FAIL_CAPACITY (compact overlap with example_outcome_mapping).
#   - Part 3 (7.1, 7.2 intent): SUCCESS outcome -> SaveBanner::SUCCESS, any failure ->
#     SaveBanner::FAILURE, mirroring UIController::drainSaveRequest's pure classification.
#
# It includes the SDK-free persistence codec/manager headers, the in-memory FakeFlashStore, and
# the SDK-free ui/state/UIState.h (for SaveBanner). It links genseq_persistence (serialize /
# PersistenceManager); SaveBanner is header-only. NO Pico SDK libs, NO RapidCheck, so it builds
# host-side unconditionally. Its own main() means it MUST be excluded from the property glob.
# ---------------------------------------------------------------------------
set(EXAMPLE_BANNER_MAPPING_SRC "${TEST_DIR}/example_banner_mapping.cpp")

add_executable(genseq_example_banner_mapping "${EXAMPLE_BANNER_MAPPING_SRC}")
target_include_directories(genseq_example_banner_mapping PRIVATE
    ${EMISSION_INCLUDE_DIRS}
    "${SRC_DIR}/persistence"
    "${TEST_DIR}/persistence"
    "${SRC_DIR}/ui"
    "${SRC_DIR}/ui/state"
)
# Link the persistence codec/manager (serialize / PersistenceManager) but NONE of the Pico SDK
# libs and NO RapidCheck. SaveBanner (ui/state/UIState.h) is header-only.
target_link_libraries(genseq_example_banner_mapping PRIVATE genseq_persistence)
add_test(NAME genseq_example_banner_mapping COMMAND genseq_example_banner_mapping)

# ---------------------------------------------------------------------------
# Example test: exactly-once core1 launch guard (task 4.3).
#
# A standalone example (not property-based) validating Requirement 4.4: repeated
# invocation of createSequencerTask launches core1 exactly once and does not
# construct a second Sequencer/UartMidiOutput.
#
# It compiles the REAL src/sequencer/sequencer_task.cpp host-side and links the
# emission library (genseq_emission) for the Sequencer/common symbols. It does
# NOT compile the real UartMidiOutput.cpp and links NO Pico SDK libraries: the
# test itself provides counting seams for multicore_launch_core1, the
# UartMidiOutput ctor/write, and commands::receiveCommand so it can observe the
# launch/construction counts.
#
# Like genseq_example_destruction, it carries its own main() plus symbol
# definitions, so it MUST be excluded from the property-test glob below.
# ---------------------------------------------------------------------------
set(EXAMPLE_LAUNCH_GUARD_SRC "${TEST_DIR}/example_launch_guard.cpp")

add_executable(genseq_example_launch_guard
    "${EXAMPLE_LAUNCH_GUARD_SRC}"
    "${SRC_DIR}/sequencer/sequencer_task.cpp"
)
target_include_directories(genseq_example_launch_guard PRIVATE ${EMISSION_INCLUDE_DIRS})
# Link the emission logic (Sequencer + common) but NONE of the Pico SDK libs and
# NOT the real UartMidiOutput.cpp (its host double lives in the test source).
target_link_libraries(genseq_example_launch_guard PRIVATE genseq_emission)
add_test(NAME genseq_example_launch_guard COMMAND genseq_example_launch_guard)

# ---------------------------------------------------------------------------
# Smoke test: host compilation with zero Pico SDK libraries (task 6.4).
#
# An EXPLICIT, self-documenting host-compilation smoke check validating Requirements
# 1.3, 3.2, 5.1, 5.5. Per the design's Testing Strategy ("Smoke (Req 1.3, 3.2, 5.1, 5.5)"),
# the build succeeding with zero errors IS the check.
#
# The smoke TU (test/smoke_host_compilation.cpp) #includes IMidiOutput.h standalone (proving
# the interface header is includable SDK-free) and sequencer.h (proving the Sequencer class
# header is usable host-side). It links genseq_emission — the REAL sequencer.cpp + common/*.cpp
# objects — and NONE of the Pico SDK hardware libraries (hardware_uart, hardware_gpio,
# pico_multicore, pico_stdlib) and NO RapidCheck. Linking the real emission objects turns this
# into a genuine end-to-end compile-AND-link check: if any emission TU referenced an unstubbed
# Pico SDK symbol, the link would fail.
#
# Like the example tests, it carries its own main(), so it MUST be excluded from the
# property-test glob below (two main()s would fail to link).
# ---------------------------------------------------------------------------
set(SMOKE_HOST_COMPILATION_SRC "${TEST_DIR}/smoke_host_compilation.cpp")

add_executable(genseq_smoke_host_compilation "${SMOKE_HOST_COMPILATION_SRC}")
target_include_directories(genseq_smoke_host_compilation PRIVATE ${EMISSION_INCLUDE_DIRS})
# Link the emission logic (Sequencer + common) but NONE of the Pico SDK libs and NO RapidCheck.
target_link_libraries(genseq_smoke_host_compilation PRIVATE genseq_emission)
add_test(NAME genseq_smoke_host_compilation COMMAND genseq_smoke_host_compilation)

# ---------------------------------------------------------------------------
# Reducer property test: non-CTRL S routes to the active view (task 6.4).
#
# Property 7 (persist-settings): for any modifier bitmask WITHOUT the CTRL bit,
# a KEY_PRESSED S is delegated to the active view and never requests a save.
#
# This test exercises ui::state::reduce (src/ui/state/Reducer.cpp), which
# references commands::send* (the multicore FIFO seam) and
# common::GateSet::createEuclidean. It is therefore built as its OWN dedicated
# executable — NOT swept into genseq_property_tests — so command.cpp / the Pico
# SDK are never pulled into that shared binary. Sources: the test TU (which
# provides host-safe no-op commands:: seam definitions and its own main()) plus
# the real Reducer.cpp. It links genseq_emission to reuse common/* (pitch_set,
# velocity_set, gate_set) and avoid duplicate symbols. Include dirs keep
# pico_stubs FIRST (Reducer.cpp -> command.h -> pico/multicore.h stub) and add
# src/ui + src/ui/state for the ui headers. Requires RapidCheck.
#
# Its own main() means it MUST be excluded from the property-test glob below.
# ---------------------------------------------------------------------------
set(REDUCER_PROPERTY7_SRC "${TEST_DIR}/property7_s_routing.cpp")

# ---------------------------------------------------------------------------
# Example test: Ctrl+S recognition and debounce intent (task 6.5).
#
# A standalone example (not property-based) validating Requirements 1.1, 1.2, 1.4:
# reduce() recognizes the Ctrl+S Save_Combo and consumes it GLOBALLY (sets
# saveRequested, does NOT route to the active view); plain S (no CTRL) still routes
# to the view and requests no save; and a second Ctrl+S while a save is already
# requested re-sets the flag idempotently and is still consumed globally. The
# actual in-progress suppression lives in UIController::drainSaveRequest via
# saveInProgress (integration/on-target scope), not the pure reducer.
#
# Like genseq_reducer_property_tests it exercises ui::state::reduce (Reducer.cpp),
# so it is built as its OWN dedicated executable: the test TU supplies host-safe
# no-op commands:: seam definitions and its own main(), and the real Reducer.cpp is
# compiled alongside it. It links genseq_emission to reuse common/* (avoiding
# duplicate symbols) but needs NO RapidCheck (it is an example), so it is built
# unconditionally like the other example targets. Include dirs keep pico_stubs
# FIRST (Reducer.cpp -> command.h -> pico/multicore.h stub) and add src/ui +
# src/ui/state for the ui headers.
#
# Its own main() means it MUST be excluded from the property-test glob below.
# ---------------------------------------------------------------------------
set(EXAMPLE_SAVE_COMBO_SRC "${TEST_DIR}/example_save_combo.cpp")

add_executable(genseq_example_save_combo
    "${EXAMPLE_SAVE_COMBO_SRC}"
    "${SRC_DIR}/ui/state/Reducer.cpp"
    "${SRC_DIR}/ui/state/SetLibrary.cpp"
    "${SRC_DIR}/ui/state/Instruments.cpp"
)
target_include_directories(genseq_example_save_combo PRIVATE
    ${EMISSION_INCLUDE_DIRS}
    "${SRC_DIR}/ui"
    "${SRC_DIR}/ui/state"
)
# Link the emission logic (common/*) but NONE of the Pico SDK libs and NO RapidCheck.
target_link_libraries(genseq_example_save_combo PRIVATE genseq_emission)
add_test(NAME genseq_example_save_combo COMMAND genseq_example_save_combo)

# ---------------------------------------------------------------------------
# Example test: canonical MIDI channel conversion and validation (task 2.1).
#
# A standalone example (not property-based) validating Requirements 5.1 and 5.9:
# one canonical internal protocol channel (0..15) covering all 16 channels with
# no aliases, lossless 1..16 user-channel conversion, removal of the old channel
# 0/1 alias, and common::Pattern's canonical-channel accessor.
#
# It includes only the SDK-free common/MidiChannel.h and common/pattern.h and
# links genseq_emission for the Pattern/common symbols; NO Pico SDK libs and NO
# RapidCheck, so it builds host-side unconditionally.
#
# Its own main() means it MUST be excluded from the property-test glob below.
# ---------------------------------------------------------------------------
set(EXAMPLE_CANONICAL_CHANNEL_SRC "${TEST_DIR}/example_canonical_channel.cpp")

add_executable(genseq_example_canonical_channel "${EXAMPLE_CANONICAL_CHANNEL_SRC}")
target_include_directories(genseq_example_canonical_channel PRIVATE ${EMISSION_INCLUDE_DIRS})
target_link_libraries(genseq_example_canonical_channel PRIVATE genseq_emission)
add_test(NAME genseq_example_canonical_channel COMMAND genseq_example_canonical_channel)

# ---------------------------------------------------------------------------
# Example test: supported Time Signature ranges (task 3.1).
#
# A standalone example (not property-based) validating Requirements 1.3 and 1.7:
# bounded numerator (1..32) and the power-of-two denominator set {1,2,4,8,16,32}
# whose every member divides 96 exactly at PPQN 24, exact beat/bar tick
# derivation, and rejection (not rounding) of unsupported values.
#
# It includes only the SDK-free common/TimeSignature.h — header-only, so it needs
# no library link at all, but links genseq_emission for consistency with the
# sibling examples; NO Pico SDK libs and NO RapidCheck, so it builds host-side
# unconditionally. Its own main() means it MUST be excluded from the glob below.
# ---------------------------------------------------------------------------
set(EXAMPLE_TIME_SIGNATURE_SRC "${TEST_DIR}/example_time_signature.cpp")

add_executable(genseq_example_time_signature "${EXAMPLE_TIME_SIGNATURE_SRC}")
target_include_directories(genseq_example_time_signature PRIVATE ${EMISSION_INCLUDE_DIRS})
target_link_libraries(genseq_example_time_signature PRIVATE genseq_emission)
add_test(NAME genseq_example_time_signature COMMAND genseq_example_time_signature)

# ---------------------------------------------------------------------------
# Example test: stable PatternId runtime identity (task 2.2).
#
# A standalone example (not property-based) validating Requirements 5.1, 6.9,
# 7.8: a PatternId stays stable when another pattern is removed/reordered, a
# reused slot gets a higher generation so a stale reference is rejected, and the
# allocator is fixed-capacity and allocation-free.
#
# It includes only the SDK-free header-only common/PatternId.h; links
# genseq_emission for consistency with the sibling examples (no symbols actually
# needed); NO Pico SDK libs and NO RapidCheck, so it builds host-side
# unconditionally. Its own main() means it MUST be excluded from the glob below.
# ---------------------------------------------------------------------------
set(EXAMPLE_PATTERN_ID_SRC "${TEST_DIR}/example_pattern_id.cpp")

add_executable(genseq_example_pattern_id "${EXAMPLE_PATTERN_ID_SRC}")
target_include_directories(genseq_example_pattern_id PRIVATE ${EMISSION_INCLUDE_DIRS})
target_link_libraries(genseq_example_pattern_id PRIVATE genseq_emission)
add_test(NAME genseq_example_pattern_id COMMAND genseq_example_pattern_id)

# Instrument routing model (instruments task 2.2): RouteTable and removePatternBit.
set(EXAMPLE_ROUTE_TABLE_SRC "${TEST_DIR}/example_route_table.cpp")
add_executable(genseq_example_route_table "${EXAMPLE_ROUTE_TABLE_SRC}")
target_include_directories(genseq_example_route_table PRIVATE ${EMISSION_INCLUDE_DIRS})
target_link_libraries(genseq_example_route_table PRIVATE genseq_emission)
add_test(NAME genseq_example_route_table COMMAND genseq_example_route_table)

# ---------------------------------------------------------------------------
# Example test: GenerationParameters value object (generative-engine-expansion
# task 1.2).
#
# A standalone example (not property-based) validating the behavior-preserving
# default contract (Requirements 1.5, 2.3, 3.3): a default-constructed value
# reports isDefault(), each single non-default field flips it false, and the
# STEP_PROB_INHERIT sentinel is distinct from an explicit 100/0 (Req 9.5).
#
# It includes only the SDK-free header-only common/GenerationParameters.h; links
# genseq_emission for consistency with the sibling examples (no symbols actually
# needed); NO Pico SDK libs and NO RapidCheck, so it builds host-side
# unconditionally. Its own main() means it MUST be excluded from the glob below.
# ---------------------------------------------------------------------------
set(EXAMPLE_GENERATION_PARAMETERS_SRC "${TEST_DIR}/example_generation_parameters.cpp")

add_executable(genseq_example_generation_parameters "${EXAMPLE_GENERATION_PARAMETERS_SRC}")
target_include_directories(genseq_example_generation_parameters PRIVATE ${EMISSION_INCLUDE_DIRS})
target_link_libraries(genseq_example_generation_parameters PRIVATE genseq_emission)
add_test(NAME genseq_example_generation_parameters COMMAND genseq_example_generation_parameters)

# ---------------------------------------------------------------------------
# Example test: scale model library (generative-engine-expansion task 2.2).
#
# A standalone example validating Requirements 1.1, 1.2, 1.3, 1.6: membership for
# major/natural-minor across roots, chromatic passes everything, each
# quantization mode over out-of-scale inputs, octave behavior, and SKIP
# suppression. Links genseq_emission for the real common/Scale.cpp. Own main(),
# so it MUST be excluded from the glob below.
# ---------------------------------------------------------------------------
set(EXAMPLE_SCALE_SRC "${TEST_DIR}/example_scale.cpp")

add_executable(genseq_example_scale "${EXAMPLE_SCALE_SRC}")
target_include_directories(genseq_example_scale PRIVATE ${EMISSION_INCLUDE_DIRS})
target_link_libraries(genseq_example_scale PRIVATE genseq_emission)
add_test(NAME genseq_example_scale COMMAND genseq_example_scale)

# ---------------------------------------------------------------------------
# Example test: emission-lens default-equivalence (generative-engine-expansion
# task 3.3).
#
# Drives the REAL Sequencer with default Generation Parameters and asserts the
# note stream is the pre-milestone one (stored pitches/velocity unchanged),
# proving the lens short-circuit (design invariant 1). Links genseq_emission for
# the real Sequencer + common. Own main(), excluded from the glob.
# ---------------------------------------------------------------------------
set(EXAMPLE_EMISSION_LENS_SRC "${TEST_DIR}/example_emission_lens.cpp")

add_executable(genseq_example_emission_lens "${EXAMPLE_EMISSION_LENS_SRC}")
target_include_directories(genseq_example_emission_lens PRIVATE ${EMISSION_INCLUDE_DIRS})
target_link_libraries(genseq_example_emission_lens PRIVATE genseq_emission)
add_test(NAME genseq_example_emission_lens COMMAND genseq_example_emission_lens)

# ---------------------------------------------------------------------------
# Example test: stream coupling (generative-engine-expansion task 5.4).
#
# Drives the real Sequencer: INDEPENDENT == today; LOCKED drives velocity index
# from pitch position via pitchPos % velocityCount, incl. mismatched lengths.
# Links genseq_emission. Own main(), excluded from the glob.
# ---------------------------------------------------------------------------
set(EXAMPLE_STREAM_COUPLING_SRC "${TEST_DIR}/example_stream_coupling.cpp")

add_executable(genseq_example_stream_coupling "${EXAMPLE_STREAM_COUPLING_SRC}")
target_include_directories(genseq_example_stream_coupling PRIVATE ${EMISSION_INCLUDE_DIRS})
target_link_libraries(genseq_example_stream_coupling PRIVATE genseq_emission)
add_test(NAME genseq_example_stream_coupling COMMAND genseq_example_stream_coupling)

# ---------------------------------------------------------------------------
# Example test: centralized NoteLifecycle (task 2.3).
#
# A standalone example validating Requirements 5.1-5.5, 5.8: ownership recorded
# at onset, release by recorded identity, overlapping-pattern retrigger with an
# aggregate refcount (final note-off only when the last owner releases),
# monophonic replacement, and releaseAll/panic leaving zero per-pattern AND
# aggregate ownership.
#
# NoteLifecycle.h is header-only and SDK-free (IMidiOutput + canonical
# channel/id types + MIDI byte tables). The test uses the host RecordingMidiOutput
# and links genseq_emission for consistency; NO Pico SDK libs, NO RapidCheck.
# Its own main() means it MUST be excluded from the glob below.
# ---------------------------------------------------------------------------
set(EXAMPLE_NOTE_LIFECYCLE_SRC "${TEST_DIR}/example_note_lifecycle.cpp")

add_executable(genseq_example_note_lifecycle "${EXAMPLE_NOTE_LIFECYCLE_SRC}")
target_include_directories(genseq_example_note_lifecycle PRIVATE ${EMISSION_INCLUDE_DIRS})
target_link_libraries(genseq_example_note_lifecycle PRIVATE genseq_emission)
add_test(NAME genseq_example_note_lifecycle COMMAND genseq_example_note_lifecycle)

# ---------------------------------------------------------------------------
# Example test: TransportTimeline (task 3.2).
#
# A standalone example validating Requirements 1.1-1.5: start() establishes the
# timeline, beat/bar boundaries derive from the tick index and meter, long-run
# tick timestamps are drift-free (carried remainder, checked against an exact
# rational reference across BPMs), a mid-run BPM change preserves tick index and
# phase, and an unsupported meter/zero BPM is rejected.
#
# TransportTimeline.h is header-only and SDK-free. Links genseq_emission for
# consistency; NO Pico SDK libs, NO RapidCheck. Its own main() means it MUST be
# excluded from the glob below.
# ---------------------------------------------------------------------------
set(EXAMPLE_TRANSPORT_TIMELINE_SRC "${TEST_DIR}/example_transport_timeline.cpp")

add_executable(genseq_example_transport_timeline "${EXAMPLE_TRANSPORT_TIMELINE_SRC}")
target_include_directories(genseq_example_transport_timeline PRIVATE ${EMISSION_INCLUDE_DIRS})
target_link_libraries(genseq_example_transport_timeline PRIVATE genseq_emission)
add_test(NAME genseq_example_transport_timeline COMMAND genseq_example_transport_timeline)

# ---------------------------------------------------------------------------
# Example test: Sequencer integration of NoteLifecycle + TransportTimeline
# (tasks 2.4, 2.5, 3.3, 4.1).
#
# Drives the REAL Sequencer through its public API with a FakeMonotonicClock to
# validate the wave-3 hot-path wiring: falling edges release the recorded onset
# (even after a pitch edit), Stop/mute/remove release ownership, repeated Play
# is a no-op, and the unified MIDI Clock emits one Start / one Clock per tick /
# one Stop.
#
# It links genseq_emission (real Sequencer + common) and uses the host
# RecordingMidiOutput + FakeMonotonicClock; NO Pico SDK libs, NO RapidCheck. Its
# own main() means it MUST be excluded from the glob below.
# ---------------------------------------------------------------------------
set(EXAMPLE_SEQUENCER_INTEGRATION_SRC "${TEST_DIR}/example_sequencer_integration.cpp")

add_executable(genseq_example_sequencer_integration "${EXAMPLE_SEQUENCER_INTEGRATION_SRC}")
target_include_directories(genseq_example_sequencer_integration PRIVATE ${EMISSION_INCLUDE_DIRS})
target_link_libraries(genseq_example_sequencer_integration PRIVATE genseq_emission)
add_test(NAME genseq_example_sequencer_integration COMMAND genseq_example_sequencer_integration)

# Golden MIDI stream (separate-velocity-set-gate-set-and-note-set task 1.1): fingerprint of the
# per-pattern-sets emission, which the set-library refactor must reproduce (Req 9.1).
set(EXAMPLE_GOLDEN_STREAM_SRC "${TEST_DIR}/example_golden_stream.cpp")
set(EXAMPLE_SET_LIBRARY_SRC "${TEST_DIR}/example_set_library.cpp")
set(EXAMPLE_SET_PERSISTENCE_SRC "${TEST_DIR}/example_set_persistence.cpp")
set(EXAMPLE_SEQUENCER_SHARING_SRC "${TEST_DIR}/example_sequencer_sharing.cpp")
set(EXAMPLE_MULTICAST_SETS_SRC "${TEST_DIR}/example_multicast_sets.cpp")
set(EXAMPLE_INSTRUMENT_ROUTING_SRC "${TEST_DIR}/example_instrument_routing.cpp")
set(EXAMPLE_PATTERN_ORDERS_SRC "${TEST_DIR}/example_pattern_orders.cpp")
set(EXAMPLE_INSTRUMENT_PERSISTENCE_SRC "${TEST_DIR}/example_instrument_persistence.cpp")
set(EXAMPLE_MIDI_BYTE_QUEUE_SRC "${TEST_DIR}/example_midi_byte_queue.cpp")
set(EXAMPLE_GATE_ORDER_SRC "${TEST_DIR}/example_gate_order.cpp")
set(EXAMPLE_NOTE_BALANCE_SRC "${TEST_DIR}/example_note_balance.cpp")
add_executable(genseq_example_golden_stream "${EXAMPLE_GOLDEN_STREAM_SRC}")
target_include_directories(genseq_example_golden_stream PRIVATE ${EMISSION_INCLUDE_DIRS})
target_link_libraries(genseq_example_golden_stream PRIVATE genseq_emission)
add_test(NAME genseq_example_golden_stream COMMAND genseq_example_golden_stream)

# Command batch framing (separate-velocity-set-gate-set-and-note-set task 3.3).
set(EXAMPLE_BATCH_FRAMING_SRC "${TEST_DIR}/example_batch_framing.cpp")
add_executable(genseq_example_batch_framing "${EXAMPLE_BATCH_FRAMING_SRC}")
target_include_directories(genseq_example_batch_framing PRIVATE ${EMISSION_INCLUDE_DIRS})
target_link_libraries(genseq_example_batch_framing PRIVATE genseq_emission)
add_test(NAME genseq_example_batch_framing COMMAND genseq_example_batch_framing)

# ---------------------------------------------------------------------------
# Example test: allocation-free core1 command path (task 6.4).
#
# Proves Sequencer::processCommand(msg, snapshot) — the application half of the
# core1 cut-over to commands::receiveCommandInto — is behaviorally equivalent to
# the legacy scalar (CommandMessage-vector) path, and validates set commands
# against the PatternSnapshot's counts. SDK-free (Sequencer + PatternSnapshot).
# ---------------------------------------------------------------------------
set(EXAMPLE_COMMAND_SNAPSHOT_PATH_SRC "${TEST_DIR}/example_command_snapshot_path.cpp")

add_executable(genseq_example_command_snapshot_path "${EXAMPLE_COMMAND_SNAPSHOT_PATH_SRC}")
target_include_directories(genseq_example_command_snapshot_path PRIVATE ${EMISSION_INCLUDE_DIRS})
target_link_libraries(genseq_example_command_snapshot_path PRIVATE genseq_emission)
add_test(NAME genseq_example_command_snapshot_path COMMAND genseq_example_command_snapshot_path)

# ---------------------------------------------------------------------------
# Example test: steady-state zero-allocation gate (task 12.2 / Req 7.9).
#
# Overrides global operator new to count allocations and asserts the per-tick
# scheduling+emission path and the allocation-free command-decode path perform
# zero heap allocations after warm-up. Documents (does not assert zero) the
# set-application allocation and the fixed queue budgets. SDK-free.
# ---------------------------------------------------------------------------
set(EXAMPLE_STEADY_STATE_ALLOCATION_SRC "${TEST_DIR}/example_steady_state_allocation.cpp")

add_executable(genseq_example_steady_state_allocation "${EXAMPLE_STEADY_STATE_ALLOCATION_SRC}")
target_include_directories(genseq_example_steady_state_allocation PRIVATE ${EMISSION_INCLUDE_DIRS})
target_link_libraries(genseq_example_steady_state_allocation PRIVATE genseq_emission)
add_test(NAME genseq_example_steady_state_allocation COMMAND genseq_example_steady_state_allocation)

# ---------------------------------------------------------------------------
# Example test: fixed-capacity MIDI event queue (task 4.2).
#
# A standalone example validating Requirements 4.1, 4.2, 4.5, 4.7: deterministic
# coincident ordering (timestamp, class priority, PatternId), real-time priority,
# fixed capacity with no growth, and reserved safety capacity (ordinary events
# refused into the reserve; a full-queue safety event reports DirectRequired).
#
# MidiEventQueue.h is header-only and SDK-free (only <cstdint> + canonical
# PatternId). Links genseq_emission for consistency; NO Pico SDK libs, NO
# RapidCheck. Its own main() means it MUST be excluded from the glob below.
# ---------------------------------------------------------------------------
set(EXAMPLE_MIDI_EVENT_QUEUE_SRC "${TEST_DIR}/example_midi_event_queue.cpp")

add_executable(genseq_example_midi_event_queue "${EXAMPLE_MIDI_EVENT_QUEUE_SRC}")
target_include_directories(genseq_example_midi_event_queue PRIVATE ${EMISSION_INCLUDE_DIRS})
target_link_libraries(genseq_example_midi_event_queue PRIVATE genseq_emission)
add_test(NAME genseq_example_midi_event_queue COMMAND genseq_example_midi_event_queue)

# ---------------------------------------------------------------------------
# Example test: Scheduler::service(now) front end (task 5.1).
#
# A standalone example validating Requirements 3.1, 3.2, 3.3: every serviced tick
# carries its intended (deadline) timestamp independent of the observation time,
# immediate safety work runs first on every call, and the per-service work is
# bounded by a documented tick budget (surplus overdue ticks reported, not
# drained in a burst; the next call resumes from the authoritative phase).
#
# Scheduler.h / TransportTimeline.h / PerformanceMetrics.h are header-only and
# SDK-free. Links genseq_emission for consistency; NO Pico SDK libs, NO
# RapidCheck. Its own main() means it MUST be excluded from the glob below.
# ---------------------------------------------------------------------------
set(EXAMPLE_SCHEDULER_SRC "${TEST_DIR}/example_scheduler.cpp")

add_executable(genseq_example_scheduler "${EXAMPLE_SCHEDULER_SRC}")
target_include_directories(genseq_example_scheduler PRIVATE ${EMISSION_INCLUDE_DIRS})
target_link_libraries(genseq_example_scheduler PRIVATE genseq_emission)
add_test(NAME genseq_example_scheduler COMMAND genseq_example_scheduler)

# ---------------------------------------------------------------------------
# Example test: output overload detection (task 4.3).
#
# A standalone example validating Requirements 4.4, 4.5, 4.6: current/max backlog
# accounting, a backlog sustained for one beat of monotonic time latching a
# sustained-overload signal, and a transient backlog that drains before one beat
# NOT latching. OverloadDetector.h is header-only and SDK-free.
# ---------------------------------------------------------------------------
set(EXAMPLE_OVERLOAD_DETECTOR_SRC "${TEST_DIR}/example_overload_detector.cpp")

add_executable(genseq_example_overload_detector "${EXAMPLE_OVERLOAD_DETECTOR_SRC}")
target_include_directories(genseq_example_overload_detector PRIVATE ${EMISSION_INCLUDE_DIRS})
target_link_libraries(genseq_example_overload_detector PRIVATE genseq_emission)
add_test(NAME genseq_example_overload_detector COMMAND genseq_example_overload_detector)

# ---------------------------------------------------------------------------
# Example test: fixed-capacity CommandInbox + sequence IDs/acks (tasks 6.1, 6.2).
#
# A standalone example validating Requirements 7.1-7.4, 7.8, 6.9: single-producer/
# single-consumer ring with complete-slot publish (no payload-word blocking),
# fixed capacity (full refused, not grown), bounded drain, monotonic sequence IDs
# with Accepted/Applied/Rejected ack status, and stale-generation rejection
# against the live PatternIdAllocator. CommandInbox.h is header-only and SDK-free.
# ---------------------------------------------------------------------------
set(EXAMPLE_COMMAND_INBOX_SRC "${TEST_DIR}/example_command_inbox.cpp")

add_executable(genseq_example_command_inbox "${EXAMPLE_COMMAND_INBOX_SRC}")
target_include_directories(genseq_example_command_inbox PRIVATE ${EMISSION_INCLUDE_DIRS})
target_link_libraries(genseq_example_command_inbox PRIVATE genseq_emission)
add_test(NAME genseq_example_command_inbox COMMAND genseq_example_command_inbox)

# ---------------------------------------------------------------------------
# Example test: fake-clock scheduler + fault integration (task 5.4).
#
# Drives the REAL Sequencer across the three lateness regimes: under one beat
# (reconcile, no catch-up burst, no fault), at/beyond one beat (fail closed:
# release notes, one Stop, latched cause, no auto-restart), and explicit Play
# restart after a fault. Links genseq_emission; NO SDK libs, NO RapidCheck.
# ---------------------------------------------------------------------------
set(EXAMPLE_SCHEDULER_FAULT_SRC "${TEST_DIR}/example_scheduler_fault.cpp")

add_executable(genseq_example_scheduler_fault "${EXAMPLE_SCHEDULER_FAULT_SRC}")
target_include_directories(genseq_example_scheduler_fault PRIVATE ${EMISSION_INCLUDE_DIRS})
target_link_libraries(genseq_example_scheduler_fault PRIVATE genseq_emission)
add_test(NAME genseq_example_scheduler_fault COMMAND genseq_example_scheduler_fault)

# ---------------------------------------------------------------------------
# Example test: fixed-capacity Pattern snapshot (task 6.4).
#
# Validates the allocation-free container core1 decodes commands into: gate
# bitset round-trip, count clamping at protocol caps, pitch/velocity round-trip,
# clear-and-reuse, and the documented fixed footprint. Header-only, SDK-free.
# ---------------------------------------------------------------------------
set(EXAMPLE_PATTERN_SNAPSHOT_SRC "${TEST_DIR}/example_pattern_snapshot.cpp")

add_executable(genseq_example_pattern_snapshot "${EXAMPLE_PATTERN_SNAPSHOT_SRC}")
target_include_directories(genseq_example_pattern_snapshot PRIVATE ${EMISSION_INCLUDE_DIRS})
target_link_libraries(genseq_example_pattern_snapshot PRIVATE genseq_emission)
add_test(NAME genseq_example_pattern_snapshot COMMAND genseq_example_pattern_snapshot)

# ---------------------------------------------------------------------------
# Example test: TimingPolicy + effective-tick resolution (task 7.1).
#
# Validates Immediate/Next Beat/Next Bar resolution against the Transport
# Timeline across meters, the on-boundary -> next-boundary convention, and isDue.
# Header-only, SDK-free.
# ---------------------------------------------------------------------------
set(EXAMPLE_TIMING_POLICY_SRC "${TEST_DIR}/example_timing_policy.cpp")

add_executable(genseq_example_timing_policy "${EXAMPLE_TIMING_POLICY_SRC}")
target_include_directories(genseq_example_timing_policy PRIVATE ${EMISSION_INCLUDE_DIRS})
target_link_libraries(genseq_example_timing_policy PRIVATE genseq_emission)
add_test(NAME genseq_example_timing_policy COMMAND genseq_example_timing_policy)

# ---------------------------------------------------------------------------
# Example test: Save Snapshot semantics (task 8.1).
#
# Validates Requirements 8.1-8.4: capture() takes an immutable by-value copy of
# accepted Working State; a later edit to the live state cannot mutate the
# in-progress snapshot; accepted (pending-application) changes are included and
# unkept drafts excluded (via what the caller passes). SaveSnapshot.h +
# PersistableConfig.h are header-only and SDK-free.
# ---------------------------------------------------------------------------
set(EXAMPLE_SAVE_SNAPSHOT_SRC "${TEST_DIR}/example_save_snapshot.cpp")

add_executable(genseq_example_save_snapshot "${EXAMPLE_SAVE_SNAPSHOT_SRC}")
target_include_directories(genseq_example_save_snapshot PRIVATE
    ${EMISSION_INCLUDE_DIRS}
    "${SRC_DIR}/persistence"
)
target_link_libraries(genseq_example_save_snapshot PRIVATE genseq_emission)
add_test(NAME genseq_example_save_snapshot COMMAND genseq_example_save_snapshot)

# ---------------------------------------------------------------------------
# Example test: atomic Pattern snapshot application (task 7.4).
#
# Validates Requirements 5.7, 6.8, 7.1: the complete gate/pitch/velocity material
# is swapped atomically; a sounding note (owned by NoteLifecycle) survives; the
# release uses the recorded onset. Header-only applier; links genseq_emission for
# common::Pattern + the sets.
# ---------------------------------------------------------------------------
set(EXAMPLE_PATTERN_SNAPSHOT_APPLY_SRC "${TEST_DIR}/example_pattern_snapshot_apply.cpp")

add_executable(genseq_example_pattern_snapshot_apply "${EXAMPLE_PATTERN_SNAPSHOT_APPLY_SRC}")
target_include_directories(genseq_example_pattern_snapshot_apply PRIVATE ${EMISSION_INCLUDE_DIRS})
target_link_libraries(genseq_example_pattern_snapshot_apply PRIVATE genseq_emission)
add_test(NAME genseq_example_pattern_snapshot_apply COMMAND genseq_example_pattern_snapshot_apply)

# ---------------------------------------------------------------------------
# Example test: bounded nonblocking save service (task 8.2).
#
# Validates Requirements 8.5-8.9: begin/pump/terminal state machine over the
# in-memory FakeFlashStore, distinct SUCCESS/FAIL outcomes, snapshot immutability
# across post-begin edits, no overlapping saves, and the UI/input service-gap
# metric. Links genseq_persistence (serialize/manager); SaveService/SaveSnapshot
# are header-only.
# ---------------------------------------------------------------------------
set(EXAMPLE_SAVE_SERVICE_SRC "${TEST_DIR}/example_save_service.cpp")

add_executable(genseq_example_save_service "${EXAMPLE_SAVE_SERVICE_SRC}")
target_include_directories(genseq_example_save_service PRIVATE
    ${EMISSION_INCLUDE_DIRS}
    "${SRC_DIR}/persistence"
    "${TEST_DIR}/persistence"
)
target_link_libraries(genseq_example_save_service PRIVATE genseq_persistence)
add_test(NAME genseq_example_save_service COMMAND genseq_example_save_service)

# ---------------------------------------------------------------------------
# Example test: distinct latched Timing Fault UI state (task 11.1).
#
# Validates Requirements 10.3, 10.4, 10.7: the latched fault indicator is
# distinct from the SaveBanner feedback, preserves Working State, is cleared only
# explicitly, and retains a machine-readable cause. ui/state/UIState.h is
# header-only (depends only on the header-only common::PlayingOrder enum).
# ---------------------------------------------------------------------------
set(EXAMPLE_FAULT_UI_STATE_SRC "${TEST_DIR}/example_fault_ui_state.cpp")

add_executable(genseq_example_fault_ui_state "${EXAMPLE_FAULT_UI_STATE_SRC}")
target_include_directories(genseq_example_fault_ui_state PRIVATE
    ${EMISSION_INCLUDE_DIRS}
    "${SRC_DIR}/ui"
    "${SRC_DIR}/ui/state"
)
target_link_libraries(genseq_example_fault_ui_state PRIVATE genseq_emission)
add_test(NAME genseq_example_fault_ui_state COMMAND genseq_example_fault_ui_state)

# ---------------------------------------------------------------------------
# Example test: backend-neutral A/B record store (task 10.1).
#
# Validates Req 9.1 + the A/B transactional shape for 9.6/9.7: commit alternates
# slots and bumps generation; load selects the newest valid committed record; a
# failed/interrupted commit preserves the previous record; capacity guard. Links
# genseq_persistence (serialize/deserialize) + the in-memory FakeFlashStore.
# ---------------------------------------------------------------------------
set(EXAMPLE_RECORD_STORE_SRC "${TEST_DIR}/example_record_store.cpp")

add_executable(genseq_example_record_store "${EXAMPLE_RECORD_STORE_SRC}")
target_include_directories(genseq_example_record_store PRIVATE
    ${EMISSION_INCLUDE_DIRS}
    "${SRC_DIR}/persistence"
    "${TEST_DIR}/persistence"
)
target_link_libraries(genseq_example_record_store PRIVATE genseq_persistence)
add_test(NAME genseq_example_record_store COMMAND genseq_example_record_store)

# ---------------------------------------------------------------------------
# Example test: MB85RS2MTA FRAM driver protocol (task 9.3 prep).
#
# Proves the SDK-free Mb85rsFram IFlashStore driver against a host device model
# (FakeFramSpi): round-trip, 3-byte addressing beyond 64 KB, WREN sequencing,
# read-back verify, device-id, and RecordStore backend-neutrality over FRAM.
# ---------------------------------------------------------------------------
set(EXAMPLE_FRAM_DRIVER_SRC "${TEST_DIR}/example_fram_driver.cpp")

add_executable(genseq_example_fram_driver "${EXAMPLE_FRAM_DRIVER_SRC}")
target_include_directories(genseq_example_fram_driver PRIVATE
    ${EMISSION_INCLUDE_DIRS}
    "${SRC_DIR}/persistence"
    "${TEST_DIR}/persistence"
)
target_link_libraries(genseq_example_fram_driver PRIVATE genseq_persistence)
add_test(NAME genseq_example_fram_driver COMMAND genseq_example_fram_driver)

# ---------------------------------------------------------------------------
# Example test: persistent fault indication + explicit-Play ack (tasks 11.2/11.3).
#
# Validates Req 10.4/10.5/10.6: the fault matrix color is distinct and takes
# precedence, does not auto-dismiss, and an explicit Play clears the latch (only
# then). ui/state/FaultIndication.h + UIState.h are header-only.
# ---------------------------------------------------------------------------
set(EXAMPLE_FAULT_INDICATION_SRC "${TEST_DIR}/example_fault_indication.cpp")

add_executable(genseq_example_fault_indication "${EXAMPLE_FAULT_INDICATION_SRC}")
target_include_directories(genseq_example_fault_indication PRIVATE
    ${EMISSION_INCLUDE_DIRS}
    "${SRC_DIR}/ui"
    "${SRC_DIR}/ui/state"
)
target_link_libraries(genseq_example_fault_indication PRIVATE genseq_emission)
add_test(NAME genseq_example_fault_indication COMMAND genseq_example_fault_indication)

# ---------------------------------------------------------------------------
# Example test: snapshot + save-coordination (task 8.3).
#
# Validates Req 8.1-8.9: draft/working/pending distinctions, mutation after
# capture, a transactional A/B failure preserving the previous record, and that
# unsafe coordination (capacity/injected failure) performs ZERO destructive
# writes. Links genseq_persistence + the in-memory FakeFlashStore.
# ---------------------------------------------------------------------------
set(EXAMPLE_SAVE_COORDINATION_SRC "${TEST_DIR}/example_save_coordination.cpp")

add_executable(genseq_example_save_coordination "${EXAMPLE_SAVE_COORDINATION_SRC}")
target_include_directories(genseq_example_save_coordination PRIVATE
    ${EMISSION_INCLUDE_DIRS}
    "${SRC_DIR}/persistence"
    "${TEST_DIR}/persistence"
)
target_link_libraries(genseq_example_save_coordination PRIVATE genseq_persistence)
add_test(NAME genseq_example_save_coordination COMMAND genseq_example_save_coordination)

# ---------------------------------------------------------------------------
# Property-test executable.
#
# The property tests (task 6.3+) live in test/*.cpp. They are auto-discovered
# via glob so 6.3 can simply drop in its .cpp. Only built when RapidCheck is
# available.
# ---------------------------------------------------------------------------
if(RAPIDCHECK_AVAILABLE)
    file(GLOB TEST_SOURCES CONFIGURE_DEPENDS "${TEST_DIR}/*.cpp")
    # Example tests carry their own main() and are built as separate targets;
    # exclude them so the property-test executable has a single main().
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_DESTRUCTION_SRC}")
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_LAUNCH_GUARD_SRC}")
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_GOLDEN_STREAM_SRC}")
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_BATCH_FRAMING_SRC}")
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_SET_LIBRARY_SRC}")
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_SET_PERSISTENCE_SRC}")
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_SEQUENCER_SHARING_SRC}")
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_MULTICAST_SETS_SRC}")
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_INSTRUMENT_ROUTING_SRC}")
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_PATTERN_ORDERS_SRC}")
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_INSTRUMENT_PERSISTENCE_SRC}")
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_MIDI_BYTE_QUEUE_SRC}")
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_NOTE_BALANCE_SRC}")
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_GATE_ORDER_SRC}")
    list(REMOVE_ITEM TEST_SOURCES "${SMOKE_HOST_COMPILATION_SRC}")
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_HEADER_LAYOUT_SRC}")
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_OUTCOME_MAPPING_SRC}")
    # The boot-banner policy example is its own dedicated target with its own
    # main(); exclude it so the shared runner keeps a single main().
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_BOOT_BANNER_POLICY_SRC}")
    # The banner-mapping example (task 7.4) is its own dedicated target with its
    # own main(); exclude it so the shared runner keeps a single main().
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_BANNER_MAPPING_SRC}")
    # The reducer property test is its own dedicated target with its own main()
    # (it compiles Reducer.cpp + commands:: seams); exclude it from the shared
    # runner so the two main()s do not collide.
    list(REMOVE_ITEM TEST_SOURCES "${REDUCER_PROPERTY7_SRC}")
    # The Ctrl+S example (task 6.5) is its own dedicated example target with its
    # own main() (it compiles Reducer.cpp + commands:: seams); exclude it from the
    # shared runner so the two main()s do not collide.
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_SAVE_COMBO_SRC}")
    # The canonical-channel example (task 2.1) is its own dedicated target with
    # its own main(); exclude it from the shared runner.
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_CANONICAL_CHANNEL_SRC}")
    # The time-signature example (task 3.1) is its own dedicated target with its
    # own main(); exclude it from the shared runner.
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_TIME_SIGNATURE_SRC}")
    # The pattern-id example (task 2.2) is its own dedicated target with its own
    # main(); exclude it from the shared runner.
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_PATTERN_ID_SRC}")
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_ROUTE_TABLE_SRC}")
    # The GenerationParameters example (generative-engine-expansion task 1.2) is
    # its own dedicated target with its own main(); exclude it from the shared runner.
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_GENERATION_PARAMETERS_SRC}")
    # The scale-library example (generative-engine-expansion task 2.2) is its own
    # dedicated target with its own main(); exclude it from the shared runner.
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_SCALE_SRC}")
    # The PitchSet scale-view example (generative-engine-expansion task 8.3)
    # compiles Reducer.cpp + its own main(); exclude it from the shared runner.
    set(EXAMPLE_PITCHSET_SCALE_VIEW_SRC "${TEST_DIR}/example_pitchset_scale_view.cpp")
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_PITCHSET_SCALE_VIEW_SRC}")
    # The GateSet grid-view example (generative-engine-expansion task 9.6)
    # compiles Reducer.cpp + its own main(); exclude it from the shared runner.
    set(EXAMPLE_GATESET_GRID_VIEW_SRC "${TEST_DIR}/example_gateset_grid_view.cpp")
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_GATESET_GRID_VIEW_SRC}")
    # The VelocitySet gen-params example (generative-engine-expansion task 10)
    # compiles Reducer.cpp + its own main(); exclude it from the shared runner.
    set(EXAMPLE_VELOCITY_GENPARAMS_VIEW_SRC "${TEST_DIR}/example_velocity_genparams_view.cpp")
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_VELOCITY_GENPARAMS_VIEW_SRC}")
    # The GEN_PARAMS_SET FIFO round-trip (task 10.4) compiles command.cpp with a
    # std::queue FIFO double + its own main(); exclude it from the shared runner.
    set(EXAMPLE_GENPARAMS_FIFO_SRC "${TEST_DIR}/example_genparams_fifo.cpp")
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_GENPARAMS_FIFO_SRC}")
    # The emission-lens example (generative-engine-expansion task 3.3) is its own
    # dedicated target with its own main(); exclude it from the shared runner.
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_EMISSION_LENS_SRC}")
    # The stream-coupling example (generative-engine-expansion task 5.4) is its own
    # dedicated target with its own main(); exclude it from the shared runner.
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_STREAM_COUPLING_SRC}")
    # The NoteLifecycle (2.3) and TransportTimeline (3.2) examples are their own
    # dedicated targets with their own main(); exclude them from the shared runner.
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_NOTE_LIFECYCLE_SRC}")
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_TRANSPORT_TIMELINE_SRC}")
    # The Sequencer integration example (tasks 2.4/2.5/3.3/4.1) is its own target
    # with its own main(); exclude it from the shared runner.
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_SEQUENCER_INTEGRATION_SRC}")
    # The allocation-free command-path example (6.4) is its own target with its
    # own main(); exclude it from the shared runner.
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_COMMAND_SNAPSHOT_PATH_SRC}")
    # The steady-state allocation gate (12.2) overrides global operator new and
    # has its own main(); it MUST be its own target, never in the shared runner.
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_STEADY_STATE_ALLOCATION_SRC}")
    # The MIDI event queue (4.2) and Scheduler (5.1) examples are their own
    # targets with their own main(); exclude them from the shared runner.
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_MIDI_EVENT_QUEUE_SRC}")
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_SCHEDULER_SRC}")
    # The overload detector (4.3) and CommandInbox (6.1/6.2) examples are their
    # own targets with their own main(); exclude them from the shared runner.
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_OVERLOAD_DETECTOR_SRC}")
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_COMMAND_INBOX_SRC}")
    # Wave-6 examples (5.4 scheduler-fault, 6.4 pattern-snapshot, 7.1 timing-
    # policy) are their own targets with their own main(); exclude them.
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_SCHEDULER_FAULT_SRC}")
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_PATTERN_SNAPSHOT_SRC}")
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_TIMING_POLICY_SRC}")
    # Wave-7 save-snapshot example (8.1) is its own target with its own main().
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_SAVE_SNAPSHOT_SRC}")
    # Wave-8 examples (7.4 apply, 8.2 save-service, 11.1 fault-ui-state) are
    # their own targets with their own main(); exclude them from the runner.
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_PATTERN_SNAPSHOT_APPLY_SRC}")
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_SAVE_SERVICE_SRC}")
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_FAULT_UI_STATE_SRC}")
    # Wave-9 host examples (10.1 record-store, 11.2/11.3 fault-indication, 8.3
    # save-coordination) are their own targets with their own main().
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_RECORD_STORE_SRC}")
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_FRAM_DRIVER_SRC}")
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_FAULT_INDICATION_SRC}")
    list(REMOVE_ITEM TEST_SOURCES "${EXAMPLE_SAVE_COORDINATION_SRC}")

    if(NOT TEST_SOURCES)
        message(STATUS
            "No test/*.cpp sources found yet (task 6.3 adds them). Property-test "
            "executable will be created once test sources exist.")
    else()
        add_executable(genseq_property_tests ${TEST_SOURCES})
        target_include_directories(genseq_property_tests PRIVATE
            ${EMISSION_INCLUDE_DIRS}
            "${SRC_DIR}/persistence"
            "${TEST_DIR}/persistence"
        )
        # Link the persistence codec/manager alongside the emission logic so any
        # persistence property/example tests dropped into test/*.cpp (and their
        # test/persistence/FakeFlashStore.h) compile and link (task 8.2).
        target_link_libraries(genseq_property_tests PRIVATE genseq_emission genseq_persistence rapidcheck)

        add_test(NAME genseq_property_tests COMMAND genseq_property_tests)
    endif()

    # Dedicated reducer property-test target (task 6.4). Compiles the real
    # Reducer.cpp host-side alongside the test TU (which supplies host-safe
    # commands:: seams and its own main()); links genseq_emission for common/*
    # and rapidcheck for the property runner.
    add_executable(genseq_reducer_property_tests
        "${REDUCER_PROPERTY7_SRC}"
        "${SRC_DIR}/ui/state/Reducer.cpp"
        "${SRC_DIR}/ui/state/SetLibrary.cpp"
        "${SRC_DIR}/ui/state/Instruments.cpp"
    )
    target_include_directories(genseq_reducer_property_tests PRIVATE
        ${EMISSION_INCLUDE_DIRS}
        "${SRC_DIR}/ui"
        "${SRC_DIR}/ui/state"
    )
    target_link_libraries(genseq_reducer_property_tests PRIVATE genseq_emission rapidcheck)
    add_test(NAME genseq_reducer_property_tests COMMAND genseq_reducer_property_tests)
endif()

# ---------------------------------------------------------------------------
# Example test: PitchSet scale controls + membership cue (generative-engine-
# expansion task 8.3). Compiles the real Reducer.cpp + PersistMapping.cpp with
# host-safe commands:: seam stubs; links genseq_emission for common::scale and
# the enums. Own main(), standalone target (NOT in the shared glob).
# ---------------------------------------------------------------------------
add_executable(genseq_example_pitchset_scale_view
    "${EXAMPLE_PITCHSET_SCALE_VIEW_SRC}"
    "${SRC_DIR}/ui/state/Reducer.cpp"
    "${SRC_DIR}/ui/state/SetLibrary.cpp"
    "${SRC_DIR}/ui/state/Instruments.cpp"
    "${SRC_DIR}/ui/state/PersistMapping.cpp"
)
target_include_directories(genseq_example_pitchset_scale_view PRIVATE
    ${EMISSION_INCLUDE_DIRS}
    "${SRC_DIR}"
    "${SRC_DIR}/ui"
    "${SRC_DIR}/ui/state"
    "${SRC_DIR}/persistence"
)
target_link_libraries(genseq_example_pitchset_scale_view PRIVATE genseq_emission)
add_test(NAME genseq_example_pitchset_scale_view COMMAND genseq_example_pitchset_scale_view)

# ---------------------------------------------------------------------------
# Example test: GateSet per-step grid editor (generative-engine-expansion task
# 9.6). Compiles the real Reducer.cpp + PersistMapping.cpp with host-safe
# commands:: seam stubs; links genseq_emission for common::GateSet. Own main().
# ---------------------------------------------------------------------------
add_executable(genseq_example_gateset_grid_view
    "${EXAMPLE_GATESET_GRID_VIEW_SRC}"
    "${SRC_DIR}/ui/state/Reducer.cpp"
    "${SRC_DIR}/ui/state/SetLibrary.cpp"
    "${SRC_DIR}/ui/state/Instruments.cpp"
    "${SRC_DIR}/ui/state/PersistMapping.cpp"
)
target_include_directories(genseq_example_gateset_grid_view PRIVATE
    ${EMISSION_INCLUDE_DIRS}
    "${SRC_DIR}"
    "${SRC_DIR}/ui"
    "${SRC_DIR}/ui/state"
    "${SRC_DIR}/persistence"
)
target_link_libraries(genseq_example_gateset_grid_view PRIVATE genseq_emission)
add_test(NAME genseq_example_gateset_grid_view COMMAND genseq_example_gateset_grid_view)

# ---------------------------------------------------------------------------
# Example test: VelocitySet gen-params + R10 control map (generative-engine-
# expansion task 10). Compiles Reducer.cpp + PersistMapping.cpp with host-safe
# commands:: seam stubs; links genseq_emission. Own main().
# ---------------------------------------------------------------------------
add_executable(genseq_example_velocity_genparams_view
    "${EXAMPLE_VELOCITY_GENPARAMS_VIEW_SRC}"
    "${SRC_DIR}/ui/state/Reducer.cpp"
    "${SRC_DIR}/ui/state/SetLibrary.cpp"
    "${SRC_DIR}/ui/state/Instruments.cpp"
    "${SRC_DIR}/ui/state/PersistMapping.cpp"
)
target_include_directories(genseq_example_velocity_genparams_view PRIVATE
    ${EMISSION_INCLUDE_DIRS}
    "${SRC_DIR}"
    "${SRC_DIR}/ui"
    "${SRC_DIR}/ui/state"
    "${SRC_DIR}/persistence"
)
target_link_libraries(genseq_example_velocity_genparams_view PRIVATE genseq_emission)
add_test(NAME genseq_example_velocity_genparams_view COMMAND genseq_example_velocity_genparams_view)

# Set library model (separate-velocity-set-gate-set-and-note-set tasks 2.2-2.4). Compiles the real
# Reducer.cpp + SetLibrary.cpp with host-safe commands:: seam stubs. Own main().
add_executable(genseq_example_set_library
    "${EXAMPLE_SET_LIBRARY_SRC}"
    "${SRC_DIR}/ui/state/Reducer.cpp"
    "${SRC_DIR}/ui/state/SetLibrary.cpp"
    "${SRC_DIR}/ui/state/Instruments.cpp"
)
target_include_directories(genseq_example_set_library PRIVATE
    ${EMISSION_INCLUDE_DIRS}
    "${SRC_DIR}"
    "${SRC_DIR}/ui"
    "${SRC_DIR}/ui/state"
    "${SRC_DIR}/persistence"
)
target_link_libraries(genseq_example_set_library PRIVATE genseq_emission)
add_test(NAME genseq_example_set_library COMMAND genseq_example_set_library)

# Format v3 persistence (task 7.5): shared refs, legacy migration, invalid-reference rejection.
add_executable(genseq_example_set_persistence
    "${EXAMPLE_SET_PERSISTENCE_SRC}"
    "${SRC_DIR}/ui/state/PersistMapping.cpp"
    "${SRC_DIR}/persistence/SaveRecord.cpp"
)
target_include_directories(genseq_example_set_persistence PRIVATE
    ${EMISSION_INCLUDE_DIRS}
    "${SRC_DIR}"
    "${SRC_DIR}/ui"
    "${SRC_DIR}/ui/state"
    "${SRC_DIR}/persistence"
    "${TEST_DIR}"
)
target_link_libraries(genseq_example_set_persistence PRIVATE genseq_emission)
add_test(NAME genseq_example_set_persistence COMMAND genseq_example_set_persistence)

# Instrument persistence (instruments task 9.5): v4 block, legacy migration, validation.
add_executable(genseq_example_instrument_persistence
    "${EXAMPLE_INSTRUMENT_PERSISTENCE_SRC}"
    "${SRC_DIR}/ui/state/PersistMapping.cpp"
    "${SRC_DIR}/persistence/SaveRecord.cpp"
)
target_include_directories(genseq_example_instrument_persistence PRIVATE
    ${EMISSION_INCLUDE_DIRS}
    "${SRC_DIR}"
    "${SRC_DIR}/ui"
    "${SRC_DIR}/ui/state"
    "${SRC_DIR}/persistence"
    "${TEST_DIR}"
)
target_link_libraries(genseq_example_instrument_persistence PRIVATE genseq_emission)
add_test(NAME genseq_example_instrument_persistence COMMAND genseq_example_instrument_persistence)

# Shared sets on the real sequencer (tasks 9.1-9.3): reducer fan-out bridged into a Sequencer.
add_executable(genseq_example_sequencer_sharing
    "${EXAMPLE_SEQUENCER_SHARING_SRC}"
    "${SRC_DIR}/ui/state/Reducer.cpp"
    "${SRC_DIR}/ui/state/SetLibrary.cpp"
    "${SRC_DIR}/ui/state/Instruments.cpp"
)
target_include_directories(genseq_example_sequencer_sharing PRIVATE
    ${EMISSION_INCLUDE_DIRS}
    "${SRC_DIR}"
    "${SRC_DIR}/ui"
    "${SRC_DIR}/ui/state"
    "${SRC_DIR}/persistence"
)
target_link_libraries(genseq_example_sequencer_sharing PRIVATE genseq_emission)
add_test(NAME genseq_example_sequencer_sharing COMMAND genseq_example_sequencer_sharing)

# ---------------------------------------------------------------------------
# Example test: GEN_PARAMS_SET FIFO round-trip (generative-engine-expansion task
# 10.4). Compiles the REAL command.cpp with a std::queue-backed FIFO double so
# sendGenParams -> receiveCommandInto round-trips a GenerationParameters through
# the actual cross-core encode/decode. Links genseq_emission for PatternSnapshot
# + the enums. Own main().
# ---------------------------------------------------------------------------
add_executable(genseq_example_genparams_fifo
    "${EXAMPLE_GENPARAMS_FIFO_SRC}"
    "${SRC_DIR}/commands/command.cpp"
)
target_include_directories(genseq_example_genparams_fifo PRIVATE
    ${EMISSION_INCLUDE_DIRS}
    "${SRC_DIR}/commands"
)
target_link_libraries(genseq_example_genparams_fifo PRIVATE genseq_emission)
add_test(NAME genseq_example_genparams_fifo COMMAND genseq_example_genparams_fifo)

# Multicast set commands (10.2 follow-up): real command.cpp over a FIFO double + real Sequencer.
add_executable(genseq_example_multicast_sets
    "${EXAMPLE_MULTICAST_SETS_SRC}"
    "${SRC_DIR}/commands/command.cpp"
)
target_include_directories(genseq_example_multicast_sets PRIVATE
    ${EMISSION_INCLUDE_DIRS}
    "${SRC_DIR}/commands"
)
target_link_libraries(genseq_example_multicast_sets PRIVATE genseq_emission)
add_test(NAME genseq_example_multicast_sets COMMAND genseq_example_multicast_sets)

# Instrument routing (instruments task 5.3): INSTRUMENT_SET wire format + core1 fan-out.
add_executable(genseq_example_instrument_routing
    "${EXAMPLE_INSTRUMENT_ROUTING_SRC}"
    "${SRC_DIR}/commands/command.cpp"
)
target_include_directories(genseq_example_instrument_routing PRIVATE
    ${EMISSION_INCLUDE_DIRS}
    "${SRC_DIR}/commands"
)
target_link_libraries(genseq_example_instrument_routing PRIVATE genseq_emission)
add_test(NAME genseq_example_instrument_routing COMMAND genseq_example_instrument_routing)

# Pattern settings task 4: playing orders in GEN_PARAMS_SET, per-pattern order on a shared Set.
add_executable(genseq_example_pattern_orders
    "${EXAMPLE_PATTERN_ORDERS_SRC}"
    "${SRC_DIR}/commands/command.cpp"
)
target_include_directories(genseq_example_pattern_orders PRIVATE
    ${EMISSION_INCLUDE_DIRS}
    "${SRC_DIR}/commands"
)
target_link_libraries(genseq_example_pattern_orders PRIVATE genseq_emission)
add_test(NAME genseq_example_pattern_orders COMMAND genseq_example_pattern_orders)

# Hanging-note regression: random edits while playing keep On/Off alternating per key.
add_executable(genseq_example_note_balance "${EXAMPLE_NOTE_BALANCE_SRC}")
target_include_directories(genseq_example_note_balance PRIVATE ${EMISSION_INCLUDE_DIRS})
target_link_libraries(genseq_example_note_balance PRIVATE genseq_emission)
add_test(NAME genseq_example_note_balance COMMAND genseq_example_note_balance)

# Gate playing order: backwards and pendulum block sequences, held notes, fallbacks.
add_executable(genseq_example_gate_order "${EXAMPLE_GATE_ORDER_SRC}")
target_include_directories(genseq_example_gate_order PRIVATE ${EMISSION_INCLUDE_DIRS})
target_link_libraries(genseq_example_gate_order PRIVATE genseq_emission)
add_test(NAME genseq_example_gate_order COMMAND genseq_example_gate_order)

# Non-blocking MIDI output buffer and overload fault (instruments tasks 14.4 / 15.3).
add_executable(genseq_example_midi_byte_queue "${EXAMPLE_MIDI_BYTE_QUEUE_SRC}")
target_include_directories(genseq_example_midi_byte_queue PRIVATE ${EMISSION_INCLUDE_DIRS})
target_link_libraries(genseq_example_midi_byte_queue PRIVATE genseq_emission)
add_test(NAME genseq_example_midi_byte_queue COMMAND genseq_example_midi_byte_queue)
