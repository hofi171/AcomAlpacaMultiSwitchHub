#include "alpaca/alpaca_switch_server.hpp"
#include "alpaca/configuration_server.hpp"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <iostream>
#include <mutex>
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

void respond_method(httplib::Response& response) {
    response.set_content(json{
        {"ClientTransactionID", 0},
        {"ServerTransactionID", 1},
        {"ErrorNumber", 0},
        {"ErrorMessage", ""}
    }.dump(), "application/json");
}

class FakeRemoteServer {
public:
    FakeRemoteServer(
        std::atomic_bool& switch_state,
        std::atomic<double>& switch_value,
        std::atomic_bool& connected,
        std::atomic_int& connect_count)
        : switch_state_(switch_state),
          switch_value_(switch_value),
          connected_(connected),
          connect_count_(connect_count) {
        server_.Get("/management/apiversions", [](const httplib::Request&, httplib::Response& response) {
            respond_value(response, json::array({1}));
        });
        server_.Get("/api/v1/switch/2/connected", [this](const httplib::Request&, httplib::Response& response) {
            respond_value(response, connected_.load());
        });
        server_.Get("/api/v1/switch/3/connected", [](const httplib::Request&, httplib::Response& response) {
            respond_value(response, false);
        });
        server_.Put("/api/v1/switch/2/connect", [this](const httplib::Request&, httplib::Response& response) {
            ++connect_count_;
            connected_.store(true);
            respond_method(response);
        });
        server_.Put("/api/v1/switch/2/disconnect", [this](const httplib::Request&, httplib::Response& response) {
            connected_.store(false);
            respond_method(response);
        });
        server_.Get("/api/v1/switch/2/getswitch", [this](const httplib::Request&, httplib::Response& response) {
            respond_value(response, switch_state_.load());
        });
        server_.Get("/api/v1/switch/2/getswitchvalue", [this](const httplib::Request&, httplib::Response& response) {
            respond_value(response, switch_value_.load());
        });
        server_.Put("/api/v1/switch/2/setswitch", [this](const httplib::Request& request, httplib::Response& response) {
            if (request.get_param_value("Id") != "4") {
                response.status = 400;
                return;
            }
            const auto state = request.get_param_value("State");
            if (state != "true" && state != "false") {
                response.status = 400;
                return;
            }
            switch_state_.store(state == "true");
            respond_method(response);
        });
        server_.Put("/api/v1/switch/2/setswitchvalue", [this](const httplib::Request& request, httplib::Response& response) {
            if (request.get_param_value("Id") != "4") {
                response.status = 400;
                return;
            }
            try {
                switch_value_.store(std::stod(request.get_param_value("Value")));
                respond_method(response);
            } catch (const std::exception&) {
                response.status = 400;
            }
        });
    }

    ~FakeRemoteServer() {
        server_.stop();
        if (worker_.joinable()) worker_.join();
    }

    std::uint16_t start() {
        const auto port = server_.bind_to_any_port("127.0.0.1");
        require(port > 0, "Could not bind fake remote Switch server.");
        worker_ = std::thread([this] { server_.listen_after_bind(); });
        for (int attempt = 0; attempt < 100; ++attempt) {
            httplib::Client client("127.0.0.1", port);
            if (client.Get("/management/apiversions")) {
                return static_cast<std::uint16_t>(port);
            }
            std::this_thread::sleep_for(std::chrono::milliseconds{10});
        }
        throw std::runtime_error("Fake remote Switch server did not start.");
    }

private:
    httplib::Server server_;
    std::thread worker_;
    std::atomic_bool& switch_state_;
    std::atomic<double>& switch_value_;
    std::atomic_bool& connected_;
    std::atomic_int& connect_count_;
};

json response_json(const httplib::Result& response) {
    require(static_cast<bool>(response), "HTTP request failed.");
    require(response->status == 200, "Alpaca endpoint did not return HTTP 200.");
    return json::parse(response->body);
}

