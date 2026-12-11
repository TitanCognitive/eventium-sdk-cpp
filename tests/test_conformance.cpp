/*
 * The two chat operations against the contract the gateway actually enforces.
 *
 * Copyright 2026 Titan Virtual Corp.
 * SPDX-License-Identifier: Apache-2.0
 *
 * This SDK is a facade over the C library, so the REQUEST it builds is the C
 * library's and the fixes land there. These tests exist anyway, and the reason
 * is the thing that made this defect expensive: cpp has no `/api/chat/stream`
 * path constant of its own, so a search of this subtree for the path literal
 * finds nothing -- and that absence reads exactly like "cpp is unaffected".
 * It was affected, through every one of its own public entry points. Absence of
 * a literal is absence of a literal.
 *
 * Measured against production on 2026-12-11:
 *
 *   POST /api/chat/threads  no Idempotency-Key -> 422 VALIDATION_FAILED,
 *                                                details.field "Idempotency-Key"
 *   POST /api/chat/stream   {"message": "<str>"} -> 422 "message must be an
 *                                                  object."
 *
 * So these assert the WIRE -- the bytes and the header block that leave the
 * process through THIS surface. Asserting only that a call returned a value,
 * against a mock that accepts anything, is a test of the mock.
 */

#include "support/harness.hpp"

#include <eventium/eventium.hpp>

extern "C" {
#include "mock_gateway.h"
}

#include <chrono>
#include <cstdlib>
#include <memory>
#include <string>
#include <utility>

namespace {

struct MockDeleter {
    void operator()(ev_mock_t *mock) const noexcept { ev_mock_stop(mock); }
};
using MockPtr = std::unique_ptr<ev_mock_t, MockDeleter>;

MockPtr start_mock() { return MockPtr(ev_mock_start()); }

eventium::Client client_for(const MockPtr &mock, int retries = 0) {
    eventium::Config config;
    config.base_url(ev_mock_base_url(mock.get()))
        .api_key("evk_live_TOPSECRET")
        .max_retries(retries)
        .backoff(std::chrono::milliseconds(1), std::chrono::milliseconds(5));
    return std::move(eventium::Client::create(config)).value();
}

std::string header_of(const MockPtr &mock, const char *name) {
    const ev_mock_request *request = ev_mock_last(mock.get());
    if (request == nullptr) {
        return {};
    }
    char *value = ev_mock_header(request, name);
    if (value == nullptr) {
        return {};
    }
    std::string out(value);
    free(value);
    return out;
}

std::string body_of(const MockPtr &mock) {
    const ev_mock_request *request = ev_mock_last(mock.get());
    if (request == nullptr || request->body == nullptr) {
        return {};
    }
    return std::string(request->body);
}

constexpr const char *THREAD = "8f14e45f-ceea-467a-9c9b-1e0a4d4b0b7c";
constexpr const char *THREAD_CREATED =
    R"({"schema_version":"1.0","thread":{"id":"8f14e45f-ceea-467a-9c9b-1e0a4d4b0b7c"}})";

}  // namespace

// A POSITIVE CONTROL on the shared guard, and it is first on purpose.
//
// The mock compiled into this target is the C SDK's, and it derives the
// contract's required-parameter set by resolving `$ref`. Every parameter in
// that document IS a `$ref`, so a resolver that quietly stopped working would
// find zero required headers, enforce nothing, and leave every test below
// passing while measuring nothing. An empty set is a broken check, not a clean
// result -- which is precisely the state that certified this defect four times.
EV_TEST(the_shared_guard_derived_a_non_empty_required_set) {
    EV_CHECK_MSG(ev_mock_contract_requirement_count() >= 5,
                 "the mock derived " +
                     std::to_string(ev_mock_contract_requirement_count()) +
                     " required headers from the embedded contract; the contract "
                     "marks Idempotency-Key required on five operations, so "
                     "anything less means the $ref resolution is broken and this "
                     "suite is vacuous");
}

