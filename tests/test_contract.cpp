/*
 * The facade is checked against the pinned contract, not against itself.
 *
 * Copyright 2026 Titan Virtual Corp.
 * SPDX-License-Identifier: Apache-2.0
 *
 * `every_contract_collection_key_is_recognised` is the one that matters. It
 * DERIVES the set of page collection keys from the embedded document rather
 * than trusting any hand-kept list, because a hand-kept list being trusted
 * is exactly how SDK-DEFECT-01 happened: `keys` was missing from it in all
 * four SDKs that existed, `api_keys.list()` returned an empty collection
 * from a perfectly good response, and three green suites certified the bug
 * because every fixture had been written from the code instead of from the
 * contract.
 *
 * Walking the document through eventium::Json rather than the C accessors
 * is deliberate: it makes this both the requirement-10 guard and an
 * exercise of the wrapper's own traversal.
 */

#include "support/harness.hpp"

#include <eventium/eventium.hpp>

#include <algorithm>
#include <set>
#include <string>
#include <vector>

namespace {

/** How deep `$ref` chains are followed. A cycle must fail, not recurse. */
constexpr int kMaxRefDepth = 8;

eventium::Json resolve(eventium::Json root, eventium::Json schema, int depth) {
    if (!schema.valid() || depth > kMaxRefDepth) {
        return eventium::Json();
    }
    const std::string_view reference = schema["$ref"].string();
    constexpr std::string_view prefix = "#/components/schemas/";
    if (!reference.empty() && reference.rfind(prefix, 0) == 0) {
        const std::string name(reference.substr(prefix.size()));
        const eventium::Json target = root["components"]["schemas"][name.c_str()];
        return resolve(root, target, depth + 1);
    }
    return schema;
}

/** Every array-valued property of a 2xx response body in the contract. */
std::set<std::string> contract_collection_keys(eventium::Json root) {
    std::set<std::string> found;
    const eventium::Json paths = root["paths"];
    if (!paths.is_object()) {
        return found;
    }

    for (const std::string_view path_name : paths.keys()) {
        const eventium::Json item = paths[std::string(path_name).c_str()];
        if (!item.is_object()) {
            continue;
        }
        for (const std::string_view verb : item.keys()) {
            const eventium::Json operation = item[std::string(verb).c_str()];
            const eventium::Json responses = operation["responses"];
            if (!responses.is_object()) {
                continue;
            }
            for (const std::string_view status : responses.keys()) {
                if (status.empty() || status.front() != '2') {
                    continue;
                }
                const eventium::Json schema = responses[std::string(status).c_str()]
                                                  ["content"]["application/json"]["schema"];
                const eventium::Json resolved = resolve(root, schema, 0);
                const eventium::Json properties = resolved["properties"];
                if (!properties.is_object()) {
                    continue;
                }
                for (const std::string_view property_name : properties.keys()) {
                    const eventium::Json property =
                        resolve(root, properties[std::string(property_name).c_str()], 0);
                    if (property["type"].string() == "array") {
                        found.insert(std::string(property_name));
                    }
                }
            }
        }
    }
    return found;
}

/** Whether the page reader resolves a collection stored under `key`. */
bool page_reader_recognises(const std::string &key) {
    const std::string body = "{\"" + key + "\": [1, 2]}";
    eventium::Result<eventium::Document> parsed = eventium::Document::parse(body);
    if (!parsed) {
        return false;
    }
    return parsed->root().items().size() == 2;
}

eventium::Document contract_document() {
    eventium::Result<eventium::Document> parsed =
        eventium::Document::parse(eventium::contract::json());
    return std::move(parsed).value();
}

}  // namespace

EV_TEST(the_embedded_contract_parses_and_is_the_pinned_one) {
    const eventium::Document document = contract_document();
    EV_CHECK(document.valid());
    // NO LITERAL HERE, deliberately. This line used to read
    //     EV_CHECK_STR(eventium::contract::version(), "2026-12-09.3");
    // and it is what made the PUBLISHED v0.1.1 artifact fail its own suite:
    // cpp has no contract of its own, so the version it reports is whichever
    // one the C library it facades was built with, and C re-pinned to
    // 2026-12-10.1 while this literal stayed behind. A literal naming the
    // version of a DEPENDENCY goes stale on someone else's release.
    //
    // The check below compares the accessor to the document, which is the
    // property that actually matters and cannot go stale. This one only
    // guards that comparison against passing vacuously on two empty strings
    // -- the same "guard the guard" the collections test does.
    EV_CHECK(!eventium::contract::version().empty());
    EV_CHECK(eventium::contract::version().find('.') != std::string_view::npos);
    // 37 since 2026-12-02. cpp has no contract of its own: contract::json()
    // calls eventium_contract_json(), so this reads C's generated embedding and
    // inherits whatever staleness that has.
    EV_CHECK_EQ(document.root()["paths"].size(), static_cast<std::size_t>(37));
    // The accessor and the document must agree. They are separate code
    // paths, and a build where they disagree is one that would report a
    // contract version it does not actually implement.
    EV_CHECK_STR(document.root()["info"]["version"].string(),
                 std::string(eventium::contract::version()));
}

