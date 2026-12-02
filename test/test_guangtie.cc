/*
 * test_guangtie.cc - focused coverage for the Guangtie integration.
 *
 * The live platform is not available in tests. These cases pin the signing
 * layout, exercise the real client against a loopback HTTP server, and drive
 * the renewal keeper synchronously with a fake camera store.
 */
#include "catch_amalgamated.hpp"

#include <cstdint>
#include <future>
#include <stdexcept>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "LoopbackHttpServer.h"
#include "service/camera/GuangtieClient.h"
#include "service/camera/GuangtieService.h"
#include "service/camera/GuangtieStreamKeeper.h"
#include "service/camera/ICameraDeviceCrud.h"
#include "util/dto/ChannelStatusDto.h"

namespace {

using cosmo::MsgCameraInfo;
using cosmo::MsgCameraType;
using cosmo::service::GuangtieCamera;
using cosmo::service::GuangtieConfig;
using cosmo::service::GuangtiePreview;
using cosmo::service::GuangtieRegion;
using cosmo::util::ErrorEnum;

struct FakeCameraCrud : cosmo::service::ICameraDeviceCrud {
    std::vector<MsgCameraInfo> cameras;
    std::unordered_map<std::string, ErrorEnum> add_results;
    std::unordered_set<std::string> throw_on_add;
    int add_calls{0};
    int update_calls{0};

    ErrorEnum Add(MsgCameraInfo& config, std::string& id) override {
        ++add_calls;
        if (throw_on_add.count(config.videoChannelId) != 0) {
            throw std::runtime_error("simulated camera store failure");
        }
        const auto result = add_results.find(config.videoChannelId);
        if (result != add_results.end() && result->second != ErrorEnum::Success) {
            return result->second;
        }
        id                    = config.videoChannelId;
        config.videoChannelId = id;
        cameras.push_back(config);
        return ErrorEnum::Success;
    }

    ErrorEnum Update(MsgCameraInfo& config) override {
        ++update_calls;
        for (auto& camera : cameras) {
            if (camera.videoChannelId != config.videoChannelId) {
                continue;
            }
            // Mirror CameraServiceImpl::Update: display fields are only
            // overwritten when the caller supplies them.
            if (!config.channelName.empty()) {
                camera.channelName = config.channelName;
            }
            if (!config.channelCode.empty()) {
                camera.channelCode = config.channelCode;
            }
            if (!config.channelGroup.empty()) {
                camera.channelGroup = config.channelGroup;
            }
            if (!config.guangtieIndexCode.empty()) {
                camera.url                   = config.url;
                camera.guangtieIndexCode     = config.guangtieIndexCode;
                camera.guangtieProtocol      = config.guangtieProtocol;
                camera.guangtieStreamType    = config.guangtieStreamType;
                camera.guangtieTokenExpireAt = config.guangtieTokenExpireAt;
                camera.guangtieLastRefreshAt = config.guangtieLastRefreshAt;
                camera.guangtieGuardEnabled  = config.guangtieGuardEnabled;
            }
            return ErrorEnum::Success;
        }
        return ErrorEnum::CameraNotExist;
    }

    ErrorEnum Delete(const std::string&) override {
        return ErrorEnum::Success;
    }

    std::vector<MsgCameraInfo> Query(const std::string&, int, int, int, size_t& total,
                                     const std::string&, const std::string&) override {
        total = cameras.size();
        return cameras;
    }
};

std::string HeaderValue(const std::string& request, const std::string& name) {
    const std::string needle = "\r\n" + name + ": ";
    const auto start         = request.find(needle);
    if (start == std::string::npos) {
        return {};
    }
    const auto value_start = start + needle.size();
    const auto end         = request.find("\r\n", value_start);
    return request.substr(value_start, end - value_start);
}

std::unordered_set<std::string> CollectRegionCodes(const std::vector<GuangtieRegion>& regions) {
    std::unordered_set<std::string> codes;
    std::vector<const GuangtieRegion*> pending;
    for (const auto& region : regions) {
        pending.push_back(&region);
    }
    while (!pending.empty()) {
        const GuangtieRegion* region = pending.back();
        pending.pop_back();
        codes.insert(region->indexCode);
        for (const auto& child : region->children) {
            pending.push_back(&child);
        }
    }
    return codes;
}

GuangtieConfig LoopbackConfig(std::uint16_t port) {
    GuangtieConfig config;
    config.host           = "http://127.0.0.1:" + std::to_string(port);
    config.appKey         = "ak-test";
    config.appSecret      = "sk-test";
    config.pageSize       = 50;
    config.timeoutSeconds = 5;
    config.tlsVerify      = false;
    return config;
}

}  // namespace

