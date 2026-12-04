#pragma once

#include "version.h"

#ifndef CURL_STATICLIB
#define CURL_STATICLIB
#endif
#include <curl/curl.h>
#include <bcrypt.h>
#include <wincrypt.h>

#include "permessage_deflate.hpp"
#include "transport_error.hpp"
#include "websocket_endpoint.hpp"
#include "websocket_frames.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <charconv>
#include <chrono>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

#pragma comment(lib, "bcrypt.lib")
#pragma comment(lib, "ws2_32.lib")
#pragma comment(lib, "crypt32.lib")

namespace ap::net {
using namespace std::chrono_literals;

inline bool valid_userinfo(std::string_view text) {
    if (text.empty()) return false;
    for (size_t i = 0; i < text.size(); ++i) {
        const auto ch = static_cast<unsigned char>(text[i]);
        if (ch == '%') {
            if (i + 2 >= text.size() || !std::isxdigit(text[i + 1]) || !std::isxdigit(text[i + 2])) return false;
            i += 2;
        } else if (!std::isalnum(ch) && std::string_view("-._~!$&'()*+,;=:").find(ch) == text.npos) return false;
    }
    return true;
}

inline Endpoint endpoint(std::string_view url) {
    if (url.empty() || url.size() > 2048 || url.find_first_of("#\\") != url.npos ||
        std::any_of(url.begin(), url.end(), [](unsigned char ch) { return ch <= 32 || ch >= 127; })) {
        throw std::invalid_argument("Invalid server URL. Use an ASCII host and a percent-encoded path.");
    }
    Endpoint result;
    if (url.substr(0, 6) == "wss://") {
        url.remove_prefix(6);
        result.secure = true;
    } else if (url.substr(0, 5) == "ws://") {
        url.remove_prefix(5);
    } else if (url.find("://") != url.npos) {
        throw std::invalid_argument("Server must use ws://, wss:// or host:port.");
    }
    const auto end = url.find_first_of("/?");
    auto host = url.substr(0, end);
    // The companion can repeat the room credentials here. Login uses the INI's Slot and Password.
    if (const auto at = host.rfind('@'); at != host.npos) {
        if (!valid_userinfo(host.substr(0, at))) throw std::invalid_argument("Malformed credentials in server address.");
        host.remove_prefix(at + 1);
    }
    // Like the stock AP client, every scheme uses port 38281 when omitted; bare hosts use WS.
    unsigned number = 38281;
    size_t port = host.find(':');
    if (!host.empty() && host.front() == '[') {
        const auto bracket = host.find(']');
        if (bracket == host.npos || bracket <= 1) throw std::invalid_argument("Invalid IPv6 server address.");
        port = bracket + 1 == host.size() ? host.npos : bracket + 1;
    }
    if (port != host.npos) {
        const char* last = host.data() + host.size();
        const auto parsed = std::from_chars(host.data() + port + 1, last, number);
        if (host[port] != ':' || parsed.ec != std::errc{} || parsed.ptr != last || !number || number > 65535) {
            throw std::invalid_argument("Invalid server port. Enclose IPv6 addresses in brackets.");
        }
        host = host.substr(0, port);
    }
    if (host.empty()) throw std::invalid_argument("Missing server hostname.");
    result.url = (result.secure ? "wss://" : "ws://") + std::string(host) + ":" + std::to_string(number);
    if (end == url.npos || url[end] == '?') result.url += '/';
    if (end != url.npos) result.url += url.substr(end);
    return result;
}

inline void check(CURLcode result, const char* operation) {
    if (result == CURLE_OK) return;
    std::string reason = std::string(operation) + ": " + curl_easy_strerror(result);
    if (result == CURLE_PEER_FAILED_VERIFICATION || result == CURLE_SSL_CONNECT_ERROR) {
        reason += " (TLS handshake or certificate validation failed)";
    }
    throw TransportError(reason);
}

using CurlHandle = std::unique_ptr<CURL, decltype(&curl_easy_cleanup)>;
inline CurlHandle open_curl(bool secure) {
    // Initialized once and never cleaned up: the ASI is pinned. The AP socket and the sheet worker each take a handle.
    static const CURLcode initialized = curl_global_init(CURL_GLOBAL_DEFAULT);
    check(initialized, "Initialize networking");
    CurlHandle handle(curl_easy_init(), curl_easy_cleanup);
    if (!handle) throw TransportError("Cannot allocate libcurl connection");
    // Under Wine, Schannel does not validate the peer: give libcurl the trusted roots for its own checks.
    if (secure && GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "wine_server_call")) {
        const auto store = CertOpenSystemStoreW(0, L"ROOT");
        if (!store) throw TransportError("Cannot open the trusted root certificate store");
        auto close = [](HCERTSTORE h) { CertCloseStore(h, 0); };
        std::unique_ptr<void, decltype(close)> owner(store, close);
        std::unique_ptr<const CERT_CONTEXT, decltype(&CertFreeCertificateContext)> cert(nullptr, CertFreeCertificateContext);
        std::string roots;
        for (;;) {
            cert.reset(CertEnumCertificatesInStore(store, cert.release()));
            if (!cert) break;
            DWORD length = 0;
            if (!CryptBinaryToStringA(cert->pbCertEncoded, cert->cbCertEncoded, CRYPT_STRING_BASE64HEADER, nullptr, &length) || !length) {
                throw TransportError("Cannot measure trusted root certificate");
            }
            std::string pem(length, '\0');
            if (!CryptBinaryToStringA(cert->pbCertEncoded, cert->cbCertEncoded, CRYPT_STRING_BASE64HEADER, pem.data(), &length)) {
                throw TransportError("Cannot encode trusted root certificate");
            }
            roots.append(pem.c_str());
        }
        if (GetLastError() != static_cast<DWORD>(CRYPT_E_NOT_FOUND) || roots.empty()) {
            throw TransportError("Cannot read the trusted root certificate store");
        }
        curl_blob blob{roots.data(), roots.size(), CURL_BLOB_COPY};
        check(curl_easy_setopt(handle.get(), CURLOPT_CAINFO_BLOB, &blob), "Set trusted roots");
    }
    return handle;
}

