#include "alpaca/alpaca_switch_server.hpp"
#include "alpaca/build_version.hpp"
#include "alpaca/device_constants.hpp"

#include <charconv>
#include <cctype>
#include <fstream>
#include <initializer_list>
#include <limits>
#include <stdexcept>
#include <string>
#include <system_error>
#include <utility>

namespace alpaca {
namespace {

constexpr std::int32_t invalid_value_error = 0x401;
constexpr std::int32_t internal_error = 0x500;
constexpr std::uint32_t hub_device_number = 0;

std::string parameter(const httplib::Request& request, const std::string& name) {
    auto normalize = [](std::string value) {
        for (auto& ch : value) {
            if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
        }
        return value;
    };
    const auto target = normalize(name);
    for (const auto& [key, value] : request.params) {
        if (normalize(key) == target) {
            return value;
        }
    }
    return {};
}

std::uint32_t unsigned_parameter(const httplib::Request& request, const std::string& name) {
    const auto text = parameter(request, name);
    std::uint32_t value{};
    const auto [end, error] = std::from_chars(text.data(), text.data() + text.size(), value);
    if (text.empty() || error != std::errc{} || end != text.data() + text.size()) {
        throw std::invalid_argument("Missing or invalid " + name + " parameter.");
    }
    return value;
}

bool bool_parameter(const httplib::Request& request, const std::string& name) {
    auto text = parameter(request, name);
    for (auto& ch : text) {
        if (ch >= 'A' && ch <= 'Z') ch = static_cast<char>(ch - 'A' + 'a');
    }
    if (text == "true" || text == "1") return true;
    if (text == "false" || text == "0") return false;
    throw std::invalid_argument("Missing or invalid " + name + " parameter.");
}

bool connection_parameter(const httplib::Request& request) {
    for (const auto* name : {"Connected", "State", "Value"}) {
        if (!parameter(request, name).empty()) {
            return bool_parameter(request, name);
        }
    }
    throw std::invalid_argument("Missing or invalid Connected parameter.");
}

double double_parameter(const httplib::Request& request, const std::string& name) {
    const auto text = parameter(request, name);
    std::size_t parsed = 0;
    double value{};
    try {
        value = std::stod(text, &parsed);
    } catch (const std::exception&) {
        throw std::invalid_argument("Missing or invalid " + name + " parameter.");
    }
    if (parsed != text.size()) {
        throw std::invalid_argument("Invalid " + name + " parameter.");
    }
    return value;
}

}

AlpacaSwitchServer::AlpacaSwitchServer(
    ProfileDocument& document,
    std::mutex& document_mutex,
    std::filesystem::path profile_path,
    std::filesystem::path web_root,
    std::uint16_t configuration_port)
    : hub_(document, document_mutex, std::move(profile_path)) {
    std::ifstream input(web_root / "index.html", std::ios::binary);
    if (!input) {
        throw std::runtime_error("Unable to open web UI: " + (web_root / "index.html").string());
    }
    setup_html_.assign(std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{});
    constexpr std::string_view api_base_marker = "__ALPACA_HUB_API_BASE__";
    const auto marker_position = setup_html_.find(api_base_marker);
    if (marker_position != std::string::npos) {
        const auto api_base = "http://127.0.0.1:" + std::to_string(configuration_port);
        setup_html_.replace(marker_position, api_base_marker.size(), api_base);
    }
    register_routes();
}

AlpacaSwitchServer::~AlpacaSwitchServer() {
    stop();
}

std::uint16_t AlpacaSwitchServer::start(std::uint16_t port, bool enable_discovery) {
    if (server_thread_.joinable()) {
        throw std::logic_error("Alpaca Switch server is already running.");
    }

    int bound_port = 0;
    if (port == 0) {
        bound_port = server_.bind_to_any_port("0.0.0.0");
    } else if (server_.bind_to_port("0.0.0.0", port)) {
        bound_port = port;
    }
    if (bound_port <= 0 || bound_port > std::numeric_limits<std::uint16_t>::max()) {
        throw std::runtime_error("Unable to bind Alpaca Switch server to the requested port.");
    }
    port_ = static_cast<std::uint16_t>(bound_port);

    if (enable_discovery && !discovery_responder_.start(port_)) {
        server_.stop();
        throw std::runtime_error("Unable to bind Alpaca discovery UDP port 32227.");
    }
    server_thread_ = std::thread([this] { server_.listen_after_bind(); });
    return port_;
}

void AlpacaSwitchServer::stop() {
    discovery_responder_.stop();
    server_.stop();
    if (server_thread_.joinable()) {
        server_thread_.join();
    }
}

void AlpacaSwitchServer::handle_value(
    const httplib::Request& request,
    httplib::Response& response,
    const std::function<nlohmann::json()>& operation) {
    try {
        const auto value = operation();
        send_success(request, response, &value);
    } catch (const std::invalid_argument& exception) {
        send_error(request, response, invalid_value_error, exception.what());
    } catch (const std::out_of_range& exception) {
        send_error(request, response, invalid_value_error, exception.what());
    } catch (const std::exception& exception) {
        send_error(request, response, internal_error, exception.what());
    }
}

void AlpacaSwitchServer::handle_method(
    const httplib::Request& request,
    httplib::Response& response,
    const std::function<void()>& operation) {
    try {
        operation();
        send_success(request, response, nullptr);
    } catch (const std::invalid_argument& exception) {
        send_error(request, response, invalid_value_error, exception.what());
    } catch (const std::out_of_range& exception) {
        send_error(request, response, invalid_value_error, exception.what());
    } catch (const std::exception& exception) {
        send_error(request, response, internal_error, exception.what());
    }
}

void AlpacaSwitchServer::send_success(
    const httplib::Request& request,
    httplib::Response& response,
    const nlohmann::json* value) {
    const auto client_transaction_id = parameter(request, "ClientTransactionID");
    std::uint32_t client_id = 0;
    if (!client_transaction_id.empty()) {
        const auto [end, error] = std::from_chars(
            client_transaction_id.data(),
            client_transaction_id.data() + client_transaction_id.size(),
            client_id);
        if (error != std::errc{} || end != client_transaction_id.data() + client_transaction_id.size()) {
            client_id = 0;
        }
    }

    auto server_id = transaction_id_.fetch_add(1);
    if (server_id == 0) {
        server_id = transaction_id_.fetch_add(1);
    }
    nlohmann::json body{
        {"ClientTransactionID", client_id},
        {"ServerTransactionID", server_id},
        {"ErrorNumber", 0},
        {"ErrorMessage", ""}
    };
    if (value != nullptr) {
        body["Value"] = *value;
    }
    response.status = 200;
    response.set_content(body.dump(), "application/json; charset=utf-8");
}

void AlpacaSwitchServer::send_error(
    const httplib::Request& request,
    httplib::Response& response,
    std::int32_t error_number,
    const std::string& message) {
    const auto client_transaction_id = parameter(request, "ClientTransactionID");
    std::uint32_t client_id = 0;
    if (!client_transaction_id.empty()) {
        const auto [end, error] = std::from_chars(
            client_transaction_id.data(),
            client_transaction_id.data() + client_transaction_id.size(),
            client_id);
        if (error != std::errc{} || end != client_transaction_id.data() + client_transaction_id.size()) {
            client_id = 0;
        }
    }

    auto server_id = transaction_id_.fetch_add(1);
    if (server_id == 0) {
        server_id = transaction_id_.fetch_add(1);
    }
    response.status = 200;
    response.set_content(nlohmann::json{
        {"ClientTransactionID", client_id},
        {"ServerTransactionID", server_id},
        {"ErrorNumber", error_number},
        {"ErrorMessage", message}
    }.dump(), "application/json; charset=utf-8");
}

void AlpacaSwitchServer::register_routes() {
    server_.Get("/management/apiversions", [this](const auto& request, auto& response) {
        handle_value(request, response, [] { return nlohmann::json::array({1}); });
    });
    server_.Get("/management/v1/description", [this](const auto& request, auto& response) {
        handle_value(request, response, [] {
            return nlohmann::json{
                {"ServerName", hub_device_name},
                {"Manufacturer", "AlpacaMultiSwitchHub"},
                {"ManufacturerVersion", ALPACA_BUILD_VERSION},
                {"Location", "Local network"}
            };
        });
    });
    server_.Get("/management/v1/configureddevices", [this](const auto& request, auto& response) {
        handle_value(request, response, [] {
            return nlohmann::json::array({nlohmann::json{
                {"DeviceName", hub_device_name},
                {"DeviceType", "Switch"},
                {"DeviceNumber", hub_device_number},
                {"UniqueID", hub_device_unique_id}
            }});
        });
    });

    server_.Get("/setup", [this](const httplib::Request&, httplib::Response& response) {
        response.set_content(setup_html_, "text/html; charset=utf-8");
    });
    server_.Get("/setup/v1/switch/0/setup", [this](const httplib::Request&, httplib::Response& response) {
        response.set_content(setup_html_, "text/html; charset=utf-8");
    });

    const std::string device_base = "/api/v1/switch/0/";
    server_.Get(device_base + "name", [this](const auto& request, auto& response) {
        handle_value(request, response, [] { return hub_device_name; });
    });
    server_.Get(device_base + "description", [this](const auto& request, auto& response) {
        handle_value(request, response, [] { return "Aggregated remote Alpaca Switch channels."; });
    });
    server_.Get(device_base + "driverinfo", [this](const auto& request, auto& response) {
        handle_value(request, response, [] { return "C++ Alpaca Switch aggregation hub."; });
    });
    server_.Get(device_base + "driverversion", [this](const auto& request, auto& response) {
        handle_value(request, response, [] { return ALPACA_BUILD_VERSION; });
    });
    server_.Get(device_base + "interfaceversion", [this](const auto& request, auto& response) {
        handle_value(request, response, [] { return 2; });
    });
    server_.Get(device_base + "connected", [this](const auto& request, auto& response) {
        handle_value(request, response, [this] { return hub_.all_connected(); });
    });
    server_.Put(device_base + "connected", [this](const auto& request, auto& response) {
        handle_method(request, response, [this, &request] {
            if (connection_parameter(request)) {
                hub_.connect_all();
            } else {
                hub_.disconnect_all();
            }
        });
    });
    server_.Put(device_base + "connect", [this](const auto& request, auto& response) {
        handle_method(request, response, [this] { hub_.connect_all(); });
    });
    server_.Put(device_base + "disconnect", [this](const auto& request, auto& response) {
        handle_method(request, response, [this] { hub_.disconnect_all(); });
    });
    server_.Get(device_base + "supportedactions", [this](const auto& request, auto& response) {
        handle_value(request, response, [] { return nlohmann::json::array(); });
    });

    server_.Get(device_base + "maxswitch", [this](const auto& request, auto& response) {
        handle_value(request, response, [this] { return hub_.max_switch(); });
    });
    server_.Get(device_base + "canwrite", [this](const auto& request, auto& response) {
        handle_value(request, response, [this, &request] {
            return hub_.channel(unsigned_parameter(request, "Id")).can_write;
        });
    });
    server_.Get(device_base + "getswitch", [this](const auto& request, auto& response) {
        handle_value(request, response, [this, &request] {
            return hub_.get_switch(unsigned_parameter(request, "Id"));
        });
    });
    server_.Get(device_base + "getswitchvalue", [this](const auto& request, auto& response) {
        handle_value(request, response, [this, &request] {
            return hub_.get_switch_value(unsigned_parameter(request, "Id"));
        });
    });
    server_.Get(device_base + "getswitchname", [this](const auto& request, auto& response) {
        handle_value(request, response, [this, &request] {
            return hub_.channel(unsigned_parameter(request, "Id")).name;
        });
    });
    server_.Get(device_base + "getswitchdescription", [this](const auto& request, auto& response) {
        handle_value(request, response, [this, &request] {
            return hub_.channel(unsigned_parameter(request, "Id")).description;
        });
    });
    server_.Get(device_base + "minswitchvalue", [this](const auto& request, auto& response) {
        handle_value(request, response, [this, &request] {
            return hub_.channel(unsigned_parameter(request, "Id")).min_value;
        });
    });
    server_.Get(device_base + "maxswitchvalue", [this](const auto& request, auto& response) {
        handle_value(request, response, [this, &request] {
            return hub_.channel(unsigned_parameter(request, "Id")).max_value;
        });
    });
    server_.Get(device_base + "switchstep", [this](const auto& request, auto& response) {
        handle_value(request, response, [this, &request] {
            return hub_.switch_step(unsigned_parameter(request, "Id"));
        });
    });
    server_.Put(device_base + "setswitch", [this](const auto& request, auto& response) {
        handle_method(request, response, [this, &request] {
            hub_.set_switch(unsigned_parameter(request, "Id"), bool_parameter(request, "State"));
        });
    });
    server_.Put(device_base + "setswitchvalue", [this](const auto& request, auto& response) {
        handle_method(request, response, [this, &request] {
            hub_.set_switch_value(unsigned_parameter(request, "Id"), double_parameter(request, "Value"));
        });
    });
    server_.Put(device_base + "setswitchname", [this](const auto& request, auto& response) {
        handle_method(request, response, [this, &request] {
            hub_.set_switch_name(unsigned_parameter(request, "Id"), parameter(request, "Name"));
        });
    });
}

}