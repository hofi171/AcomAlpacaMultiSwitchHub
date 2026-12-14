#ifndef BBC5CF78_9011_41F3_8033_3FF879FB52D6
#define BBC5CF78_9011_41F3_8033_3FF879FB52D6

#include <cstdint>
#include <memory>

namespace alpaca {

class DiscoveryResponder {
public:
    DiscoveryResponder();
    ~DiscoveryResponder();

    DiscoveryResponder(const DiscoveryResponder&) = delete;
    DiscoveryResponder& operator=(const DiscoveryResponder&) = delete;

    bool start(std::uint16_t alpaca_port, std::uint16_t discovery_port = 32227);
    void stop();

private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

}


#endif /* BBC5CF78_9011_41F3_8033_3FF879FB52D6 */