struct ConnectionPermission {
    std::atomic_bool allowed{true};
    std::mutex mutex;
    fd_set sockets{}; // curl can try several resolved addresses in parallel.

    void check() const {
        if (!allowed) throw TransportError("Room connection canceled");
    }

    static int prepare_socket(void* data, curl_socket_t fd, curlsocktype) {
        auto& visit = *static_cast<ConnectionPermission*>(data);
        std::lock_guard lock(visit.mutex);
        if (!visit.allowed || visit.sockets.fd_count == FD_SETSIZE) return CURL_SOCKOPT_ERROR;
        FD_SET(fd, &visit.sockets);
        return CURL_SOCKOPT_OK;
    }

    static int close_socket(void* data, curl_socket_t fd) {
        auto& visit = *static_cast<ConnectionPermission*>(data);
        {
            std::lock_guard lock(visit.mutex);
            FD_CLR(fd, &visit.sockets);
        }
        return closesocket(fd) == SOCKET_ERROR;
    }

    void revoke() {
        std::lock_guard lock(mutex);
        allowed = false;
        // Wake Schannel inside curl_easy_send. Only curl's close callback releases the socket.
        for (unsigned i = 0; i < sockets.fd_count; ++i) shutdown(sockets.fd_array[i], SD_BOTH);
    }
};

class WebSocket {
    using Clock = std::chrono::steady_clock;
    std::shared_ptr<ConnectionPermission> permission; // curl_easy_cleanup can call close_socket.
    CurlHandle connection{nullptr, curl_easy_cleanup};
    curl_socket_t socket = CURL_SOCKET_BAD;
    Inflater inflater;
    FrameReader reader;
    std::array<char, 16384> buffer;
    std::string_view pending; // Received bytes in buffer that the reader has not consumed.

    bool wait(short events, Clock::time_point deadline) const {
        for (;;) {
            permission->check();
            const auto remaining = std::chrono::ceil<std::chrono::milliseconds>(deadline - Clock::now());
            if (remaining <= 0ms) return false;
            WSAPOLLFD fd{socket, events, 0};
            const int ready = WSAPoll(&fd, 1, static_cast<int>(std::min(remaining, 50ms).count()));
            if (ready == SOCKET_ERROR) throw TransportError("Room socket poll failed (" + std::to_string(WSAGetLastError()) + ")");
            if (ready) return true;
        }
    }

