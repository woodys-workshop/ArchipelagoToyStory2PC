#include "../src/permessage_deflate.hpp"
#include "../src/transport_error.hpp"
#include "../src/websocket_frames.hpp"

#include <zlib.h>

#include <cassert>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
using ap::net::Inflater;
using namespace std::string_view_literals;
constexpr auto flush_tail = "\x00\x00\xff\xff"sv;

enum class Rejection { transport, terminal };

template<class Action>
Rejection expect_rejection(Action action, std::string_view description) {
    try {
        action();
    } catch (const ap::net::TransportError&) {
        return Rejection::transport;
    } catch (const std::runtime_error&) {
        return Rejection::terminal;
    }
    throw std::runtime_error("Unexpectedly accepted: " + std::string(description));
}

// One server message: a sync flush without its tail, compressed against the given history.
std::string peer_compress(std::string_view text, int bits = 15, std::string_view history = {}, int level = Z_DEFAULT_COMPRESSION) {
    z_stream stream{};
    // zlib rejects a raw 8-bit compressor; a 9-bit one with a 256-byte dictionary stays inside that window here.
    assert(deflateInit2(&stream, level, Z_DEFLATED, -std::max(9, bits), 8, Z_DEFAULT_STRATEGY) == Z_OK);
    if (!history.empty()) {
        assert(deflateSetDictionary(&stream, reinterpret_cast<const Bytef*>(history.data()), static_cast<uInt>(history.size())) == Z_OK);
    }
    std::string wire(deflateBound(&stream, text.size()) + 6, '\0');
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(text.data()));
    stream.avail_in = static_cast<uInt>(text.size());
    stream.next_out = reinterpret_cast<Bytef*>(wire.data());
    stream.avail_out = static_cast<uInt>(wire.size());
    assert(deflate(&stream, Z_SYNC_FLUSH) == Z_OK && !stream.avail_in && stream.avail_out);
    wire.resize(wire.size() - stream.avail_out);
    deflateEnd(&stream);
    assert(std::string_view(wire).substr(wire.size() - flush_tail.size()) == flush_tail);
    wire.resize(wire.size() - flush_tail.size());
    return wire;
}

void rfc_examples() {
    Inflater client;
    ap::net::FrameReader reader;
    auto receive = [&](std::string_view wire) {
        const auto message = reader.consume(wire);
        assert(message && message->type == ap::net::FrameType::text && wire.empty());
        return message->compressed ? client.decompress(message->payload) : message->payload;
    };
    const auto plain = "\x81\x05world"sv;
    assert(receive(plain) == "world");
    // RFC 7692 sections 7.2.3.2 and 7.2.3.4. Only compressed messages contribute to the dictionary.
    assert(receive("\x41\x03\xf2\x48\xcd" "\x80\x04\xc9\xc9\x07\x00"sv) == "Hello");
    const auto hello_again = "\xc1\x05\xf2\x00\x11\x00\x00"sv;
    assert(receive(hello_again) == "Hello");
    assert(receive(plain) == "world");
    assert(receive(hello_again) == "Hello");
    assert(receive("\xc1\x08\xf3\x48\xcd\xc9\xc9\x07\x00\x00"sv) == "Hello");
    assert(receive(hello_again) == "Hello");
    assert(receive("\xc1\x01\x00"sv).empty());
    assert(expect_rejection([&] { receive("\xc1\x06\xf2\x48\xcd\xc9\xc9\x07"sv); },
                            "incomplete flush marker") == Rejection::transport);
}

std::string test_text(size_t length) {
    std::mt19937 random(7692);
    std::string result(length, ' ');
    for (auto& ch : result) ch = static_cast<char>('!' + random() % 94);
    return result;
}

// The server chooses its window and whether each message starts with an empty one.
void server_modes(int bits, bool takeover) {
    Inflater client;
    const auto text = test_text((1u << bits) / 3);
    assert(client.decompress(peer_compress(text, bits)) == text);
    const auto repeated = peer_compress(text, bits, takeover ? std::string_view(text) : ""sv);
    assert(!takeover || repeated.size() < text.size() / 4);
    assert(client.decompress(repeated) == text);
    assert(client.decompress(peer_compress(text, bits)) == text); // A fresh server context after shared history.
    Inflater fresh;
    if (takeover) {
        assert(expect_rejection([&] { fresh.decompress(repeated); }, "history the client never received") == Rejection::transport);
    }
}

void decoded_limit() {
    Inflater client;
    std::string text(8 * 1024 * 1024, 'x');
    assert(client.decompress(peer_compress(text)) == text);
    const auto stored = peer_compress(text, 15, {}, Z_NO_COMPRESSION);
    assert(stored.size() > text.size() && client.decompress(stored) == text);
    text += 'y';
    const auto over_limit = peer_compress(text);
    assert(expect_rejection([&] { client.decompress(over_limit); }, "8 MiB plus one decoded byte") == Rejection::terminal);
}
}

int main() {
    rfc_examples();
    for (int bits = 8; bits <= 15; ++bits) {
        server_modes(bits, true);
        server_modes(bits, false);
    }
    decoded_limit();
}
