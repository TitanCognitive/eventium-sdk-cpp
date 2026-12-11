/*
 * The official Eventium C++ client.
 *
 * Copyright 2026 Titan Virtual Corp.
 * SPDX-License-Identifier: Apache-2.0
 *
 * A hand-written facade over the Eventium C library, not a generated one and
 * not a second protocol implementation. C++ has no standard HTTP or TLS, so
 * a "native" C++ client would end up wrapping libcurl -- which is exactly
 * what libeventium already is. Reimplementing retry, redaction and
 * stream-termination logic a second time in the same process space is where
 * two SDKs shipping from one repository drift apart.
 *
 * What makes wrapping acceptable here and not in Rust: C++ is
 * ABI-compatible with C, RAII over an opaque handle is genuinely idiomatic,
 * and unique_ptr with a custom deleter is the normal way to own a C
 * resource. The wrapper introduces nothing the language was trying to
 * prevent -- unlike a Rust binding, where every boundary is `unsafe` and
 * Send/Sync degrade from compiler proofs to author assertions.
 *
 * ERRORS. One function per operation, returning Result<T>, which is shaped
 * like std::expected: check it, or call .value() and let it throw. That is
 * both documented paths with one function rather than two, and it behaves
 * identically on C++17 and C++23 -- a facade whose error handling changes
 * shape with the standard is worse than one that picks a shape.
 *
 * OWNERSHIP. Three rules cover the whole API:
 *   1. A Document owns its JSON tree. Move it; it cannot be copied.
 *   2. A Json is a *view* into a Document. It is valid only while that
 *      Document is alive, exactly like string_view into a string.
 *   3. A ChatEvent from ChatStream::next() is valid only until the next
 *      call to next(), or until the stream is destroyed.
 *
 * THREAD SAFETY. A Client may be shared across threads. A Request, a
 * ChatStream, a Document and an Error may not -- give each thread its own.
 * ChatStream::cancel() is the exception and is safe from another thread.
 */

#ifndef EVENTIUM_HPP
#define EVENTIUM_HPP

#include <eventium/eventium.h>

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

/*
 * Symbol visibility.
 *
 * The library is built with -fvisibility=hidden, so everything public has to
 * say so. Without this the shared object exports nothing and a consumer
 * fails at LINK time with a wall of undefined references -- which is what
 * happened the first time the downstream-consumer test ran, and is the
 * reason that test exists.
 *
 * Templates are deliberately NOT annotated: Result<T> is instantiated in the
 * consumer's own translation unit, so there is nothing to export.
 */
#if defined(_WIN32)
#  if defined(EVENTIUM_CPP_SHARED)
#    if defined(EVENTIUM_CPP_BUILDING)
#      define EVENTIUM_CPP_API __declspec(dllexport)
#    else
#      define EVENTIUM_CPP_API __declspec(dllimport)
#    endif
#  else
#    define EVENTIUM_CPP_API
#  endif
#elif defined(__GNUC__) || defined(__clang__)
#  define EVENTIUM_CPP_API __attribute__((visibility("default")))
#else
#  define EVENTIUM_CPP_API
#endif

namespace eventium {

/** The outcome class of a call. Mirrors `eventium_status`. */
enum class Status {
    Ok = EVENTIUM_OK,
    Config = EVENTIUM_ERR_CONFIG,
    InvalidArgument = EVENTIUM_ERR_INVALID_ARGUMENT,
    OutOfMemory = EVENTIUM_ERR_OUT_OF_MEMORY,
    Connection = EVENTIUM_ERR_CONNECTION,
    Timeout = EVENTIUM_ERR_TIMEOUT,
    Cancelled = EVENTIUM_ERR_CANCELLED,
    Http = EVENTIUM_ERR_HTTP,
    Response = EVENTIUM_ERR_RESPONSE,
    Stream = EVENTIUM_ERR_STREAM,
};

/* ===================================================================== */
/* Error                                                                 */
/* ===================================================================== */

/** A failure, owning the underlying C error. Movable, not copyable. */
class EVENTIUM_CPP_API Error {
public:
    Error() = default;
    explicit Error(Status status, eventium_error_t *owned) noexcept
        : status_(status), handle_(owned) {}

    Error(Error &&) noexcept = default;
    Error &operator=(Error &&) noexcept = default;
    Error(const Error &) = delete;
    Error &operator=(const Error &) = delete;

