#pragma once

#include <memory>
#include <string>
#include <string_view>

namespace ap::net {
// A 15-bit window reads every window size and context mode a server can select.
class Inflater {
    struct Stream;
    std::unique_ptr<Stream> stream;

public:
    Inflater();
    ~Inflater();
    std::string decompress(std::string_view payload);
};
}
