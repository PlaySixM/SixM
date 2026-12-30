// The router's side of [network] upnp (server/upnp.hpp): what is read from its messages, and what is refused.
#include "server/upnp.hpp"
#include "shared/socket_compat.hpp"

#include <iostream>

namespace u = sixm::upnp;
static int failures = 0;
static void check(bool ok, const std::string &what) {
    std::cout << (ok ? "  [ ok ] " : "  [FAIL] ") << what << '\n';
    failures += !ok;
}

/// A device on this machine that answers one search with `answer`.
static std::string searched(const std::string &location, const std::string &st) {
    SOCKET s = ::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_in a{};
    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    socklen_t len = sizeof a;
    if (bind(s, reinterpret_cast<sockaddr *>(&a), sizeof a) != 0 || getsockname(s, reinterpret_cast<sockaddr *>(&a), &len) != 0) return "no socket";
    sixm::sock::setTimeouts(s, 2000);
    std::string asked;
    std::thread device([&] {
        char buf[2048];
        sockaddr_in from{};
        socklen_t n = sizeof from;
        const auto got = recvfrom(s, buf, sizeof buf, 0, reinterpret_cast<sockaddr *>(&from), &n);
        if (got <= 0) return;
        asked.assign(buf, std::size_t(got));
        const std::string answer = "HTTP/1.1 200 OK\r\nCACHE-CONTROL: max-age=120\r\nST: " + st + "\r\nLocation: " + location + "\r\n\r\n";
        sendto(s, answer.data(), int(answer.size()), 0, reinterpret_cast<sockaddr *>(&from), n);
    });
    const auto found = u::discover("127.0.0.1", "127.0.0.1", ntohs(a.sin_port), 800);
    device.join();
    sixm::sock::close(s);
    check(asked.starts_with("M-SEARCH * HTTP/1.1\r\n") && asked.ends_with("\r\n\r\n"), "the search is a search");
    return found;
}

int main() {
    sixm::sock::Init sockets;
    const std::string igd = "urn:schemas-upnp-org:device:InternetGatewayDevice:1", page = "http://127.0.0.1:5000/rootDesc.xml";
    check(searched(page, igd) == page, "a router that answers is found");
    check(searched("http://10.0.0.9:80/x.xml", igd).empty(), "an answer that points to another machine is not");
    check(searched("http://example.com/x.xml", igd).empty(), "nor one that points outside");
    check(searched(page, "urn:schemas-upnp-org:device:MediaRenderer:1").empty(), "nor a television's");
    check(u::locationOf("HTTP/1.1 200 OK\r\nst:" + igd + "\r\nlocation:" + page + "\r\n\r\n") == page, "header names in any case");
    check(u::locationOf("NOTIFY * HTTP/1.1\r\nST: " + igd + "\r\nLOCATION: " + page + "\r\n\r\n").empty() && u::locationOf("").empty(), "only an answer counts");

    const std::string description = "<root><device><serviceList><service><serviceType>urn:schemas-upnp-org:service:Layer3Forwarding:1</serviceType>"
                                    "<controlURL>/l3f</controlURL></service></serviceList><deviceList><device><serviceList><service>\n"
                                    "<serviceType>urn:schemas-upnp-org:service:WANIPConnection:2</serviceType>\n<controlURL> /ctl/IPConn </controlURL></service>"
                                    "</serviceList></device></deviceList></device></root>";
    const auto s = u::serviceOf(description);
    check(s && s->type.ends_with("WANIPConnection:2") && s->control == "/ctl/IPConn", "the right one of a router's services");
    check(!u::serviceOf("<service><serviceType>urn:schemas-upnp-org:service:WANIPConnection:1</serviceType></service>") && !u::serviceOf("<service>") && !u::serviceOf(""),
          "a description without the address, cut off, or empty");
    check(u::element("<s:Envelope><m:NewInternalClient xmlns:m=\"x\">192.168.1.7</m:NewInternalClient>", "NewInternalClient") == "192.168.1.7" &&
              u::element("<errorCode>725</errorCode>", "errorCode") == "725" && u::element("<a", "a").empty() && u::element("<a>1", "a").empty(),
          "an element, prefixed or not");
    check(u::sharedAddress("100.64.3.2") && u::sharedAddress("10.1.1.1") && u::sharedAddress("192.168.0.2") && !u::sharedAddress("8.8.8.8") && !u::sharedAddress(""),
          "a router behind the provider's shared address");
    std::cout << (failures ? "UPNP FAILED\n" : "UPNP PASSED\n");
    return failures != 0;
}
