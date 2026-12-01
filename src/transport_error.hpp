#pragma once

#include <stdexcept>

namespace ap::net {
class TransportError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};
}
