#ifndef D780A909_1A97_4BD0_B794_EE6C88E3F357
#define D780A909_1A97_4BD0_B794_EE6C88E3F357

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace alpaca {

struct SwitchChannelMetadata {
    std::uint32_t index{};
    std::string name;
    std::string description;
    bool can_write{};
    double min_value{};
    double max_value{1.0};
    double step{1.0};
};

struct RemoteSwitchDevice {
    std::string id;
    std::string unique_id;
    std::string name;
    std::string short_name;
    std::string host;
    std::uint16_t port{};
    std::uint32_t device_number{};
    bool enabled{true};
    std::vector<SwitchChannelMetadata> channels;
};

struct Profile {
    std::string name;
    std::vector<RemoteSwitchDevice> devices;
};

struct ProfileDocument {
    std::uint32_t schema_version{1};
    std::string active_profile{"Default"};
    std::vector<Profile> profiles{{Profile{"Default", {}}}};
};

class ProfileStore {
public:
    static ProfileDocument load(const std::filesystem::path& path);
    static void save(const std::filesystem::path& path, const ProfileDocument& document);
};

const Profile& active_profile(const ProfileDocument& document);
std::vector<std::string> validate_profile_document(const ProfileDocument& document);

}


#endif /* D780A909_1A97_4BD0_B794_EE6C88E3F357 */