TEST_CASE("Guangtie signing: canonical string and HMAC are stable", "[guangtie][sign]") {
    const std::string canonical = cosmo::service::BuildGuangtieStringToSign(
        "POST", "/artemis/api/resource/v1/regions", "Tue, 15 Nov 1994 08:12:31 GMT",
        "nonce-123", "ak");
    CHECK(canonical ==
          "POST\n"
          "*/*\n"
          "application/json\n"
          "Tue, 15 Nov 1994 08:12:31 GMT\n"
          "x-ca-key:ak\n"
          "x-ca-nonce:nonce-123\n"
          "/artemis/api/resource/v1/regions");

    // Fixed vector generated from the canonical string above with key "sk".
    CHECK(cosmo::service::BuildGuangtieSignature("sk", canonical) ==
          "ewdtLqZkDkB1TH1i080mwlEy27hwLAD1ryh9lwXVXOM=");
}

TEST_CASE("Guangtie preview: prefers transcode=0 and rewrites the inner host",
          "[guangtie][preview][http]") {
    cosmo::test::LoopbackHttpServer server;
    REQUIRE(server.Start());
    std::vector<std::string> requests;
    auto served = std::async(std::launch::async, [&]() {
        return server.ServeResponses(
            {{200, R"({"code":"0","data":{"url":"rtsp://192.168.0.43:554/openUrl/token1"}})"}},
            &requests);
    });

    auto config           = LoopbackConfig(server.Port());
    config.innerHost      = "192.168.0.43:554";
    config.publicHost     = "public.example:554";
    cosmo::service::GuangtieClient client(config);
    const auto preview = client.PreviewUrl("cam-preview", 1, "rtsp");

    REQUIRE(served.get());
    REQUIRE(requests.size() == 1);
    CHECK(requests[0].find("POST /artemis/api/video/v2/cameras/previewURLs HTTP/1.1\r\n") == 0);
    CHECK(requests[0].find(R"("cameraIndexCode":"cam-preview")") != std::string::npos);
    CHECK(requests[0].find(R"("streamType":1)") != std::string::npos);
    CHECK(requests[0].find(R"("protocol":"rtsp")") != std::string::npos);
    CHECK(requests[0].find(R"("transmode":0)") != std::string::npos);
    CHECK(requests[0].find(R"("expand":"transcode=0")") != std::string::npos);
    CHECK(requests[0].find(R"("streamform":"ps")") != std::string::npos);
    CHECK(preview.url == "rtsp://public.example:554/openUrl/token1");
    CHECK(preview.protocol == "rtsp");
    CHECK(preview.streamType == 1);
    CHECK(preview.tokenExpireAt > 0);
}

TEST_CASE("Guangtie preview: retries transcode=1 when transcode=0 is rejected",
          "[guangtie][preview][http]") {
    cosmo::test::LoopbackHttpServer server;
    REQUIRE(server.Start());
    std::vector<std::string> requests;
    auto served = std::async(std::launch::async, [&]() {
        return server.ServeResponses(
            {{200, R"({"code":"0x02401004","msg":"transcode unsupported"})"},
             {200, R"({"code":"0","data":{"url":"rtsp://192.168.0.43:554/openUrl/token2"}})"}},
            &requests);
    });

    auto config           = LoopbackConfig(server.Port());
    config.innerHost      = "192.168.0.43:554";
    config.publicHost     = "public.example:554";
    cosmo::service::GuangtieClient client(config);
    const auto preview = client.PreviewUrl("cam-retry", 0, "rtsp");

    REQUIRE(served.get());
    REQUIRE(requests.size() == 2);
    CHECK(requests[0].find(R"("expand":"transcode=0")") != std::string::npos);
    CHECK(requests[1].find(R"("expand":"transcode=1")") != std::string::npos);
    CHECK(preview.url == "rtsp://public.example:554/openUrl/token2");
}

TEST_CASE("Guangtie regions: flat pages build a sorted, lossless tree", "[guangtie][regions]") {
    std::vector<GuangtieRegion> flat = {
        {"r2", "Beta", "", {}},
        {"r1", "Alpha", "", {}},
        {"c2", "Zulu", "r1", {}},
        {"c1", "Bravo", "r1", {}},
        {"g1", "Grand", "c1", {}},
        {"o1", "Orphan", "missing-parent", {}},
        {"x1", "XOne", "x2", {}},
        {"x2", "XTwo", "x1", {}},
    };

    const auto tree = cosmo::service::BuildGuangtieRegionTree(flat);
    REQUIRE(tree.size() == 4);
    CHECK(tree[0].indexCode == "r1");
    CHECK(tree[1].indexCode == "r2");
    CHECK(tree[2].indexCode == "o1");
    CHECK(tree[3].indexCode == "x1");

    REQUIRE(tree[0].children.size() == 2);
    CHECK(tree[0].children[0].indexCode == "c1");
    CHECK(tree[0].children[1].indexCode == "c2");
    REQUIRE(tree[0].children[0].children.size() == 1);
    CHECK(tree[0].children[0].children[0].indexCode == "g1");

    const auto codes = CollectRegionCodes(tree);
    CHECK(codes.size() == flat.size());
    for (const auto& region : flat) {
        CHECK(codes.count(region.indexCode) == 1);
    }
}

TEST_CASE("Guangtie catalog: region names and subtree filtering", "[guangtie][catalog]") {
    const std::vector<GuangtieRegion> flat = {
        {"r1", "Alpha", "", {}},
        {"c1", "Bravo", "r1", {}},
        {"g1", "Grand", "c1", {}},
        {"r2", "Beta", "", {}},
    };
    const auto tree = cosmo::service::BuildGuangtieRegionTree(flat);

    std::vector<GuangtieCamera> cameras = {
        {"cam-r1", "Cam R1", "r1", "", 0, "", "", "", false, false},
        {"cam-c1", "Cam C1", "c1", "", 0, "", "", "", false, false},
        {"cam-g1", "Cam G1", "g1", "", 0, "", "", "", false, false},
        {"cam-r2", "Cam R2", "r2", "", 0, "", "", "", false, false},
        {"cam-unknown", "Cam Unknown", "unknown-region", "", 0, "", "", "", false, false},
    };

    cosmo::service::ApplyGuangtieRegionNames(cameras, tree);
    CHECK(cameras[0].regionName == "Alpha");
    CHECK(cameras[1].regionName == "Bravo");
    CHECK(cameras[2].regionName == "Grand");
    CHECK(cameras[4].regionName.empty());

    const auto r1 = cosmo::service::FilterGuangtieCamerasByRegion(cameras, tree, "r1");
    REQUIRE(r1.size() == 3);
    CHECK(r1[0].indexCode == "cam-r1");
    CHECK(r1[1].indexCode == "cam-c1");
    CHECK(r1[2].indexCode == "cam-g1");

    const auto c1 = cosmo::service::FilterGuangtieCamerasByRegion(cameras, tree, "c1");
    REQUIRE(c1.size() == 2);
    CHECK(c1[0].indexCode == "cam-c1");
    CHECK(c1[1].indexCode == "cam-g1");

    const auto unknown =
        cosmo::service::FilterGuangtieCamerasByRegion(cameras, tree, "unknown-region");
    REQUIRE(unknown.size() == 1);
    CHECK(unknown[0].indexCode == "cam-unknown");

    CHECK(cosmo::service::FilterGuangtieCamerasByRegion(cameras, tree, "").size() ==
          cameras.size());
}

TEST_CASE("Guangtie import: real client over loopback reports per-camera failures",
          "[guangtie][import][http]") {
    const std::string regions_body = R"({
        "code": "0",
        "data": {
            "total": 2,
            "list": [
                {"indexCode": "r1", "name": "Region A", "parentIndexCode": ""},
                {"indexCode": "r2", "name": "Region B", "parentIndexCode": ""}
            ]
        }
    })";
    const std::string cameras_body = R"({
        "code": "0",
        "data": {
            "total": 5,
            "list": [
                {"cameraIndexCode": "cam-a", "cameraName": "Camera A", "regionIndexCode": "r1",
                 "status": 0, "statusName": "online"},
                {"cameraIndexCode": "cam-b", "cameraName": "Camera B", "regionIndexCode": "r1",
                 "status": 0, "statusName": "online"},
                {"cameraIndexCode": "cam-c", "cameraName": "Camera C", "regionIndexCode": "r2",
                 "status": 1, "statusName": "offline"},
                {"cameraIndexCode": "cam-d", "cameraName": "Camera D", "regionIndexCode": "r2",
                 "status": 0, "statusName": "online"},
                {"cameraIndexCode": "cam-e", "cameraName": "Camera E", "regionIndexCode": "r2",
                 "status": 0, "statusName": "online"}
            ]
        }
    })";

    cosmo::test::LoopbackHttpServer server;
    REQUIRE(server.Start());
    std::vector<std::string> requests;
    auto served = std::async(std::launch::async, [&]() {
        return server.ServeResponses({{200, regions_body}, {200, cameras_body}}, &requests);
    });

    FakeCameraCrud crud;
    MsgCameraInfo existing;
    existing.videoChannelId    = "cam-e";
    existing.channelType       = MsgCameraType::MsgCameraTypeGuangtie;
    existing.guangtieIndexCode = "cam-e";
    crud.cameras.push_back(existing);
    crud.add_results["cam-b"] = ErrorEnum::CameraCountLimit;
    crud.throw_on_add.insert("cam-c");

    cosmo::service::GuangtieServiceImpl service(crud, LoopbackConfig(server.Port()));
    const auto result = service.Import(
        {"cam-a", "cam-b", "cam-c", "cam-d", "cam-e", "missing-camera", "../evil"});

    REQUIRE(served.get());
    REQUIRE(requests.size() == 2);
    CHECK(requests[0].find("POST /artemis/api/resource/v1/regions HTTP/1.1\r\n") == 0);
    CHECK(requests[1].find("POST /artemis/api/resource/v1/cameras HTTP/1.1\r\n") == 0);
    for (const auto& request : requests) {
        CHECK(HeaderValue(request, "Accept") == "*/*");
        CHECK(HeaderValue(request, "Content-Type") == "application/json");
        CHECK(HeaderValue(request, "X-Ca-Key") == "ak-test");
        CHECK(HeaderValue(request, "X-Ca-Signature-Headers") == "x-ca-key,x-ca-nonce");
        const auto date  = HeaderValue(request, "Date");
        const auto nonce = HeaderValue(request, "X-Ca-Nonce");
        CHECK_FALSE(date.empty());
        CHECK_FALSE(nonce.empty());
        const auto expected = cosmo::service::BuildGuangtieSignature(
            "sk-test", cosmo::service::BuildGuangtieStringToSign(
                           "POST", request.substr(5, request.find(" HTTP/1.1") - 5), date, nonce,
                           "ak-test"));
        CHECK(HeaderValue(request, "X-Ca-Signature") == expected);
    }

    REQUIRE(result.added.size() == 2);
    CHECK(result.added[0].indexCode == "cam-a");
    CHECK(result.added[0].regionName == "Region A");
    CHECK(result.added[0].videoChannelId == "cam-a");
    CHECK_FALSE(result.added[0].streamReady);
    CHECK(result.added[1].indexCode == "cam-d");
    CHECK(result.added[1].regionName == "Region B");

    REQUIRE(result.failed.size() == 5);
    const std::unordered_map<std::string, std::string> reasons = [&]() {
        std::unordered_map<std::string, std::string> map;
        for (const auto& failure : result.failed) {
            map[failure.indexCode] = failure.reason;
        }
        return map;
    }();
    CHECK(reasons.at("cam-b") == "camera_count_limit");
    CHECK(reasons.at("cam-c") == "save_failed");
    CHECK(reasons.at("cam-e") == "already_exists");
    CHECK(reasons.at("missing-camera") == "platform_not_found");
    CHECK(reasons.at("../evil") == "invalid_index_code");
    CHECK(crud.add_calls == 4);

    // A successful import carries stable platform metadata for the guard.
    REQUIRE(crud.cameras.size() == 3);
    const auto& imported = crud.cameras.back();
    CHECK(imported.channelType == MsgCameraType::MsgCameraTypeGuangtie);
    CHECK(imported.guangtieIndexCode == "cam-d");
    CHECK(imported.guangtieRegionName == "Region B");
    CHECK(imported.guangtieGuardEnabled);
    CHECK(imported.channelGroup == "广铁");
}

