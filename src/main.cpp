#include "alpaca/profile_store.hpp"
#include "alpaca/configuration_server.hpp"
#include "alpaca/alpaca_switch_server.hpp"

#include <charconv>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <limits>
#include <memory>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>

#include <nlohmann/json.hpp>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#endif

namespace {

struct Options {
    std::filesystem::path config_path{"profiles.json"};
    std::filesystem::path web_root;
    std::uint16_t ui_port{8080};
    std::uint16_t alpaca_port{11111};
    bool windows_service{};
};

std::uint16_t parse_port(const std::string& value) {
    unsigned int port{};
    const auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), port);
    if (error != std::errc{} || end != value.data() + value.size() || port == 0 || port > 65535) {
        throw std::invalid_argument("UI port must be between 1 and 65535.");
    }
    return static_cast<std::uint16_t>(port);
}

void resolve_relative_path(std::filesystem::path& path, const std::filesystem::path& base_directory) {
    if (path.is_relative()) {
        path = base_directory / path;
    }
}

Options parse_arguments(int argc, char* argv[]) {
    Options options;
    const auto executable_directory = std::filesystem::absolute(argv[0]).parent_path();
    options.web_root = executable_directory / "web";

    std::filesystem::path service_config_path = executable_directory / "service.json";
    for (int index = 1; index + 1 < argc; ++index) {
        if (std::string_view{argv[index]} == "--service-config") {
            service_config_path = argv[index + 1];
            resolve_relative_path(service_config_path, executable_directory);
        }
    }

    bool service_mode = false;
    for (int index = 1; index < argc; ++index) {
        if (std::string_view{argv[index]} == "--service") {
            service_mode = true;
            break;
        }
    }

    if (service_mode && std::filesystem::exists(service_config_path)) {
        std::ifstream stream{service_config_path, std::ios::binary};
        std::string json_text{std::istreambuf_iterator<char>{stream}, std::istreambuf_iterator<char>{}};
        if (json_text.size() >= 3 &&
            static_cast<unsigned char>(json_text[0]) == 0xef &&
            static_cast<unsigned char>(json_text[1]) == 0xbb &&
            static_cast<unsigned char>(json_text[2]) == 0xbf) {
            json_text.erase(0, 3);
        }
        nlohmann::json settings = nlohmann::json::parse(json_text);

        const auto base_directory = service_config_path.parent_path();
        if (settings.contains("configPath")) {
            options.config_path = settings.at("configPath").get<std::string>();
            resolve_relative_path(options.config_path, base_directory);
        }
        if (settings.contains("webRoot")) {
            options.web_root = settings.at("webRoot").get<std::string>();
            resolve_relative_path(options.web_root, base_directory);
        }
        if (settings.contains("uiPort")) {
            options.ui_port = parse_port(std::to_string(settings.at("uiPort").get<unsigned int>()));
        }
        if (settings.contains("alpacaPort")) {
            options.alpaca_port = parse_port(std::to_string(settings.at("alpacaPort").get<unsigned int>()));
        }
    }

    for (int index = 1; index < argc; ++index) {
        const std::string argument{argv[index]};
        if (argument == "--config" && index + 1 < argc) {
            options.config_path = argv[++index];
        } else if (argument == "--web-root" && index + 1 < argc) {
            options.web_root = argv[++index];
        } else if (argument == "--ui-port" && index + 1 < argc) {
            options.ui_port = parse_port(argv[++index]);
        } else if (argument == "--alpaca-port" && index + 1 < argc) {
            options.alpaca_port = parse_port(argv[++index]);
        } else if (argument == "--service") {
            options.windows_service = true;
        } else if (argument == "--service-config") {
            ++index;
        } else if (argument == "--help" || argument == "-h") {
            std::cout << "Usage: AlpacaMultiSwitchHub [--config <path>] [--web-root <directory>] "
                         "[--ui-port <port>] [--alpaca-port <port>] [--service] "
                         "[--service-config <path>]\n";
            std::exit(0);
        } else {
            throw std::invalid_argument("Unknown or incomplete argument: " + argument);
        }
    }
    if (options.windows_service) {
        resolve_relative_path(options.config_path, executable_directory);
        resolve_relative_path(options.web_root, executable_directory);
    }
    return options;
}

class Application {
public:
    explicit Application(Options options) : options_(std::move(options)) {}

    ~Application() { stop(); }

    void start(bool service_mode) {
        if (std::filesystem::exists(options_.config_path)) {
            document_ = alpaca::ProfileStore::load(options_.config_path);
        } else {
            alpaca::ProfileStore::save(options_.config_path, document_);
        }

        alpaca_server_ = std::make_unique<alpaca::AlpacaSwitchServer>(
            document_, document_mutex_, options_.config_path, options_.web_root, options_.ui_port);
        const auto alpaca_port = alpaca_server_->start(options_.alpaca_port);
        const auto setup_origin = "http://127.0.0.1:" + std::to_string(alpaca_port);
        configuration_server_ = std::make_unique<alpaca::ConfigurationServer>(
            document_, document_mutex_, options_.config_path, options_.web_root, setup_origin);

        if (service_mode) {
            configuration_server_->start(options_.ui_port);
        } else {
            std::cout << "Configuration UI: " << setup_origin << "/setup/v1/switch/0/setup\n";
            std::cout << "Local configuration API: http://127.0.0.1:" << options_.ui_port << '\n';
            std::cout << "Alpaca Switch API: http://0.0.0.0:" << alpaca_port << "/api/v1/switch/0/\n";
        }
    }

