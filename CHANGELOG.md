# Changelog

All notable changes to the Eventium C++ SDK.

The format follows [Keep a Changelog](https://keepachangelog.com/en/1.1.0/),
and this project adheres to [Semantic Versioning](https://semver.org/).

## [Unreleased]

Nothing yet.

## [0.1.4] - 2026-12-11

Requires the C library at **0.1.6**. No library behaviour changed in this release:
both fixes are to the test suite and the documentation, and both were reported by
independent certification against the **published v0.1.3 artifact** rather than found
in the monorepo -- which is the only place they were visible.

### Fixed - the test suite could not be configured outside the monorepo

`tests/CMakeLists.txt` compiled the C SDK's mock gateway through the hard-coded
relative path `../../c/tests/support/mock_gateway.c` and raised `FATAL_ERROR` when it
was absent. Inside the monorepo that sibling exists; in the release tarball it does
not. Since tests default to ON for a top-level build, **the published tarball could
not even configure.**

The path is now the cache variable `EVENTIUM_C_SOURCE_DIR`, so the suite can be run
against any C SDK checkout:

```bash
cmake -S . -B build -DEVENTIUM_C_SOURCE_DIR=/path/to/eventium-sdk-c
```

When that source is absent the build no longer fails outright. It warns, naming what
is then uncovered, and registers one deliberately failing test,
`cpp_transport_suite_unavailable_without_c_source`.

That sentinel is deliberate, and the first attempt at this fix did not have it. With
no tests registered at all, `ctest` prints `No tests were found!!!` and then **exits
zero** (measured, cmake 3.28.3) -- so an empty suite is green to anything checking an
exit code, which is a worse failure than the `FATAL_ERROR` it replaced. A failing test
is the only arrangement where "the suite could not run" cannot be read as "the suite
passed".

Verified on both arms: with no C source, configure succeeds and `ctest` exits 8 with
1 failure of 1; with `EVENTIUM_C_SOURCE_DIR` pointed at a real C checkout, the 4 test
executables and 8 tests register as before and the sentinel is absent.

### Fixed - the documented `pkg-config` command did not work

The README advertised:

```bash
g++ -std=c++17 app.cpp $(pkg-config --cflags --libs eventium-cpp) -o app
```

which fails on the default build with undefined `curl_global_init`. The obvious
diagnosis -- broken `.pc` metadata -- is wrong. The metadata is correct: it declares
`Requires.private: libcurl`, and `pkg-config --static --libs` does emit `-lcurl`. The
mismatch is that this package installs **static archives only**, and for a static-only
install a non-static `--libs` correctly omits a *private* dependency. The command was
asking the wrong question.

The README now passes `--static`. Building with `-DBUILD_SHARED_LIBS=ON` makes the
original line work verbatim.

### Changed - both integration paths are now measured, not declared

The README said of `find_package` and `pkg-config` that "**Neither has been built
yet**... a design intent, not a test result". Both have now been built against the
published artifact. `find_package(eventiumCpp)` with `eventium::cpp` works end to end.
The `pkg-config` path needed `--static`, as above. The Status section also no longer
claims the SDK is unreleased, which stopped being true at `v0.1.3`.

## [0.1.3] - 2026-12-11

Requires the C library at **0.1.6**. This SDK has no contract of its own; the
contract it reports is whichever one the linked C library embeds.

### Fixed — a successful thread create returned no id, and nothing failed

Read first, because it is the one a caller hits silently. `POST
/api/chat/threads` answers with an **envelope**:

```json
{"schema_version": "1.0", "thread": {"...": "...", "id": "<uuid>"}}
```

The published contract declares **no schema** for that 201 — only the
description `ThreadV1` — so the document cannot settle the shape, and
`(*created)["id"]` looks entirely reasonable. It yields nothing. Two official
SDKs did exactly that and handed back a null id from every successful create;
nothing threw, so nothing reported it, and their fixtures returned the id flat
so no test saw it either.

**New: `Chat::thread_id(const Document &)`**, which accepts the envelope and
the flat shape both. Use it instead of indexing the result.

### Added — a capability restored, not a bug fixed

- **`Chat::create_thread` gained `project_id` and `channel_id`.** They were
  hardcoded `nullptr` in the facade, so a C++ caller could not set either —
  and `POST /api/chat/stream` is refused `409 CANONICAL_PROJECT_REQUIRED`
  unless the thread carries one of them. **Those two fields are the only ones
  that satisfy that precondition, so this SDK could not reach a streamable
  thread at all, even with a perfectly formed body.** Fixing the body without
  this would have moved the failure, not removed it.
- `create_thread` and both workspace selections accept a caller
  `Idempotency-Key`. One is minted either way; only a caller-supplied key
  makes a retry automatic.

### Fixed — both chat operations were unusable through this facade

Measured against the deployed service on 2026-12-11:

```
POST /api/chat/threads  no Idempotency-Key -> 422 VALIDATION_FAILED,
                                             details.field = "Idempotency-Key"
POST /api/chat/stream   {"message": "<str>"} -> 422 "message must be an object."
```

This SDK is a facade, so the request is the C library's and the fixes land
there — `Idempotency-Key` on every unsafe method, and the corrected
`chat/stream` body (`schema_version`, `thread_id`, `client_request_id`,
`message` as an **object** with a UUID `id`, `mode`). Both arrive here by
inheritance from C `0.1.6`.

**Worth stating because it is how this SDK got overlooked:** cpp has no
`/api/chat/stream` path constant of its own, so searching this repository for
the path literal finds nothing — and that absence reads exactly like "cpp is
unaffected". It was affected, through every one of its own public entry points.
Absence of a literal is absence of a literal.

### Changed

- **`Chat::stream(message, thread_id, options)`** — `thread_id` is now a
  required positional parameter, so the one-argument call this README and the
  `chat_stream` example used **no longer compiles**. It was optional, and a
  turn happens inside a thread: that call built a request the gateway refuses.
  A compile error is the strongest available form of this guard, which is why
  the signature changed rather than only gaining a runtime check.
- The trailing `workspace_id` / `last_event_id` parameters are replaced by
  `Chat::StreamOptions`, carrying `mode`, `client_request_id`, `message_id`,
  `workspace_id`, `context_json`, `rule_json`, `last_event_id` and
  `idempotency_key`. A struct rather than eight more defaulted parameters: the
  C entry point takes eleven arguments in a fixed order, which is exactly the
  shape that produces a transposition nobody notices.
- `mode` is validated against `auto`/`write`/`rule`, a **different** closed
  set from `create_thread`'s `single`/`multi`. It is optional server-side and
  defaults to `auto`, so a supplied value is validated and one is never
  demanded.

### Fixed — the tests, which is why this shipped

- **`a_thread_create_mints_a_client_thread_id_not_a_header` asserted that no
  `Idempotency-Key` was sent, and passed in every release through v0.1.2
  because the SDK had the defect.** It would have failed this fix and passed
  the bug — a wrong behaviour turned into a contract, where widening it meant
  deleting a green test.

  Its original reasoning is kept in place, because it was coherent and still
  wrong: it argued the idempotency here is the gateway's, since
  `client_thread_id` is stored as the thread's `source_id`. That is true, and
  it is a statement about the **body**; the header is enforced independently
  and no property of the body satisfies it.

  The same comment recorded that an earlier version *had* expected a header
  and was changed because it "was written from the Rust SDK rather than from
  the C library this wraps -- and the Rust SDK turned out to be the one that
  was wrong." **The Rust SDK was right.** The test had been reconciled against
  the implementation instead of against the service, and agreement among
  clients was used as the evidence — which is a guard weakened by consensus
  among clients that were all wrong together. No amount of test coverage
  detects that, because unanimity is exactly what correctness looks like from
  inside.
- Its fixture returned `{"id":"t1"}`, a shape no gateway response has. It
  returns the real envelope with a real UUID now. A fixture written to match
  the code is the thing that certifies the code.
- **Five stream tests passed no thread at all**, so each built a request the
  gateway refuses twice over while the mock accepted it. They pass a thread
  now.
- New `tests/test_conformance.cpp` asserts the wire through this surface: all
  five stream fields, `message` as an object, the header present, a caller key
  winning, a `GET` carrying none, the thread mode refused, both selections sent
  as **POST** (production answers 405 to `PUT`, and three of the eleven
  official SDKs sent `PUT`), that `create_thread` can now set a project and a
  channel, and — the one no header assertion can see — that a **minted key does
  not make a POST retryable**.
- It also asserts the shared C mock derived a **non-empty** required-header
  set. That set is resolved through `$ref`, and a resolver that quietly stopped
  working would enforce nothing while every other test still passed.
- Verified by re-introducing the defect: **9 checks fail with it and none
  without**; with the guard disabled under the same injection **3** fail, all
  of them the new direct wire assertions.

`tests/test_contract.cpp` and `tests/test_facade.cpp` are deliberately
**unchanged**: v0.1.2 already replaced their hard-coded contract literal with a
non-vacuous accessor-versus-document comparison, which is a better fix than
updating the literal would have been — a literal naming a *dependency's*
version goes stale on someone else's release.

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