TEST_CASE("Guangtie keeper: renews empty, failed or expired streams", "[guangtie][keeper]") {
    FakeCameraCrud crud;
    auto add_camera = [&](const std::string& id, const std::string& url, int status, bool guard,
                          int64_t token_expire_at = 0) {
        MsgCameraInfo camera;
        camera.videoChannelId        = id;
        camera.channelName           = "Name " + id;
        camera.channelType           = MsgCameraType::MsgCameraTypeGuangtie;
        camera.url                   = url;
        camera.dataStatus            = status;
        camera.guangtieIndexCode     = id;
        camera.guangtieGuardEnabled  = guard;
        camera.guangtieTokenExpireAt = token_expire_at;
        crud.cameras.push_back(camera);
    };
    add_camera("healthy", "rtsp://old/healthy",
               static_cast<int>(cosmo::service::camera::AlgDemuxStatus::AlgDemuxReading), true);
    add_camera("empty", "", static_cast<int>(cosmo::service::camera::AlgDemuxStatus::AlgDemuxInit),
               true);
    add_camera("failed", "rtsp://old/failed",
               static_cast<int>(cosmo::service::camera::AlgDemuxStatus::AlgDemuxReadFailed), true);
    add_camera("disabled", "", static_cast<int>(cosmo::service::camera::AlgDemuxStatus::AlgDemuxInit),
               false);
    add_camera("expired", "rtsp://old/expired",
               static_cast<int>(cosmo::service::camera::AlgDemuxStatus::AlgDemuxInit), true, 1);
    add_camera("expired-active", "rtsp://old/expired-active",
               static_cast<int>(cosmo::service::camera::AlgDemuxStatus::AlgDemuxReading), true, 1);

    MsgCameraInfo live;
    live.videoChannelId = "live";
    live.channelType    = MsgCameraType::MsgCameraTypeLive;
    crud.cameras.push_back(live);

    std::vector<std::string> fetched;
    cosmo::service::GuangtieStreamKeeper keeper(
        crud,
        [&](const std::string& index_code, int stream_type) {
            fetched.push_back(index_code);
            GuangtiePreview preview;
            preview.url           = "rtsp://new/" + index_code;
            preview.protocol      = "rtsp";
            preview.streamType    = stream_type;
            preview.tokenExpireAt = 424242;
            return preview;
        },
        15);

    keeper.SweepOnce();

    REQUIRE(fetched.size() == 3);
    CHECK(fetched[0] == "empty");
    CHECK(fetched[1] == "failed");
    CHECK(fetched[2] == "expired");
    CHECK(crud.update_calls == 3);

    const auto find = [&](const std::string& id) -> const MsgCameraInfo& {
        for (const auto& camera : crud.cameras) {
            if (camera.videoChannelId == id) {
                return camera;
            }
        }
        throw std::runtime_error("missing camera " + id);
    };
    CHECK(find("healthy").url == "rtsp://old/healthy");
    CHECK(find("empty").url == "rtsp://new/empty");
    CHECK(find("empty").channelName == "Name empty");
    CHECK(find("empty").guangtieTokenExpireAt == 424242);
    CHECK(find("empty").guangtieLastRefreshAt > 0);
    CHECK(find("expired").url == "rtsp://new/expired");
    CHECK(find("expired-active").url == "rtsp://old/expired-active");
    CHECK(find("disabled").url.empty());
    CHECK(find("live").url.empty());
}

