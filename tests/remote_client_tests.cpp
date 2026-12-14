#include "alpaca/remote_client.hpp"

#include <chrono>
#include <stdexcept>
#include <string>
#include <thread>

#include <httplib.h>
#include <nlohmann/json.hpp>

namespace {

using json = nlohmann::json;

void require(bool condition, const std::string& message) {
    if (!condition) {
        throw std::runtime_error(message);
    }
}

void respond_value(httplib::Response& response, const json& value) {
    response.set_content(json{
        {"Value", value},
        {"ClientTransactionID", 0},
        {"ServerTransactionID", 1},
        {"ErrorNumber", 0},
        {"ErrorMessage", ""}
    }.dump(), "application/json");
}

void test_filters_and_reads_switch_metadata() {
    httplib::Server fake_server;
    fake_server.Get("/management/v1/configureddevices", [](const httplib::Request&, httplib::Response& response) {
        respond_value(response, json::array({
            {{"DeviceName", "Camera"}, {"DeviceType", "Camera"}, {"DeviceNumber", 0}},
            {{"DeviceName", "Main relay bank"}, {"DeviceType", "Switch"}, {"DeviceNumber", 1}, {"UniqueID", "remote-switch-guid"}}
        }));
    });
    fake_server.Get("/api/v1/switch/1/maxswitch", [](const httplib::Request&, httplib::Response& response) {
        respond_value(response, 1);
    });
    fake_server.Get("/api/v1/switch/1/getswitchname", [](const httplib::Request& request, httplib::Response& response) {
        require(request.get_param_value("Id") == "0", "Wrong channel ID requested for name.");
        respond_value(response, "Pier lights");
    });
    fake_server.Get("/api/v1/switch/1/getswitchdescription", [](const httplib::Request&, httplib::Response& response) {
        respond_value(response, "Pier illumination");
    });
    fake_server.Get("/api/v1/switch/1/canwrite", [](const httplib::Request&, httplib::Response& response) {
        respond_value(response, true);
    });
    fake_server.Get("/api/v1/switch/1/minswitchvalue", [](const httplib::Request&, httplib::Response& response) {
        respond_value(response, 0.0);
    });
    fake_server.Get("/api/v1/switch/1/maxswitchvalue", [](const httplib::Request&, httplib::Response& response) {
        respond_value(response, 1.0);
    });
    fake_server.Get("/api/v1/switch/1/switchstep", [](const httplib::Request& request, httplib::Response& response) {
        require(request.get_param_value("Id") == "0", "Wrong channel ID requested for step.");
        respond_value(response, 0.25);
    });

    const auto port = fake_server.bind_to_any_port("127.0.0.1");
    require(port > 0, "Could not bind fake Alpaca server.");
    std::thread server_thread([&fake_server] { fake_server.listen_after_bind(); });

    try {
        alpaca::RemoteAlpacaClient client;
        std::vector<alpaca::RemoteSwitchDevice> devices;
        const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds{3};
        std::string last_error;
        while (std::chrono::steady_clock::now() < deadline) {
            try {
                devices = client.probe_switches("127.0.0.1", static_cast<std::uint16_t>(port));
                break;
            } catch (const std::exception& exception) {
                last_error = exception.what();
                std::this_thread::sleep_for(std::chrono::milliseconds{20});
            }
        }
        fake_server.stop();
        server_thread.join();
        require(devices.size() == 1, "Non-Switch configured device was not filtered out: " + last_error);
        require(devices.front().device_number == 1, "Wrong Switch device number returned.");
        require(devices.front().unique_id == "remote-switch-guid", "Remote UniqueID was not retained.");
        require(devices.front().channels.size() == 1, "Switch channel count was not probed.");
        require(devices.front().channels.front().name == "Pier lights", "Switch channel name was not read.");
        require(devices.front().channels.front().can_write, "Switch writability was not read.");
        require(devices.front().channels.front().step == 0.25, "Switch step was not read.");
    } catch (...) {
        fake_server.stop();
        if (server_thread.joinable()) server_thread.join();
        throw;
    }
}

}

int main() {
    test_filters_and_reads_switch_metadata();
    return 0;
}