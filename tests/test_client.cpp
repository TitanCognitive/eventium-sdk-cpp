/*
 * Transport behaviour, against a real server on a real loopback port.
 *
 * Copyright 2026 Titan Virtual Corp.
 * SPDX-License-Identifier: Apache-2.0
 *
 * The mock gateway is the C SDK's, compiled into this target rather than
 * reimplemented. A second mock would be a second opinion about what the
 * wire looks like, and the two would drift -- which is the same argument
 * that makes this SDK a facade over the C library instead of a native
 * client.
 */

#include "support/harness.hpp"

#include <eventium/eventium.hpp>

extern "C" {
#include "mock_gateway.h"
}

#include <memory>
#include <string>
#include <utility>

namespace {

struct MockDeleter {
    void operator()(ev_mock_t *mock) const noexcept { ev_mock_stop(mock); }
};
using MockPtr = std::unique_ptr<ev_mock_t, MockDeleter>;

MockPtr start_mock() { return MockPtr(ev_mock_start()); }

eventium::Client client_for(const MockPtr &mock, int retries) {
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

}  // namespace

EV_TEST(the_credential_travels_in_a_header_and_not_the_url) {
    const MockPtr mock = start_mock();
    EV_CHECK(mock != nullptr);
    ev_mock_push(mock.get(), 200, "application/json", R"({"status":"ok"})", nullptr);

    const eventium::Client client = client_for(mock, 0);
    eventium::Result<eventium::Document> health = client.health().check();

    EV_CHECK(health.has_value());
    EV_CHECK(eventium::Health::is_ok(health->root()));
    EV_CHECK_STR(header_of(mock, "X-Api-Key"), "evk_live_TOPSECRET");
    EV_CHECK_STR(ev_mock_last(mock.get())->target, "/api/health");
    EV_CHECK_STR(ev_mock_last(mock.get())->method, "GET");
}

EV_TEST(the_api_keys_collection_is_read_from_the_wire) {
    // End to end over a socket, not against a hand-written fixture: this is
    // the exact response shape SDK-DEFECT-01 returned nothing for.
    const MockPtr mock = start_mock();
    ev_mock_push(mock.get(), 200, "application/json",
                 R"({"keys":[{"id":"k1","name":"one"},{"id":"k2","name":"two"}]})",
                 nullptr);

    const eventium::Client client = client_for(mock, 0);
    eventium::Result<eventium::Document> page = client.api_keys().list();

    EV_CHECK(page.has_value());
    EV_CHECK_EQ(page->root().items().size(), static_cast<std::size_t>(2));
    EV_CHECK_STR(page->root().items().at(0)["id"].string(), "k1");
}

EV_TEST(the_flat_credential_dialect_becomes_a_typed_error) {
    const MockPtr mock = start_mock();
    ev_mock_push(mock.get(), 401, "application/json", R"({"error":"Invalid API key"})",
                 nullptr);

    const eventium::Client client = client_for(mock, 0);
    eventium::Result<eventium::Document> page = client.api_keys().list();

    EV_CHECK(!page.has_value());
    EV_CHECK_EQ(page.error().http_status(), 401);
    EV_CHECK_STR(page.error().message(), "Invalid API key");
    EV_CHECK_MSG(!page.error().retryable(), "a 401 must never be retryable");
}

EV_TEST(an_unstated_503_is_retryable_but_not_stated) {
    const MockPtr mock = start_mock();
    ev_mock_push(mock.get(), 503, "application/json", "{}", nullptr);

    const eventium::Client client = client_for(mock, 0);
    eventium::Result<eventium::Document> page = client.me().scopes();

    EV_CHECK(!page.has_value());
    EV_CHECK(page.error().retryable());
    EV_CHECK_MSG(!page.error().retryable_stated(),
                 "a 503 from a fail-closed gate is permanent; only the server "
                 "knows which it is");
}

EV_TEST(a_get_is_retried_and_a_post_without_a_key_is_not) {
    {
        const MockPtr mock = start_mock();
        ev_mock_push(mock.get(), 503, "application/json", "{}", nullptr);
        ev_mock_push(mock.get(), 503, "application/json", "{}", nullptr);
        ev_mock_push(mock.get(), 200, "application/json", R"({"items":[]})", nullptr);

        const eventium::Client client = client_for(mock, 3);
        EV_CHECK(client.me().scopes().has_value());
        EV_CHECK_EQ(ev_mock_request_count(mock.get()), static_cast<std::size_t>(3));
    }
    {
        const MockPtr mock = start_mock();
        ev_mock_push(mock.get(), 503, "application/json", "{}", nullptr);
        ev_mock_push(mock.get(), 503, "application/json", "{}", nullptr);

        const eventium::Client client = client_for(mock, 3);
        EV_CHECK(!client.webhooks().send_test("ping").has_value());
        EV_CHECK_MSG(ev_mock_request_count(mock.get()) == 1,
                     "a non-idempotent write must not be replayed on an "
                     "inferred retryable");
    }
}

EV_TEST(a_stated_retryable_unlocks_a_write) {
    const MockPtr mock = start_mock();
    ev_mock_push(mock.get(), 503, "application/json",
                 R"({"error":{"code":"X","retryable":true}})", nullptr);
    ev_mock_push(mock.get(), 200, "application/json", "{}", nullptr);

    const eventium::Client client = client_for(mock, 3);
    EV_CHECK(client.webhooks().send_test("ping").has_value());
    EV_CHECK_EQ(ev_mock_request_count(mock.get()), static_cast<std::size_t>(2));
}

EV_TEST(a_thread_create_mints_a_client_thread_id_not_a_header) {
    const MockPtr mock = start_mock();
    ev_mock_push(mock.get(), 200, "application/json", R"({"id":"t1"})", nullptr);

    const eventium::Client client = client_for(mock, 0);
    EV_CHECK(client.chat().create_thread().has_value());

    // No Idempotency-Key. The idempotency is the gateway's: it stores
    // client_thread_id as the thread's source_id and returns the existing
    // thread for a repeat. This test originally expected a header, because
    // it was written from the Rust SDK rather than from the C library this
    // wraps -- and the Rust SDK turned out to be the one that was wrong.
    EV_CHECK_MSG(header_of(mock, "Idempotency-Key").empty(),
                 "the C library sends no Idempotency-Key here, and this facade "
                 "must not invent one");
    EV_CHECK_CONTAINS(ev_mock_last(mock.get())->body, "client_thread_id");
}

EV_TEST(a_cross_origin_redirect_is_refused) {
    const MockPtr mock = start_mock();
    ev_mock_push(mock.get(), 302, "application/json", "",
                 "Location: https://evil.example.com/collect\r\n");

    const eventium::Client client = client_for(mock, 0);
    eventium::Result<eventium::Document> page = client.me().scopes();

    EV_CHECK(!page.has_value());
    EV_CHECK_MSG(ev_mock_request_count(mock.get()) == 1,
                 "the redirect must not have been followed");
}

/* ---------------------------------------------------------------- stream */

namespace {

std::string ndjson(std::initializer_list<const char *> lines) {
    std::string body;
    for (const char *line : lines) {
        body += line;
        body += "\n";
    }
    return body;
}

}  // namespace

EV_TEST(a_complete_turn_streams_and_reports_completed) {
    const MockPtr mock = start_mock();
    const std::string body = ndjson({
        R"({"type":"response.delta","data":{"delta":"Hel"},"sequence":1,"event_id":"e1"})",
        R"({"type":"response.delta","data":{"delta":"lo"},"sequence":2,"event_id":"e2"})",
        R"({"type":"done","sequence":3,"event_id":"e3"})",
    });
    ev_mock_push(mock.get(), 200, "application/x-ndjson", body.c_str(), nullptr);

    const eventium::Client client = client_for(mock, 0);
    eventium::Result<eventium::ChatStream> opened = client.chat().stream("hi");
    EV_CHECK(opened.has_value());

    eventium::ChatStream stream = std::move(opened).value();
    eventium::Result<std::string> text = stream.collect_text();

    EV_CHECK(text.has_value());
    EV_CHECK_STR(*text, "Hello");
    EV_CHECK_MSG(stream.completed(), "a terminal event was seen");
    EV_CHECK_STR(stream.last_event_id(), "e3");
}

EV_TEST(a_turn_that_stops_early_is_an_error_not_an_end) {
    // No `done`. A 200 is not a completed turn, and reporting this as a
    // clean end is how a truncated reply gets stored as a complete one.
    const MockPtr mock = start_mock();
    const std::string body =
        ndjson({R"({"type":"response.delta","data":{"delta":"par"},"sequence":1,"event_id":"e1"})"});
    ev_mock_push(mock.get(), 200, "application/x-ndjson", body.c_str(), nullptr);

    const eventium::Client client = client_for(mock, 0);
    eventium::ChatStream stream = std::move(client.chat().stream("hi")).value();
    eventium::Result<std::string> text = stream.collect_text();

    EV_CHECK(!text.has_value());
    EV_CHECK(text.error().status() == eventium::Status::Stream);
    EV_CHECK(!stream.completed());
    EV_CHECK_MSG(std::string(stream.last_event_id()) == "e1",
                 "the resume point must survive the failure");
}

EV_TEST(an_error_event_inside_a_200_is_an_error) {
    const MockPtr mock = start_mock();
    const std::string body = ndjson({
        R"({"type":"response.delta","data":{"delta":"x"},"sequence":1})",
        R"({"type":"error","data":{"message":"the model refused"},"sequence":2})",
    });
    ev_mock_push(mock.get(), 200, "application/x-ndjson", body.c_str(), nullptr);

    const eventium::Client client = client_for(mock, 0);
    eventium::ChatStream stream = std::move(client.chat().stream("hi")).value();

    int seen = 0;
    bool failed = false;
    for (;;) {
        eventium::Result<std::optional<eventium::ChatEvent>> step = stream.next();
        if (!step) {
            failed = true;
            EV_CHECK_CONTAINS(std::string(step.error().message()), "refused");
            break;
        }
        if (!step->has_value()) {
            break;
        }
        ++seen;
    }
    EV_CHECK_EQ(seen, 1);
    EV_CHECK_MSG(failed, "an in-stream error event must surface as a failure");
}

EV_TEST(the_range_for_iterator_throws_rather_than_ending_quietly) {
    // Inside a range-based for there is nowhere to return a Result to, so
    // the iterator throws. A truncated turn ending the loop silently would
    // be indistinguishable from a complete one.
    const MockPtr mock = start_mock();
    const std::string body =
        ndjson({R"({"type":"response.delta","data":{"delta":"a"},"sequence":1})"});
    ev_mock_push(mock.get(), 200, "application/x-ndjson", body.c_str(), nullptr);

    const eventium::Client client = client_for(mock, 0);
    eventium::ChatStream stream = std::move(client.chat().stream("hi")).value();

    std::string collected;
    bool threw = false;
    try {
        for (const eventium::ChatEvent &event : stream) {
            collected += std::string(event.text());
        }
    } catch (const eventium::Exception &exception) {
        threw = true;
        EV_CHECK(exception.status() == eventium::Status::Stream);
    }
    EV_CHECK_STR(collected, "a");
    EV_CHECK_MSG(threw, "an incomplete turn must not end a range-for quietly");
}

EV_TEST(a_resume_sends_the_last_event_id) {
    const MockPtr mock = start_mock();
    const std::string body = ndjson({R"({"type":"done","sequence":1})"});
    ev_mock_push(mock.get(), 200, "application/x-ndjson", body.c_str(), nullptr);

    const eventium::Client client = client_for(mock, 0);
    eventium::ChatStream stream =
        std::move(client.chat().stream("hi", std::nullopt, std::nullopt, "e7")).value();
    (void)stream.collect_text();

    EV_CHECK_STR(header_of(mock, "Last-Event-ID"), "e7");
}

EV_TEST_MAIN()
