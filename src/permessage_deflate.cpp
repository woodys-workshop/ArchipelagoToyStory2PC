#include "permessage_deflate.hpp"
#include "websocket_frames.hpp"

#include <zlib.h>

#include <algorithm>
#include <stdexcept>

namespace ap::net {
namespace {
constexpr std::string_view flush_tail("\x00\x00\xff\xff", 4);
constexpr size_t chunk_size = 16 * 1024;

void check_zlib(int status, const char* operation) {
    if (status != Z_OK) throw TransportError(std::string(operation) + ": " + zError(status));
}

void inflate_bytes(z_stream& stream, std::string_view input, std::string& output) {
    char buffer[chunk_size];
    stream.next_in = reinterpret_cast<Bytef*>(const_cast<char*>(input.data()));
    stream.avail_in = static_cast<uInt>(input.size());
    do {
        const size_t remaining = websocket_message_limit - output.size();
        const auto space = static_cast<uInt>(std::min(chunk_size, remaining + 1));
        stream.next_out = reinterpret_cast<Bytef*>(buffer);
        stream.avail_out = space;
        const int status = inflate(&stream, Z_SYNC_FLUSH);
        if (status == Z_BUF_ERROR && !stream.avail_in) break;
        if (status == Z_STREAM_END) {
            // RFC 7692 permits byte-aligned final blocks inside a message. The LZ77 history still applies.
            check_zlib(inflateResetKeep(&stream), "Resume WebSocket decompression");
        } else check_zlib(status, "Decompress WebSocket message");
        const auto produced = space - stream.avail_out;
        if (produced > remaining) throw std::runtime_error("Room message exceeds 8 MiB after decompression");
        output.append(buffer, produced);
    } while (stream.avail_in || !stream.avail_out);
}
}

struct Inflater::Stream : z_stream {};

Inflater::Inflater() : stream(std::make_unique<Stream>()) {
    check_zlib(inflateInit2(stream.get(), -15), "Initialize WebSocket decompressor");
}

Inflater::~Inflater() { inflateEnd(stream.get()); }

std::string Inflater::decompress(std::string_view payload) {
    std::string output;
    inflate_bytes(*stream, payload, output);
    // The omitted bytes must be the length fields of an empty stored block, not input for an unfinished block.
    if (inflateSyncPoint(stream.get()) != 1) throw TransportError("Incomplete permessage-deflate flush marker");
    inflate_bytes(*stream, flush_tail, output);
    return output;
}
}
