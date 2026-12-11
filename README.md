# Eventium C++ SDK

The official C++ client for the [Eventium API](https://api.eventium.ai).

```cpp
#include <eventium/eventium.hpp>
#include <iostream>

int main() {
    const eventium::Runtime runtime;          // process-wide init, RAII

    eventium::Config config;
    config.from_env();                        // EVENTIUM_API_KEY
    auto client = std::move(eventium::Client::create(config)).value();

    auto scopes = client.me().scopes();
    if (!scopes) {
        std::cerr << scopes.error().to_string() << "\n";
        return 1;
    }
    for (const eventium::Json &scope : scopes->root().items()) {
        std::cout << scope["kind"].string() << " " << scope["id"].string() << "\n";
    }
}
```

C++17 or newer. Built and tested on **C++17, 20 and 23**, with **GCC and
Clang**, on every commit.

---

## Installing

```bash
cmake -S . -B build -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build
cmake --install build --prefix /usr/local
```

The Eventium C library is a dependency. Install it first and this will find
it; inside the monorepo, the sibling `sdk/c` is used automatically.

```cmake
find_package(eventiumCpp REQUIRED)
target_link_libraries(app PRIVATE eventium::cpp)
```

```bash
g++ -std=c++17 app.cpp $(pkg-config --cflags --libs --static eventium-cpp) -o app
```

Both paths have now been BUILT, which the previous version of this section could not
claim. Measured by Phase 7 against the published v0.1.3 artifact on a host with
libcurl and a C++17 compiler:

- `find_package(eventiumCpp)` with `eventium::cpp` — **works end to end.**
- the `pkg-config` line above — **required `--static`, which is why it now carries it.**

That second result is worth stating precisely, because the obvious diagnosis is the
wrong one. The `.pc` metadata is CORRECT: it declares `Requires.private: libcurl`, and
`pkg-config --static --libs` does emit `-lcurl`. The mismatch is that this package
installs **static archives only**, and for a static-only install a non-static `--libs`
correctly omits a *private* dependency — so the old command failed with undefined
`curl_global_init`. Nothing was broken; the command was asking the wrong question.
Configuring with `-DBUILD_SHARED_LIBS=ON` makes the original non-static line work
verbatim, and produces the expected soname chain (measured on v0.1.3, where it was
`libeventium-cpp.so -> .so.0 -> .so.0.1.3`).

**The test suite is a separate matter and is NOT runnable from this tarball.** It
compiles the C SDK's mock gateway and needs that SDK's *internal* headers, which an
installed C package does not ship. From the tarball, `cmake` warns that no tests were
registered and names what is then uncovered, and the suite reduces to a single
deliberately failing test, `cpp_transport_suite_unavailable_without_c_source`.

That sentinel exists because of a measured surprise: with no tests registered, `ctest`
prints `No tests were found!!!` and **exits zero**, so an empty suite is green to any
CI that checks an exit code. A failing test is the only arrangement in which "the
suite could not run" cannot be read as "the suite passed". To run it for real, clone
the C SDK and configure with
`-DEVENTIUM_C_SOURCE_DIR=/path/to/eventium-sdk-c`. A successful configure and build of
this tarball is evidence about the LIBRARY, never about the transport.

## Why this wraps the C library instead of being native

C++ has no standard HTTP or TLS, so a "native" C++ client would end up
wrapping libcurl — which is exactly what `libeventium` already is.
Reimplementing retry, redaction and stream-termination logic a second time
in the same process space is where two SDKs shipping from one repository
drift apart.

What makes wrapping right here and wrong in Rust: C++ is ABI-compatible with
C, RAII over an opaque handle is genuinely idiomatic, and `unique_ptr` with a
custom deleter is the normal way to own a C resource. The wrapper introduces
nothing the language was trying to prevent. A Rust binding would make every
boundary `unsafe` and turn `Send`/`Sync` from compiler proofs into author
assertions, which is why the Rust SDK is native.

## Errors

One function per operation, returning `Result<T>`. It is shaped like
`std::expected`: check it, or call `.value()` and let it throw
`eventium::Exception`. That is both documented error paths with one function
rather than two.

```cpp
auto keys = client.api_keys().list();
if (!keys) {
    const eventium::Error &error = keys.error();
    if (error.http_status() == 401) { /* credential rejected */ }
    std::cerr << error.to_string() << "\n";
}
```

`Result<T>` is deliberately **one type on every standard**, not an alias for
`std::expected` where it happens to exist. An API whose error type changes
shape with the compiler is worse than one that picks a shape.

The gateway speaks three error dialects and documents one; all three
normalise to `Error`, so an auth failure is not reported as "unknown error".

**Read `retryable()` together with `retryable_stated()`.** The gateway
answers `503` for a permanently closed entitlement gate as well as for a
transient failure. `retryable_stated()` is true only when the *server* said
so. Building a retry policy on the first alone is how a client retries
forever against a gate that will never open.

## Ownership

Three rules cover the whole API.

1. A `Document` **owns** its JSON tree. Move it; it cannot be copied.
2. A `Json` is a **view** into a `Document`, valid only while that Document
   is alive — exactly like `string_view` into a `string`.
3. A `ChatEvent` from `ChatStream::next()` is valid only until the next call
   to `next()`.

Every handle type is move-only, and the compiler enforces it. Reading a
missing field is not an error: every accessor takes a fallback, so a cleanup
path needs no cascade of guards.

## Configuration

Setters do not return a status. The **first** failure is remembered and
surfaces from `Client::create`, so a configuration can be written as one
expression and checked exactly once — and a later failure, usually a
consequence of the first, does not send the reader to the wrong line.

Four refusals, all before a request exists: a credential over plaintext
outside loopback; an API key and a bearer token together; a credential in the
URL; and `Authorization` or `X-Api-Key` supplied through `Config::header`,
which would bypass the first three.

`Cookie` is **not** refused — a session cookie against a development gateway
is legitimate, and it is redacted either way. The Python, C and Rust SDKs
refuse the same two and no more.

## Streaming chat

`/api/chat/stream` is NDJSON, and it carries failures *inside* a 200: the
status is sent before the first token exists.

A turn happens inside a **thread**, so `thread_id` is required — it was
optional through 0.1.2, and the one-argument form earlier copies of this
README showed built a request the gateway refuses with
`422 VALIDATION_FAILED`.

Read the id with `Chat::thread_id` rather than indexing the result. The 201 is
an envelope — `{"schema_version":"1.0","thread":{…,"id":"<uuid>"}}` — and the
published contract declares no schema for it, so `(*created)["id"]` looks
correct and silently yields nothing.

```cpp
auto created = client.chat().create_thread();
const std::string thread = eventium::Chat::thread_id(created.value());

auto opened = client.chat().stream("hello", thread);
auto stream = std::move(opened).value();

for (;;) {
    auto step = stream.next();
    if (!step) { /* in-stream error, out-of-order, or truncated */ break; }
    if (!step->has_value()) break;              // end of a completed turn
    std::cout << (*step)->text() << std::flush;
}

if (!stream.completed()) {
    // The connection stopped; the turn did not finish.
    std::cerr << "resume from " << stream.last_event_id() << "\n";
}
```

To **resume** rather than re-run, pass `last_event_id` **and the same
`client_request_id` the interrupted turn used**:

```cpp
eventium::Chat::StreamOptions resume;
resume.client_request_id = turn_id;        // the SAME one, not a fresh one
resume.last_event_id = stream.last_event_id();
auto reopened = client.chat().stream("hello", thread, resume);
```

That id is the turn's durable execution identity. Reconnecting with a value
the server does not recognise makes it **dispatch a second execution** instead
of re-attaching to the first — a silent duplicate run, not a visible error. So
mint it once per logical turn and keep it: `StreamOptions::client_request_id`
left empty mints a fresh one, which is right for a new turn and wrong for a
reconnect.

A range-based `for` works too, and **throws** on failure — inside a `for`
statement there is nowhere to return a `Result` to, and ending the loop
quietly would make a truncated turn look complete:

```cpp
for (const eventium::ChatEvent &event : stream) {
    std::cout << event.text();
}
```

The event payload lives under `data` (`data.delta`, then `data.text`, then
`data.content`). The envelope is observed behaviour: the contract types this
operation as `application/x-ndjson` with no schema.

## Thread safety

A `Client` may be shared across threads. A `Request`, `ChatStream`,
`Document` or `Error` may not — give each thread its own.
`ChatStream::cancel()` is the exception and is safe from another thread.

`Runtime` initialises process-wide state once and releases it on scope exit.
It is reference-counted, so nesting is safe; construct one at the top of
`main`.

## Logging and secrets

`Config::logger` takes a callback. **No header value is ever logged**, secret
or not — stronger than redacting known names, since a header the library has
never heard of still cannot leak. Body content is never logged, only its
length. The URL is logged in full, so do not put a secret in a query
parameter.

## Building and testing

```bash
cmake -S . -B build -DEVENTIUM_CPP_SANITIZE=address,undefined \
                    -DEVENTIUM_SANITIZE=address,undefined
cmake --build build
cd build && ctest --output-on-failure
```

138 checks across three binaries. The transport tests reuse the C SDK's mock
gateway — a real HTTP server on a real loopback port — rather than growing a
second one, because two mocks are two opinions about what the wire looks
like.

**On WSL with `networkingMode=mirrored` that loopback does not work**: all of
`127.0.0.0/8` is handed to the Windows host, so every network test fails as a
timeout. Use the container, which has its own network namespace:

```bash
docker build -t eventium-sdk-cpp-build tests/docker
docker run --rm -v "$PWD/..:/sdk:ro" eventium-sdk-cpp-build \
    bash -c 'cmake -S /sdk/cpp -B /b && cmake --build /b -j4 && cd /b && ctest'
```

## Examples

| File | Shows |
|---|---|
| [`examples/health.cpp`](examples/health.cpp) | The smallest complete program; no credential required |
| [`examples/api_keys.cpp`](examples/api_keys.cpp) | Reading a paged collection through `Json::items()` |
| [`examples/chat_stream.cpp`](examples/chat_stream.cpp) | NDJSON streaming, and how a 200 can still be a failed turn |

They link `eventium::cpp` and include only the public header, so a missing
export breaks their build rather than someone else's install.

## Status

**Released by git tag; not published to any package index.** There is no vcpkg
port and no Conan recipe, and Conan was never the intended channel -- a search
there returns `200` with an empty result set for any query, so a `200` from it is
not evidence either way. For this SDK the **git tag is the distribution channel**:
`v0.1.4` is fetchable from the repository and that is how a consumer obtains it.

Still pre-`1.0`, so the API may change between patch versions.

## License

Apache-2.0. See [LICENSE](LICENSE) and [NOTICE](NOTICE).