    void run_console() {
        configuration_server_->listen(options_.ui_port);
    }

    void stop() {
        if (configuration_server_) {
            configuration_server_->stop();
        }
        if (alpaca_server_) {
            alpaca_server_->stop();
        }
    }

private:
    Options options_;
    alpaca::ProfileDocument document_;
    std::mutex document_mutex_;
    std::unique_ptr<alpaca::AlpacaSwitchServer> alpaca_server_;
    std::unique_ptr<alpaca::ConfigurationServer> configuration_server_;
};

#ifdef _WIN32
constexpr wchar_t service_name[] = L"AlpacaMultiSwitchHub";
SERVICE_STATUS_HANDLE service_status_handle{};
SERVICE_STATUS service_status{};
HANDLE service_stop_event{};
Options service_options;

void publish_service_status(DWORD state, DWORD win32_exit_code = NO_ERROR, DWORD service_exit_code = 0) {
    service_status.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
    service_status.dwCurrentState = state;
    service_status.dwWin32ExitCode = win32_exit_code;
    service_status.dwServiceSpecificExitCode = service_exit_code;
    service_status.dwWaitHint = state == SERVICE_START_PENDING || state == SERVICE_STOP_PENDING ? 10000 : 0;
    service_status.dwControlsAccepted = state == SERVICE_RUNNING
        ? SERVICE_ACCEPT_STOP | SERVICE_ACCEPT_SHUTDOWN
        : 0;
    service_status.dwCheckPoint = state == SERVICE_START_PENDING || state == SERVICE_STOP_PENDING ? 1 : 0;
    if (service_status_handle != nullptr) {
        SetServiceStatus(service_status_handle, &service_status);
    }
}

DWORD WINAPI service_control_handler(DWORD control, DWORD, LPVOID, LPVOID) {
    if (control == SERVICE_CONTROL_STOP || control == SERVICE_CONTROL_SHUTDOWN) {
        publish_service_status(SERVICE_STOP_PENDING);
        SetEvent(service_stop_event);
        return NO_ERROR;
    }
    if (control == SERVICE_CONTROL_INTERROGATE) {
        SetServiceStatus(service_status_handle, &service_status);
        return NO_ERROR;
    }
    return ERROR_CALL_NOT_IMPLEMENTED;
}

void WINAPI service_main(DWORD, LPWSTR*) {
    service_status_handle = RegisterServiceCtrlHandlerExW(service_name, service_control_handler, nullptr);
    if (service_status_handle == nullptr) {
        return;
    }

    publish_service_status(SERVICE_START_PENDING);
    try {
        Application application{service_options};
        application.start(true);
        publish_service_status(SERVICE_RUNNING);
        WaitForSingleObject(service_stop_event, INFINITE);
        publish_service_status(SERVICE_STOP_PENDING);
        application.stop();
        publish_service_status(SERVICE_STOPPED);
    } catch (const std::exception& exception) {
        const auto message = std::string{"AlpacaMultiSwitchHub service failed: "} + exception.what() + "\n";
        OutputDebugStringA(message.c_str());
        publish_service_status(SERVICE_STOPPED, ERROR_SERVICE_SPECIFIC_ERROR, ERROR_GEN_FAILURE);
    } catch (...) {
        OutputDebugStringW(L"AlpacaMultiSwitchHub service failed with an unknown error.\n");
        publish_service_status(SERVICE_STOPPED, ERROR_SERVICE_SPECIFIC_ERROR, ERROR_GEN_FAILURE);
    }
}

int run_as_windows_service(const Options& options) {
    service_options = options;
    service_stop_event = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (service_stop_event == nullptr) {
        throw std::runtime_error("Unable to create the Windows service stop event.");
    }

    SERVICE_TABLE_ENTRYW service_table[] = {
        {const_cast<LPWSTR>(service_name), service_main},
        {nullptr, nullptr}
    };
    const auto started = StartServiceCtrlDispatcherW(service_table);
    const auto error = started ? NO_ERROR : GetLastError();
    CloseHandle(service_stop_event);
    service_stop_event = nullptr;
    if (!started) {
        throw std::runtime_error("Unable to connect to the Windows Service Control Manager: " + std::to_string(error));
    }
    return 0;
}
#endif

}

int main(int argc, char* argv[]) {
    try {
        const auto options = parse_arguments(argc, argv);
        if (options.windows_service) {
#ifdef _WIN32
            return run_as_windows_service(options);
#else
            throw std::runtime_error("Windows service mode is only available on Windows.");
#endif
        }

        Application application{options};
        application.start(false);
        application.run_console();
        application.stop();
        return 0;
    } catch (const std::exception& exception) {
        std::cerr << "AlpacaMultiSwitchHub: " << exception.what() << '\n';
        return 1;
    }
}