EV_TEST(a_stream_sends_every_field_the_operation_requires) {
    const MockPtr mock = start_mock();
    ev_mock_push(mock.get(), 200, "application/x-ndjson",
                 "{\"type\":\"done\",\"sequence\":1}\n", nullptr);

    const eventium::Client client = client_for(mock);
    eventium::Result<eventium::ChatStream> opened =
        client.chat().stream("what do you know about Helios?", THREAD);
    EV_CHECK(opened.has_value());
    if (!opened) {
        return;
    }
    eventium::ChatStream stream = std::move(opened).value();
    (void)stream.collect_text();

    const std::string body = body_of(mock);
    // The five fields, walked against production by fixing each 422 in turn.
    EV_CHECK_CONTAINS(body, R"("schema_version":"1.0")");
    EV_CHECK_CONTAINS(body, std::string(R"("thread_id":")") + THREAD + R"(")");
    EV_CHECK_CONTAINS(body, R"("client_request_id")");
    EV_CHECK_CONTAINS(body, R"("mode":"auto")");
    // message is an OBJECT. Through 0.1.2 this facade sent it as a STRING, and
    // message.id is required by the server while absent from the top level of
    // the published schema -- so a reader of the contract alone would not know.
    EV_CHECK_CONTAINS(body, R"("message":{)");
    EV_CHECK_CONTAINS(body, R"("id":)");
    EV_CHECK_MSG(body.find(R"("message":")") == std::string::npos,
                 "message was sent as a string: " + body);
    EV_CHECK_MSG(!header_of(mock, "Idempotency-Key").empty(),
                 "no Idempotency-Key on POST /api/chat/stream");
}

EV_TEST(a_stream_without_a_thread_does_not_compile_so_an_empty_one_is_refused) {
    // thread_id is a required POSITIONAL parameter now, so the one-argument
    // call this SDK's own README and example used will not compile -- which is
    // the strongest possible version of this guard and the reason the signature
    // changed rather than gaining a runtime check alone.
    //
    // An EMPTY thread id still has to be refused, because a caller who reads a
    // missing id out of a response gets "" rather than a compile error. The C
    // library refuses it before anything is sent.
    const MockPtr mock = start_mock();
    const eventium::Client client = client_for(mock);
    eventium::Result<eventium::ChatStream> opened = client.chat().stream("hello", "");

    EV_CHECK(!opened.has_value());
    EV_CHECK_MSG(ev_mock_request_count(mock.get()) == 0,
                 "a request was sent for a call that cannot succeed");
}

EV_TEST(the_thread_mode_is_refused_on_a_stream) {
    // Adjacent operations, DIFFERENT closed enumerations: create_thread takes
    // single/multi, a stream takes auto/write/rule. Sending one to the other is
    // a 422, and the names are close enough that conflating them is the
    // obvious mistake.
    const MockPtr mock = start_mock();
    const eventium::Client client = client_for(mock);

    eventium::Chat::StreamOptions options;
    options.mode = "single";
    eventium::Result<eventium::ChatStream> opened =
        client.chat().stream("hello", THREAD, options);

    EV_CHECK(!opened.has_value());
    EV_CHECK_MSG(ev_mock_request_count(mock.get()) == 0,
                 "a request was sent with a mode the operation refuses");
}

EV_TEST(a_resumed_turn_re_sends_the_same_client_request_id) {
    // The failure this prevents is SILENT. The gateway uses client_request_id
    // to tell a reconnect from a new turn, so reconnecting with a fresh value
    // makes the server DISPATCH A SECOND EXECUTION rather than re-attach -- a
    // duplicate run that reports nothing at all.
    const MockPtr mock = start_mock();
    ev_mock_push(mock.get(), 200, "application/x-ndjson",
                 "{\"type\":\"done\",\"sequence\":1}\n", nullptr);

    const eventium::Client client = client_for(mock);
    eventium::Chat::StreamOptions options;
    options.client_request_id = "3f2b1c4d-5e6f-4a7b-8c9d-0e1f2a3b4c5d";
    options.last_event_id = "evt_17";
    eventium::Result<eventium::ChatStream> opened =
        client.chat().stream("resume me", THREAD, options);
    EV_CHECK(opened.has_value());
    if (opened) {
        eventium::ChatStream stream = std::move(opened).value();
        (void)stream.collect_text();
    }
    EV_CHECK_CONTAINS(body_of(mock), "3f2b1c4d-5e6f-4a7b-8c9d-0e1f2a3b4c5d");
    EV_CHECK_STR(header_of(mock, "Last-Event-ID"), "evt_17");
}

EV_TEST(a_caller_key_wins_and_a_get_gets_none) {
    const MockPtr mock = start_mock();
    const eventium::Client client = client_for(mock);

    ev_mock_push(mock.get(), 201, "application/json", THREAD_CREATED, nullptr);
    EV_CHECK(client.chat()
                 .create_thread(std::nullopt, std::nullopt, std::nullopt, std::nullopt,
                                std::nullopt, std::nullopt, "caller-chose-this")
                 .has_value());
    EV_CHECK_STR(header_of(mock, "Idempotency-Key"), "caller-chose-this");

    // A GET carries none. Not laziness: a key on a safe method asks the gateway
    // to open an idempotency claim for a read, which costs a record and means
    // nothing. If that were ever wrong this assertion would have to be DELETED
    // rather than changed, which is what marks it as encoding a decision.
    ev_mock_push(mock.get(), 200, "application/json", R"({"items":[]})", nullptr);
    EV_CHECK(client.chat().list_threads().has_value());
    EV_CHECK_MSG(header_of(mock, "Idempotency-Key").empty(),
                 "a GET carried an Idempotency-Key");
}

EV_TEST(a_minted_key_does_not_make_a_post_retryable) {
    // THE REGRESSION THIS CAME CLOSEST TO SHIPPING, and no header assertion can
    // see it. The retry rule returns true when an idempotency key is present.
    // Now that a key is minted for EVERY unsafe request, feeding the effective
    // key to that rule would silently begin auto-retrying POSTs on every path,
    // including the ones where there is no evidence the gateway holds a claim to
    // deduplicate against -- so a replay is a real duplicate write.
    //
    // Two responses queued, ONE attempt required.
    const MockPtr mock = start_mock();
    ev_mock_push(mock.get(), 503, "application/json",
                 R"({"error":{"code":"UPSTREAM","message":"later"}})", nullptr);
    ev_mock_push(mock.get(), 201, "application/json", THREAD_CREATED, nullptr);

    const eventium::Client client = client_for(mock, 3);
    EV_CHECK(!client.chat().create_thread().has_value());
    EV_CHECK_MSG(ev_mock_request_count(mock.get()) == 1,
                 "the POST was attempted " +
                     std::to_string(ev_mock_request_count(mock.get())) +
                     " times; a MINTED key must not make an unsafe method "
                     "retryable, only a caller-supplied one");
}

EV_TEST(both_workspace_selections_are_posted_with_a_key) {
    // POST, not PUT. Measured 2026-12-11: PUT answers 405 method not allowed.
    // Three of the eleven official SDKs sent PUT. This one was already correct
    // and that correctness was undefended -- nothing failed if someone
    // "corrected" it to PUT.
    const MockPtr mock = start_mock();
    const eventium::Client client = client_for(mock);
    const char *workspace = "11111111-2222-4333-8444-555555555555";

    ev_mock_push(mock.get(), 200, "application/json", R"({"ok":true})", nullptr);
    EV_CHECK(client.workspaces().select_agent(workspace, R"({"agent_id":"a"})").has_value());
    EV_CHECK_STR(ev_mock_last(mock.get())->method, "POST");
    EV_CHECK_CONTAINS(std::string(ev_mock_last(mock.get())->target), "/agent-selection");
    EV_CHECK_MSG(!header_of(mock, "Idempotency-Key").empty(),
                 "no Idempotency-Key on the agent selection");

    ev_mock_push(mock.get(), 200, "application/json", R"({"ok":true})", nullptr);
    EV_CHECK(client.workspaces()
                 .select_memory(workspace, R"({"memory_id":"m"})", "mine")
                 .has_value());
    EV_CHECK_STR(ev_mock_last(mock.get())->method, "POST");
    EV_CHECK_CONTAINS(std::string(ev_mock_last(mock.get())->target), "/memory-selection");
    EV_CHECK_STR(header_of(mock, "Idempotency-Key"), "mine");
}

EV_TEST(create_thread_can_set_a_project_and_a_channel) {
    // These two were hardcoded nullptr in the facade, so a C++ caller could not
    // set either -- and chat.stream is refused 409 CANONICAL_PROJECT_REQUIRED
    // unless the thread carries one of them. The surface was missing exactly the
    // fields that make a thread streamable.
    const MockPtr mock = start_mock();
    ev_mock_push(mock.get(), 201, "application/json", THREAD_CREATED, nullptr);

    const eventium::Client client = client_for(mock);
    EV_CHECK(client.chat()
                 .create_thread("multi", std::nullopt, "a title",
                                "22222222-3333-4444-8555-666666666666",
                                "33333333-4444-4555-8666-777777777777",
                                "44444444-5555-4666-8777-888888888888")
                 .has_value());
    const std::string body = body_of(mock);
    EV_CHECK_CONTAINS(body, R"("project_id":"33333333-4444-4555-8666-777777777777")");
    EV_CHECK_CONTAINS(body, R"("channel_id":"44444444-5555-4666-8777-888888888888")");
    EV_CHECK_CONTAINS(body, R"("mode":"multi")");
}

EV_TEST_MAIN()
