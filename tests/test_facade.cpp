/*
 * The facade's own semantics: Result, ownership, and the refusals.
 *
 * Copyright 2026 Titan Virtual Corp.
 * SPDX-License-Identifier: Apache-2.0
 */

#include "support/harness.hpp"

#include <eventium/eventium.hpp>

#include <string>
#include <type_traits>
#include <utility>
#include <vector>

namespace {

eventium::Client make_client(const char *base_url, const char *key) {
    eventium::Config config;
    config.base_url(base_url).api_key(key);
    return std::move(eventium::Client::create(config)).value();
}

}  // namespace

/* ------------------------------------------------------------- Result<T> */

EV_TEST(result_carries_a_value_or_an_error) {
    eventium::Result<int> ok(7);
    EV_CHECK(ok.has_value());
    EV_CHECK(static_cast<bool>(ok));
    EV_CHECK_EQ(ok.value(), 7);
    EV_CHECK_EQ(*ok, 7);
}

EV_TEST(result_value_throws_on_an_error) {
    eventium::Config config;
    config.base_url("http://api.eventium.ai").api_key("evk_x");
    eventium::Result<eventium::Client> client = eventium::Client::create(config);

    EV_CHECK(!client.has_value());
    EV_CHECK(!static_cast<bool>(client));

    bool threw = false;
    try {
        (void)std::move(client).value();
    } catch (const eventium::Exception &exception) {
        threw = true;
        EV_CHECK(exception.status() == eventium::Status::Config);
        EV_CHECK(std::string(exception.what()).size() > 0);
    }
    EV_CHECK_MSG(threw, "value() on an error Result must throw");
}

EV_TEST(result_is_move_only) {
    // Copying a Result would copy an Error, which owns a C handle. The
    // compiler should refuse, and this records that it does.
    EV_CHECK(!std::is_copy_constructible<eventium::Result<int>>::value);
    EV_CHECK(std::is_move_constructible<eventium::Result<int>>::value);
    EV_CHECK(!std::is_copy_constructible<eventium::Document>::value);
    EV_CHECK(!std::is_copy_constructible<eventium::Client>::value);
    EV_CHECK(!std::is_copy_constructible<eventium::ChatStream>::value);
}

EV_TEST(value_or_supplies_a_fallback_without_throwing) {
    eventium::Config config;
    config.base_url("http://api.eventium.ai").api_key("evk_x");
    eventium::Result<eventium::Client> failed = eventium::Client::create(config);
    EV_CHECK(!failed.has_value());

    eventium::Result<int> error_result(std::move(failed).error());
    EV_CHECK_EQ(std::move(error_result).value_or(42), 42);
}

/* ------------------------------------------------------------- ownership */

EV_TEST(a_document_owns_its_tree_and_a_json_borrows_it) {
    eventium::Document document =
        std::move(eventium::Document::parse(R"({"a":{"b":[1,2,3]}})")).value();
    const eventium::Json view = document.root()["a"]["b"];
    EV_CHECK(view.is_array());
    EV_CHECK_EQ(view.size(), static_cast<std::size_t>(3));
    EV_CHECK_EQ(view.at(1).integer(), static_cast<std::int64_t>(2));

    // Moving the Document moves ownership; the original is left empty, and
    // asking an empty Document for its root is not a crash.
    const eventium::Document moved = std::move(document);
    EV_CHECK(moved.valid());
    EV_CHECK(!document.valid());          // NOLINT(bugprone-use-after-move)
    EV_CHECK(!document.root().valid());   // NOLINT(bugprone-use-after-move)
}

EV_TEST(reading_a_missing_field_reads_as_the_fallback) {
    eventium::Document document =
        std::move(eventium::Document::parse(R"({"present":"yes"})")).value();
    const eventium::Json root = document.root();

    EV_CHECK_STR(root["present"].string(), "yes");
    EV_CHECK_STR(root["absent"].string("fallback"), "fallback");
    EV_CHECK_EQ(root["absent"].number(1.5), 1.5);
    EV_CHECK_EQ(root["absent"].integer(9), static_cast<std::int64_t>(9));
    EV_CHECK(root["absent"].boolean(true));
    EV_CHECK(!root["absent"].valid());
    EV_CHECK_EQ(root["absent"].size(), static_cast<std::size_t>(0));
}

EV_TEST(a_dotted_path_walks_objects_and_arrays) {
    eventium::Document document = std::move(
        eventium::Document::parse(R"({"error":{"details":{"scopes":["a","b"]}}})")).value();
    EV_CHECK_STR(document.root().path("error.details.scopes.1").string(), "b");
    EV_CHECK(!document.root().path("error.nope").valid());
}

EV_TEST(malformed_json_is_an_error_not_a_crash) {
    eventium::Result<eventium::Document> parsed = eventium::Document::parse("{not json");
    EV_CHECK(!parsed.has_value());
    EV_CHECK(parsed.error().status() != eventium::Status::Ok);
}

EV_TEST(dump_round_trips) {
    eventium::Document document =
        std::move(eventium::Document::parse(R"({"n":1})")).value();
    const std::string text = document.root().dump();
    EV_CHECK_CONTAINS(text, "\"n\"");
    eventium::Result<eventium::Document> again = eventium::Document::parse(text);
    EV_CHECK(again.has_value());
    EV_CHECK_EQ(again->root()["n"].integer(), static_cast<std::int64_t>(1));
}

/* --------------------------------------------------------------- refusals */

EV_TEST(a_credential_over_plaintext_is_refused) {
    eventium::Config config;
    config.base_url("http://api.eventium.ai").api_key("evk_live_x");
    eventium::Result<eventium::Client> client = eventium::Client::create(config);
    EV_CHECK_MSG(!client.has_value(),
                 "a credential must not travel in the clear to a public host");
}