    void send_frame(FrameType type, std::string payload) {
        std::array<unsigned char, 4> mask;
        if (BCryptGenRandom(nullptr, mask.data(), static_cast<ULONG>(mask.size()), BCRYPT_USE_SYSTEM_PREFERRED_RNG) < 0) {
            throw TransportError("Cannot generate WebSocket mask");
        }
        const auto frame = client_frame(type, std::move(payload), mask);
        std::string_view bytes(frame);
        const auto deadline = Clock::now() + 15s;
        while (!bytes.empty()) {
            size_t sent = 0;
            permission->check();
            const auto result = curl_easy_send(connection.get(), bytes.data(), bytes.size(), &sent);
            if (result != CURLE_AGAIN) check(result, "Send WebSocket frame");
            bytes.remove_prefix(sent);
            if (bytes.empty()) return;
            if (result == CURLE_OK && !sent) throw TransportError("Room socket closed while sending");
            if (!wait(POLLWRNORM, deadline)) throw TransportError("Sending room message timed out");
        }
    }

public:
    explicit WebSocket(const Endpoint& address, std::shared_ptr<ConnectionPermission> visit = std::make_shared<ConnectionPermission>())
        : permission(std::move(visit)) {
        permission->check();
        // Declared first so the header list outlives the handle when the upgrade fails.
        std::unique_ptr<curl_slist, decltype(&curl_slist_free_all)> request(nullptr, curl_slist_free_all);
        auto handle = open_curl(address.secure);
        auto option = [&](CURLoption name, auto value) {
            check(curl_easy_setopt(handle.get(), name, value), "Set WebSocket option");
        };
        const auto offer = std::string("Sec-WebSocket-Extensions: ") + deflate_offer;
        request.reset(curl_slist_append(nullptr, offer.c_str()));
        if (!request) throw TransportError("Cannot allocate WebSocket upgrade headers");
        option(CURLOPT_URL, address.url.c_str());
        option(CURLOPT_PROTOCOLS_STR, address.secure ? "wss" : "ws");
        option(CURLOPT_FOLLOWLOCATION, 0L);
        option(CURLOPT_SSL_VERIFYPEER, 1L);
        option(CURLOPT_SSL_VERIFYHOST, 2L);
        option(CURLOPT_USERAGENT, "ToyStory2AP/" TS2AP_VERSION);
        option(CURLOPT_CONNECTTIMEOUT_MS, 10000L);
        option(CURLOPT_TIMEOUT_MS, 15000L);
        option(CURLOPT_CONNECT_ONLY, 2L);
        option(CURLOPT_WS_OPTIONS, CURLWS_RAW_MODE);
        option(CURLOPT_HTTPHEADER, request.get());
        option(CURLOPT_SOCKOPTDATA, permission.get());
        option(CURLOPT_SOCKOPTFUNCTION, ConnectionPermission::prepare_socket);
        option(CURLOPT_CLOSESOCKETDATA, permission.get());
        option(CURLOPT_CLOSESOCKETFUNCTION, ConnectionPermission::close_socket);
        option(CURLOPT_NOPROGRESS, 0L);
        option(CURLOPT_XFERINFODATA, permission.get());
        option(CURLOPT_XFERINFOFUNCTION, +[](void* data, curl_off_t, curl_off_t, curl_off_t, curl_off_t) -> int {
            return !static_cast<const ConnectionPermission*>(data)->allowed;
        });
        permission->check();
        const auto result = curl_easy_perform(handle.get());
        permission->check();
        long status = 0;
        check(curl_easy_getinfo(handle.get(), CURLINFO_RESPONSE_CODE, &status), "Read upgrade status");
        if (status && status != 101) throw TransportError("WebSocket upgrade returned HTTP " + std::to_string(status));
        check(result, "Connect to room");
        if (status != 101) throw TransportError("Room did not return a WebSocket upgrade response");
        check(curl_easy_getinfo(handle.get(), CURLINFO_ACTIVESOCKET, &socket), "Get room socket");
        if (socket == CURL_SOCKET_BAD) throw TransportError("Room socket unavailable");
        option(CURLOPT_HTTPHEADER, static_cast<curl_slist*>(nullptr));
        connection = std::move(handle);
    }

    void send(std::string text) { send_frame(FrameType::text, std::move(text)); }

    std::optional<std::string> receive(std::chrono::milliseconds timeout) {
        if (pending.empty()) {
            const auto deadline = Clock::now() + timeout;
            size_t count = 0;
            CURLcode result;
            // The upgrade or Schannel may already have buffered bytes even when the socket is not readable.
            while ((result = curl_easy_recv(connection.get(), buffer.data(), buffer.size(), &count)) == CURLE_AGAIN) {
                if (!wait(POLLRDNORM, deadline)) return {};
            }
            check(result, "Receive WebSocket frame");
            if (!count) throw TransportError("Room closed the connection without a WebSocket Close frame");
            pending = {buffer.data(), count};
        }
        auto frame = reader.consume(pending);
        if (!frame || frame->type == FrameType::pong) return {};
        if (frame->type == FrameType::ping) {
            send_frame(FrameType::pong, std::move(frame->payload));
            return {};
        }
        if (frame->type == FrameType::close) {
            const auto* code = reinterpret_cast<const unsigned char*>(frame->payload.data());
            const auto status = frame->payload.size() >= 2 ? code[0] * 256 + code[1] : 1005;
            send_frame(FrameType::close, "\x03\xe8");
            throw TransportError("Room closed the connection (WebSocket " + std::to_string(status) + ")");
        }
        if (frame->compressed) return inflater.decompress(frame->payload);
        return std::move(frame->payload);
    }
};
}
