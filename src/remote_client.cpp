#include "alpaca/remote_client.hpp"

#include <algorithm>
#include <cctype>
#include <cmath>
#include <iomanip>
#include <limits>
#include <sstream>
#include <stdexcept>
#include <string>
#include <thread>

#include <httplib.h>
#include <nlohmann/json.hpp>

namespace alpaca {
namespace {

using json = nlohmann::json;

json request_alpaca(
    const std::string& host,
    std::uint16_t port,
    const std::string& path,
    const std::string* form_body = nullptr) {
    httplib::Client client(host, static_cast<int>(port));
    client.set_connection_timeout(1, 0);
    client.set_read_timeout(2, 0);
    client.set_write_timeout(1, 0);

    const auto response = form_body == nullptr
        ? client.Get(path)
        : client.Put(path, *form_body, "application/x-www-form-urlencoded");
    if (!response) {
        throw std::runtime_error("Connection failed while requesting " + path);
    }
    if (response->status != 200) {
        throw std::runtime_error("Alpaca endpoint returned HTTP " + std::to_string(response->status));
    }

    json body;
    try {
        body = json::parse(response->body);
    } catch (const json::exception& exception) {
        throw std::runtime_error("Alpaca endpoint returned invalid JSON: " + std::string{exception.what()});
    }

    if (body.value("ErrorNumber", -1) != 0) {
        throw std::runtime_error("Alpaca error: " + body.value("ErrorMessage", std::string{"Unknown error"}));
    }
    return body;
}

json get_alpaca_value(const std::string& host, std::uint16_t port, const std::string& path) {
    const auto body = request_alpaca(host, port, path);
    if (!body.contains("Value")) {
        throw std::runtime_error("Alpaca response is missing Value.");
    }
    return body.at("Value");
}

void put_alpaca(
    const std::string& host,
    std::uint16_t port,
    const std::string& path,
    const std::string& body) {
    request_alpaca(host, port, path, &body);
}

std::string lower_ascii(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return value;
}

std::string endpoint_id(const std::string& host, std::uint16_t port, std::uint32_t device_number) {
    return host + ":" + std::to_string(port) + "/" + std::to_string(device_number);
}

}

std::vector<RemoteSwitchDevice> RemoteAlpacaClient::probe_switches(
    const std::string& host,
    std::uint16_t port) const {
    if (host.empty() || port == 0) {
        throw std::invalid_argument("A non-empty host and non-zero Alpaca port are required.");
    }

    const auto configured_devices = get_alpaca_value(host, port, "/management/v1/configureddevices");
    if (!configured_devices.is_array()) {
        throw std::runtime_error("Management configureddevices Value is not an array.");
    }

    std::vector<RemoteSwitchDevice> switches;
    for (const auto& configured_device : configured_devices) {
        if (!configured_device.is_object() || !configured_device.contains("DeviceType") ||
            lower_ascii(configured_device.at("DeviceType").get<std::string>()) != "switch") {
            continue;
        }

        const auto device_number = configured_device.at("DeviceNumber").get<std::uint32_t>();
        std::string name = configured_device.value("DeviceName", std::string{});
        const auto unique_id = configured_device.value("UniqueID", std::string{});
        if (name.empty()) {
            name = "Switch " + std::to_string(device_number);
        }
        try {
            switches.push_back(probe_switch(host, port, device_number, std::move(name), unique_id));
        } catch (const std::exception&) {
            // A server can list a device that is temporarily unavailable; keep probing its peers.
        }
    }
    return switches;
}

RemoteSwitchDevice RemoteAlpacaClient::probe_switch(
    const std::string& host,
    std::uint16_t port,
    std::uint32_t device_number,
    std::string display_name,
    std::string unique_id) const {
    if (host.empty() || port == 0) {
        throw std::invalid_argument("A non-empty host and non-zero Alpaca port are required.");
    }

    const auto base = "/api/v1/switch/" + std::to_string(device_number) + "/";
    const auto max_switch_json = get_alpaca_value(host, port, base + "maxswitch");
    const auto max_switch = max_switch_json.get<std::int64_t>();
    if (max_switch < 0 || max_switch > 4096) {
        throw std::runtime_error("Remote MaxSwitch is outside the supported range.");
    }

    RemoteSwitchDevice device;
    device.id = endpoint_id(host, port, device_number);
    device.unique_id = std::move(unique_id);
    device.host = host;
    device.port = port;
    device.device_number = device_number;
    device.enabled = true;
    device.name = std::move(display_name);
    for (std::int64_t index = 0; index < max_switch; ++index) {
        const auto id = std::to_string(index);
        SwitchChannelMetadata channel;
        channel.index = static_cast<std::uint32_t>(index);
        channel.name = get_alpaca_value(host, port, base + "getswitchname?Id=" + id).get<std::string>();
        channel.description = get_alpaca_value(host, port, base + "getswitchdescription?Id=" + id).get<std::string>();
        channel.can_write = get_alpaca_value(host, port, base + "canwrite?Id=" + id).get<bool>();
        channel.min_value = get_alpaca_value(host, port, base + "minswitchvalue?Id=" + id).get<double>();
        channel.max_value = get_alpaca_value(host, port, base + "maxswitchvalue?Id=" + id).get<double>();
        try {
            channel.step = get_alpaca_value(host, port, base + "switchstep?Id=" + id).get<double>();
        } catch (const std::exception&) {
            channel.step = 1.0;
        }
        if (channel.min_value > channel.max_value) {
            throw std::runtime_error("Remote Switch reports an invalid value range.");
        }
        device.channels.push_back(std::move(channel));
    }
    return device;
}

bool RemoteAlpacaClient::is_reachable(const std::string& host, std::uint16_t port) const {
    try {
        return get_alpaca_value(host, port, "/management/apiversions").is_array();
    } catch (const std::exception&) {
        return false;
    }
}

bool RemoteAlpacaClient::is_device_connected(
    const std::string& host,
    std::uint16_t port,
    std::uint32_t device_number) const {
    try {
        const auto path = "/api/v1/switch/" + std::to_string(device_number) + "/connected";
        return get_alpaca_value(host, port, path).get<bool>();
    } catch (const std::exception&) {
        return false;
    }
}

bool RemoteAlpacaClient::ensure_connected(
    const std::string& host,
    std::uint16_t port,
    std::uint32_t device_number) const {
    if (is_device_connected(host, port, device_number)) {
        return true;
    }

    const auto base = "/api/v1/switch/" + std::to_string(device_number) + "/";
    try {
        put_alpaca(host, port, base + "connect", "ClientID=1&ClientTransactionID=1");
    } catch (const std::exception&) {
        return false;
    }

    for (int attempt = 0; attempt < 10; ++attempt) {
        std::this_thread::sleep_for(std::chrono::milliseconds{100});
        if (is_device_connected(host, port, device_number)) {
            return true;
        }
    }
    return false;
}

void RemoteAlpacaClient::disconnect_device(
    const std::string& host,
    std::uint16_t port,
    std::uint32_t device_number) const {
    const auto path = "/api/v1/switch/" + std::to_string(device_number) + "/disconnect";
    put_alpaca(host, port, path, "ClientID=1&ClientTransactionID=1");
}

bool RemoteAlpacaClient::get_switch_state(
    const std::string& host,
    std::uint16_t port,
    std::uint32_t device_number,
    std::uint32_t channel_id) const {
    if (!ensure_connected(host, port, device_number)) {
        throw std::runtime_error("Remote Alpaca Switch is not connected.");
    }
    const auto path = "/api/v1/switch/" + std::to_string(device_number) +
        "/getswitch?Id=" + std::to_string(channel_id);
    return get_alpaca_value(host, port, path).get<bool>();
}

double RemoteAlpacaClient::get_switch_value(
    const std::string& host,
    std::uint16_t port,
    std::uint32_t device_number,
    std::uint32_t channel_id) const {
    if (!ensure_connected(host, port, device_number)) {
        throw std::runtime_error("Remote Alpaca Switch is not connected.");
    }
    const auto path = "/api/v1/switch/" + std::to_string(device_number) +
        "/getswitchvalue?Id=" + std::to_string(channel_id);
    return get_alpaca_value(host, port, path).get<double>();
}

void RemoteAlpacaClient::set_switch_state(
    const std::string& host,
    std::uint16_t port,
    std::uint32_t device_number,
    std::uint32_t channel_id,
    bool state) const {
    if (!ensure_connected(host, port, device_number)) {
        throw std::runtime_error("Remote Alpaca Switch is not connected.");
    }
    const auto path = "/api/v1/switch/" + std::to_string(device_number) + "/setswitch";
    const auto body = "Id=" + std::to_string(channel_id) + "&State=" + (state ? "true" : "false");
    put_alpaca(host, port, path, body);
}

void RemoteAlpacaClient::set_switch_value(
    const std::string& host,
    std::uint16_t port,
    std::uint32_t device_number,
    std::uint32_t channel_id,
    double value) const {
    if (!ensure_connected(host, port, device_number)) {
        throw std::runtime_error("Remote Alpaca Switch is not connected.");
    }
    if (!std::isfinite(value)) {
        throw std::invalid_argument("Switch values must be finite.");
    }
    std::ostringstream value_text;
    value_text << std::setprecision(std::numeric_limits<double>::max_digits10) << value;
    const auto path = "/api/v1/switch/" + std::to_string(device_number) + "/setswitchvalue";
    const auto body = "Id=" + std::to_string(channel_id) + "&Value=" + value_text.str();
    put_alpaca(host, port, path, body);
}

}