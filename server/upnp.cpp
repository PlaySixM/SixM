#include "server/upnp.hpp"
#include "server/http_client.hpp"
#include "shared/json.hpp"
#include "shared/socket_compat.hpp"
#include <algorithm>
#include <cctype>
#include <iostream>

namespace sixm::upnp {
namespace {
std::string lowered(std::string_view s) {
    std::string out(s);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    return out;
}
std::string trimmed(std::string_view s) {
    const auto a = s.find_first_not_of(" \t\r\n");
    return a == std::string_view::npos ? std::string() : std::string(s.substr(a, s.find_last_not_of(" \t\r\n") - a + 1));
}
struct Udp {
    SOCKET fd = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    ~Udp() {
        if (fd != INVALID_SOCKET) sock::close(fd);
    }
};
sockaddr_in address(const std::string &ip, unsigned port) {
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_port = htons(static_cast<u_short>(port));
    if (inet_pton(AF_INET, ip.c_str(), &a.sin_addr) != 1) a.sin_family = AF_UNSPEC;
    return a;
}
std::string text(const sockaddr_in &a) {
    char out[INET_ADDRSTRLEN]{};
    return inet_ntop(AF_INET, &a.sin_addr, out, sizeof out) ? out : "";
}
/// This machine's address on the way to `ip`. Nothing is sent: a UDP connect only picks the route.
std::string localAddressTo(const std::string &ip) {
    Udp u;
    auto to = address(ip, 9);
    sockaddr_in me{};
    socklen_t len = sizeof me;
    if (u.fd == INVALID_SOCKET || ::connect(u.fd, reinterpret_cast<sockaddr *>(&to), sizeof to) != 0 ||
        getsockname(u.fd, reinterpret_cast<sockaddr *>(&me), &len) != 0)
        return {};
    return text(me);
}
bool homeAddress(const std::string &ip) {
    const auto a = address(ip, 0);
    if (a.sin_family != AF_INET) return false;
    const auto c = httpout::classifyV4(ntohl(a.sin_addr.s_addr));
    return c == httpout::AddressClass::Private || c == httpout::AddressClass::Loopback;
}
/// One request to the router, at a private address and without following it elsewhere.
httpout::Response ask(const std::string &url, const std::string &soapAction, const std::string &body, unsigned timeoutMs, httpout::Cancel *cancel) {
    httpout::Response bad;
    bad.code = "protocol";
    const auto entry = httpout::parseAllowEntry(url, true);
    if (!entry || !homeAddress(entry->url.host)) return bad;
    httpout::Request r;
    r.url = entry->url;
    r.timeoutMs = timeoutMs;
    r.maxRedirects = 0;
    r.maxResponseBytes = 256 * 1024;
    if (!body.empty()) {
        r.method = "POST";
        r.body = body;
        r.hasBody = true;
        r.headers = {{"Content-Type", "text/xml; charset=\"utf-8\""}, {"SOAPAction", "\"" + soapAction + "\""}};
    }
    return httpout::fetch(r, [&](const httpout::Url &u) { return httpout::allows(*entry, u) ? &*entry : nullptr; }, nullptr, cancel);
}
}  // namespace

std::string locationOf(std::string_view answer) {
    if (!answer.starts_with("HTTP/1.")) return {};
    std::string location;
    bool router = false;
    for (std::size_t at = 0; at < answer.size();) {
        const auto end = std::min(answer.find('\n', at), answer.size());
        const auto line = answer.substr(at, end - at);
        at = end + 1;
        const auto colon = line.find(':');
        if (colon == std::string_view::npos) continue;
        const auto key = lowered(trimmed(line.substr(0, colon)));
        if (key == "location") location = trimmed(line.substr(colon + 1));
        if (key == "st") router = line.find("InternetGatewayDevice") != std::string_view::npos;
    }
    return router && location.starts_with("http://") && location.size() < 300 ? location : std::string();
}

std::string element(std::string_view xml, std::string_view name) {
    for (std::size_t at = 0; (at = xml.find('<', at)) != std::string_view::npos; ++at) {
        const auto end = xml.find('>', at);
        if (end == std::string_view::npos) return {};
        auto tag = xml.substr(at + 1, end - at - 1);
        tag = tag.substr(0, tag.find_first_of(" \t\r\n/", 1));
        if (const auto colon = tag.find(':'); colon != std::string_view::npos) tag.remove_prefix(colon + 1);
        if (tag != name) continue;
        const auto close = xml.find('<', end);
        return close == std::string_view::npos ? std::string() : trimmed(xml.substr(end + 1, close - end - 1));
    }
    return {};
}

std::optional<Service> serviceOf(std::string_view description) {
    for (std::size_t at = 0; (at = description.find("<service>", at)) != std::string_view::npos;) {
        const auto end = description.find("</service>", at);
        if (end == std::string_view::npos) break;
        const auto block = description.substr(at, end - at);
        at = end;
        Service s{element(block, "serviceType"), element(block, "controlURL")};
        if ((s.type.starts_with("urn:schemas-upnp-org:service:WANIPConnection:") || s.type.starts_with("urn:schemas-upnp-org:service:WANPPPConnection:")) &&
            s.type.size() < 80 && s.type.find_first_of("<>\"&\r\n") == std::string::npos && !s.control.empty() && s.control.size() < 300)
            return s;
    }
    return std::nullopt;
}

std::string soap(const std::string &service, std::string_view action, std::string_view arguments) {
    const std::string a(action);
    return "<?xml version=\"1.0\"?>\r\n<s:Envelope xmlns:s=\"http://schemas.xmlsoap.org/soap/envelope/\" "
           "s:encodingStyle=\"http://schemas.xmlsoap.org/soap/encoding/\"><s:Body><u:" + a + " xmlns:u=\"" + service + "\">" +
           std::string(arguments) + "</u:" + a + "></s:Body></s:Envelope>\r\n";
}

bool sharedAddress(std::string_view ipv4) {
    const auto a = address(std::string(ipv4), 0);
    return a.sin_family == AF_INET && httpout::classifyV4(ntohl(a.sin_addr.s_addr)) == httpout::AddressClass::Private;
}

std::string discover(const std::string &local, const std::string &group, unsigned port, unsigned waitMs) {
    Udp u;
    auto me = address(local, 0), to = address(group, port);
    if (u.fd == INVALID_SOCKET || me.sin_family != AF_INET || to.sin_family != AF_INET) return {};
    if (bind(u.fd, reinterpret_cast<sockaddr *>(&me), sizeof me) != 0) return {};  // the search leaves by the way players come in
    setsockopt(u.fd, IPPROTO_IP, IP_MULTICAST_IF, reinterpret_cast<const char *>(&me.sin_addr), sizeof me.sin_addr);
    sock::setTimeouts(u.fd, 250);
    for (const char *version : {"1", "2"}) {
        const std::string search = "M-SEARCH * HTTP/1.1\r\nHOST: " + group + ":" + std::to_string(port) +
                                   "\r\nMAN: \"ssdp:discover\"\r\nMX: 2\r\nST: urn:schemas-upnp-org:device:InternetGatewayDevice:" + version + "\r\n\r\n";
        sendto(u.fd, search.data(), int(search.size()), sock::sendFlags, reinterpret_cast<sockaddr *>(&to), sizeof to);
    }
    const auto end = std::chrono::steady_clock::now() + std::chrono::milliseconds(waitMs);
    while (std::chrono::steady_clock::now() < end) {
        char buf[2048];
        sockaddr_in from{};
        socklen_t len = sizeof from;
        const auto n = recvfrom(u.fd, buf, sizeof buf, 0, reinterpret_cast<sockaddr *>(&from), &len);
        if (n <= 0) continue;
        const auto location = locationOf({buf, std::size_t(n)});
        const auto entry = location.empty() ? std::nullopt : httpout::parseAllowEntry(location, true);
        if (entry && entry->url.host == text(from) && homeAddress(entry->url.host)) return location;
    }
    return {};
}

PortMapping::PortMapping(unsigned internalPort, unsigned externalPort, std::string listenAddress, std::string router)
    : internal_(internalPort), external_(externalPort), listen_(std::move(listenAddress)), router_(std::move(router)), thread_([this] { run(); }) {}

PortMapping::~PortMapping() {
    {
        std::lock_guard lock(m_);
        stop_ = true;
    }
    cancel_.cancel();
    wake_.notify_all();
    thread_.join();
}

void PortMapping::say(std::string_view state, const std::string &words) {
    if (const std::string now = std::string(state) + words; now == said_) return;  // a renewal that changes nothing is not news
    else said_ = now;
    std::cout << ("{\"event\":\"upnp\",\"state\":\"" + std::string(state) + "\",\"port\":" + std::to_string(external_) + ",\"text\":\"" +
                  jsonEscape(words) + "\"}\n");
}

std::optional<PortMapping::Gateway> PortMapping::find(std::string &why) {
    const bool any = listen_ == "0.0.0.0" || listen_.empty();
    std::string location = router_;
    if (location.empty()) {
        const auto local = any ? localAddressTo("192.0.2.1") : listen_;  // the default route
        if (!local.empty() && !homeAddress(local)) {
            why = "this machine has a public address of its own, so there is no router to ask";
            return std::nullopt;
        }
        location = local.empty() ? local : discover(local);
    }
    if (location.empty()) {
        why = "no router answered. UPnP is off in many routers: turn it on in the router's settings, or forward the port by hand";
        return std::nullopt;
    }
    const auto page = ask(location, "", "", 5000, &cancel_);
    const auto service = page.status == 200 ? serviceOf(page.body) : std::nullopt;
    const auto base = httpout::parseAllowEntry(location, true);
    if (!service || !base) {
        why = "the router answered but does not say how it opens ports";
        return std::nullopt;
    }
    const auto control = httpout::resolveLocation(base->url, service->control);
    if (!control || control->host != base->url.host || control->scheme != "http") {  // never another machine than the router
        why = "the router's description points to another machine and is not used";
        return std::nullopt;
    }
    Gateway g{control->text(), service->type, any ? localAddressTo(base->url.host) : listen_};
    return g;
}

bool PortMapping::open(const Gateway &g, std::string &why, unsigned &leaseS) {
    const std::string which = "<NewRemoteHost></NewRemoteHost><NewExternalPort>" + std::to_string(external_) +
                              "</NewExternalPort><NewProtocol>TCP</NewProtocol>";
    const auto call = [&](std::string_view action, const std::string &arguments) {
        return ask(g.control, g.type + "#" + std::string(action), soap(g.type, action, arguments), 5000, &cancel_);
    };
    // Some routers overwrite another machine's mapping without a word.
    if (const auto there = call("GetSpecificPortMappingEntry", which); there.status == 200)
        if (const auto owner = element(there.body, "NewInternalClient"); !owner.empty() && owner != g.local) {
            why = "another device on your network already has this port on the router";
            return false;
        }
    for (const unsigned lease : {3600u, 0u}) {  // 0: a router that keeps mappings for good only (error 725)
        const auto r = call("AddPortMapping", which + "<NewInternalPort>" + std::to_string(internal_) + "</NewInternalPort><NewInternalClient>" + g.local +
                                                  "</NewInternalClient><NewEnabled>1</NewEnabled><NewPortMappingDescription>SixM server"
                                                  "</NewPortMappingDescription><NewLeaseDuration>" + std::to_string(lease) + "</NewLeaseDuration>");
        if (r.status == 200) {
            leaseS = lease;
            const auto outside = element(call("GetExternalIPAddress", "").body, "NewExternalIPAddress");
            say("open", sharedAddress(outside)
                            ? "The router opened the port, but it has no public address of its own (your provider shares one between customers), so "
                              "players still cannot reach this server. Ask the provider for a public IPv4 address, or host the server elsewhere"
                            : "The router opened the port for this server");
            return true;
        }
        const auto error = element(r.body, "errorCode");
        if (error == "725") continue;
        why = error == "718" ? "another device on your network already has this port on the router"
              : error == "606" || error == "501" ? "the router refused to open the port (error " + error + "). Forward it by hand"
              : r.status ? "the router refused to open the port (" + (error.empty() ? "HTTP " + std::to_string(r.status) : "error " + error.substr(0, 8)) + ")"
                         : "the router stopped answering";
        return false;
    }
    why = "the router refused to open the port (error 725)";
    return false;
}

void PortMapping::run() {
    std::optional<Gateway> held;
    for (;;) {
        std::string why;
        unsigned lease = 3600;
        auto g = find(why);
        const bool ok = g && open(*g, why, lease);
        std::unique_lock lock(m_);
        if (ok) held = g;
        else if (!stop_) say("failed", why);
        // Half a lease; a mapping kept for good is looked at as often (a router forgets it when it restarts).
        if (wake_.wait_for(lock, ok ? std::chrono::seconds(1800) : std::chrono::seconds(600), [this] { return stop_; })) break;
    }
    if (!held) return;
    const auto r = ask(held->control, held->type + "#DeletePortMapping",
                       soap(held->type, "DeletePortMapping", "<NewRemoteHost></NewRemoteHost><NewExternalPort>" + std::to_string(external_) +
                                                                 "</NewExternalPort><NewProtocol>TCP</NewProtocol>"), 2000, nullptr);
    say("closed", r.status == 200 ? "The router closed the port again" : "The router did not confirm; the port closes by itself within the hour");
}

}  // namespace sixm::upnp