    Status status() const noexcept { return status_; }

    /** The HTTP status, or 0 when no response was produced. */
    int http_status() const noexcept {
        return eventium_error_http_status(handle_.get());
    }

    /** The server's code, or a synthetic `HTTP_<status>`. Never null. */
    std::string_view code() const noexcept {
        return eventium_error_code(handle_.get());
    }

    std::string_view message() const noexcept {
        return eventium_error_message(handle_.get());
    }

    std::string_view request_id() const noexcept {
        return eventium_error_request_id(handle_.get());
    }

    /** The capability a 403 named, if it named one. */
    std::optional<std::string_view> capability() const noexcept {
        std::string_view value = eventium_error_capability(handle_.get());
        if (value.empty()) {
            return std::nullopt;
        }
        return value;
    }

    /**
     * Whether a retry may succeed. Read it together with
     * `retryable_stated()`: the gateway answers 503 both for a transient
     * failure and for a permanently closed entitlement gate, so this is
     * only trustworthy when the server actually said it.
     */
    bool retryable() const noexcept {
        return eventium_error_retryable(handle_.get());
    }

    /** True when the *server* stated retryability; false when inferred. */
    bool retryable_stated() const noexcept {
        return eventium_error_retryable_stated(handle_.get());
    }

    std::optional<double> retry_after_seconds() const noexcept {
        double value = eventium_error_retry_after_seconds(handle_.get());
        if (value < 0.0) {
            return std::nullopt;
        }
        return value;
    }

    std::string to_string() const;

    /** The underlying handle, borrowed. */
    const eventium_error_t *raw() const noexcept { return handle_.get(); }

private:
    struct Deleter {
        void operator()(eventium_error_t *error) const noexcept {
            eventium_error_free(error);
        }
    };

    Status status_ = Status::Ok;
    std::unique_ptr<eventium_error_t, Deleter> handle_;
};

/** Thrown by `Result<T>::value()`. The exception-based path. */
class EVENTIUM_CPP_API Exception : public std::runtime_error {
public:
    explicit Exception(Error error)
        : std::runtime_error(error.to_string()), error_(std::move(error)) {}

    const Error &error() const noexcept { return error_; }
    Status status() const noexcept { return error_.status(); }

private:
    Error error_;
};

/* ===================================================================== */
/* Result                                                                */
/* ===================================================================== */

/**
 * A value or an `Error`, shaped like `std::expected`.
 *
 * Deliberately one type on every supported standard rather than aliasing
 * `std::expected` under C++23 and something else under C++17: an API whose
 * error type changes shape with the compiler is a worse API than one that
 * picks a shape and keeps it.
 */
template <class T>
class Result {
public:
    Result(T value) : storage_(std::move(value)) {}            // NOLINT
    Result(Error error) : storage_(std::move(error)) {}        // NOLINT

    Result(Result &&) noexcept = default;
    Result &operator=(Result &&) noexcept = default;
    Result(const Result &) = delete;
    Result &operator=(const Result &) = delete;

    bool has_value() const noexcept { return storage_.index() == 0; }
    explicit operator bool() const noexcept { return has_value(); }

    /** The value, or throw `Exception`. */
    T &value() & {
        throw_if_error();
        return std::get<0>(storage_);
    }

    T &&value() && {
        throw_if_error();
        return std::move(std::get<0>(storage_));
    }

    const T &value() const & {
        throw_if_error();
        return std::get<0>(storage_);
    }

    /** Undefined unless `has_value()`. Use when you have already checked. */
    T &operator*() & noexcept { return std::get<0>(storage_); }
    const T &operator*() const & noexcept { return std::get<0>(storage_); }
    T *operator->() noexcept { return &std::get<0>(storage_); }
    const T *operator->() const noexcept { return &std::get<0>(storage_); }

    /** The error. Undefined unless `!has_value()`. */
    const Error &error() const & noexcept { return std::get<1>(storage_); }
    Error &&error() && noexcept { return std::move(std::get<1>(storage_)); }

    T value_or(T fallback) && {
        return has_value() ? std::move(std::get<0>(storage_)) : std::move(fallback);
    }

private:
    void throw_if_error() const {
        if (!has_value()) {
            // The error is moved out, because an Exception owns its error
            // and a Result that has been thrown from is finished with.
            throw Exception(std::move(const_cast<Error &>(std::get<1>(storage_))));
        }
    }

