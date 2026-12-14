
#include "alpaca/profile_store.hpp"
#include "alpaca/remote_client.hpp"

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <string>
#include <vector>

namespace alpaca {

struct VirtualSwitchChannel {
    std::uint32_t id{};
    bool connection_status{};
    std::string name;
    std::string description;
    bool can_write{};
    double min_value{};
    double max_value{1.0};
    double step{1.0};
    RemoteSwitchDevice remote_device;
    std::uint32_t remote_channel_id{};
};

class SwitchHub {
public:
    SwitchHub(ProfileDocument& document, std::mutex& document_mutex, std::filesystem::path profile_path);

    std::uint32_t max_switch() const;
    VirtualSwitchChannel channel(std::uint32_t virtual_id) const;
    double switch_step(std::uint32_t virtual_id) const;
    bool all_connected() const;
    void connect_all() const;
    void disconnect_all() const;
    bool get_switch(std::uint32_t virtual_id) const;
    double get_switch_value(std::uint32_t virtual_id) const;
    void set_switch(std::uint32_t virtual_id, bool state) const;
    void set_switch_value(std::uint32_t virtual_id, double value) const;
    void set_switch_name(std::uint32_t virtual_id, const std::string& name);

private:
    std::vector<RemoteSwitchDevice> active_devices() const;
    std::vector<VirtualSwitchChannel> channels() const;

    ProfileDocument& document_;
    std::mutex& document_mutex_;
    std::filesystem::path profile_path_;
    RemoteAlpacaClient remote_client_;
};

}