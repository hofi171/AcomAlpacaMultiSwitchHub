#include "alpaca/configuration_server.hpp"
#include "alpaca/device_constants.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <limits>
#include <mutex>
#include <set>
#include <stdexcept>
#include <utility>

#include <nlohmann/json.hpp>

namespace alpaca {
namespace {

using json = nlohmann::json;

void send_json(httplib::Response& response, int status, const json& body) {
    response.status = status;
    response.set_content(body.dump(), "application/json; charset=utf-8");
}

std::string lower_ascii(std::string value) {
    std::transform(value.begin(), value.end(), value.begin(), [](unsigned char ch) {
        return static_cast<char>(std::tolower(ch));
    });
    return value;
}

const Profile* find_profile(const ProfileDocument& document, const std::string& name) {
    const auto target = lower_ascii(name);
    const auto found = std::find_if(document.profiles.begin(), document.profiles.end(), [&](const Profile& profile) {
        return lower_ascii(profile.name) == target;
    });
    return found == document.profiles.end() ? nullptr : &*found;
}

Profile* find_profile(ProfileDocument& document, const std::string& name) {
    const auto target = lower_ascii(name);
    const auto found = std::find_if(document.profiles.begin(), document.profiles.end(), [&](const Profile& profile) {
        return lower_ascii(profile.name) == target;
    });
    return found == document.profiles.end() ? nullptr : &*found;
}

std::uint64_t unsigned_field(const json& body, const char* field) {
    const auto& value = body.at(field);
    if (value.is_number_unsigned()) {
        return value.get<std::uint64_t>();
    }
    if (value.is_number_integer()) {
        const auto number = value.get<std::int64_t>();
        if (number >= 0) {
            return static_cast<std::uint64_t>(number);
        }
    }
    throw std::invalid_argument(std::string{field} + " must be a non-negative integer.");
}

std::uint16_t port_field(const json& body) {
    const auto port = unsigned_field(body, "port");
    if (port == 0 || port > std::numeric_limits<std::uint16_t>::max()) {
        throw std::invalid_argument("port must be between 1 and 65535.");
    }
    return static_cast<std::uint16_t>(port);
}

json remote_device_json(const RemoteSwitchDevice& device) {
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
    return {
        {"id", device.id},
        {"uniqueID", device.unique_id},
        {"name", device.name},
            {"shortName", device.short_name},
        {"host", device.host},
        {"port", device.port},
        {"deviceNumber", device.device_number},
        {"enabled", device.enabled},
        {"channels", std::move(channels)}
    };
}

}

ConfigurationServer::ConfigurationServer(
    ProfileDocument& document,
    std::mutex& document_mutex,
    std::filesystem::path profile_path,
    std::filesystem::path web_root,
    std::string allowed_origin)
    : document_(document),
      mutex_(document_mutex),
      profile_path_(std::move(profile_path)),
      allowed_origin_(std::move(allowed_origin)) {
    std::ifstream input(web_root / "index.html", std::ios::binary);
    if (!input) {
        throw std::runtime_error("Unable to open web UI: " + (web_root / "index.html").string());
    }
    index_html_.assign(std::istreambuf_iterator<char>{input}, std::istreambuf_iterator<char>{});
    constexpr std::string_view api_base_marker = "__ALPACA_HUB_API_BASE__";
    const auto marker_position = index_html_.find(api_base_marker);
    if (marker_position != std::string::npos) {
        index_html_.replace(marker_position, api_base_marker.size(), "");
    }
    register_routes();
}

ConfigurationServer::~ConfigurationServer() {
    stop();
}

void ConfigurationServer::listen(std::uint16_t port) {
    if (!server_.listen("127.0.0.1", port)) {
        throw std::runtime_error("Unable to start configuration UI on 127.0.0.1:" + std::to_string(port));
    }
}

std::uint16_t ConfigurationServer::start(std::uint16_t port) {
    if (server_thread_.joinable()) {
        throw std::logic_error("Configuration server is already running.");
    }
    int bound_port = 0;
    if (port == 0) {
        bound_port = server_.bind_to_any_port("127.0.0.1");
    } else if (server_.bind_to_port("127.0.0.1", port)) {
        bound_port = port;
    }
    if (bound_port <= 0 || bound_port > std::numeric_limits<std::uint16_t>::max()) {
        throw std::runtime_error("Unable to bind configuration server to the requested port.");
    }
    server_thread_ = std::thread([this] { server_.listen_after_bind(); });
    return static_cast<std::uint16_t>(bound_port);
}

void ConfigurationServer::stop() {
    server_.stop();
    if (server_thread_.joinable()) {
        server_thread_.join();
    }
}

void ConfigurationServer::register_routes() {
    server_.set_pre_routing_handler([this](const httplib::Request& request, httplib::Response& response) {
        const auto origin = request.get_header_value("Origin");
        if (allowed_origin_.empty() || origin != allowed_origin_) {
            return httplib::Server::HandlerResponse::Unhandled;
        }
        response.set_header("Access-Control-Allow-Origin", allowed_origin_);
        response.set_header("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
        response.set_header("Access-Control-Allow-Headers", "Content-Type");
        response.set_header("Vary", "Origin");
        if (request.method == "OPTIONS") {
            response.status = 204;
            return httplib::Server::HandlerResponse::Handled;
        }
        return httplib::Server::HandlerResponse::Unhandled;
    });

    server_.Get("/", [this](const httplib::Request&, httplib::Response& response) {
        response.set_content(index_html_, "text/html; charset=utf-8");
    });

    server_.Get("/api/state", [this](const httplib::Request&, httplib::Response& response) {
        json profiles = json::array();
        std::vector<RemoteSwitchDevice> active_devices;
        std::string active_profile_name;
        {
            std::lock_guard lock{mutex_};
            for (const auto& profile : document_.profiles) {
                profiles.push_back(profile.name);
            }
            active_profile_name = document_.active_profile;

            const auto* profile = find_profile(document_, document_.active_profile);
            if (profile != nullptr) {
                active_devices = profile->devices;
            }
        }

        json devices = json::array();
        for (const auto& device : active_devices) {
            auto item = remote_device_json(device);
            item["connected"] = device.enabled && remote_client_.is_device_connected(
                device.host,
                device.port,
                device.device_number);
            devices.push_back(std::move(item));
        }
        send_json(response, 200, {
            {"activeProfile", active_profile_name},
            {"profiles", std::move(profiles)},
            {"devices", std::move(devices)}
        });
    });

    server_.Post("/api/discover", [this](const httplib::Request&, httplib::Response& response) {
        try {
            auto devices = remote_client_.discover_switches();
            std::erase_if(devices, [](const RemoteSwitchDevice& device) {
                return device.unique_id == hub_device_unique_id;
            });
            json result = json::array();
            for (const auto& device : devices) {
                result.push_back(remote_device_json(device));
            }
            send_json(response, 200, {{"devices", std::move(result)}});
        } catch (const std::exception& exception) {
            send_json(response, 502, {{"error", exception.what()}});
        }
    });

    server_.Post("/api/probe", [this](const httplib::Request& request, httplib::Response& response) {
        try {
            const auto body = json::parse(request.body);
            const auto host = body.at("host").get<std::string>();
            const auto port = port_field(body);
            const auto devices = remote_client_.probe_switches(host, port);
            json result = json::array();
            for (const auto& device : devices) {
                result.push_back(remote_device_json(device));
            }
            send_json(response, 200, {{"devices", std::move(result)}});
        } catch (const std::exception& exception) {
            send_json(response, 400, {{"error", exception.what()}});
        }
    });

    server_.Post("/api/devices", [this](const httplib::Request& request, httplib::Response& response) {
        try {
            const auto body = json::parse(request.body);
            const auto host = body.at("host").get<std::string>();
            const auto port = port_field(body);
            const auto number = unsigned_field(body, "deviceNumber");
            if (number > std::numeric_limits<std::uint32_t>::max()) {
                throw std::invalid_argument("deviceNumber is outside the supported range.");
            }

            auto available = remote_client_.probe_switches(host, port);
            const auto candidate = std::find_if(available.begin(), available.end(), [&](const RemoteSwitchDevice& device) {
                return device.device_number == number;
            });
            if (candidate == available.end()) {
                send_json(response, 422, {{"error", "The selected endpoint is not a reachable Alpaca Switch device."}});
                return;
            }

            auto device = *candidate;
            if (body.contains("name")) {
                const auto display_name = body.at("name").get<std::string>();
                if (!display_name.empty()) {
                    device.name = display_name;
                }
            }

            std::lock_guard lock{mutex_};
            auto updated = document_;
            auto* profile = find_profile(updated, updated.active_profile);
            if (profile == nullptr) {
                throw std::logic_error("The active profile does not exist.");
            }
            if (std::any_of(profile->devices.begin(), profile->devices.end(), [&](const RemoteSwitchDevice& current) {
                    return current.id == device.id;
                })) {
                send_json(response, 409, {{"error", "This Switch device is already in the active profile."}});
                return;
            }
            profile->devices.push_back(device);
            ProfileStore::save(profile_path_, updated);
            document_ = std::move(updated);
            send_json(response, 201, remote_device_json(device));
        } catch (const std::exception& exception) {
            send_json(response, 400, {{"error", exception.what()}});
        }
    });

    server_.Post("/api/devices/remove", [this](const httplib::Request& request, httplib::Response& response) {
        try {
            const auto body = json::parse(request.body);
            const auto id = body.at("id").get<std::string>();
            std::lock_guard lock{mutex_};
            auto updated = document_;
            auto* profile = find_profile(updated, updated.active_profile);
            if (profile == nullptr) {
                throw std::logic_error("The active profile does not exist.");
            }
            const auto old_size = profile->devices.size();
            std::erase_if(profile->devices, [&](const RemoteSwitchDevice& device) { return device.id == id; });
            if (profile->devices.size() == old_size) {
                send_json(response, 404, {{"error", "The device was not found in the active profile."}});
                return;
            }
            ProfileStore::save(profile_path_, updated);
            document_ = std::move(updated);
            send_json(response, 200, {{"ok", true}});
        } catch (const std::exception& exception) {
            send_json(response, 400, {{"error", exception.what()}});
        }
    });

    server_.Post("/api/devices/short-name", [this](const httplib::Request& request, httplib::Response& response) {
        try {
            const auto body = json::parse(request.body);
            const auto id = body.at("id").get<std::string>();
            auto short_name = body.at("shortName").get<std::string>();
            const auto first = std::find_if_not(short_name.begin(), short_name.end(), [](unsigned char ch) {
                return std::isspace(ch) != 0;
            });
            const auto last = std::find_if_not(short_name.rbegin(), short_name.rend(), [](unsigned char ch) {
                return std::isspace(ch) != 0;
            }).base();
            short_name = first < last ? std::string(first, last) : std::string{};
            if (short_name.size() > 48) {
                throw std::invalid_argument("Short names must be 48 characters or fewer.");
            }

            std::lock_guard lock{mutex_};
            auto updated = document_;
            auto* profile = find_profile(updated, updated.active_profile);
            if (profile == nullptr) {
                throw std::logic_error("The active profile does not exist.");
            }
            const auto device = std::find_if(profile->devices.begin(), profile->devices.end(), [&](const RemoteSwitchDevice& item) {
                return item.id == id;
            });
            if (device == profile->devices.end()) {
                send_json(response, 404, {{"error", "The device was not found in the active profile."}});
                return;
            }

            device->short_name = short_name;
            ProfileStore::save(profile_path_, updated);
            document_ = std::move(updated);
            send_json(response, 200, {{"ok", true}, {"shortName", short_name}});
        } catch (const std::exception& exception) {
            send_json(response, 400, {{"error", exception.what()}});
        }
    });

    server_.Post("/api/devices/reorder", [this](const httplib::Request& request, httplib::Response& response) {
        try {
            const auto body = json::parse(request.body);
            const auto ids = body.at("ids").get<std::vector<std::string>>();
            std::lock_guard lock{mutex_};
            auto updated = document_;
            auto* profile = find_profile(updated, updated.active_profile);
            if (profile == nullptr) {
                throw std::logic_error("The active profile does not exist.");
            }
            if (ids.size() != profile->devices.size()) {
                send_json(response, 400, {{"error", "Reorder must include every profile device exactly once."}});
                return;
            }

            std::set<std::string> unique_ids;
            std::vector<RemoteSwitchDevice> reordered;
            reordered.reserve(ids.size());
            for (const auto& id : ids) {
                if (!unique_ids.insert(id).second) {
                    send_json(response, 400, {{"error", "Reorder contains a duplicate device ID."}});
                    return;
                }
                const auto device = std::find_if(profile->devices.begin(), profile->devices.end(), [&](const RemoteSwitchDevice& item) {
                    return item.id == id;
                });
                if (device == profile->devices.end()) {
                    send_json(response, 400, {{"error", "Reorder contains a device outside the active profile."}});
                    return;
                }
                reordered.push_back(*device);
            }

            profile->devices = std::move(reordered);
            ProfileStore::save(profile_path_, updated);
            document_ = std::move(updated);
            send_json(response, 200, {{"ok", true}});
        } catch (const std::exception& exception) {
            send_json(response, 400, {{"error", exception.what()}});
        }
    });

    server_.Post("/api/profiles", [this](const httplib::Request& request, httplib::Response& response) {
        try {
            const auto body = json::parse(request.body);
            const auto name = body.at("name").get<std::string>();
            std::lock_guard lock{mutex_};
            auto updated = document_;
            if (name.empty() || find_profile(updated, name) != nullptr) {
                send_json(response, 409, {{"error", "Enter a unique, non-empty profile name."}});
                return;
            }
            updated.profiles.push_back(Profile{name, {}});
            updated.active_profile = name;
            ProfileStore::save(profile_path_, updated);
            document_ = std::move(updated);
            send_json(response, 201, {{"activeProfile", name}});
        } catch (const std::exception& exception) {
            send_json(response, 400, {{"error", exception.what()}});
        }
    });

    server_.Post("/api/profiles/active", [this](const httplib::Request& request, httplib::Response& response) {
        try {
            const auto body = json::parse(request.body);
            const auto name = body.at("name").get<std::string>();
            std::lock_guard lock{mutex_};
            auto updated = document_;
            const auto* profile = find_profile(updated, name);
            if (profile == nullptr) {
                send_json(response, 404, {{"error", "Profile not found."}});
                return;
            }
            updated.active_profile = profile->name;
            ProfileStore::save(profile_path_, updated);
            document_ = std::move(updated);
            send_json(response, 200, {{"activeProfile", document_.active_profile}});
        } catch (const std::exception& exception) {
            send_json(response, 400, {{"error", exception.what()}});
        }
    });
}

}