    std::variant<T, Error> storage_;
};

/** `Result` with no value, for operations that only report success. */
struct Unit {};
using Status_ = Result<Unit>;

/* ===================================================================== */
/* JSON                                                                  */
/* ===================================================================== */

class Document;

/**
 * A borrowed view into a `Document`.
 *
 * Valid only while the owning Document is alive, exactly like a
 * `string_view` into a `string`. An invalid or absent value is not an
 * error: every accessor takes a fallback, so reading a missing field reads
 * as the fallback rather than throwing.
 */
class EVENTIUM_CPP_API Json {
public:
    Json() noexcept = default;
    explicit Json(const eventium_json_t *raw) noexcept : raw_(raw) {}

    bool valid() const noexcept { return raw_ != nullptr; }
    explicit operator bool() const noexcept { return valid(); }

    bool is_null() const noexcept { return type() == EVENTIUM_JSON_NULL; }
    bool is_bool() const noexcept { return type() == EVENTIUM_JSON_BOOL; }
    bool is_number() const noexcept { return type() == EVENTIUM_JSON_NUMBER; }
    bool is_string() const noexcept { return type() == EVENTIUM_JSON_STRING; }
    bool is_array() const noexcept { return type() == EVENTIUM_JSON_ARRAY; }
    bool is_object() const noexcept { return type() == EVENTIUM_JSON_OBJECT; }

    /** An object member, or an invalid Json. */
    Json operator[](const char *key) const noexcept {
        return Json(eventium_json_get(raw_, key));
    }

    /** An array element, or an invalid Json. */
    Json at(std::size_t index) const noexcept {
        return Json(eventium_json_at(raw_, index));
    }

    /**
     * A dot-separated path, e.g. `"error.code"`. An all-digit segment
     * indexes an array (`"details.missing_scopes.0"`), decided by the
     * node's type, so an object with a key named `"0"` still resolves by
     * name.
     */
    Json path(const char *dotted) const noexcept {
        return Json(eventium_json_path(raw_, dotted));
    }

    /** Array length, or object size, or 0. */
    std::size_t size() const noexcept {
        if (is_array()) {
            return eventium_json_array_length(raw_);
        }
        if (is_object()) {
            return eventium_json_object_size(raw_);
        }
        return 0;
    }

    std::string_view string(std::string_view fallback = {}) const noexcept {
        const char *value = eventium_json_string(raw_, nullptr);
        return value ? std::string_view(value) : fallback;
    }

    double number(double fallback = 0.0) const noexcept {
        return eventium_json_number(raw_, fallback);
    }

    std::int64_t integer(std::int64_t fallback = 0) const noexcept {
        return eventium_json_int(raw_, fallback);
    }

    bool boolean(bool fallback = false) const noexcept {
        return eventium_json_bool(raw_, fallback);
    }

    /**
     * The page's collection, whatever property the gateway used for it.
     *
     * Never read the collection by name. `GET /api/api-keys` returns its
     * items under `keys`, while others use `items`, `data`, `endpoints` and
     * more -- a caller that hardcodes one is correct for one endpoint and
     * silently empty for the rest. Reaching past this is how SDK-DEFECT-01
     * happened in all four SDKs that existed at the time.
     */
    std::vector<Json> items() const;

    /** Object keys, in document order. */
    std::vector<std::string_view> keys() const;

    /** Serialised JSON text. Empty on failure. */
    std::string dump() const;

    const eventium_json_t *raw() const noexcept { return raw_; }

private:
    eventium_json_type type() const noexcept {
        return eventium_json_type_of(raw_);
    }

    const eventium_json_t *raw_ = nullptr;
};

/** Owns a JSON tree. Move-only; `Json` views borrow from it. */
class EVENTIUM_CPP_API Document {
public:
    Document() noexcept = default;
    explicit Document(eventium_json_t *owned) noexcept : handle_(owned) {}

    Document(Document &&) noexcept = default;
    Document &operator=(Document &&) noexcept = default;
    Document(const Document &) = delete;
    Document &operator=(const Document &) = delete;

    /** A view of the root. Valid while this Document is. */
    Json root() const noexcept { return Json(handle_.get()); }
    Json operator*() const noexcept { return root(); }

    bool valid() const noexcept { return handle_ != nullptr; }
    explicit operator bool() const noexcept { return valid(); }

