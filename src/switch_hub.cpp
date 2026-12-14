#include "alpaca/switch_hub.hpp"

#include <algorithm>
#include <cmath>
#include <limits>
#include <stdexcept>
#include <utility>

namespace alpaca {
namespace {

Profile* find_active_profile(ProfileDocument& document) {
    const auto target = document.active_profile;
    const auto found = std::find_if(document.profiles.begin(), document.profiles.end(), [&](const Profile& profile) {
        return profile.name == target;
    });
    return found == document.profiles.end() ? nullptr : &*found;
}

}

SwitchHub::SwitchHub(
    ProfileDocument& document,
    std::mutex& document_mutex,
    std::filesystem::path profile_path)
    : document_(document),
      document_mutex_(document_mutex),
      profile_path_(std::move(profile_path)) {}

std::vector<RemoteSwitchDevice> SwitchHub::active_devices() const {
    std::lock_guard lock{document_mutex_};
    const auto& profile = active_profile(document_);
    return profile.devices;
}

std::vector<VirtualSwitchChannel> SwitchHub::channels() const {
    const auto devices = active_devices();
    std::vector<VirtualSwitchChannel> result;

    for (const auto& device : devices) {
        if (!device.enabled) {
            continue;
        }
        if (result.size() >= std::numeric_limits<std::uint32_t>::max()) {
            throw std::overflow_error("The configured Switch channel count exceeds the Alpaca limit.");
        }
        const auto device_label = device.short_name.empty() ? device.name : device.short_name;
        result.push_back({
            static_cast<std::uint32_t>(result.size()),
            true,
            device_label + " Connected",
            "On when this remote Switch device is connected.",
            false,
            0.0,
            1.0,
            1.0,
            device,
            0
        });
    }

    for (const auto& device : devices) {
        if (!device.enabled) {
            continue;
        }
        for (const auto& metadata : device.channels) {
            if (result.size() >= std::numeric_limits<std::uint32_t>::max()) {
                throw std::overflow_error("The configured Switch channel count exceeds the Alpaca limit.");
            }
            const auto channel_name = device.short_name.empty()
                ? metadata.name
                : device.short_name + " - " + metadata.name;
            result.push_back({
                static_cast<std::uint32_t>(result.size()),
                false,
                channel_name,
                metadata.description,
                metadata.can_write,
                metadata.min_value,
                metadata.max_value,
                metadata.step,
                device,
                metadata.index
            });
        }
    }
    result.push_back({
        static_cast<std::uint32_t>(result.size()),
        true,
        "All Switch Devices Connected",
        "On when every enabled remote Switch device is connected.",
        false,
        0.0,
        1.0,
        1.0,
        {},
        0
    });
    return result;
}

std::uint32_t SwitchHub::max_switch() const {
    return static_cast<std::uint32_t>(channels().size());
}

VirtualSwitchChannel SwitchHub::channel(std::uint32_t virtual_id) const {
    const auto mapping = channels();
    if (virtual_id >= mapping.size()) {
        throw std::out_of_range("Switch Id is outside the configured range.");
    }
    return mapping[virtual_id];
}

bool SwitchHub::all_connected() const {
    const auto devices = active_devices();
    bool has_enabled_device = false;
    for (const auto& device : devices) {
        if (!device.enabled) {
            continue;
        }
        has_enabled_device = true;
        if (!remote_client_.is_device_connected(device.host, device.port, device.device_number)) {
            return false;
        }
    }
    return has_enabled_device;
}

void SwitchHub::connect_all() const {
    const auto devices = active_devices();
    for (const auto& device : devices) {
        if (device.enabled && !remote_client_.ensure_connected(device.host, device.port, device.device_number)) {
            throw std::runtime_error("Unable to connect remote Switch device: " + device.name);
        }
    }
}

void SwitchHub::disconnect_all() const {
    const auto devices = active_devices();
    std::string first_error;
    for (const auto& device : devices) {
        if (!device.enabled) {
            continue;
        }
        try {
            remote_client_.disconnect_device(device.host, device.port, device.device_number);
        } catch (const std::exception& exception) {
            if (first_error.empty()) {
                first_error = exception.what();
            }
        }
    }
    if (!first_error.empty()) {
        throw std::runtime_error(first_error);
    }
}

bool SwitchHub::get_switch(std::uint32_t virtual_id) const {
    const auto mapped = channel(virtual_id);
    if (mapped.connection_status) {
        if (!mapped.remote_device.id.empty()) {
            return remote_client_.is_device_connected(
                mapped.remote_device.host,
                mapped.remote_device.port,
                mapped.remote_device.device_number);
        }
        return all_connected();
    }
    return remote_client_.get_switch_state(
        mapped.remote_device.host,
        mapped.remote_device.port,
        mapped.remote_device.device_number,
        mapped.remote_channel_id);
}

double SwitchHub::get_switch_value(std::uint32_t virtual_id) const {
    const auto mapped = channel(virtual_id);
    if (mapped.connection_status) {
        return get_switch(virtual_id) ? 1.0 : 0.0;
    }
    return remote_client_.get_switch_value(
        mapped.remote_device.host,
        mapped.remote_device.port,
        mapped.remote_device.device_number,
        mapped.remote_channel_id);
}

void SwitchHub::set_switch(std::uint32_t virtual_id, bool state) const {
    const auto mapped = channel(virtual_id);
    if (mapped.connection_status || !mapped.can_write) {
        throw std::invalid_argument("This virtual Switch channel is read-only.");
    }
    remote_client_.set_switch_state(
        mapped.remote_device.host,
        mapped.remote_device.port,
        mapped.remote_device.device_number,
        mapped.remote_channel_id,
        state);
}

void SwitchHub::set_switch_value(std::uint32_t virtual_id, double value) const {
    const auto mapped = channel(virtual_id);
    if (mapped.connection_status || !mapped.can_write) {
        throw std::invalid_argument("This virtual Switch channel is read-only.");
    }
    if (!std::isfinite(value) || value < mapped.min_value || value > mapped.max_value) {
        throw std::invalid_argument("Value is outside the virtual Switch channel range.");
    }
    remote_client_.set_switch_value(
        mapped.remote_device.host,
        mapped.remote_device.port,
        mapped.remote_device.device_number,
        mapped.remote_channel_id,
        value);
}

void SwitchHub::set_switch_name(std::uint32_t virtual_id, const std::string& name) {
    if (name.empty()) {
        throw std::invalid_argument("Switch name must not be empty.");
    }
    const auto mapped = channel(virtual_id);
    if (mapped.connection_status) {
        throw std::invalid_argument("The connection-status channel cannot be renamed.");
    }

    std::lock_guard lock{document_mutex_};
    auto updated = document_;
    auto* profile = find_active_profile(updated);
    if (profile == nullptr) {
        throw std::logic_error("The active profile does not exist.");
    }
    const auto device = std::find_if(profile->devices.begin(), profile->devices.end(), [&](const RemoteSwitchDevice& item) {
        return item.id == mapped.remote_device.id;
    });
    if (device == profile->devices.end()) {
        throw std::logic_error("The remote Switch device is no longer in the active profile.");
    }
    const auto channel_metadata = std::find_if(
        device->channels.begin(), device->channels.end(), [&](const SwitchChannelMetadata& item) {
            return item.index == mapped.remote_channel_id;
        });
    if (channel_metadata == device->channels.end()) {
        throw std::logic_error("The remote Switch channel is no longer in the active profile.");
    }
    channel_metadata->name = name;
    ProfileStore::save(profile_path_, updated);
    document_ = std::move(updated);
}

double SwitchHub::switch_step(std::uint32_t virtual_id) const {
    return channel(virtual_id).step;
}

}