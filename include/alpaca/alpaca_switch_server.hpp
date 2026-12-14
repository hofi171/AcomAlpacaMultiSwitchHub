#ifndef FB985851_98F4_4044_B69E_9EEAA8CF97D5
#define FB985851_98F4_4044_B69E_9EEAA8CF97D5

#include "alpaca/discovery_responder.hpp"
#include "alpaca/switch_hub.hpp"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <thread>

#include <httplib.h>
#include <nlohmann/json.hpp>

namespace alpaca {

class AlpacaSwitchServer {
public:
    AlpacaSwitchServer(
        ProfileDocument& document,
        std::mutex& document_mutex,
        std::filesystem::path profile_path,
        std::filesystem::path web_root = "web",
        std::uint16_t configuration_port = 8080);
    ~AlpacaSwitchServer();

    AlpacaSwitchServer(const AlpacaSwitchServer&) = delete;
    AlpacaSwitchServer& operator=(const AlpacaSwitchServer&) = delete;

    std::uint16_t start(std::uint16_t port = 11111, bool enable_discovery = true);
    void stop();

private:
    void register_routes();
    void handle_value(
        const httplib::Request& request,
        httplib::Response& response,
        const std::function<nlohmann::json()>& operation);
    void handle_method(
        const httplib::Request& request,
        httplib::Response& response,
        const std::function<void()>& operation);
    void send_success(
        const httplib::Request& request,
        httplib::Response& response,
        const nlohmann::json* value);
    void send_error(
        const httplib::Request& request,
        httplib::Response& response,
        std::int32_t error_number,
        const std::string& message);

    SwitchHub hub_;
    httplib::Server server_;
    DiscoveryResponder discovery_responder_;
    std::thread server_thread_;
    std::atomic<std::uint32_t> transaction_id_{1};
    std::uint16_t port_{};
    std::string setup_html_;
};

}


#endif /* FB985851_98F4_4044_B69E_9EEAA8CF97D5 */