    /** Parse JSON text. */
    static Result<Document> parse(std::string_view text);

private:
    struct Deleter {
        void operator()(eventium_json_t *value) const noexcept {
            eventium_json_free(value);
        }
    };
    std::unique_ptr<eventium_json_t, Deleter> handle_;
};

/* ===================================================================== */
/* Contract                                                              */
/* ===================================================================== */

namespace contract {

/** The pinned contract's `info.version`, as the linked C library embeds it.
 *
 * Deliberately not exemplified with a version string: cpp has no contract of
 * its own, so this value tracks the C library it is built against, and an
 * example here would date on someone else's release. See the C library's
 * CHANGELOG for which contract a given build embeds. */
EVENTIUM_CPP_API std::string_view version() noexcept;

/** The pinned OpenAPI document, as JSON text. Borrowed. */
EVENTIUM_CPP_API std::string_view json() noexcept;

/** The library version actually linked. */
EVENTIUM_CPP_API std::string_view library_version() noexcept;

}  // namespace contract

/* ===================================================================== */
/* Configuration                                                         */
/* ===================================================================== */

enum class LogLevel {
    Off = EVENTIUM_LOG_OFF,
    Warn = EVENTIUM_LOG_WARN,
    Info = EVENTIUM_LOG_INFO,
    Debug = EVENTIUM_LOG_DEBUG,
};

/**
 * A chainable configuration.
 *
 * Setters do not throw and do not return a status. The first failure is
 * remembered and surfaces from `Client::create`, so a configuration can be
 * written as one expression and still be checked exactly once.
 */
class EVENTIUM_CPP_API Config {
public:
    Config();

    Config(Config &&) noexcept = default;
    Config &operator=(Config &&) noexcept = default;
    Config(const Config &) = delete;
    Config &operator=(const Config &) = delete;

    /**
     * Gateway base URL. Defaults to `https://api.eventium.ai`.
     *
     * A plaintext `http://` URL is **refused** while a credential is set,
     * unless the host is loopback.
     */
    Config &base_url(std::string_view url);

    Config &api_key(std::string_view key);
    Config &bearer_token(std::string_view token);

    /** Read `EVENTIUM_API_KEY`, `EVENTIUM_BEARER_TOKEN`, `EVENTIUM_BASE_URL`. */
    Config &from_env();

    Config &connect_timeout(std::chrono::milliseconds value);
    Config &request_timeout(std::chrono::milliseconds value);
    Config &stream_timeout(std::chrono::milliseconds value);
    Config &max_retries(int value);
    Config &backoff(std::chrono::milliseconds initial, std::chrono::milliseconds max);
    Config &follow_redirects(bool value);

    /** A header sent with every request. A credential header is refused. */
    Config &header(std::string_view name, std::string_view value);

    /** Receive one line per request, with credentials already redacted. */
    Config &logger(LogLevel level, std::function<void(LogLevel, std::string_view)> sink);

    /** The first deferred failure, if any. */
    const std::optional<Error> &deferred_error() const noexcept { return deferred_; }

    const eventium_config_t *raw() const noexcept { return handle_.get(); }

private:
    friend class Client;

    void remember(eventium_status status, eventium_error_t *error);

    struct Deleter {
        void operator()(eventium_config_t *config) const noexcept {
            eventium_config_free(config);
        }
    };

    std::unique_ptr<eventium_config_t, Deleter> handle_;
    std::optional<Error> deferred_;
    std::shared_ptr<std::function<void(LogLevel, std::string_view)>> sink_;
};

/* ===================================================================== */
/* Streaming                                                             */
/* ===================================================================== */

/** One event of a chat turn. A borrowed view; see the ownership rules. */
class EVENTIUM_CPP_API ChatEvent {
public:
    ChatEvent() noexcept = default;
    explicit ChatEvent(Json value) noexcept : value_(value) {}

    /** The event's `type`, or `""`. */
    std::string_view type() const noexcept {
        return eventium_event_type(value_.raw());
    }

    /** Incremental text of a `response.delta`, or `""` for anything else. */
    std::string_view text() const noexcept {
        return eventium_event_text(value_.raw());
    }

    /** Whether this event ends the stream. */
    bool terminal() const noexcept {
        return eventium_event_is_terminal(value_.raw());
    }

