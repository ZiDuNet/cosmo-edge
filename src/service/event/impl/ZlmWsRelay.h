// ZlmWsRelay — bridges a browser WebSocket to the local ZLMediaKit WS-FLV
// endpoint.  The browser connection is accepted by the engine's existing
// uWebSockets server, which is already proxied by the deployment's nginx.
#pragma once

#include <atomic>
#include <functional>
#include <string>
#include <thread>

namespace cosmo::service {

class ZlmWsRelay {
public:
    using DataSink  = std::function<void(std::string)>;
    using CloseSink = std::function<void()>;

    ZlmWsRelay(std::string upstream_url, DataSink on_data, CloseSink on_closed);
    ~ZlmWsRelay();

    ZlmWsRelay(const ZlmWsRelay&)            = delete;
    ZlmWsRelay& operator=(const ZlmWsRelay&) = delete;

    void Start();
    void Stop();

private:
    void Run();
    void NotifyClosed();

    std::string upstream_url_;
    DataSink on_data_;
    CloseSink on_closed_;
    std::atomic<bool> stopping_{false};
    std::thread thread_;
};

}  // namespace cosmo::service