TEST_CASE("Guangtie keeper: failed renewal backs off before retrying", "[guangtie][keeper]") {
    FakeCameraCrud crud;
    MsgCameraInfo camera;
    camera.videoChannelId       = "broken";
    camera.channelType          = MsgCameraType::MsgCameraTypeGuangtie;
    camera.guangtieIndexCode    = "broken";
    camera.guangtieGuardEnabled = true;
    crud.cameras.push_back(camera);

    int calls = 0;
    cosmo::service::GuangtieStreamKeeper keeper(
        crud,
        [&](const std::string&, int) -> GuangtiePreview {
            ++calls;
            throw cosmo::service::GuangtieError("HTTP_FAILED", "simulated outage");
        },
        15);

    keeper.SweepOnce();
    CHECK(calls == 1);
    keeper.SweepOnce();
    CHECK(calls == 1);

    // Once the stream reports healthy the retry state is cleared, so a later
    // real failure is retried immediately instead of staying backed off.
    crud.cameras[0].url        = "rtsp://tmp/recovered";
    crud.cameras[0].dataStatus =
        static_cast<int>(cosmo::service::camera::AlgDemuxStatus::AlgDemuxReading);
    keeper.SweepOnce();
    CHECK(calls == 1);
    crud.cameras[0].url.clear();
    crud.cameras[0].dataStatus =
        static_cast<int>(cosmo::service::camera::AlgDemuxStatus::AlgDemuxOpenFailed);
    keeper.SweepOnce();
    CHECK(calls == 2);
}