    Json json() const noexcept { return value_; }

private:
    Json value_;
};

/**
 * A pull iterator over an `application/x-ndjson` response.
 *
 * `/api/chat/stream` sends its 200 **before the first token exists**, so a
 * failure arrives inside the stream and a turn that was cut off looks
 * exactly like one that finished. After a clean loop, `completed()` is what
 * separates the two.
 */
class EVENTIUM_CPP_API ChatStream {
public:
    ChatStream() noexcept = default;
    explicit ChatStream(eventium_stream_t *owned) noexcept : handle_(owned) {}

    ChatStream(ChatStream &&) noexcept = default;
    ChatStream &operator=(ChatStream &&) noexcept = default;
    ChatStream(const ChatStream &) = delete;
    ChatStream &operator=(const ChatStream &) = delete;

    /**
     * The next event, or `std::nullopt` at the end of a **completed** turn.
     *
     * Fails for an in-stream `error` event, for events out of sequence, and
     * for a stream that ended without its terminal event.
     */
    Result<std::optional<ChatEvent>> next();

    /** Safe from another thread. The in-flight `next()` returns Cancelled. */
    void cancel() noexcept { eventium_stream_cancel(handle_.get()); }

    /** Whether a terminal event was seen. */
    bool completed() const noexcept {
        return eventium_stream_completed(handle_.get());
    }

    /** Pass back as `last_event_id` to resume rather than re-run. */
    std::string_view last_event_id() const noexcept {
        return eventium_stream_last_event_id(handle_.get());
    }

    std::string_view request_id() const noexcept {
        return eventium_stream_request_id(handle_.get());
    }

    /** Accumulate the whole turn's text. Fails if the turn did not finish. */
    Result<std::string> collect_text();

    /**
     * Range-based `for` support. The iterator **throws** on failure, which
     * is the only thing it can do inside a `for` statement -- use `next()`
     * where you would rather branch than catch.
     */
    class iterator {
    public:
        using iterator_category = std::input_iterator_tag;
        using value_type = ChatEvent;
        using difference_type = std::ptrdiff_t;
        using pointer = const ChatEvent *;
        using reference = const ChatEvent &;

        iterator() noexcept = default;
        explicit iterator(ChatStream *stream) : stream_(stream) { advance(); }

        const ChatEvent &operator*() const noexcept { return current_; }
        const ChatEvent *operator->() const noexcept { return &current_; }
        iterator &operator++() {
            advance();
            return *this;
        }
        bool operator==(const iterator &other) const noexcept {
            return stream_ == other.stream_;
        }
        bool operator!=(const iterator &other) const noexcept {
            return !(*this == other);
        }

    private:
        void advance();

        ChatStream *stream_ = nullptr;
        ChatEvent current_;
    };

    iterator begin() { return iterator(this); }
    iterator end() { return iterator(); }

private:
    struct Deleter {
        void operator()(eventium_stream_t *stream) const noexcept {
            eventium_stream_free(stream);
        }
    };
    std::unique_ptr<eventium_stream_t, Deleter> handle_;
};

/* ===================================================================== */
/* Requests                                                              */
/* ===================================================================== */

/** A request under construction. Chainable; move-only. */
class EVENTIUM_CPP_API Request {
public:
    Request(std::string_view method, std::string_view path);

    Request(Request &&) noexcept = default;
    Request &operator=(Request &&) noexcept = default;
    Request(const Request &) = delete;
    Request &operator=(const Request &) = delete;

    Request &query(std::string_view name, std::string_view value);
    Request &json_body(std::string_view text);
    Request &header(std::string_view name, std::string_view value);

    /**
     * Sent as `Idempotency-Key`, and it unlocks retrying a write. Without
     * one, a non-idempotent request is not replayed on a transient failure
     * unless the server itself said it was safe.
     */
    Request &idempotency_key(std::string_view key);
    Request &request_id(std::string_view id);

    const std::optional<Error> &deferred_error() const noexcept { return deferred_; }
    const eventium_request_t *raw() const noexcept { return handle_.get(); }

private:
    friend class Client;

    void remember(eventium_status status, eventium_error_t *error);

