#pragma once

#include "transport_error.hpp"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace ap::net {
enum class FrameType : unsigned char { continuation = 0, text = 1, binary = 2, close = 8, ping = 9, pong = 10 };

struct FrameMessage {
    FrameType type;
    bool compressed;
    std::string payload;
};

inline constexpr std::size_t websocket_message_limit = 8 * 1024 * 1024;
// Allow 64 KiB of DEFLATE expansion on the wire. Decoded text is still limited to 8 MiB.
inline constexpr std::size_t websocket_compressed_limit = websocket_message_limit + 64 * 1024;

class FrameReader {
    std::array<unsigned char, 10> header{};
    std::size_t header_used = 0, payload_left = 0;
    std::string message, control;
    bool fragmented = false, message_compressed = false;

    bool read_header(std::string_view& input, std::size_t needed) {
        while (header_used < needed && !input.empty()) {
            header[header_used++] = static_cast<unsigned char>(input.front());
            input.remove_prefix(1);
        }
        return header_used >= needed;
    }

    bool begin_frame(std::string_view& input) {
        if (!read_header(input, 2)) return false;
        const auto type = static_cast<FrameType>(header[0] & 0x0f);
        const bool rsv1 = (header[0] & 0x40) != 0;
        const unsigned length_code = header[1] & 0x7f;
        if (header[1] & 0x80) throw TransportError("Masked WebSocket server frame");
        if (header[0] & 0x30) throw TransportError("Unexpected WebSocket reserved bits");
        if (type == FrameType::continuation) {
            if (!fragmented || rsv1) throw TransportError("Invalid WebSocket continuation");
        } else if (type == FrameType::text || type == FrameType::binary) {
            if (fragmented) throw TransportError("Expected a WebSocket continuation");
            message_compressed = rsv1;
        } else if (type != FrameType::close && type != FrameType::ping && type != FrameType::pong) {
            throw TransportError("Unsupported WebSocket opcode");
        } else if (!(header[0] & 0x80) || rsv1 || length_code > 125 || (type == FrameType::close && length_code == 1)) {
            throw TransportError("Invalid WebSocket control frame");
        }

        std::uint64_t length = length_code;
        if (length_code >= 126) {
            const std::size_t needed = length_code == 126 ? 4 : 10;
            if (!read_header(input, needed)) return false;
            length = 0;
            for (std::size_t i = 2; i < needed; ++i) length = (length << 8) | header[i];
            if (length < (length_code == 126 ? 126u : 65536u) || (length_code == 127 && (header[2] & 0x80))) {
                throw TransportError("Invalid WebSocket payload length");
            }
        }
        if (type == FrameType::binary) throw std::runtime_error("Expected a UTF-8 Archipelago message");
        if (type == FrameType::text || type == FrameType::continuation) {
            const auto limit = message_compressed ? websocket_compressed_limit : websocket_message_limit;
            if (length > limit - message.size()) {
                throw std::runtime_error(message_compressed ? "Compressed room message exceeds its wire limit" : "Room message exceeds 8 MiB");
            }
        }
        payload_left = static_cast<std::size_t>(length);
        header_used = 0;
        return true;
    }

public:
    // Return one control or assembled wire message, leaving any subsequent frames in input.
    std::optional<FrameMessage> consume(std::string_view& input) {
        while (!input.empty()) {
            if (!payload_left && !begin_frame(input)) return {};
            const auto opcode = header[0] & 0x0f;
            const bool is_control = (opcode & 8) != 0;
            auto& payload = is_control ? control : message;
            const auto count = std::min(payload_left, input.size());
            payload.append(input.data(), count);
            input.remove_prefix(count);
            payload_left -= count;
            if (payload_left) return {};

            if (is_control) return FrameMessage{static_cast<FrameType>(opcode), false, std::exchange(control, {})};
            fragmented = (header[0] & 0x80) == 0;
            if (!fragmented) return FrameMessage{FrameType::text, message_compressed, std::exchange(message, {})};
        }
        return {};
    }
};

inline std::string client_frame(FrameType type, std::string payload, const std::array<unsigned char, 4>& mask) {
    const std::uint64_t length = payload.size();
    std::string header;
    header += static_cast<char>(0x80 | static_cast<unsigned char>(type));
    if (length <= 125) {
        header += static_cast<char>(0x80 | length);
    } else {
        const bool short_length = length <= 65535;
        header += static_cast<char>(short_length ? 0xfe : 0xff);
        for (int shift = short_length ? 8 : 56; shift >= 0; shift -= 8) {
            header += static_cast<char>((length >> shift) & 0xff);
        }
    }
    header.append(reinterpret_cast<const char*>(mask.data()), mask.size());
    auto* bytes = reinterpret_cast<unsigned char*>(payload.data());
    for (std::size_t i = 0; i < payload.size(); ++i) bytes[i] ^= mask[i % mask.size()];
    payload.insert(0, header);
    return payload;
}
}
