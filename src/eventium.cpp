/*
 * Implementation of the Eventium C++ facade.
 *
 * Copyright 2026 Titan Virtual Corp.
 * SPDX-License-Identifier: Apache-2.0
 *
 * Every function here is a thin translation: take C++ types, call one C
 * entry point, wrap the result. There is deliberately no logic of its own --
 * no second retry policy, no second redaction list, no second view of what a
 * completed stream is. Two implementations of those in one repository is how
 * they drift.
 */

#include <eventium/eventium.hpp>

#include <atomic>
#include <cstring>
#include <mutex>

namespace eventium {
namespace {

/** A C string from an optional, or nullptr. Keeps the storage alive. */
class CStr {
public:
    explicit CStr(std::optional<std::string_view> value) {
        if (value.has_value()) {
            storage_ = std::string(*value);
            present_ = true;
        }
    }
    explicit CStr(std::string_view value) : storage_(value), present_(true) {}

    const char *get() const noexcept { return present_ ? storage_.c_str() : nullptr; }

private:
    std::string storage_;
    bool present_ = false;
};

/** Null-terminated copies of a vector of views, plus the pointer array. */
class CStrArray {
public:
    explicit CStrArray(const std::vector<std::string_view> &values) {
        storage_.reserve(values.size());
        pointers_.reserve(values.size());
        for (const auto &value : values) {
            storage_.emplace_back(value);
        }
        for (const auto &value : storage_) {
            pointers_.push_back(value.c_str());
        }
    }

