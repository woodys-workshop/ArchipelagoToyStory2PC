#pragma once

#include <string>

namespace ap::net {
struct Endpoint {
    std::string url; // ws:// or wss:// with an explicit port and path.
    bool secure = false;
};
}
