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

    // thread_id, workspace_id and last_event_id are all optional. Passing a
    // last_event_id RESUMES an interrupted turn instead of re-running it.
    eventium::Result<eventium::ChatStream> started = client.chat().stream(message);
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
                     "answer above is incomplete. Resume from last_event_id="
                  << stream.last_event_id() << "\n";
        return 1;
    }
    if (!stream.request_id().empty()) {
        std::cerr << "request_id=" << stream.request_id() << "\n";
    }
    return 0;
}
