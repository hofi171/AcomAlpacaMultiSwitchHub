#include "alpaca/profile_store.hpp"

#include <filesystem>
#include <fstream>
#include <iostream>
#include <stdexcept>
#include <string>

namespace {

void require(bool condition, const std::string& message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

alpaca::ProfileDocument sample_document() {
    alpaca::RemoteSwitchDevice device{
        "switch-a",
        "remote-switch-guid",
        "Observatory relays",
        "Obs",
        "192.168.1.20",
        11111,
        0,
        true,
        {{0, "Dome light", "Main dome light", true, 0.0, 1.0, 0.25}}
    };
    return {1, "Night", {{"Night", {device}}, {"Day", {}}}};
}

void test_round_trip_and_replace() {
    const auto path = std::filesystem::temp_directory_path() / "alpaca-hub-profile-store-test.json";
    std::error_code ignored;
    std::filesystem::remove(path, ignored);
    std::filesystem::remove(path.string() + ".tmp", ignored);

    auto document = sample_document();
    alpaca::ProfileStore::save(path, document);
    auto loaded = alpaca::ProfileStore::load(path);
    require(loaded.active_profile == "Night", "Active profile did not round-trip.");
    require(alpaca::active_profile(loaded).devices.size() == 1, "Remote device did not round-trip.");
        require(alpaca::active_profile(loaded).devices.front().unique_id == "remote-switch-guid",
            "Remote UniqueID did not round-trip.");
            require(alpaca::active_profile(loaded).devices.front().short_name == "Obs",
                "Device short name did not round-trip.");
    require(alpaca::active_profile(loaded).devices.front().channels.front().name == "Dome light",
            "Channel metadata did not round-trip.");
        require(alpaca::active_profile(loaded).devices.front().channels.front().step == 0.25,
            "Switch step did not round-trip.");

    loaded.active_profile = "Day";
    alpaca::ProfileStore::save(path, loaded);
    require(alpaca::ProfileStore::load(path).active_profile == "Day", "Existing file was not replaced.");

    std::filesystem::remove(path, ignored);
}

void test_loads_profiles_without_unique_id() {
        const auto path = std::filesystem::temp_directory_path() / "alpaca-hub-legacy-profile-test.json";
        {
                std::ofstream output(path, std::ios::binary | std::ios::trunc);
                output << R"({
    "schemaVersion": 1,
    "activeProfile": "Default",
    "profiles": [{
        "name": "Default",
        "devices": [{
            "id": "switch-old",
            "name": "Legacy switch",
            "host": "192.168.1.25",
            "port": 11111,
            "deviceNumber": 0,
            "enabled": true,
            "channels": []
        }]
    }]
})";
        }
        const auto loaded = alpaca::ProfileStore::load(path);
        require(loaded.profiles.front().devices.front().unique_id.empty(),
                        "Legacy profile without UniqueID was not accepted.");
            require(loaded.profiles.front().devices.front().short_name.empty(),
                "Legacy profile without a short name was not accepted.");
        std::error_code ignored;
        std::filesystem::remove(path, ignored);
}

void test_rejects_invalid_document() {
    auto document = sample_document();
    document.active_profile = "Missing";
    const auto errors = alpaca::validate_profile_document(document);
    require(!errors.empty(), "Invalid active profile was accepted.");
}

}

int main() {
    try {
        test_round_trip_and_replace();
        test_loads_profiles_without_unique_id();
        test_rejects_invalid_document();
        std::cout << "Profile store tests passed.\n";
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << "Profile store test failed: " << exception.what() << '\n';
        return 1;
    }
}