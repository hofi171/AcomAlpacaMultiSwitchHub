#include "alpaca/discovery_responder.hpp"

#include <atomic>
#include <chrono>
#include <string>
#include <thread>

#include <asio.hpp>

namespace alpaca {

class DiscoveryResponder::Impl {
public:
    using udp = asio::ip::udp;

    bool start(std::uint16_t alpaca_port, std::uint16_t discovery_port) {
        asio::error_code error;
        socket.open(udp::v4(), error);
        if (error) return false;
        socket.set_option(asio::socket_base::reuse_address(true), error);
        if (error) return false;
        socket.bind(udp::endpoint{udp::v4(), discovery_port}, error);
        if (error) return false;
        socket.non_blocking(true, error);
        if (error) return false;

        response = "{\"AlpacaPort\":" + std::to_string(alpaca_port) + "}";
        running = true;
        worker = std::thread([this] { run(); });
        return true;
    }

    void stop() {
        running = false;
        if (worker.joinable()) {
            worker.join();
        }
        asio::error_code ignored;
        socket.close(ignored);
    }

    ~Impl() { stop(); }

private:
    void run() {
        std::array<char, 128> buffer{};
        while (running) {
            udp::endpoint sender;
            asio::error_code error;
            const auto received = socket.receive_from(asio::buffer(buffer), sender, 0, error);
            if (error == asio::error::would_block || error == asio::error::try_again) {
                std::this_thread::sleep_for(std::chrono::milliseconds{10});
                continue;
            }
            if (error) {
                break;
            }
            if (std::string{buffer.data(), received} != "alpacadiscovery1") {
                continue;
            }
            socket.send_to(asio::buffer(response), sender, 0, error);
        }
    }

    asio::io_context context;
    udp::socket socket{context};
    std::atomic_bool running{false};
    std::thread worker;
    std::string response;
};

DiscoveryResponder::DiscoveryResponder() : impl_(std::make_unique<Impl>()) {}
DiscoveryResponder::~DiscoveryResponder() = default;

bool DiscoveryResponder::start(std::uint16_t alpaca_port, std::uint16_t discovery_port) {
    return impl_->start(alpaca_port, discovery_port);
}

void DiscoveryResponder::stop() {
    impl_->stop();
}

}