EV_TEST(loopback_is_the_only_plaintext_exemption) {
    for (const char *allowed : {"http://localhost:8000", "http://127.0.0.1:1"}) {
        eventium::Config config;
        config.base_url(allowed).api_key("evk_x");
        EV_CHECK_MSG(eventium::Client::create(config).has_value(),
                     std::string(allowed) + " should be allowed");
    }
    for (const char *refused : {"http://127.evil.com", "http://localhost.evil.com"}) {
        eventium::Config config;
        config.base_url(refused).api_key("evk_x");
        EV_CHECK_MSG(!eventium::Client::create(config).has_value(),
                     std::string(refused) + " must not be treated as loopback");
    }
}

EV_TEST(the_first_configuration_failure_is_the_one_reported) {
    // Setters do not each return a status, so a configuration can be
    // written as one expression. The FIRST failure is kept, because a later
    // one is usually a consequence and reporting it sends the reader to the
    // wrong line.
    eventium::Config config;
    config.base_url("not-a-url").api_key("evk_x").header("X-Fine", "yes");
    EV_CHECK(config.deferred_error().has_value());
    EV_CHECK(!eventium::Client::create(config).has_value());
}

EV_TEST(a_credential_header_cannot_be_smuggled_through_the_header_builder) {
    // Exactly the two the SDK sets itself, matching Python and Rust. These
    // are the ones that would bypass the plaintext and mutual-exclusion
    // checks.
    for (const char *name : {"Authorization", "authorization", "x-api-key", "X-Api-Key"}) {
        eventium::Config config;
        config.header(name, "value");
        EV_CHECK_MSG(!eventium::Client::create(config).has_value(),
                     std::string(name) + " must be refused as an extra header");
    }
    // Everything else is the caller's business. Refusing `Cookie` would be
    // over-reach: a session cookie against a development gateway is
    // legitimate, and the C library redacts it either way. This test
    // expected a refusal until the C library disagreed, which sent me to
    // check Python -- it refuses exactly two as well.
    for (const char *name : {"X-Tenant", "Cookie", "X-CSRF-Token"}) {
        eventium::Config config;
        config.header(name, "value");
        EV_CHECK_MSG(eventium::Client::create(config).has_value(),
                     std::string(name) + " must be allowed as an extra header");
    }
}

EV_TEST(a_bad_request_surfaces_before_it_is_sent) {
    const eventium::Client client = make_client("https://api.eventium.ai", "evk_x");
    eventium::Request request("GET", "/api/health");
    request.header("Authorization", "Bearer smuggled");
    EV_CHECK(request.deferred_error().has_value());

    eventium::Result<eventium::Document> response = client.send(request);
    EV_CHECK_MSG(!response.has_value(),
                 "a request carrying a deferred failure must not be sent");
}

/* ------------------------------------------------------------------ error */

EV_TEST(an_error_renders_without_the_body) {
    eventium::Config config;
    config.base_url("http://api.eventium.ai").api_key("evk_live_TOPSECRET");
    eventium::Result<eventium::Client> client = eventium::Client::create(config);
    EV_CHECK(!client.has_value());

    const std::string text = client.error().to_string();
    EV_CHECK_MSG(text.find("TOPSECRET") == std::string::npos,
                 "the credential reached the error text: " + text);
    EV_CHECK(!text.empty());
}

EV_TEST(the_client_reports_configuration_without_a_request) {
    const eventium::Client client = make_client("https://api.eventium.ai", "evk_x");
    EV_CHECK_STR(client.base_url(), "https://api.eventium.ai");
    // Configured, NOT accepted. Only a request establishes the latter.
    EV_CHECK(client.is_authenticated());
    // Compared against the free function, not a literal: these are two code
    // paths to one source, and a literal here names a DEPENDENCY's version,
    // which goes stale on someone else's release. The published v0.1.1 failed
    // its own suite this way.
    EV_CHECK(!client.contract_version().empty());
    EV_CHECK_STR(client.contract_version(), std::string(eventium::contract::version()));

    eventium::Config anonymous;
    anonymous.base_url("https://api.eventium.ai");
    const eventium::Client guest = std::move(eventium::Client::create(anonymous)).value();
    EV_CHECK(!guest.is_authenticated());
}

EV_TEST(the_twelve_namespaces_are_reachable) {
    const eventium::Client client = make_client("https://api.eventium.ai", "evk_x");
    // Constructed rather than merely named, and counted, because "the same
    // twelve" is the cross-language requirement.
    int built = 0;
    (void)client.health();      ++built;
    (void)client.platform();    ++built;
    (void)client.me();          ++built;
    (void)client.api_keys();    ++built;
    (void)client.webhooks();    ++built;
    (void)client.chat();        ++built;
    (void)client.mcp();         ++built;
    (void)client.skills();      ++built;
    (void)client.marketplace(); ++built;
    (void)client.documents();   ++built;
    (void)client.media();       ++built;
    (void)client.workspaces();  ++built;
    EV_CHECK_EQ(built, 12);
}

EV_TEST(health_is_ok_accepts_both_documented_shapes) {
    for (const char *body : {R"({"status":"ok"})", R"({"ok":true})"}) {
        eventium::Document document = std::move(eventium::Document::parse(body)).value();
        EV_CHECK_MSG(eventium::Health::is_ok(document.root()),
                     std::string("not accepted: ") + body);
    }
    for (const char *body : {R"({"status":"degraded"})", R"({"ok":false})", "{}"}) {
        eventium::Document document = std::move(eventium::Document::parse(body)).value();
        EV_CHECK_MSG(!eventium::Health::is_ok(document.root()),
                     std::string("wrongly accepted: ") + body);
    }
}

EV_TEST_MAIN()
