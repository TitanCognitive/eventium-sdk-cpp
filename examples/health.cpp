// Is the gateway reachable, and what does this build implement?
//
// Copyright 2026 Titan Virtual Corp.
// SPDX-License-Identifier: Apache-2.0
//
//     ./health
//
// The smallest complete program: /api/health needs no credential, so this
// runs against a stock install with nothing configured. Set
// EVENTIUM_BASE_URL to point somewhere other than the public gateway.

#include <eventium/eventium.hpp>

#include <iostream>

int main() {
    // Initialises the TLS backend once and releases it on scope exit. RAII
    // rather than a pair of calls the caller has to remember to match.
    const eventium::Runtime runtime;

    eventium::Config config;
    config.from_env();  // EVENTIUM_BASE_URL, and a credential if one is set

    eventium::Result<eventium::Client> opened = eventium::Client::create(config);
    if (!opened) {
        std::cerr << "client: " << opened.error().to_string() << "\n";
        return 1;
    }
    const eventium::Client client = std::move(opened).value();

    std::cout << "eventium " << eventium::contract::library_version()
              << ", contract " << eventium::contract::version() << "\n"
              << "gateway: " << client.base_url() << "\n";

    eventium::Result<eventium::Document> health = client.health().check();
    if (!health) {
        std::cerr << "GET /api/health: " << health.error().to_string() << "\n";
        return 1;
    }

    // Not "the call succeeded". A 200 says the gateway answered, not that
    // it is well; the body says that, and it has used two shapes across
    // releases -- which is why this is a function and not a field read.
    if (eventium::Health::is_ok(health->root())) {
        std::cout << "health: ok\n";
        return 0;
    }
    std::cout << "health: NOT ok\n" << health->root().dump() << "\n";
    return 1;
}
