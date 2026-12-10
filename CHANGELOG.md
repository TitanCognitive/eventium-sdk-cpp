# Changelog

All notable changes to the Eventium C++ SDK.

The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/).

## [Unreleased]

Nothing yet.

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
