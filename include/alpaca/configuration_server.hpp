#ifndef D2974C21_A9CF_4436_8889_F8FC25466E35
#define D2974C21_A9CF_4436_8889_F8FC25466E35

#include "alpaca/profile_store.hpp"
#include "alpaca/remote_client.hpp"

#include <filesystem>
#include <mutex>
#include <string>
#include <thread>

#include <httplib.h>

namespace alpaca {

class ConfigurationServer {
public:
    ConfigurationServer(
        ProfileDocument& document,
        std::mutex& document_mutex,
        std::filesystem::path profile_path,
        std::filesystem::path web_root,
        std::string allowed_origin = {});
    ~ConfigurationServer();

    void listen(std::uint16_t port);
    std::uint16_t start(std::uint16_t port = 0);
    void stop();

private:
    void register_routes();

    ProfileDocument& document_;
    std::mutex& mutex_;
    std::filesystem::path profile_path_;
    std::string index_html_;
    std::string allowed_origin_;
    RemoteAlpacaClient remote_client_;
    httplib::Server server_;
    std::thread server_thread_;
};

}


#endif /* D2974C21_A9CF_4436_8889_F8FC25466E35 */