    const char *const *data() const noexcept {
        return pointers_.empty() ? nullptr : pointers_.data();
    }
    std::size_t size() const noexcept { return pointers_.size(); }

private:
    std::vector<std::string> storage_;
    std::vector<const char *> pointers_;
};

Error make_error(eventium_status status, eventium_error_t *raw) {
    return Error(static_cast<Status>(status), raw);
}

/** Wrap a C call that yields an owned JSON document. */
template <class Call>
Result<Document> document_from(Call &&call) {
    eventium_json_t *out = nullptr;
    eventium_error_t *error = nullptr;
    eventium_status status = call(&out, &error);
    if (status != EVENTIUM_OK) {
        eventium_json_free(out);
        return make_error(status, error);
    }
    // A 2xx with an empty body yields a null document rather than an error:
    // DELETE legitimately answers 204, and making the caller branch on a
    // failure for a success is worse than handing back an empty Document.
    return Document(out);
}

}  // namespace

/* ------------------------------------------------------------------ Error */

std::string Error::to_string() const {
    std::string text;
    text += "[";
    const int http = http_status();
    if (http > 0) {
        text += std::to_string(http);
        text += " ";
    }
    text += std::string(code());
    text += "] ";
    text += std::string(message());
    const std::string_view request = request_id();
    if (!request.empty()) {
        text += " (request_id=";
        text += std::string(request);
        text += ")";
    }
    return text;
}

/* ------------------------------------------------------------------- Json */

std::vector<Json> Json::items() const {
    std::vector<Json> out;
    const eventium_json_t *collection = eventium_json_page_items(raw_);
    if (collection == nullptr) {
        return out;
    }
    const std::size_t count = eventium_json_array_length(collection);
    out.reserve(count);
    for (std::size_t index = 0; index < count; ++index) {
        out.emplace_back(eventium_json_at(collection, index));
    }
    return out;
}

std::vector<std::string_view> Json::keys() const {
    std::vector<std::string_view> out;
    if (!is_object()) {
        return out;
    }
    const std::size_t count = eventium_json_object_size(raw_);
    out.reserve(count);
    for (std::size_t index = 0; index < count; ++index) {
        const char *key = eventium_json_key_at(raw_, index);
        if (key != nullptr) {
            out.emplace_back(key);
        }
    }
    return out;
}

std::string Json::dump() const {
    char *text = nullptr;
    if (eventium_json_write(raw_, &text, nullptr) != EVENTIUM_OK || text == nullptr) {
        return {};
    }
    std::string out(text);
    eventium_string_free(text);
    return out;
}

Result<Document> Document::parse(std::string_view text) {
    eventium_json_t *out = nullptr;
    eventium_error_t *error = nullptr;
    const eventium_status status =
        eventium_json_parse(text.data(), text.size(), &out, &error);
    if (status != EVENTIUM_OK) {
        return make_error(status, error);
    }
    return Document(out);
}

/* --------------------------------------------------------------- contract */

namespace contract {

std::string_view version() noexcept { return eventium_contract_version(); }
std::string_view json() noexcept { return eventium_contract_json(); }
std::string_view library_version() noexcept { return eventium_version(); }

}  // namespace contract

/* ----------------------------------------------------------------- Config */

Config::Config() {
    eventium_config_t *config = nullptr;
    eventium_error_t *error = nullptr;
    const eventium_status status = eventium_config_new(&config, &error);
    if (status != EVENTIUM_OK) {
        deferred_ = make_error(status, error);
        return;
    }
    handle_.reset(config);
}

void Config::remember(eventium_status status, eventium_error_t *error) {
    if (status == EVENTIUM_OK) {
        eventium_error_free(error);
        return;
    }
    if (deferred_.has_value()) {
        // Keep the FIRST failure. A later one is usually a consequence, and
        // reporting the consequence sends the reader to the wrong line.
        eventium_error_free(error);
        return;
    }
    deferred_ = make_error(status, error);
}

// The status is sequenced BEFORE `error` is read. Writing this as
// `remember((expr), error)` looks equivalent and is not: the order in which
// function arguments are evaluated is unspecified, so `error` could be read
// while still null and every error object the C layer allocated would leak.
// ASan found it; the ordinary test run passed straight through.
#define EVENTIUM_CFG(expr)                              \
    do {                                                \
        if (!handle_) return *this;                     \
        eventium_error_t *error = nullptr;              \
        const eventium_status ev_status = (expr);       \
        remember(ev_status, error);                     \
    } while (0)

Config &Config::base_url(std::string_view url) {
    const CStr value(url);
    EVENTIUM_CFG(eventium_config_set_base_url(handle_.get(), value.get(), &error));
    return *this;
}

Config &Config::api_key(std::string_view key) {
    const CStr value(key);
    EVENTIUM_CFG(eventium_config_set_api_key(handle_.get(), value.get(), &error));
    return *this;
}

Config &Config::bearer_token(std::string_view token) {
    const CStr value(token);
    EVENTIUM_CFG(eventium_config_set_bearer_token(handle_.get(), value.get(), &error));
    return *this;
}

Config &Config::from_env() {
    EVENTIUM_CFG(eventium_config_from_env(handle_.get(), &error));
    return *this;
}

Config &Config::connect_timeout(std::chrono::milliseconds value) {
    EVENTIUM_CFG(eventium_config_set_connect_timeout_ms(
        handle_.get(), static_cast<long>(value.count()), &error));
    return *this;
}

Config &Config::request_timeout(std::chrono::milliseconds value) {
    EVENTIUM_CFG(eventium_config_set_request_timeout_ms(
        handle_.get(), static_cast<long>(value.count()), &error));
    return *this;
}

Config &Config::stream_timeout(std::chrono::milliseconds value) {
    EVENTIUM_CFG(eventium_config_set_stream_timeout_ms(
        handle_.get(), static_cast<long>(value.count()), &error));
    return *this;
}

Config &Config::max_retries(int value) {
    EVENTIUM_CFG(eventium_config_set_max_retries(handle_.get(), value, &error));
    return *this;
}

Config &Config::backoff(std::chrono::milliseconds initial, std::chrono::milliseconds max) {
    EVENTIUM_CFG(eventium_config_set_backoff_ms(handle_.get(),
                                                static_cast<long>(initial.count()),
                                                static_cast<long>(max.count()), &error));
    return *this;
}

Config &Config::follow_redirects(bool value) {
    EVENTIUM_CFG(eventium_config_set_follow_redirects(handle_.get(), value, &error));
    return *this;
}

Config &Config::header(std::string_view name, std::string_view value) {
    const CStr name_c(name);
    const CStr value_c(value);
    EVENTIUM_CFG(
        eventium_config_add_header(handle_.get(), name_c.get(), value_c.get(), &error));
    return *this;
}

namespace {

/** Trampoline from the C callback to the std::function the caller gave us. */
void log_trampoline(eventium_log_level level, const char *message, void *user_data) {
    auto *sink = static_cast<std::function<void(LogLevel, std::string_view)> *>(user_data);
    if (sink != nullptr && *sink) {
        (*sink)(static_cast<LogLevel>(level), message != nullptr ? message : "");
    }
}

}  // namespace

Config &Config::logger(LogLevel level, std::function<void(LogLevel, std::string_view)> sink) {
    // Held by shared_ptr and kept alive by the Client, because the C library
    // stores a bare void* and will call it long after this expression ends.
    sink_ = std::make_shared<std::function<void(LogLevel, std::string_view)>>(std::move(sink));
    EVENTIUM_CFG(eventium_config_set_logger(handle_.get(),
                                            static_cast<eventium_log_level>(level),
                                            &log_trampoline, sink_.get(), &error));
    return *this;
}

#undef EVENTIUM_CFG

/* ---------------------------------------------------------------- Request */

Request::Request(std::string_view method, std::string_view path) {
    const CStr method_c(method);
    const CStr path_c(path);
    eventium_request_t *request = nullptr;
    eventium_error_t *error = nullptr;
    const eventium_status status =
        eventium_request_new(method_c.get(), path_c.get(), &request, &error);
    if (status != EVENTIUM_OK) {
        deferred_ = make_error(status, error);
        return;
    }
    handle_.reset(request);
}

void Request::remember(eventium_status status, eventium_error_t *error) {
    if (status == EVENTIUM_OK) {
        eventium_error_free(error);
        return;
    }
    if (deferred_.has_value()) {
        eventium_error_free(error);
        return;
    }
    deferred_ = make_error(status, error);
}

// Sequenced for the same reason as EVENTIUM_CFG above.
#define EVENTIUM_REQ(expr)                              \
    do {                                                \
        if (!handle_) return *this;                     \
        eventium_error_t *error = nullptr;              \
        const eventium_status ev_status = (expr);       \
        remember(ev_status, error);                     \
    } while (0)

Request &Request::query(std::string_view name, std::string_view value) {
    const CStr name_c(name);
    const CStr value_c(value);
    EVENTIUM_REQ(
        eventium_request_add_query(handle_.get(), name_c.get(), value_c.get(), &error));
    return *this;
}

Request &Request::json_body(std::string_view text) {
    const CStr text_c(text);
    EVENTIUM_REQ(eventium_request_set_json_body(handle_.get(), text_c.get(), &error));
    return *this;
}

Request &Request::header(std::string_view name, std::string_view value) {
    const CStr name_c(name);
    const CStr value_c(value);
    EVENTIUM_REQ(
        eventium_request_add_header(handle_.get(), name_c.get(), value_c.get(), &error));
    return *this;
}

Request &Request::idempotency_key(std::string_view key) {
    const CStr key_c(key);
    EVENTIUM_REQ(eventium_request_set_idempotency_key(handle_.get(), key_c.get(), &error));
    return *this;
}

Request &Request::request_id(std::string_view id) {
    const CStr id_c(id);
    EVENTIUM_REQ(eventium_request_set_request_id(handle_.get(), id_c.get(), &error));
    return *this;
}

#undef EVENTIUM_REQ

/* ---------------------------------------------------------------- Runtime */

namespace {
std::mutex g_runtime_mutex;
int g_runtime_refcount = 0;
}  // namespace

Runtime::Runtime() {
    std::lock_guard<std::mutex> guard(g_runtime_mutex);
    if (g_runtime_refcount++ == 0) {
        eventium_error_t *error = nullptr;
        if (eventium_global_init(&error) != EVENTIUM_OK) {
            // Nothing can work after this, and a constructor has no other
            // way to say so.
            Error owned = make_error(EVENTIUM_ERR_CONFIG, error);
            g_runtime_refcount = 0;
            throw Exception(std::move(owned));
        }
    }
}

Runtime::~Runtime() {
    std::lock_guard<std::mutex> guard(g_runtime_mutex);
    if (--g_runtime_refcount == 0) {
        eventium_global_cleanup();
    }
}

/* ----------------------------------------------------------------- Client */

Result<Client> Client::create(const Config &config) {
    if (config.deferred_error().has_value()) {
        // Surface the FIRST configuration failure here, which is why the
        // setters do not each return a status: a configuration can be
        // written as one expression and checked exactly once.
        auto &stored = const_cast<std::optional<Error> &>(config.deferred_error());
        Error moved = std::move(*stored);
        stored.reset();
        return moved;
    }
    eventium_client_t *client = nullptr;
    eventium_error_t *error = nullptr;
    const eventium_status status = eventium_client_new(config.raw(), &client, &error);
    if (status != EVENTIUM_OK) {
        return make_error(status, error);
    }
    return Client(client);
}

Result<Client> Client::with_api_key(std::string_view key) {
    Config config;
    config.api_key(key);
    return create(config);
}

Result<Client> Client::from_env() {
    Config config;
    config.from_env();
    return create(config);
}

Result<Document> Client::send(const Request &request) const {
    if (request.deferred_error().has_value()) {
        auto &stored = const_cast<std::optional<Error> &>(request.deferred_error());
        Error moved = std::move(*stored);
        stored.reset();
        return moved;
    }
    return document_from([&](eventium_json_t **out, eventium_error_t **error) {
        return eventium_send(handle_.get(), request.raw(), out, error);
    });
}

Health Client::health() const noexcept { return Health(this); }
Platform Client::platform() const noexcept { return Platform(this); }
Me Client::me() const noexcept { return Me(this); }
ApiKeys Client::api_keys() const noexcept { return ApiKeys(this); }
Webhooks Client::webhooks() const noexcept { return Webhooks(this); }
Chat Client::chat() const noexcept { return Chat(this); }
Mcp Client::mcp() const noexcept { return Mcp(this); }
Skills Client::skills() const noexcept { return Skills(this); }
Marketplace Client::marketplace() const noexcept { return Marketplace(this); }
Documents Client::documents() const noexcept { return Documents(this); }
Media Client::media() const noexcept { return Media(this); }
Workspaces Client::workspaces() const noexcept { return Workspaces(this); }

/* ------------------------------------------------------------ namespaces */

#define EVENTIUM_CALL(expr)                                                  \
    document_from([&](eventium_json_t **out, eventium_error_t **error) {     \
        return (expr);                                                       \
    })

Result<Document> Health::check() const {
    return EVENTIUM_CALL(eventium_health(client_->raw(), out, error));
}

Result<Document> Health::dependencies() const {
    return EVENTIUM_CALL(eventium_health_dependencies(client_->raw(), out, error));
}

Result<Document> Platform::config() const {
    return EVENTIUM_CALL(eventium_public_config(client_->raw(), out, error));
}

Result<Document> Me::scopes() const {
    return EVENTIUM_CALL(eventium_me_scopes(client_->raw(), out, error));
}

Result<Document> Me::capabilities(std::optional<std::string_view> workspace_id) const {
    const CStr workspace(workspace_id);
    return EVENTIUM_CALL(
        eventium_me_capabilities(client_->raw(), workspace.get(), out, error));
}

Result<bool> Me::verify_credential() const {
    bool accepted = false;
    eventium_error_t *error = nullptr;
    const eventium_status status =
        eventium_verify_credential(client_->raw(), &accepted, &error);
    if (status != EVENTIUM_OK) {
        return make_error(status, error);
    }
    eventium_error_free(error);
    return accepted;
}

Result<Document> ApiKeys::list() const {
    return EVENTIUM_CALL(eventium_api_keys_list(client_->raw(), out, error));
}

Result<Document> ApiKeys::create(std::string_view name,
                                 const std::vector<std::string_view> &scopes) const {
    const CStr name_c(name);
    const CStrArray scopes_c(scopes);
    return EVENTIUM_CALL(eventium_api_keys_create(client_->raw(), name_c.get(),
                                                  scopes_c.data(), scopes_c.size(), out,
                                                  error));
}

Result<Document> ApiKeys::remove(std::string_view key_id) const {
    const CStr key(key_id);
    return EVENTIUM_CALL(eventium_api_keys_delete(client_->raw(), key.get(), out, error));
}

Result<Document> Webhooks::event_types() const {
    return EVENTIUM_CALL(eventium_webhook_event_types(client_->raw(), out, error));
}

Result<Document> Webhooks::list_endpoints() const {
    return EVENTIUM_CALL(eventium_webhook_endpoints_list(client_->raw(), out, error));
}

Result<Document> Webhooks::create_endpoint(std::string_view url,
                                           const std::vector<std::string_view> &events,
                                           std::optional<std::string_view> description) const {
    const CStr url_c(url);
    const CStrArray events_c(events);
    const CStr description_c(description);
    return EVENTIUM_CALL(eventium_webhook_endpoint_create(
        client_->raw(), url_c.get(), events_c.data(), events_c.size(),
        description_c.get(), out, error));
}

Result<Document> Webhooks::update_endpoint(std::string_view endpoint_id,
                                           std::optional<std::string_view> url,
                                           const std::vector<std::string_view> &events,
                                           std::optional<bool> active) const {
    const CStr endpoint(endpoint_id);
    const CStr url_c(url);
    const CStrArray events_c(events);
    const bool active_value = active.value_or(false);
    const bool *active_ptr = active.has_value() ? &active_value : nullptr;
    return EVENTIUM_CALL(eventium_webhook_endpoint_update(
        client_->raw(), endpoint.get(), url_c.get(), events_c.data(), events_c.size(),
        active_ptr, out, error));
}

Result<Document> Webhooks::delete_endpoint(std::string_view endpoint_id, bool hard) const {
    const CStr endpoint(endpoint_id);
    return EVENTIUM_CALL(
        eventium_webhook_endpoint_delete(client_->raw(), endpoint.get(), hard, out, error));
}

Result<Document> Webhooks::deliveries(int limit) const {
    return EVENTIUM_CALL(eventium_webhook_deliveries(client_->raw(), limit, out, error));
}

Result<Document> Webhooks::send_test(std::optional<std::string_view> event_type,
                                     std::optional<std::string_view> data_json,
                                     std::optional<std::string_view> endpoint_id) const {
    const CStr event(event_type);
    const CStr data(data_json);
    const CStr endpoint(endpoint_id);
    return EVENTIUM_CALL(eventium_webhook_send_test(client_->raw(), event.get(), data.get(),
                                                    endpoint.get(), out, error));
}

Result<Document> Chat::list_threads() const {
    return EVENTIUM_CALL(eventium_chat_threads_list(client_->raw(), out, error));
}

Result<Document> Chat::create_thread(std::optional<std::string_view> mode,
                                     std::optional<std::string_view> client_thread_id,
                                     std::optional<std::string_view> title,
                                     std::optional<std::string_view> workspace_id,
                                     std::optional<std::string_view> project_id,
                                     std::optional<std::string_view> channel_id,
                                     std::optional<std::string_view> idempotency_key) const {
    const CStr mode_c(mode);
    const CStr thread_c(client_thread_id);
    const CStr title_c(title);
    const CStr workspace_c(workspace_id);
    /* project_id and channel_id were hardcoded nullptr here, so a C++ caller
     * could not set either -- and chat.stream is refused 409
     * CANONICAL_PROJECT_REQUIRED unless the thread carries one of them. The
     * surface was missing the only fields that make a thread streamable. */
    const CStr project_c(project_id);
    const CStr channel_c(channel_id);
    const CStr key_c(idempotency_key);
    return EVENTIUM_CALL(eventium_chat_thread_create_ex(
        client_->raw(), mode_c.get(), thread_c.get(), title_c.get(), workspace_c.get(),
        project_c.get(), channel_c.get(), key_c.get(), out, error));
}

std::string Chat::thread_id(const Document &document) {
    const char *id = eventium_chat_thread_id(document.root().raw());
    return id ? std::string(id) : std::string();
}

Result<ChatStream> Chat::stream(std::string_view message, std::string_view thread_id,
                                const StreamOptions &options) const {
    const CStr message_c(message);
    const CStr thread_c(thread_id);
    const CStr mode_c(options.mode);
    const CStr request_c(options.client_request_id);
    const CStr message_id_c(options.message_id);
    const CStr workspace_c(options.workspace_id);
    const CStr context_c(options.context_json);
    const CStr rule_c(options.rule_json);
    const CStr resume_c(options.last_event_id);
    const CStr key_c(options.idempotency_key);

    eventium_stream_t *stream = nullptr;
    eventium_error_t *error = nullptr;
    /*
     * Through 0.1.2 this sent {"message": "<text>"} with an optional
     * thread_id, and the gateway answered 422 "message must be an object."
     * The body is built in the C SDK, so this facade inherits the corrected
     * shape -- schema_version, thread_id, client_request_id, message as an
     * object with a UUID id, and mode -- rather than duplicating it.
     */
    const eventium_status status = eventium_chat_stream_ex(
        client_->raw(), message_c.get(), thread_c.get(), mode_c.get(),
        request_c.get(), message_id_c.get(), workspace_c.get(), context_c.get(),
        rule_c.get(), resume_c.get(), key_c.get(), &stream, &error);
    if (status != EVENTIUM_OK) {
        eventium_stream_free(stream);
        return make_error(status, error);
    }
    return ChatStream(stream);
}

Result<Document> Mcp::list_tools() const {
    return EVENTIUM_CALL(eventium_mcp_tools_list(client_->raw(), out, error));
}

Result<Document> Mcp::install_tool(std::string_view tool,
                                   std::optional<std::string_view> scope) const {
    const CStr tool_c(tool);
    const CStr scope_c(scope);
    return EVENTIUM_CALL(
        eventium_mcp_tool_install(client_->raw(), tool_c.get(), scope_c.get(), out, error));
}

Result<Document> Mcp::invoke_tool(std::string_view tool, std::string_view arguments_json) const {
    const CStr tool_c(tool);
    const CStr args_c(arguments_json);
    return EVENTIUM_CALL(
        eventium_mcp_tool_invoke(client_->raw(), tool_c.get(), args_c.get(), out, error));
}

Result<Document> Skills::list() const {
    return EVENTIUM_CALL(eventium_skills_list(client_->raw(), out, error));
}

Result<Document> Skills::install(std::string_view skill,
                                 std::optional<std::string_view> scope) const {
    const CStr skill_c(skill);
    const CStr scope_c(scope);
    return EVENTIUM_CALL(
        eventium_skill_install(client_->raw(), skill_c.get(), scope_c.get(), out, error));
}

Result<Document> Marketplace::listings() const {
    return EVENTIUM_CALL(eventium_marketplace_listings(client_->raw(), out, error));
}

Result<Document> Marketplace::create_listing(std::string_view listing_json) const {
    const CStr listing(listing_json);
    return EVENTIUM_CALL(
        eventium_marketplace_listing_create(client_->raw(), listing.get(), out, error));
}

Result<Document> Marketplace::install(std::string_view listing_id,
                                      std::optional<std::string_view> options_json) const {
    const CStr listing(listing_id);
    const CStr options(options_json);
    return EVENTIUM_CALL(eventium_marketplace_install(client_->raw(), listing.get(),
                                                      options.get(), out, error));
}

Result<Document> Documents::ingest(std::optional<std::string_view> content,
                                   std::optional<std::string_view> url,
                                   std::optional<std::string_view> title,
                                   std::optional<std::string_view> workspace_id,
                                   std::optional<std::string_view> project_id) const {
    const CStr content_c(content);
    const CStr url_c(url);
    const CStr title_c(title);
    const CStr workspace_c(workspace_id);
    const CStr project_c(project_id);
    return EVENTIUM_CALL(eventium_documents_ingest(client_->raw(), content_c.get(),
                                                   url_c.get(), title_c.get(),
                                                   workspace_c.get(), project_c.get(), out,
                                                   error));
}

Result<Document> Media::init_upload(std::string_view descriptor_json,
                                    std::optional<std::string_view> idempotency_key) const {
    const CStr descriptor(descriptor_json);
    const CStr key(idempotency_key);
    return EVENTIUM_CALL(eventium_media_upload_init(client_->raw(), descriptor.get(),
                                                    key.get(), out, error));
}

Result<Document> Workspaces::select_agent(
    std::string_view workspace_id, std::string_view selection_json,
    std::optional<std::string_view> idempotency_key) const {
    const CStr workspace(workspace_id);
    const CStr selection(selection_json);
    const CStr key(idempotency_key);
    return EVENTIUM_CALL(eventium_workspace_select_agent_ex(
        client_->raw(), workspace.get(), selection.get(), key.get(), out, error));
}

Result<Document> Workspaces::select_memory(
    std::string_view workspace_id, std::string_view selection_json,
    std::optional<std::string_view> idempotency_key) const {
    const CStr workspace(workspace_id);
    const CStr selection(selection_json);
    const CStr key(idempotency_key);
    return EVENTIUM_CALL(eventium_workspace_select_memory_ex(
        client_->raw(), workspace.get(), selection.get(), key.get(), out, error));
}

#undef EVENTIUM_CALL

/* ------------------------------------------------------------ ChatStream */

Result<std::optional<ChatEvent>> ChatStream::next() {
    const eventium_json_t *event = nullptr;
    eventium_error_t *error = nullptr;
    const eventium_status status = eventium_stream_next(handle_.get(), &event, &error);
    if (status != EVENTIUM_OK) {
        return make_error(status, error);
    }
    eventium_error_free(error);
    if (event == nullptr) {
        return std::optional<ChatEvent>(std::nullopt);
    }
    return std::optional<ChatEvent>(ChatEvent(Json(event)));
}

Result<std::string> ChatStream::collect_text() {
    std::string out;
    for (;;) {
        Result<std::optional<ChatEvent>> step = next();
        if (!step) {
            return std::move(step).error();
        }
        const std::optional<ChatEvent> &event = *step;
        if (!event.has_value()) {
            return out;
        }
        out += std::string(event->text());
    }
}

void ChatStream::iterator::advance() {
    if (stream_ == nullptr) {
        return;
    }
    Result<std::optional<ChatEvent>> step = stream_->next();
    if (!step) {
        // Inside a range-based for there is nowhere to return a Result to.
        // Throwing is the only honest option; `next()` is there for callers
        // who would rather branch than catch.
        throw Exception(std::move(step).error());
    }
    const std::optional<ChatEvent> &event = *step;
    if (!event.has_value()) {
        stream_ = nullptr;  // now equal to end()
        current_ = ChatEvent();
        return;
    }
    current_ = *event;
}

}  // namespace eventium