    struct Deleter {
        void operator()(eventium_request_t *request) const noexcept {
            eventium_request_free(request);
        }
    };
    std::unique_ptr<eventium_request_t, Deleter> handle_;
    std::optional<Error> deferred_;
};

/* ===================================================================== */
/* Client                                                                */
/* ===================================================================== */

class Health;
class Platform;
class Me;
class ApiKeys;
class Webhooks;
class Chat;
class Mcp;
class Skills;
class Marketplace;
class Documents;
class Media;
class Workspaces;

/**
 * Initialise process-wide state once, before the first client, and release
 * it after the last. Constructing one at the top of `main` is the usual
 * shape; it is reference-counted, so nesting is safe.
 */
class EVENTIUM_CPP_API Runtime {
public:
    Runtime();
    ~Runtime();
    Runtime(const Runtime &) = delete;
    Runtime &operator=(const Runtime &) = delete;
};

/** An Eventium API client. Safe to share across threads. Move-only. */
class EVENTIUM_CPP_API Client {
public:
    static Result<Client> create(const Config &config);
    static Result<Client> with_api_key(std::string_view key);
    static Result<Client> from_env();

    Client(Client &&) noexcept = default;
    Client &operator=(Client &&) noexcept = default;
    Client(const Client &) = delete;
    Client &operator=(const Client &) = delete;

    std::string_view base_url() const noexcept {
        return eventium_client_base_url(handle_.get());
    }

    /**
     * Whether a credential is *configured* -- not whether it is accepted.
     * Only a request establishes that; see `Me::verify_credential`.
     */
    bool is_authenticated() const noexcept {
        return eventium_client_is_authenticated(handle_.get());
    }

    std::string_view contract_version() const noexcept { return contract::version(); }

    /** Send a request and parse the response body. */
    Result<Document> send(const Request &request) const;

    Health health() const noexcept;
    Platform platform() const noexcept;
    Me me() const noexcept;
    ApiKeys api_keys() const noexcept;
    Webhooks webhooks() const noexcept;
    Chat chat() const noexcept;
    Mcp mcp() const noexcept;
    Skills skills() const noexcept;
    Marketplace marketplace() const noexcept;
    Documents documents() const noexcept;
    Media media() const noexcept;
    Workspaces workspaces() const noexcept;

    eventium_client_t *raw() const noexcept { return handle_.get(); }

private:
    explicit Client(eventium_client_t *owned) noexcept : handle_(owned) {}

    struct Deleter {
        void operator()(eventium_client_t *client) const noexcept {
            eventium_client_free(client);
        }
    };
    std::unique_ptr<eventium_client_t, Deleter> handle_;
};

/* ===================================================================== */
/* Namespaces                                                            */
/* ===================================================================== */

/** Base for the twelve namespaces: a non-owning handle on a Client. */
class EVENTIUM_CPP_API Namespace {
public:
    explicit Namespace(const Client *client) noexcept : client_(client) {}

protected:
    const Client *client_;
};

class EVENTIUM_CPP_API Health : public Namespace {
public:
    using Namespace::Namespace;
    Result<Document> check() const;
    Result<Document> dependencies() const;

    /**
     * Whether the gateway reported healthy.
     *
     * `/api/health` has answered both `{"status":"ok"}` and `{"ok":true}`
     * across releases, so both are accepted and anything else reads as not
     * healthy rather than being guessed at.
     */
    static bool is_ok(Json health) noexcept {
        return eventium_health_is_ok(health.raw());
    }
};

class EVENTIUM_CPP_API Platform : public Namespace {
public:
    using Namespace::Namespace;
    Result<Document> config() const;
};

class EVENTIUM_CPP_API Me : public Namespace {
public:
    using Namespace::Namespace;

    /**
     * `GET /api/me/scopes` -- the contexts this credential can address.
     *
     * This is the project-discovery operation. The published contract has
     * **no** `/projects` collection.
     */
    Result<Document> scopes() const;

    /**
     * `GET /api/me/capabilities`. Answers 404 for a scope the credential
     * does not own, and **503 when the entitlement authority is
     * unreachable** -- it fails closed, so do not read a 503 as "no access".
     */
    Result<Document> capabilities(std::optional<std::string_view> workspace_id = std::nullopt) const;

    /**
     * Confirm the credential is accepted, cheaply. `false` only for a
     * genuine 401; any other failure is an error, because "the gateway is
     * down" and "your key is wrong" are different answers.
     */
    Result<bool> verify_credential() const;

    static bool allows(Json capabilities, std::string_view capability) noexcept {
        return eventium_capabilities_allow(capabilities.raw(), std::string(capability).c_str());
    }
};

class EVENTIUM_CPP_API ApiKeys : public Namespace {
public:
    using Namespace::Namespace;

