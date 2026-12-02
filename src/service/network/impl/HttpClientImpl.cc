// HttpClientImpl — Concrete IHttpClient implementation that delegates to cosmo::network::http::H...

#include "service/network/impl/HttpClientImpl.h"

#include "network/http/HttpRequest.h"

namespace cosmo::service {
namespace {

void ApplyOptions(cosmo::network::http::HttpRequest& request, const HttpRequestOptions& options) {
    if (!options.proxy.empty()) {
        request.SetProxy(options.proxy);
    }
    request.SetSslVerify(options.tls_verify);
    if (!options.ca_bundle_path.empty()) {
        request.SetCaBundlePath(options.ca_bundle_path);
    }
}

}  // namespace

HttpResponse HttpClientImpl::Get(const std::string& url, long connectTimeoutSec, long timeoutSec,
                                 const std::vector<std::pair<std::string, std::string>>& headers) {
    cosmo::network::http::HttpStringHandler handler;
    cosmo::network::http::HttpRequest httpReq(url, handler);

    for (const auto& header : headers) {
        httpReq.AppendHeader(header.first, header.second);
    }
    httpReq.SetConnectTimeout(connectTimeoutSec);
    httpReq.SetTimeout(timeoutSec);

    HttpResponse response;
    response.statusCode = httpReq.Submit(cosmo::network::http::HttpRequestMethod::kGet);
    response.body       = handler.GetData();
    return response;
}

HttpResponse HttpClientImpl::GetWithOptions(
    const std::string& url, long connectTimeoutSec, long timeoutSec,
    const std::vector<std::pair<std::string, std::string>>& headers, const HttpRequestOptions& options) {
    cosmo::network::http::HttpStringHandler handler;
    cosmo::network::http::HttpRequest httpReq(url, handler);

    for (const auto& header : headers) {
        httpReq.AppendHeader(header.first, header.second);
    }
    httpReq.SetConnectTimeout(connectTimeoutSec);
    httpReq.SetTimeout(timeoutSec);
    ApplyOptions(httpReq, options);

    HttpResponse response;
    response.statusCode = httpReq.Submit(cosmo::network::http::HttpRequestMethod::kGet);
    response.body       = handler.GetData();
    return response;
}

HttpResponse HttpClientImpl::Post(const std::string& url, const std::string& data,
                                  const std::string& contentType, long connectTimeoutSec, long timeoutSec,
                                  const std::vector<std::pair<std::string, std::string>>& headers) {
    cosmo::network::http::HttpStringHandler handler;
    cosmo::network::http::HttpRequest httpReq(url, handler);

    httpReq.AppendHeader("Expect", "");
    for (const auto& header : headers) {
        httpReq.AppendHeader(header.first, header.second);
    }
    httpReq.SetContentType(contentType);
    httpReq.SetData(data);
    httpReq.SetConnectTimeout(connectTimeoutSec);
    httpReq.SetTimeout(timeoutSec);

    HttpResponse response;
    response.statusCode = httpReq.Submit(cosmo::network::http::HttpRequestMethod::kPost);
    response.body       = handler.GetData();
    return response;
}

HttpResponse HttpClientImpl::PostWithOptions(
    const std::string& url, const std::string& data, const std::string& contentType, long connectTimeoutSec,
    long timeoutSec, const std::vector<std::pair<std::string, std::string>>& headers,
    const HttpRequestOptions& options) {
    cosmo::network::http::HttpStringHandler handler;
    cosmo::network::http::HttpRequest httpReq(url, handler);

    httpReq.AppendHeader("Expect", "");
    for (const auto& header : headers) {
        httpReq.AppendHeader(header.first, header.second);
    }
    httpReq.SetContentType(contentType);
    httpReq.SetData(data);
    httpReq.SetConnectTimeout(connectTimeoutSec);
    httpReq.SetTimeout(timeoutSec);
    ApplyOptions(httpReq, options);

    HttpResponse response;
    response.statusCode = httpReq.Submit(cosmo::network::http::HttpRequestMethod::kPost);
    response.body       = handler.GetData();
    return response;
}

}  // namespace cosmo::service
