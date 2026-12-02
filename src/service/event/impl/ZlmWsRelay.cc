#include "service/event/impl/ZlmWsRelay.h"

#include <curl/curl.h>

#include <poll.h>

#include <chrono>
#include <cstring>
#include <mutex>
#include <vector>

#include "util/Log.h"

namespace cosmo::service {

namespace {
std::once_flag g_curl_init_once;

void EnsureCurlInitialized() {
    std::call_once(g_curl_init_once, []() { curl_global_init(CURL_GLOBAL_DEFAULT); });
}
}  // namespace

ZlmWsRelay::ZlmWsRelay(std::string upstream_url, DataSink on_data, CloseSink on_closed)
    : upstream_url_(std::move(upstream_url)), on_data_(std::move(on_data)), on_closed_(std::move(on_closed)) {}

ZlmWsRelay::~ZlmWsRelay() {
    Stop();
}

void ZlmWsRelay::Start() {
    if (thread_.joinable()) {
        return;
    }
    thread_ = std::thread([this]() { Run(); });
}

void ZlmWsRelay::Stop() {
    stopping_.store(true, std::memory_order_release);
    if (thread_.joinable() && thread_.get_id() != std::this_thread::get_id()) {
        thread_.join();
    }
}

void ZlmWsRelay::NotifyClosed() {
    if (!stopping_.load(std::memory_order_acquire) && on_closed_) {
        on_closed_();
    }
}

void ZlmWsRelay::Run() {
    EnsureCurlInitialized();
    CURL* curl = curl_easy_init();
    if (!curl) {
        LOG_WARN("{}", "[ZLM-WS] curl_easy_init failed");
        NotifyClosed();
        return;
    }

    curl_easy_setopt(curl, CURLOPT_URL, upstream_url_.c_str());
    curl_easy_setopt(curl, CURLOPT_CONNECT_ONLY, 2L);
    curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);

    const CURLcode connect_rc = curl_easy_perform(curl);
    if (connect_rc != CURLE_OK) {
        LOG_WARN("[ZLM-WS] upstream connect failed: {} ({})", upstream_url_,
                 curl_easy_strerror(connect_rc));
        curl_easy_cleanup(curl);
        NotifyClosed();
        return;
    }

    curl_socket_t fd = CURL_SOCKET_BAD;
    curl_easy_getinfo(curl, CURLINFO_ACTIVESOCKET, &fd);

    std::vector<char> buffer(64 * 1024);
    while (!stopping_.load(std::memory_order_acquire)) {
        size_t received = 0;
        const curl_ws_frame* meta = nullptr;
        const CURLcode rc =
            curl_ws_recv(curl, buffer.data(), buffer.size(), &received, &meta);
        if (rc == CURLE_OK) {
            if (received > 0 && on_data_) {
                const bool control_frame =
                    meta && (meta->flags & (CURLWS_CLOSE | CURLWS_PING | CURLWS_PONG));
                if (!control_frame) {
                    on_data_(std::string(buffer.data(), received));
                }
            }
            continue;
        }
        if (rc == CURLE_AGAIN) {
            if (fd != CURL_SOCKET_BAD) {
                pollfd item{fd, POLLIN, 0};
                (void)poll(&item, 1, 100);
            } else {
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
            continue;
        }
        if (rc != CURLE_OK && !stopping_.load(std::memory_order_acquire)) {
            LOG_INFO("[ZLM-WS] upstream closed: {} ({})", upstream_url_,
                     curl_easy_strerror(rc));
        }
        break;
    }

    curl_easy_cleanup(curl);
    NotifyClosed();
}

}  // namespace cosmo::service