    /** `GET /api/api-keys`. Read the collection with `Json::items()`. */
    Result<Document> list() const;

    /**
     * `POST /api/api-keys`. The response carries the secret **once and
     * never again**; store it before the Document is destroyed.
     */
    Result<Document> create(std::string_view name,
                            const std::vector<std::string_view> &scopes = {}) const;

    Result<Document> remove(std::string_view key_id) const;
};

class EVENTIUM_CPP_API Webhooks : public Namespace {
public:
    using Namespace::Namespace;
    Result<Document> event_types() const;
    Result<Document> list_endpoints() const;

    /** A destination must be `https://`: the gateway posts signed payloads. */
    Result<Document> create_endpoint(std::string_view url,
                                     const std::vector<std::string_view> &events,
                                     std::optional<std::string_view> description = std::nullopt) const;

    /** Every field is optional; omitted fields are left unchanged. */
    Result<Document> update_endpoint(std::string_view endpoint_id,
                                     std::optional<std::string_view> url = std::nullopt,
                                     const std::vector<std::string_view> &events = {},
                                     std::optional<bool> active = std::nullopt) const;

    /**
     * `hard` requests permanent removal. The default is `false`, which
     * deactivates and is reversible -- the destructive form is something a
     * caller should have to ask for by name.
     */
    Result<Document> delete_endpoint(std::string_view endpoint_id, bool hard = false) const;

    /** `limit` of 0 or less omits the parameter and takes the default. */
    Result<Document> deliveries(int limit = 0) const;

    Result<Document> send_test(std::optional<std::string_view> event_type = std::nullopt,
                               std::optional<std::string_view> data_json = std::nullopt,
                               std::optional<std::string_view> endpoint_id = std::nullopt) const;
};

class EVENTIUM_CPP_API Chat : public Namespace {
public:
    using Namespace::Namespace;

    Result<Document> list_threads() const;

    /**
     * `client_thread_id` is stored as the thread's `source_id`, so
     * re-sending the same value returns the existing thread rather than
     * creating a second one -- which is what makes a retried create safe.
     * One is minted when empty.
     */
    Result<Document> create_thread(std::optional<std::string_view> mode = std::nullopt,
                                   std::optional<std::string_view> client_thread_id = std::nullopt,
                                   std::optional<std::string_view> title = std::nullopt,
                                   std::optional<std::string_view> workspace_id = std::nullopt,
                                   std::optional<std::string_view> project_id = std::nullopt,
                                   std::optional<std::string_view> channel_id = std::nullopt,
                                   std::optional<std::string_view> idempotency_key = std::nullopt) const;

    /**
     * The thread id out of a create_thread result.
     *
     * The gateway answers with an ENVELOPE -- {"schema_version": "1.0",
     * "thread": {..., "id": "<uuid>"}} -- and the published contract declares
     * no schema for that 201, so reading `document["id"]` looks entirely
     * reasonable and yields nothing. Two official SDKs shipped exactly that
     * and handed back a null id from every successful create, with nothing
     * throwing. Use this instead of indexing the result.
     *
     * Returns an empty string when there is no id, which is how a caller
     * distinguishes "no thread" from a UUID without an exception.
     */
    static std::string thread_id(const Document &document);

    /**
     * Everything beyond message and thread_id for a streamed turn.
     *
     * A struct rather than eight more defaulted parameters: the C entry point
     * takes eleven arguments in a fixed order, which is exactly the shape that
     * produces a call nobody can read and a transposition nobody notices.
     */
    /*
     * No default member initializers here, deliberately. A nested class's
     * NSDMI may not be REQUIRED before the end of the enclosing class, and
     * `= StreamOptions()` on the stream() declaration below requires exactly
     * that -- GCC rejects it for all eight members. std::optional
     * default-constructs empty, so the initializers bought nothing anyway.
     */
    struct StreamOptions {
        /**
         * "auto" (the default), "write" or "rule".
         *
         * A DIFFERENT closed set from create_thread's "single"/"multi".
         * Adjacent operations, different enumerations: sending a thread mode
         * here is a 422 from the gateway, and it is refused locally instead.
         * Optional server-side, so leaving this empty sends "auto".
         */
        std::optional<std::string_view> mode;
        /**
         * The turn's DURABLE EXECUTION IDENTITY, minted when empty.
         *
         * RE-SEND THE SAME VALUE TO RESUME. The gateway uses it to tell a
         * reconnect from a new turn, so reconnecting with an unknown value
         * makes the server dispatch a SECOND execution rather than
         * re-attaching to the first -- a silent duplicate run, not a visible
         * error.
         */
        std::optional<std::string_view> client_request_id;
        /** message.id. Required by the server, absent from the published
         *  schema's top level, minted when empty. */
        std::optional<std::string_view> message_id;
        std::optional<std::string_view> workspace_id;
        std::optional<std::string_view> context_json;
        std::optional<std::string_view> rule_json;
        std::optional<std::string_view> last_event_id;
        /** Sent either way -- one is minted, because the gateway requires the
         *  header -- but only a CALLER's key makes a retry automatic. */
        std::optional<std::string_view> idempotency_key;
    };