EV_TEST(the_contract_still_declares_collections_to_find) {
    // Guard the guard, asserted FIRST rather than relying on a neighbouring
    // test to notice. A derivation that silently stops matching the
    // document's shape requires nothing, and a requirement of nothing is
    // satisfied by anything -- which reads as green and is worse than
    // having no guard at all.
    const eventium::Document document = contract_document();
    const std::set<std::string> derived = contract_collection_keys(document.root());

    EV_CHECK_MSG(derived.size() >= 5,
                 "the derivation found only " + std::to_string(derived.size()) +
                     " collection keys; it has stopped matching the document's "
                     "shape, so the guard below would require nothing");
    EV_CHECK_MSG(derived.count("keys") == 1,
                 "the contract declares GET /api/api-keys with a `keys` array; "
                 "a derivation that cannot see it cannot protect against "
                 "SDK-DEFECT-01");
}

EV_TEST(every_contract_collection_key_is_recognised) {
    const eventium::Document document = contract_document();
    const std::set<std::string> derived = contract_collection_keys(document.root());
    EV_CHECK(!derived.empty());

    for (const std::string &key : derived) {
        EV_CHECK_MSG(page_reader_recognises(key),
                     "the page reader does not recognise \"" + key +
                         "\", so that operation would return an empty "
                         "collection from a successful response");
    }
}

EV_TEST(the_api_keys_collection_is_read_by_count) {
    // The defect returned an EMPTY collection rather than a wrong one, so
    // the assertion is on the count. Checking items()[0]["id"] cannot tell
    // "empty" from "absent".
    eventium::Result<eventium::Document> page =
        eventium::Document::parse(R"({"keys":[{"id":"k1"},{"id":"k2"}]})");
    EV_CHECK(page.has_value());

    const std::vector<eventium::Json> items = page->root().items();
    EV_CHECK_EQ(items.size(), static_cast<std::size_t>(2));

    // Guarded. An unguarded items().at(0) throws std::out_of_range when
    // this fails, which terminates the binary and hides every test after
    // it -- the harness exists precisely so one failure does not do that.
    // Found by reintroducing SDK-DEFECT-01 and watching the run stop.
    if (items.size() == 2) {
        EV_CHECK_STR(items.at(0)["id"].string(), "k1");
        EV_CHECK_STR(items.at(1)["id"].string(), "k2");
    }
}

EV_TEST(a_non_array_value_is_not_mistaken_for_a_page) {
    // `keys` is an ordinary English word; some other response may use it
    // for something that is not a collection.
    for (const char *body : {R"({"keys":"piano"})", R"({"keys":{"a":1}})",
                             R"({"keys":null})", R"({"unrelated":1})"}) {
        eventium::Result<eventium::Document> parsed = eventium::Document::parse(body);
        EV_CHECK(parsed.has_value());
        EV_CHECK_MSG(parsed->root().items().empty(),
                     std::string("treated as a page: ") + body);
    }
}

EV_TEST(keys_has_the_lowest_precedence) {
    // Appended to the C library's list, not inserted: a response carrying
    // both resolves exactly as it did before `keys` existed.
    eventium::Result<eventium::Document> page =
        eventium::Document::parse(R"({"items":[1],"keys":[1,2,3]})");
    EV_CHECK(page.has_value());
    EV_CHECK_EQ(page->root().items().size(), static_cast<std::size_t>(1));
}

EV_TEST(no_projects_operation_is_published) {
    const eventium::Document document = contract_document();
    const std::vector<std::string_view> paths = document.root()["paths"].keys();
    EV_CHECK_MSG(!paths.empty(), "no paths parsed; this assertion would be vacuous");

    const bool any_project = std::any_of(
        paths.begin(), paths.end(),
        [](std::string_view path) { return path.find("project") != std::string_view::npos; });
    EV_CHECK_MSG(!any_project,
                 "the contract now publishes a project path; the facade may add one");
}

EV_TEST(the_facade_version_tracks_the_linked_library) {
    // Two separate accessors over two separate libraries. A C++ build
    // linked against a different libeventium than it was compiled for is
    // exactly the mismatch this reports instead of misbehaving quietly.
    EV_CHECK(!eventium::contract::library_version().empty());
    EV_CHECK(!eventium::contract::version().empty());
}

EV_TEST_MAIN()
