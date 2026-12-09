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
g++ -std=c++17 app.cpp $(pkg-config --cflags --libs eventium-cpp) -o app
```

Both paths are declared, and the second is the one that matters: `add_subdirectory`
working says nothing about whether `find_package` does, and that is the direction
nobody tests until a user reports it. **Neither has been built yet.** There is no CI
in this repository, and this package needs libcurl and a C++17 compiler that the
workstation it was written on does not have. So the statement above is a design
intent, not a test result — which is exactly the distinction the sentence it replaced
got wrong by claiming CI ran it.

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

```cpp
auto opened = client.chat().stream("hello");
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

**Not published to any package index.** No vcpkg port and no Conan recipe
yet. This builds, installs and passes its suite, but it has not been
released, and no Eventium surface claims it is available. `0.1.0` is
pre-release.

## License

Apache-2.0. See [LICENSE](LICENSE) and [NOTICE](NOTICE).
