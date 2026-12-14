#ifndef F74875B1_18F9_4AB9_B617_3B9849D7A775
#define F74875B1_18F9_4AB9_B617_3B9849D7A775

#include "alpaca/profile_store.hpp"

#include <chrono>
#include <cstdint>
#include <string>
#include <vector>

namespace alpaca {

class RemoteAlpacaClient {
public:
    std::vector<RemoteSwitchDevice> discover_switches(
        std::chrono::milliseconds discovery_window = std::chrono::milliseconds{3000}) const;
    std::vector<RemoteSwitchDevice> probe_switches(const std::string& host, std::uint16_t port) const;
    RemoteSwitchDevice probe_switch(
        const std::string& host,
        std::uint16_t port,
        std::uint32_t device_number,
        std::string display_name = {},
        std::string unique_id = {}) const;
    bool is_reachable(const std::string& host, std::uint16_t port) const;
    bool is_device_connected(const std::string& host, std::uint16_t port, std::uint32_t device_number) const;
    bool ensure_connected(const std::string& host, std::uint16_t port, std::uint32_t device_number) const;
    void disconnect_device(const std::string& host, std::uint16_t port, std::uint32_t device_number) const;
    bool get_switch_state(
        const std::string& host,
        std::uint16_t port,
        std::uint32_t device_number,
        std::uint32_t channel_id) const;
    double get_switch_value(
        const std::string& host,
        std::uint16_t port,
        std::uint32_t device_number,
        std::uint32_t channel_id) const;
    void set_switch_state(
        const std::string& host,
        std::uint16_t port,
        std::uint32_t device_number,
        std::uint32_t channel_id,
        bool state) const;
    void set_switch_value(
        const std::string& host,
        std::uint16_t port,
        std::uint32_t device_number,
        std::uint32_t channel_id,
        double value) const;
};

}


#endif /* F74875B1_18F9_4AB9_B617_3B9849D7A775 */
