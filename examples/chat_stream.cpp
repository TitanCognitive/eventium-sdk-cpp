// Stream one chat turn and print it as it arrives.
//
// Copyright 2026 Titan Virtual Corp.
// SPDX-License-Identifier: Apache-2.0
//
//     EVENTIUM_API_KEY=evk_... ./chat_stream "what can you do?"
//
// The thing worth copying is the end. /api/chat/stream sends its 200 before
// the first token exists, so a failure arrives INSIDE the stream and a turn
// that was cut off looks exactly like one that finished. Checking the HTTP
// status reports a failed turn as a success with no content.

#include <eventium/eventium.hpp>

#include <iostream>
#include <string>

int main(int argc, char **argv) {
    const eventium::Runtime runtime;
    const std::string message = argc > 1 ? argv[1] : "Hello.";

    eventium::Config config;
    config.from_env();

    eventium::Result<eventium::Client> opened = eventium::Client::create(config);
    if (!opened) {
        std::cerr << "client: " << opened.error().to_string() << "\n";
        return 1;
    }
    const eventium::Client client = std::move(opened).value();
    if (!client.is_authenticated()) {
        std::cerr << "No credential. Set EVENTIUM_API_KEY or EVENTIUM_BEARER_TOKEN.\n";
        return 2;
    }

    // A TURN HAPPENS INSIDE A THREAD, so create one first and stream against
    // its id. Earlier copies of this example called stream(message) with no
    // thread, and thread_id was optional -- so the request it built could not
    // succeed: the gateway answers 422 and names the missing field.
    eventium::Result<eventium::Document> created = client.chat().create_thread();
    if (!created) {
        std::cerr << "POST /api/chat/threads: " << created.error().to_string() << "\n";
        return 1;
    }
    // Chat::thread_id rather than (*created)["id"]. The 201 is an ENVELOPE --
    // {"schema_version": "1.0", "thread": {..., "id": "<uuid>"}} -- and the
    // published contract declares no schema for it, so indexing the top level
    // looks right and silently yields nothing. Two official SDKs shipped that.
    const std::string thread = eventium::Chat::thread_id(created.value());
    if (thread.empty()) {
        std::cerr << "the thread was created but carried no id\n";
        return 1;
    }

    // Everything past thread_id is optional. Note what resuming needs: BOTH
    // last_event_id AND the SAME client_request_id the interrupted turn used.
    // That id is the turn's execution identity, so reconnecting with a fresh
    // one makes the server dispatch a SECOND execution rather than re-attach
    // to the first -- a silent duplicate run, not a visible error.
    eventium::Result<eventium::ChatStream> started =
        client.chat().stream(message, thread);
    if (!started) {
        std::cerr << "POST /api/chat/stream: " << started.error().to_string() << "\n";
        return 1;
    }
    eventium::ChatStream stream = std::move(started).value();

    // next() rather than a range-for, because here we would rather branch
    // than catch. The iterator form is in the README.
    for (;;) {
        eventium::Result<std::optional<eventium::ChatEvent>> step = stream.next();
        if (!step) {
            std::cout << "\n";
            std::cerr << "stream: " << step.error().to_string() << "\n";
            return 1;
        }
        if (!step->has_value()) {
            break;
        }
        std::cout << (*step)->text() << std::flush;
    }
    std::cout << "\n";

    // The stream ended without error, which is still not the same as the
    // turn having finished: a connection dropped between the last delta and
    // the terminal event ends the loop cleanly with a partial answer.
    if (!stream.completed()) {
        std::cerr << "warning: the stream ended without its terminal event; the "
                     "answer above is incomplete. To resume, re-send the SAME "
                     "client_request_id together with last_event_id="
                  << stream.last_event_id() << "\n";
        return 1;
    }
    if (!stream.request_id().empty()) {
        std::cerr << "request_id=" << stream.request_id() << "\n";
    }
    return 0;
}
