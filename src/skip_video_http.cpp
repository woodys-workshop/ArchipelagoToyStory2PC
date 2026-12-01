#include "skip_videos.hpp"
#include "websocket.hpp"

namespace ap::skip_videos {
namespace {
size_t append(char* bytes, size_t size, size_t count, void* dest) noexcept {
    auto& text = *static_cast<std::string*>(dest);
    if (!size || count > (max_sheet_bytes - text.size()) / size) return 0;
    try { text.append(bytes, size * count); }
    catch (...) { return 0; } // No exceptions through libcurl's C callback.
    return size * count;
}
}

std::string download_sheet(const char* url) {
    auto handle = net::open_curl(true);
    auto option = [&](CURLoption key, auto value) {
        net::check(curl_easy_setopt(handle.get(), key, value), "Set skip-video download option");
    };
    std::string csv;
    option(CURLOPT_URL, url);
    option(CURLOPT_PROTOCOLS_STR, "https");
    option(CURLOPT_REDIR_PROTOCOLS_STR, "https");
    option(CURLOPT_FOLLOWLOCATION, 1L);
    option(CURLOPT_MAXREDIRS, 5L);
    option(CURLOPT_FAILONERROR, 1L);
    option(CURLOPT_CONNECTTIMEOUT_MS, 10000L);
    option(CURLOPT_TIMEOUT_MS, 15000L);
    option(CURLOPT_MAXFILESIZE_LARGE, static_cast<curl_off_t>(max_sheet_bytes));
    option(CURLOPT_USERAGENT, "ToyStory2-AP-Client");
    option(CURLOPT_WRITEFUNCTION, append);
    option(CURLOPT_WRITEDATA, &csv);
    net::check(curl_easy_perform(handle.get()), "Download skip-video sheet");
    long status = 0;
    net::check(curl_easy_getinfo(handle.get(), CURLINFO_RESPONSE_CODE, &status), "Read HTTP status");
    if (status != 200) throw std::runtime_error("Skip-video sheet returned HTTP " + std::to_string(status));
    return csv;
}
}
