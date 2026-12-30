#pragma once
// [network] upnp = true (gameplay.toml) or --upnp 1: the server asks the home router to open its port, so an owner who
// cannot find the port forwarding page needs none (docs/hosting/UPNP.md). Off unless asked for. Own code for the few
// messages it takes: a search on the local network, the router's description, and four SOAP calls (UPnP IGD 1 and 2).
//
// Only the machine's own router is spoken to: the answer must come from a private address, and every address in it must be
// that same one. A port somebody else on the network has is left alone. The mapping lasts an hour, is renewed while the
// server runs and is taken back when it stops.
#include "server/http_client.hpp"
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <thread>

namespace sixm::upnp {

/// The LOCATION of a router's answer to the search; "" for any other device's.
std::string locationOf(std::string_view answer);
/// The service that opens ports: its type and control URL as the description has them.
struct Service {
    std::string type, control;
};
std::optional<Service> serviceOf(std::string_view description);
/// The text of one element of a small answer, whatever its namespace prefix; "" when it is not there.
std::string element(std::string_view xml, std::string_view name);
std::string soap(const std::string &service, std::string_view action, std::string_view arguments);
/// Whether a router with this address outside is itself behind another one (the provider's shared address): nobody gets in then.
bool sharedAddress(std::string_view ipv4);

/// A router that answered the search sent from `local` to `group`:`port` ("" for the network's own 239.255.255.250:1900).
std::string discover(const std::string &local, const std::string &group = "239.255.255.250", unsigned port = 1900, unsigned waitMs = 3000);

/// Keeps one TCP port open on the router from its own thread until it is destroyed. What happens goes to the server's log
/// as {"event":"upnp","state":...}: "open", "failed" with the reason in words, "closed".
class PortMapping {
  public:
    /// `router`: the description's address when the search does not find it ("" searches).
    PortMapping(unsigned internalPort, unsigned externalPort, std::string listenAddress, std::string router);
    ~PortMapping();
    PortMapping(const PortMapping &) = delete;
    PortMapping &operator=(const PortMapping &) = delete;

  private:
    struct Gateway {
        std::string control, type, local;  ///< the control URL, the service type, this machine's address as the router sees it
    };
    void run();
    std::optional<Gateway> find(std::string &why);
    bool open(const Gateway &g, std::string &why, unsigned &leaseS);
    void say(std::string_view state, const std::string &text);

    unsigned internal_, external_;
    std::string listen_, router_, said_;
    std::mutex m_;
    std::condition_variable wake_;
    bool stop_ = false;
    httpout::Cancel cancel_;
    std::thread thread_;
};

}  // namespace sixm::upnp