    /**
     * Open a streamed turn. The HTTP status is checked before this returns,
     * so an authentication failure is an error here rather than an empty
     * stream.
     *
     * `thread_id` is REQUIRED as of 0.1.3. It was optional, and a turn happens
     * inside a thread -- so the one-argument call this SDK's own README showed
     * built a request the gateway refuses with 422. Create a thread first and
     * read its id with Chat::thread_id.
     */
    /* The default argument names StreamOptions explicitly rather than using
     * `= {}`: inside the enclosing class definition GCC refuses to form the
     * aggregate from a bare brace-init-list. */
    Result<ChatStream> stream(std::string_view message, std::string_view thread_id,
                              const StreamOptions &options = StreamOptions()) const;
};

class EVENTIUM_CPP_API Mcp : public Namespace {
public:
    using Namespace::Namespace;
    Result<Document> list_tools() const;
    Result<Document> install_tool(std::string_view tool,
                                  std::optional<std::string_view> scope = std::nullopt) const;
    Result<Document> invoke_tool(std::string_view tool, std::string_view arguments_json) const;
};

class EVENTIUM_CPP_API Skills : public Namespace {
public:
    using Namespace::Namespace;
    Result<Document> list() const;
    Result<Document> install(std::string_view skill,
                             std::optional<std::string_view> scope = std::nullopt) const;
};

class EVENTIUM_CPP_API Marketplace : public Namespace {
public:
    using Namespace::Namespace;
    Result<Document> listings() const;
    Result<Document> create_listing(std::string_view listing_json) const;
    Result<Document> install(std::string_view listing_id,
                             std::optional<std::string_view> options_json = std::nullopt) const;
};

class EVENTIUM_CPP_API Documents : public Namespace {
public:
    using Namespace::Namespace;

    /** Supply `content` or `url`. Everything else is optional. */
    Result<Document> ingest(std::optional<std::string_view> content = std::nullopt,
                            std::optional<std::string_view> url = std::nullopt,
                            std::optional<std::string_view> title = std::nullopt,
                            std::optional<std::string_view> workspace_id = std::nullopt,
                            std::optional<std::string_view> project_id = std::nullopt) const;
};

class EVENTIUM_CPP_API Media : public Namespace {
public:
    using Namespace::Namespace;

    /**
     * `descriptor_json` describes the upload; the gateway decides the
     * shape, so this passes it through rather than modelling it here and
     * going stale.
     */
    Result<Document> init_upload(std::string_view descriptor_json,
                                 std::optional<std::string_view> idempotency_key = std::nullopt) const;
};

class EVENTIUM_CPP_API Workspaces : public Namespace {
public:
    using Namespace::Namespace;

    /*
     * Both are POST. Measured against production 2026-12-11: PUT answers 405
     * method not allowed, POST routes. Three of the eleven official SDKs sent
     * PUT; this one facades the C SDK, which sends POST.
     */
    Result<Document> select_agent(std::string_view workspace_id,
                                  std::string_view selection_json,
                                  std::optional<std::string_view> idempotency_key =
                                      std::nullopt) const;

    /** Selects which Atlas memory the workspace reads and writes. It changes
     *  which memory authority answers, and never bypasses Atlas. */
    Result<Document> select_memory(std::string_view workspace_id,
                                   std::string_view selection_json,
                                   std::optional<std::string_view> idempotency_key =
                                       std::nullopt) const;
};

}  // namespace eventium

#endif /* EVENTIUM_HPP */
