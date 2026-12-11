# Changelog

All notable changes to the Eventium C++ SDK.

The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/).

## [Unreleased]

Nothing yet.

## [0.1.2] - 2026-12-11

### Fixed

- **The published v0.1.1 artifact failed its own suite** — 2 of 3 tests, in a
  reconstructed monorepo pairing against the C library's v0.1.4 tag:

  ```
  test_contract.cpp:113  eventium::contract::version()  expected "2026-12-09.3"
  test_facade.cpp:220    client.contract_version()      expected "2026-12-09.3"
                         both got "2026-12-10.1"
  ```

  One root cause, and it is a dependency-versioning hazard rather than a typo.
  **cpp has no contract of its own:** `contract::json()` calls
  `eventium_contract_json()`, so the version it reports is whichever one the C
  library it facades was built with. v0.1.1's own release note says it tracks
  the re-pinned C library's contract — it tracked the *previous* re-pin, and C
  moved to `2026-12-10.1` before this tag landed. **A literal naming a
  dependency's version goes stale on someone else's release**, which is a
  strictly worse failure mode than a literal naming your own.

  Both literals are gone rather than updated. The property that matters — the
  accessor and the parsed document agreeing, which are separate code paths —
  was already asserted a few lines below and needs no literal. What remains in
  their place guards that comparison against passing vacuously on two empty
  strings, the same "guard the guard" the collections test does.

- `project(... VERSION 0.1.0)` was unchanged at tag `v0.1.1`, so the library
  `VERSION` and `SOVERSION` a consumer linked against reported `0.1.0`
  whatever they built. Now `0.1.2`.

### Known limitation, recorded rather than left implicit

- The embedded path-count assertion is still the literal `37`. The C library
  now **generates** its count (`ev_contract_path_count`, added in C `0.1.5`)
  but declares it internally, so cpp cannot see it. Closing this properly means
  exposing that constant in C's public header — a C API addition, deliberately
  not bundled with a correctness fix.
- cpp's own version is not visible to C++ code, only to CMake, so the
  version-consistency guard added to C `0.1.5` and php `0.1.5` cannot be ported
  here without first exposing it. Both are follow-ups.

## [0.1.1] - 2026-12-10

No source change to the C++ layer: it has no contract of its own, and
`contract::json()` / `contract::version()` delegate to the linked C library's
`eventium_contract_json()` / `eventium_contract_version()`. The published tag
`v0.1.0` linked a C build carrying the superseded `2026-08-11` contract, so a
C++ consumer received the stale document (and its engine-schema names) through
the C dependency. This tag links the re-pinned C (`2026-12-09.3`), which
resolves it without a byte change here.

### Changed

- Contract-version literals in the tests (`test_contract.cpp`,
  `test_facade.cpp`) and the `contract::version` doc example updated from
  `2026-08-11` to `2026-12-09.3` to match the re-pinned C library.

## [0.1.0] - 2026-11-12

Initial release. **Not published to any package index** — no vcpkg port and
no Conan recipe yet; see the status note in the README.

### Added

- A hand-written RAII facade over the Eventium C library, covering every
  operation in the published developer contract across twelve namespaces.
- `Result<T>`, shaped like `std::expected` and identical on C++17, 20 and
  23: check it, or call `.value()` and catch `eventium::Exception`.
- Move-only ownership throughout — `Document` owns a JSON tree, `Json` is a
  view into one, and the compiler refuses to copy either.
- `Runtime`, which initialises and releases process-wide state by scope
  rather than by a pair of calls the caller must remember to match.
- NDJSON chat streaming with `Last-Event-ID` resumption, cancellation from
  another thread, out-of-order detection, and a truncated-stream error. Both
  a `next()` form that returns a `Result` and a range-based `for` that
  throws.
- CMake package config and pkg-config metadata, both exercised by CI against
  an installed package from a project that has never seen this source tree.

### Notes

- Built and tested on C++17, 20 and 23 with both GCC and Clang, and under
  AddressSanitizer and UndefinedBehaviorSanitizer.
- The contract-derived SDK-DEFECT-01 guard is present from the first commit
  and was verified by reintroducing the defect in the C core.
