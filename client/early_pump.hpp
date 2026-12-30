#pragma once
// The connection's first bytes, sent before the client's slow start steps (0.2.43 test, two games at 6 fps):
// run() connects, then starts the game adapter, voice, the session and the in-game UI (CEF) before its main loop, and
// only that loop used to touch the socket. The TLS ClientHello and the hello left 11-15 s after the connect; the server
// dropped the silent connection (its hello timeout, then 5 s) and the player saw no UI. pumpEarly() is called after the
// connect, after the session is made (the hello is queued) and after each slow step: it drives the TLS handshake and
// writes what is queued, for at most budgetMs, and returns as soon as nothing is left to send.
//   * It never reads frames: Connection::flush() only advances the handshake and writes (frames the server sends wait in
//     the socket and TLS buffers for the loop's receive(), so none is lost or reordered).
//   * It never blocks: every call is non-blocking, the wait between tries is 2 ms and the budget is a hard limit.
//   * A failure (the server's pin does not match, the connection closed while sending) is kept, not thrown here, so the
//     main loop raises it inside its own handler and the player is told in game as before (EarlyPump::rethrow).
#include "networking/endpoint.hpp"
#include "shared/types.hpp"
#include <chrono>
#include <exception>
#include <thread>

namespace sixm::client {

class EarlyPump {
  public:
    enum class Result { sent, ended, timedOut, failed };
    /// Drives the handshake and writes what is queued, for at most budgetMs. `tls`: the connection is TLS, so it is not
    /// done before the handshake is (right after the connect nothing is queued yet: that call completes the handshake).
    Result pump(net::Endpoint &endpoint, net::Connection &io, unsigned budgetMs, bool tls) {
        if (failure_) return Result::failed;
        const Id end = millis() + budgetMs;
        try {
            for (;;) {
                endpoint.poll();
                io.flush();
                if (io.ended()) return Result::ended;
                if (io.drained() && (!tls || io.secure())) return Result::sent;
                if (millis() >= end) return Result::timedOut;
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
            }
        } catch (...) {
            failure_ = std::current_exception();
            return Result::failed;
        }
    }
    /// A failure kept by pump(), raised once (in the main loop's handler).
    void rethrow() {
        if (!failure_) return;
        auto f = failure_;
        failure_ = nullptr;
        std::rethrow_exception(f);
    }
    bool failed() const { return failure_ != nullptr; }

  private:
    std::exception_ptr failure_;
};

}  // namespace sixm::client