void test_virtual_switch_routes_and_forwarding() {
    std::atomic_bool remote_state{false};
    std::atomic<double> remote_value{0.25};
    std::atomic_bool remote_connected{false};
    std::atomic_int connect_count{0};
    FakeRemoteServer remote_server{remote_state, remote_value, remote_connected, connect_count};
    const auto remote_port = remote_server.start();

    alpaca::ProfileDocument document;
    auto& profile = document.profiles.front();
    profile.devices.push_back({
        "127.0.0.1:" + std::to_string(remote_port) + "/2",
        "remote-test-switch-guid",
        "Test relay bank",
        "",
        "127.0.0.1",
        remote_port,
        2,
        true,
        {{4, "Test relay", "Relay used for integration testing", true, 0.0, 1.0, 0.25}}
    });
    std::mutex document_mutex;
    const auto profile_path = std::filesystem::temp_directory_path() / "alpaca-switch-hub-integration.json";
    alpaca::ProfileStore::save(profile_path, document);

    alpaca::AlpacaSwitchServer hub_server{document, document_mutex, profile_path, "../web", 8080};
    const auto hub_port = hub_server.start(0, false);
    httplib::Client client("127.0.0.1", hub_port);
    client.set_connection_timeout(1, 0);
    client.set_read_timeout(3, 0);

    try {
        json configured;
        bool ready = false;
        for (int attempt = 0; attempt < 100; ++attempt) {
            const auto response = client.Get("/management/v1/configureddevices");
            if (response) {
                configured = response_json(response);
                ready = true;
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds{10});
        }
        require(ready, "Virtual Alpaca server did not start.");
        require(configured.at("Value").at(0).at("DeviceType") == "Switch", "Management API did not advertise a Switch.");
        require(configured.at("Value").at(0).at("DeviceNumber") == 0, "Hub device number is not zero.");

        const auto setup_response = client.Get("/setup/v1/switch/0/setup");
        require(setup_response && setup_response->status == 200, "Per-device Alpaca setup URL was not reachable.");
        require(setup_response->get_header_value("Content-Type").find("text/html") != std::string::npos,
            "Per-device Alpaca setup page did not return HTML.");
        require(setup_response->body.find("Configured switch sources") != std::string::npos,
            "Per-device setup URL did not serve the configuration UI.");
        require(setup_response->body.find("http://127.0.0.1:8080") != std::string::npos,
            "Setup UI did not target the loopback configuration API.");

        auto response = response_json(client.Get("/api/v1/switch/0/maxswitch"));
        require(response.at("Value") == 3, "Virtual MaxSwitch must include a device status, remote channel, and aggregate status.");

        response = response_json(client.Get("/api/v1/switch/0/getswitchname?Id=1"));
        require(response.at("Value") == "Test relay", "Virtual channel name did not map to the remote channel.");

        response = response_json(client.Get("/api/v1/switch/0/getswitchvalue?Id=1"));
        require(response.at("Value") == 0.25, "Virtual read did not return the remote Switch value.");

        response = response_json(client.Get("/api/v1/switch/0/switchstep?Id=1"));
        require(response.at("Value") == 0.25, "SwitchStep did not return the mapped channel step.");

        response = response_json(client.Get("/api/v1/switch/0/getswitchname?Id=0"));
        require(response.at("Value") == "Test relay bank Connected", "Per-device status switch was not placed first.");
        response = response_json(client.Get("/api/v1/switch/0/getswitch?Id=0"));
        require(response.at("Value") == true, "Per-device status did not report its remote connection.");
        response = response_json(client.Get("/api/v1/switch/0/canwrite?Id=0"));
        require(response.at("Value") == false, "Per-device status switch must be read-only.");

        response = response_json(client.Put(
            "/api/v1/switch/0/setswitch",
            "Id=1&State=true",
            "application/x-www-form-urlencoded"));
        require(response.at("ErrorNumber") == 0 && remote_state.load(), "Virtual boolean write was not forwarded.");

        response = response_json(client.Put(
            "/api/v1/switch/0/setswitchvalue",
            "Id=1&Value=0.75",
            "application/x-www-form-urlencoded"));
        require(response.at("ErrorNumber") == 0 && remote_value.load() == 0.75, "Virtual numeric write was not forwarded.");

        response = response_json(client.Get("/api/v1/switch/0/getswitch?Id=2"));
        require(response.at("Value") == true, "Health channel did not report all remotes reachable.");
        require(remote_connected.load() && connect_count.load() == 1, "Remote Switch was not connected lazily.");

        response = response_json(client.Put(
            "/api/v1/switch/0/disconnect",
            "ClientID=1&ClientTransactionID=2",
            "application/x-www-form-urlencoded"));
        require(response.at("ErrorNumber") == 0 && !remote_connected.load(), "Hub disconnect did not reach the remote Switch.");
        response = response_json(client.Get("/api/v1/switch/0/connected"));
        require(response.at("Value") == false, "Connected did not report the disconnected remote state.");
        response = response_json(client.Put(
            "/api/v1/switch/0/connect",
            "ClientID=1&ClientTransactionID=3",
            "application/x-www-form-urlencoded"));
        require(response.at("ErrorNumber") == 0 && remote_connected.load(), "Hub connect did not reach the remote Switch.");
        response = response_json(client.Put(
            "/api/v1/switch/0/connected",
            "connected=false&ClientID=1&ClientTransactionID=4",
            "application/x-www-form-urlencoded"));
        require(response.at("ErrorNumber") == 0 && !remote_connected.load(), "Connected=false compatibility request did not disconnect remotes.");
        response = response_json(client.Put(
            "/api/v1/switch/0/connected",
            "Connected=true&ClientID=1&ClientTransactionID=5",
            "application/x-www-form-urlencoded"));
        require(response.at("ErrorNumber") == 0 && remote_connected.load(), "Connected=true compatibility request did not connect remotes.");

        const alpaca::RemoteSwitchDevice second_device{
            "127.0.0.1:" + std::to_string(remote_port) + "/3",
            "second-test-switch-guid",
            "Second relay bank",
            "",
            "127.0.0.1",
            remote_port,
            3,
            true,
            {{0, "Second relay", "Second virtual channel", true, 0.0, 1.0}}
        };
        {
            std::lock_guard lock{document_mutex};
            document.profiles.front().devices.push_back(second_device);
            alpaca::ProfileStore::save(profile_path, document);
        }

        const auto setup_origin = "http://127.0.0.1:" + std::to_string(hub_port);
        alpaca::ConfigurationServer configuration_server{
            document,
            document_mutex,
            profile_path,
            "../web",
            setup_origin};
        const auto configuration_port = configuration_server.start();
        httplib::Client configuration_client("127.0.0.1", configuration_port);
        json state;
        bool configuration_ready = false;
        const httplib::Headers cors_headers{{"Origin", setup_origin}};
        for (int attempt = 0; attempt < 100; ++attempt) {
            const auto state_response = configuration_client.Get("/api/state", cors_headers);
            if (state_response) {
                state = response_json(state_response);
                configuration_ready = true;
                require(state_response->get_header_value("Access-Control-Allow-Origin") == setup_origin,
                        "Configuration API did not allow the configured setup-page origin.");
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds{10});
        }
        require(configuration_ready, "Configuration UI API did not start.");
        const httplib::Headers preflight_headers{
            {"Origin", setup_origin},
            {"Access-Control-Request-Method", "POST"},
            {"Access-Control-Request-Headers", "content-type"}
        };
        const auto preflight = configuration_client.Options("/api/profiles", preflight_headers);
        require(preflight && preflight->status == 204, "Configuration API did not answer the setup UI CORS preflight.");
        require(state.at("devices").at(0).at("connected") == true, "Connected state was not shown in configuration state.");
        require(state.at("devices").at(1).at("connected") == false, "Offline state was not shown in configuration state.");

        const auto short_name_response = configuration_client.Post(
            "/api/devices/short-name",
            json{{"id", document.profiles.front().devices.front().id}, {"shortName", "Pier"}}.dump(),
            "application/json");
        require(response_json(short_name_response).at("shortName") == "Pier", "Short name API did not return the saved value.");
        require(alpaca::ProfileStore::load(profile_path).profiles.front().devices.front().short_name == "Pier",
            "Device short name was not persisted.");
        response = response_json(client.Get("/api/v1/switch/0/getswitchname?Id=2"));
        require(response.at("Value") == "Pier - Test relay", "Virtual channel name did not include its device short name.");
        response = response_json(client.Get("/api/v1/switch/0/getswitchname?Id=0"));
        require(response.at("Value") == "Pier Connected", "Device status name did not use the short name.");

        const auto reorder_response = configuration_client.Post(
            "/api/devices/reorder",
            json{{"ids", json::array({second_device.id, document.profiles.front().devices.front().id})}}.dump(),
            "application/json");
        const auto reorder_result = response_json(reorder_response);
        require(reorder_result.at("ok") == true, "Configuration UI reorder did not succeed.");
        require(alpaca::ProfileStore::load(profile_path).profiles.front().devices.front().id == second_device.id,
                "Profile order was not persisted.");
        response = response_json(client.Get("/api/v1/switch/0/getswitchname?Id=2"));
        require(response.at("Value") == "Second relay", "Virtual channel order did not follow profile order.");
        response = response_json(client.Get("/api/v1/switch/0/getswitch?Id=0"));
        require(response.at("Value") == false, "First per-device status did not follow reordered profile order.");
        response = response_json(client.Get("/api/v1/switch/0/getswitch?Id=1"));
        require(response.at("Value") == true, "Second per-device status did not reflect the connected remote.");
        configuration_server.stop();

        response = response_json(client.Put(
            "/api/v1/switch/0/setswitch",
            "Id=4&State=false",
            "application/x-www-form-urlencoded"));
        require(response.at("ErrorNumber") == 0x401, "Health channel accepted a write.");

        response = response_json(client.Put(
            "/api/v1/switch/0/setswitch",
            "Id=0&State=false",
            "application/x-www-form-urlencoded"));
        require(response.at("ErrorNumber") == 0x401, "Per-device status channel accepted a write.");

        response = response_json(client.Get("/api/v1/switch/0/getswitch?Id=10"));
        require(response.at("ErrorNumber") == 0x401, "Invalid virtual channel ID was not rejected.");

        response = response_json(client.Put(
            "/api/v1/switch/0/setswitchname",
            "Id=3&Name=Renamed%20relay",
            "application/x-www-form-urlencoded"));
        require(response.at("ErrorNumber") == 0, "Switch channel rename failed.");
        require(alpaca::ProfileStore::load(profile_path).profiles.front().devices.back().channels.front().name == "Renamed relay",
                "Switch channel rename was not persisted.");
    } catch (...) {
        hub_server.stop();
        std::error_code ignored;
        std::filesystem::remove(profile_path, ignored);
        throw;
    }

    hub_server.stop();
    std::error_code ignored;
    std::filesystem::remove(profile_path, ignored);
}

}

int main() {
    try {
        test_virtual_switch_routes_and_forwarding();
        std::cout << "Virtual Switch integration tests passed.\n";
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << "Virtual Switch integration test failed: " << exception.what() << '\n';
        return 1;
    }
}