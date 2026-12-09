// List the API keys this credential can see.
//
// Copyright 2026 Titan Virtual Corp.
// SPDX-License-Identifier: Apache-2.0
//
//     EVENTIUM_API_KEY=evk_... ./api_keys
//
// Note what this does NOT do: it never reads the response's "keys"
// property by name. GET /api/api-keys returns its collection under "keys",
// while others use "items", "data", "endpoints" and more -- so a caller
// that hardcodes one is correct for one endpoint and silently empty for the
// rest. Json::items() knows all of them. Reaching past it is how
// SDK-DEFECT-01 happened.

#include <eventium/eventium.hpp>

#include <iomanip>
#include <iostream>

int main() {
    const eventium::Runtime runtime;

    eventium::Config config;
    config.from_env();

    eventium::Result<eventium::Client> opened = eventium::Client::create(config);
    if (!opened) {
        std::cerr << "client: " << opened.error().to_string() << "\n";
        return 1;
    }
    const eventium::Client client = std::move(opened).value();

    // Checks that a credential is CONFIGURED, not that it is accepted --
    // only a request can establish that. Failing here gives a usable
    // message instead of a 401 the user has to decode.
    if (!client.is_authenticated()) {
        std::cerr << "No credential. Set EVENTIUM_API_KEY or EVENTIUM_BEARER_TOKEN.\n";
        return 2;
    }

    eventium::Result<eventium::Document> page = client.api_keys().list();
    if (!page) {
        std::cerr << "GET /api/api-keys: " << page.error().to_string() << "\n";
        return 1;
    }

    const std::vector<eventium::Json> keys = page->root().items();
    std::cout << keys.size() << " key" << (keys.size() == 1 ? "" : "s") << "\n";
    for (const eventium::Json &key : keys) {
        // The secret is returned once, at creation, and never again -- so
        // there is nothing here to redact.
        std::cout << "  " << std::left << std::setw(28) << key["id"].string("(no id)")
                  << std::setw(24) << key["name"].string("(unnamed)")
                  << key["created_at"].string("") << "\n";
    }
    return 0;
}
