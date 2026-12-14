#include "alpaca/profile_store.hpp"

#include <algorithm>
#include <cmath>
#include <fstream>
#include <set>
#include <sstream>
#include <stdexcept>
#include <system_error>
#include <utility>

#include <nlohmann/json.hpp>

#ifdef _WIN32
#include <windows.h>
#endif

namespace alpaca {
namespace {

using json = nlohmann::json;

std::string normalized(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
        if (ch >= 'A' && ch <= 'Z') {
            return static_cast<char>(ch - 'A' + 'a');
        }
        return static_cast<char>(ch);
    });
    return value;
}

json serialize(const ProfileDocument& document) {
    json profiles = json::array();
    for (const auto& profile : document.profiles) {
        json devices = json::array();
        for (const auto& device : profile.devices) {
            json channels = json::array();
            for (const auto& channel : device.channels) {
                channels.push_back({
                    {"index", channel.index},
                    {"name", channel.name},
                    {"description", channel.description},
                    {"canWrite", channel.can_write},
                    {"minValue", channel.min_value},
                    {"maxValue", channel.max_value},
                    {"step", channel.step}
                });
            }
            devices.push_back({
                {"id", device.id},
                {"uniqueID", device.unique_id},
                {"name", device.name},
                {"shortName", device.short_name},
                {"host", device.host},
                {"port", device.port},
                {"deviceNumber", device.device_number},
                {"enabled", device.enabled},
                {"channels", std::move(channels)}
            });
        }
        profiles.push_back({{"name", profile.name}, {"devices", std::move(devices)}});
    }

    return {
        {"schemaVersion", document.schema_version},
        {"activeProfile", document.active_profile},
        {"profiles", std::move(profiles)}
    };
}

ProfileDocument deserialize(const json& value) {
    ProfileDocument document;
    document.schema_version = value.at("schemaVersion").get<std::uint32_t>();
    document.active_profile = value.at("activeProfile").get<std::string>();
    document.profiles.clear();

    for (const auto& profile_json : value.at("profiles")) {
        Profile profile;
        profile.name = profile_json.at("name").get<std::string>();

        for (const auto& device_json : profile_json.at("devices")) {
            RemoteSwitchDevice device;
            device.id = device_json.at("id").get<std::string>();
            device.unique_id = device_json.value("uniqueID", std::string{});
            device.name = device_json.at("name").get<std::string>();
            device.short_name = device_json.value("shortName", std::string{});
            device.host = device_json.at("host").get<std::string>();
            device.port = device_json.at("port").get<std::uint16_t>();
            device.device_number = device_json.at("deviceNumber").get<std::uint32_t>();
            device.enabled = device_json.at("enabled").get<bool>();

            for (const auto& channel_json : device_json.at("channels")) {
                device.channels.push_back({
                    channel_json.at("index").get<std::uint32_t>(),
                    channel_json.at("name").get<std::string>(),
                    channel_json.at("description").get<std::string>(),
                    channel_json.at("canWrite").get<bool>(),
                    channel_json.at("minValue").get<double>(),
                    channel_json.at("maxValue").get<double>(),
                    channel_json.value("step", 1.0)
                });
            }
            profile.devices.push_back(std::move(device));
        }
        document.profiles.push_back(std::move(profile));
    }

    return document;
}

void replace_file(const std::filesystem::path& temporary_path, const std::filesystem::path& path) {
#ifdef _WIN32
    if (!MoveFileExW(temporary_path.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        throw std::filesystem::filesystem_error(
            "Unable to replace profile file",
            temporary_path,
            path,
            std::error_code(static_cast<int>(GetLastError()), std::system_category()));
    }
#else
    std::filesystem::rename(temporary_path, path);
#endif
}

}

std::vector<std::string> validate_profile_document(const ProfileDocument& document) {
    std::vector<std::string> errors;
    if (document.schema_version != 1) {
        errors.emplace_back("Unsupported profile schema version.");
    }
    if (document.profiles.empty()) {
        errors.emplace_back("At least one profile is required.");
        return errors;
    }

    std::set<std::string> profile_names;
    bool active_profile_exists = false;
    for (const auto& profile : document.profiles) {
        const auto key = normalized(profile.name);
        if (profile.name.empty()) {
            errors.emplace_back("Profile names must not be empty.");
        } else if (!profile_names.insert(key).second) {
            errors.emplace_back("Profile names must be unique, ignoring case.");
        }
        active_profile_exists = active_profile_exists || key == normalized(document.active_profile);

        std::set<std::string> device_ids;
        std::set<std::string> endpoint_keys;
        for (const auto& device : profile.devices) {
            if (device.id.empty()) {
                errors.emplace_back("Remote device IDs must not be empty.");
            } else if (!device_ids.insert(device.id).second) {
                errors.emplace_back("Remote device IDs must be unique within a profile.");
            }
            if (device.name.empty() || device.host.empty()) {
                errors.emplace_back("Remote device names and hosts must not be empty.");
            }
            if (device.port == 0) {
                errors.emplace_back("Remote device ports must be between 1 and 65535.");
            }

            std::ostringstream endpoint;
            endpoint << normalized(device.host) << ':' << device.port << '/' << device.device_number;
            if (!endpoint_keys.insert(endpoint.str()).second) {
                errors.emplace_back("A remote Switch endpoint is listed more than once in a profile.");
            }

            std::set<std::uint32_t> channel_indices;
            for (const auto& channel : device.channels) {
                if (!channel_indices.insert(channel.index).second) {
                    errors.emplace_back("Remote channel indices must be unique within a device.");
                }
                if (!std::isfinite(channel.min_value) || !std::isfinite(channel.max_value) ||
                    channel.min_value > channel.max_value) {
                    errors.emplace_back("Remote channel value ranges must be finite and ordered.");
                }
            }
        }
    }

    if (!active_profile_exists) {
        errors.emplace_back("The active profile must refer to a configured profile.");
    }
    return errors;
}

const Profile& active_profile(const ProfileDocument& document) {
    const auto target = normalized(document.active_profile);
    const auto found = std::find_if(document.profiles.begin(), document.profiles.end(), [&](const Profile& profile) {
        return normalized(profile.name) == target;
    });
    if (found == document.profiles.end()) {
        throw std::invalid_argument("The active profile does not exist.");
    }
    return *found;
}

ProfileDocument ProfileStore::load(const std::filesystem::path& path) {
    std::ifstream input(path, std::ios::binary);
    if (!input) {
        throw std::runtime_error("Unable to open profile file: " + path.string());
    }

    json value;
    input >> value;
    auto document = deserialize(value);
    const auto errors = validate_profile_document(document);
    if (!errors.empty()) {
        throw std::invalid_argument("Invalid profile file: " + errors.front());
    }
    return document;
}

void ProfileStore::save(const std::filesystem::path& path, const ProfileDocument& document) {
    const auto errors = validate_profile_document(document);
    if (!errors.empty()) {
        throw std::invalid_argument("Invalid profile document: " + errors.front());
    }

    if (!path.parent_path().empty()) {
        std::filesystem::create_directories(path.parent_path());
    }
    auto temporary_path = path;
    temporary_path += ".tmp";

    {
        std::ofstream output(temporary_path, std::ios::binary | std::ios::trunc);
        if (!output) {
            throw std::runtime_error("Unable to create temporary profile file: " + temporary_path.string());
        }
        output << serialize(document).dump(2) << '\n';
        output.flush();
        if (!output) {
            throw std::runtime_error("Unable to write profile file: " + temporary_path.string());
        }
    }

    replace_file(temporary_path, path);
}

}