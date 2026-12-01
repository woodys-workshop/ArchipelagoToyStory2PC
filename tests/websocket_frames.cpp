#include "../src/transport_error.hpp"
#include "../src/websocket_frames.hpp"

#include <array>
#include <cassert>
#include <cstddef>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>

namespace {
using namespace ap::net;
using namespace std::string_view_literals;

constexpr auto deflated_hello = "\xf2\x48\xcd\xc9\xc9\x07\x00"sv; // RFC 7692, section 7.2.3.1
constexpr std::array<unsigned char, 4> hello_mask{0x37, 0xfa, 0x21, 0x3d};

void expect(const std::optional<FrameMessage>& message, FrameType type, std::string_view payload, bool compressed = false) {
    assert(message && message->type == type && message->compressed == compressed && message->payload == payload);
}

void incomplete(FrameReader& reader, std::string_view input) {
    assert(!reader.consume(input) && input.empty());
}

enum class Rejection { transport, terminal };

bool rejects_server_frame(std::string_view input, Rejection expected = Rejection::transport) {
    try {
        FrameReader{}.consume(input);
    } catch (const TransportError&) {
        return expected == Rejection::transport;
    } catch (const std::runtime_error&) {
        return expected == Rejection::terminal;
    }
    return false;
}

void fragmented_messages() {
    FrameReader reader;
    const auto ping = std::string(124, '?') + '\0';
    const auto start = "\x41\x02\xf2\x48" "\x89\x7d" + ping.substr(0, 124);
    for (char byte : start) incomplete(reader, {&byte, 1});
    auto controls = "\0" "\x8a\x00"sv;
    expect(reader.consume(controls), FrameType::ping, ping);
    assert(controls == "\x8a\x00"sv);
    expect(reader.consume(controls), FrameType::pong, {});
    assert(controls.empty());

    incomplete(reader, "\x00\x02\xcd\xc9"sv);
    auto finish = "\x80\x03\xc9\x07\x00" "\x81\x02[]" "\x88\x02\x03\xe8"sv;
    expect(reader.consume(finish), FrameType::text, deflated_hello, true);
    expect(reader.consume(finish), FrameType::text, "[]");
    expect(reader.consume(finish), FrameType::close, "\x03\xe8");
    assert(finish.empty());

    FrameReader plain;
    incomplete(plain, {});
    incomplete(plain, "\x01\x00"sv);
    incomplete(plain, "\x00\x00"sv);
    auto empty = "\x80\x00" "\x81\x00"sv;
    expect(plain.consume(empty), FrameType::text, {});
    expect(plain.consume(empty), FrameType::text, {});
    assert(empty.empty());
}

void lengths_and_mask() {
    constexpr std::array<unsigned char, 4> mask{0x00, 0x7f, 0x80, 0xff};
    constexpr struct { std::size_t size; std::string_view length; } cases[] = {
        {0, "\0"sv}, {125, "\x7d"sv}, {126, "\x7e\0\x7e"sv}, {65535, "\x7e\xff\xff"sv},
        {65536, "\x7f\0\0\0\0\0\x01\0\0"sv}, {8 * 1024 * 1024, "\x7f\0\0\0\0\0\x80\0\0"sv},
    };
    for (auto [size, length] : cases) {
        const std::string payload(size, 'x');
        std::string header = '\x81' + std::string(length);
        const auto server = header + payload;
        std::string_view input = server;
        FrameReader reader;
        for (std::size_t i = 0; i < header.size() - 1; ++i) {
            incomplete(reader, input.substr(0, 1));
            input.remove_prefix(1);
        }
        expect(reader.consume(input), FrameType::text, payload);
        assert(input.empty());

        const auto client = client_frame(FrameType::text, payload, mask);
        header[1] |= static_cast<char>(0x80);
        header.append(reinterpret_cast<const char*>(mask.data()), mask.size());
        assert(client.size() == header.size() + size && client.compare(0, header.size(), header) == 0);
        for (std::size_t i = 0; i < size; ++i) {
            assert(static_cast<unsigned char>(client[header.size() + i]) == ('x' ^ mask[i % mask.size()]));
        }
    }
    assert(client_frame(FrameType::pong, "Hello", hello_mask) == "\x8a\x85\x37\xfa\x21\x3d\x7f\x9f\x4d\x51\x58"sv);
    assert(client_frame(FrameType::ping, {}, hello_mask) == "\x89\x80\x37\xfa\x21\x3d"sv);
    assert(client_frame(FrameType::close, "\x03\xe8", hello_mask) == "\x88\x82\x37\xfa\x21\x3d\x34\x12"sv);
}

void size_limits() {
    assert(rejects_server_frame("\x81\x7f\0\0\0\0\0\x80\0\x01"sv, Rejection::terminal)); // 8 MiB + 1 with DEFLATE negotiated.
    assert(rejects_server_frame("\x01\x01x" "\x80\x7f\0\0\0\0\0\x80\0\0"sv, Rejection::terminal));
    assert(rejects_server_frame("\xc1\x7f\0\0\0\0\x01\0\0\0"sv, Rejection::terminal)); // 16 MiB on the wire.

    // 256 stored DEFLATE blocks of 32 KiB and the final sync-flush byte encode exactly 8 MiB of text.
    const auto block = std::string("\0\0\x80\xff\x7f"sv) + std::string(32768, 'x');
    std::string compressed;
    for (int i = 0; i < 256; ++i) compressed += block;
    compressed += '\0';
    FrameReader reader;
    incomplete(reader, "\x41\x00"sv);
    incomplete(reader, "\x80\x7f\0\0\0\0\0\x80\x05\x01"sv);
    std::string_view input = compressed;
    expect(reader.consume(input), FrameType::text, compressed, true);
    assert(input.empty());
    assert(client_frame(FrameType::text, compressed, hello_mask).size() == compressed.size() + 14);
}

void bad_framing() {
    assert(rejects_server_frame("\xa1\x00"sv) && rejects_server_frame("\x91\x00"sv)); // RSV2 and RSV3.
    for (auto frame : {"\xc8\x00"sv, "\x41\x00" "\xc9\x00"sv, "\xca\x00"sv}) assert(rejects_server_frame(frame));
    assert(rejects_server_frame("\x41\x00" "\xc0\x00"sv)); // RSV1 on continuation of a compressed message.
    assert(rejects_server_frame("\x80\x00"sv)); // Continuation without an initial fragment.
    assert(rejects_server_frame("\x01\x00" "\x81\x00"sv)); // New message before the final continuation.
    assert(rejects_server_frame("\x82\x00"sv, Rejection::terminal)); // Valid binary message; AP requires text.
    for (auto frame : {"\x83\x00"sv, "\x8b\x00"sv}) assert(rejects_server_frame(frame));
    assert(rejects_server_frame("\x81\x80\0\0\0\0"sv)); // Masked server frame.
    assert(rejects_server_frame("\x09\x00"sv) && rejects_server_frame("\x89\x7e\0\x7e"sv)); // Fragmented or oversized Ping.
    assert(rejects_server_frame("\x88\x01x"sv)); // Incomplete close status.
    assert(rejects_server_frame("\x82\x7e\0\0"sv) && rejects_server_frame("\x81\x7f\0\0\0\0\0\0\0\x7e"sv)); // Nonminimal lengths.
    assert(rejects_server_frame("\x81\x7f\x80\0\0\0\0\0\0\0"sv)); // High bit set in a 64-bit length.
}
}

int main() {
    fragmented_messages();
    lengths_and_mask();
    size_limits();
    bad_framing();
}
