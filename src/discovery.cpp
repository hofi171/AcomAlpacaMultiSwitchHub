#include "alpaca/remote_client.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <set>
#include <string>
#include <system_error>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <winsock2.h>
#include <iphlpapi.h>
#else
#include <arpa/inet.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <netinet/in.h>
#include <sys/socket.h>
#endif

#include <asio.hpp>
#include <nlohmann/json.hpp>

namespace alpaca {
namespace {

using udp = asio::ip::udp;

std::vector<udp::endpoint> broadcast_endpoints() {
    std::set<std::uint32_t> addresses;

#ifdef _WIN32
    ULONG buffer_size = 15000;
    std::vector<unsigned char> buffer(buffer_size);
    ULONG result = 0;
    do {
        result = GetAdaptersAddresses(
            AF_INET,
            GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER,
            nullptr,
            reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()),
            &buffer_size);
        if (result == ERROR_BUFFER_OVERFLOW) {
            buffer.resize(buffer_size);
        }
    } while (result == ERROR_BUFFER_OVERFLOW);

    if (result == NO_ERROR) {
        const auto* adapter = reinterpret_cast<const IP_ADAPTER_ADDRESSES*>(buffer.data());
        for (; adapter != nullptr; adapter = adapter->Next) {
            if (adapter->OperStatus != IfOperStatusUp || adapter->IfType == IF_TYPE_SOFTWARE_LOOPBACK) {
                continue;
            }
            for (auto* unicast = adapter->FirstUnicastAddress; unicast != nullptr; unicast = unicast->Next) {
                if (unicast->Address.lpSockaddr == nullptr || unicast->Address.lpSockaddr->sa_family != AF_INET) {
                    continue;
                }
                const auto* address = reinterpret_cast<const sockaddr_in*>(unicast->Address.lpSockaddr);
                const auto host_address = ntohl(address->sin_addr.s_addr);
                const auto prefix = unicast->OnLinkPrefixLength;
                if (prefix > 32 || (host_address & 0xff000000u) == 0x7f000000u) {
                    continue;
                }
                const auto mask = prefix == 0 ? 0u : (0xffffffffu << (32 - prefix));
                const auto broadcast = (host_address & mask) | ~mask;
                if (broadcast != host_address) {
                    addresses.insert(broadcast);
                }
            }
        }
    }
#else
    ifaddrs* interfaces = nullptr;
    if (getifaddrs(&interfaces) == 0) {
        for (auto* interface = interfaces; interface != nullptr; interface = interface->ifa_next) {
            if (interface->ifa_addr == nullptr || interface->ifa_broadaddr == nullptr ||
                (interface->ifa_flags & IFF_BROADCAST) == 0 || interface->ifa_addr->sa_family != AF_INET) {
                continue;
            }
            const auto* broadcast = reinterpret_cast<const sockaddr_in*>(interface->ifa_broadaddr);
            addresses.insert(ntohl(broadcast->sin_addr.s_addr));
        }
        freeifaddrs(interfaces);
    }
#endif

    addresses.insert(asio::ip::address_v4::broadcast().to_uint());
    std::vector<udp::endpoint> endpoints;
    endpoints.reserve(addresses.size());
    for (const auto address : addresses) {
        endpoints.emplace_back(asio::ip::address_v4{address}, 32227);
    }
    return endpoints;
}

}

std::vector<RemoteSwitchDevice> RemoteAlpacaClient::discover_switches(
    std::chrono::milliseconds discovery_window) const {
    std::vector<std::pair<std::string, std::uint16_t>> servers;
    std::set<std::string> server_keys;
    asio::io_context context;
    udp::socket socket{context, udp::endpoint{udp::v4(), 0}};
    socket.set_option(asio::socket_base::broadcast(true));
    socket.non_blocking(true);

    const std::string request = "alpacadiscovery1";
    asio::error_code send_error;
    bool sent = false;
    for (const auto& endpoint : broadcast_endpoints()) {
        socket.send_to(asio::buffer(request), endpoint, 0, send_error);
        sent = sent || !send_error;
    }
    if (!sent) {
        throw asio::system_error(send_error, "Unable to send Alpaca discovery request");
    }

    const auto deadline = std::chrono::steady_clock::now() + discovery_window;
    std::array<char, 1024> buffer{};
    while (std::chrono::steady_clock::now() < deadline) {
        udp::endpoint source;
        asio::error_code error;
        const auto received = socket.receive_from(asio::buffer(buffer), source, 0, error);
        if (error == asio::error::would_block || error == asio::error::try_again) {
            std::this_thread::sleep_for(std::chrono::milliseconds{10});
            continue;
        }
        if (error) {
            if (error == asio::error::operation_aborted || error == asio::error::bad_descriptor) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds{10});
            continue;
        }

        try {
            const auto response = nlohmann::json::parse(buffer.data(), buffer.data() + received);
            const auto advertised_port = response.at("AlpacaPort").get<std::uint32_t>();
            if (advertised_port == 0 || advertised_port > 65535) {
                continue;
            }
            const auto host = source.address().to_string();
            const auto port = static_cast<std::uint16_t>(advertised_port);
            const auto key = host + ":" + std::to_string(port);
            if (server_keys.insert(key).second) {
                servers.emplace_back(host, port);
            }
        } catch (const std::exception&) {
            // Ignore malformed or unrelated UDP packets.
        }
    }

    std::vector<RemoteSwitchDevice> switches;
    for (const auto& [host, port] : servers) {
        try {
            auto found = probe_switches(host, port);
            switches.insert(switches.end(), found.begin(), found.end());
        } catch (const std::exception&) {
            // A responding discovery service may not expose a reachable HTTP API.
        }
    }
    return switches;
}

}