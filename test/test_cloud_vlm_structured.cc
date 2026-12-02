#include "catch_amalgamated.hpp"

#include "flow/qwen3vl/OpenAiVlmClient.h"
#include "service/model/ICloudModelService.h"
#include "util/ErrorCode.h"

using cosmo::OpenAiVlmClient;
using cosmo::OpenAiVlmStructuredResult;
using cosmo::util::ErrorEnum;

TEST_CASE("Cloud VLM structured output normalizes the full review schema",
          "[cloud-vlm][vlm][structured]") {
    const std::string text =
        "```json\n"
        "{\"schema_version\":1,\"decision\":\"NO\",\"category\":\"未戴安全帽\","
        "\"severity\":\"high\",\"confidence\":92,\"description\":\"画面中人员未佩戴安全帽\","
        "\"suggestions\":[\"通知现场负责人\"],\"labels\":[\"person\"],"
        "\"need_human_review\":true}\n"
        "```";
    const auto result = OpenAiVlmClient::ParseStructuredResult(text);
    REQUIRE(result.error == ErrorEnum::Success);
    REQUIRE(result.parsed);
    REQUIRE(result.decision == "no");
    REQUIRE(result.category == "未戴安全帽");
    REQUIRE(result.severity == "high");
    REQUIRE(result.confidence == Catch::Approx(0.92f));
    REQUIRE(result.description == "画面中人员未佩戴安全帽");
    REQUIRE(result.suggestions.size() == 1);
    REQUIRE(result.labels.size() == 1);
    REQUIRE(result.need_human_review);
}

TEST_CASE("Cloud VLM structured output clamps confidence and keeps uncertain decisions",
          "[cloud-vlm][vlm][structured]") {
    const auto result = OpenAiVlmClient::ParseStructuredResult(
        "{\"decision\":\"maybe\",\"confidence\":\"1.7\",\"severity\":\"unknown\"}");
    REQUIRE(result.error == ErrorEnum::Success);
    REQUIRE(result.parsed);
    REQUIRE(result.decision == "uncertain");
    REQUIRE(result.confidence == Catch::Approx(1.0f));
    REQUIRE(result.severity == "medium");
    REQUIRE(result.need_human_review);
}

TEST_CASE("Cloud VLM structured output falls back to a plain yes or no answer",
          "[cloud-vlm][vlm][structured]") {
    const auto yes = OpenAiVlmClient::ParseStructuredResult("是");
    REQUIRE(yes.error == ErrorEnum::Success);
    REQUIRE_FALSE(yes.parsed);
    REQUIRE(yes.decision == "yes");

    const auto no = OpenAiVlmClient::ParseStructuredResult("否");
    REQUIRE(no.error == ErrorEnum::Success);
    REQUIRE(no.decision == "no");

    const auto garbage = OpenAiVlmClient::ParseStructuredResult("无法判断这是什么");
    REQUIRE(garbage.error == ErrorEnum::AI_PARSE_OUTPUT_FAILED);
    REQUIRE(garbage.decision == "uncertain");
    REQUIRE(garbage.need_human_review);
}

TEST_CASE("Cloud provider JSON keeps verified status and error details", "[cloud-vlm][provider]") {
    cosmo::service::CloudProviderInfo provider;
    provider.id           = "aliyun-bailian";
    provider.name         = "阿里百炼";
    provider.base_url     = "https://example.com/v1";
    provider.status       = "error";
    provider.latency_ms   = 321;
    provider.last_error   = "HTTP 401";
    provider.last_test_at = "2026-11-30 12:00:00";
    provider.has_api_key  = true;
    provider.api_key_mask = "sk-a****z";

    const nlohmann::json doc = provider;
    const auto restored      = doc.get<cosmo::service::CloudProviderInfo>();
    REQUIRE(restored.status == "error");
    REQUIRE(restored.latency_ms == 321);
    REQUIRE(restored.last_error == "HTTP 401");
    REQUIRE(restored.last_test_at == "2026-11-30 12:00:00");
    REQUIRE(restored.has_api_key);
    REQUIRE(restored.api_key_mask == "sk-a****z");
}

TEST_CASE("Cloud provider JSON keeps transport and custom headers", "[cloud-vlm][provider]") {
    nlohmann::json doc = {
        {"id", "gateway"},
        {"name", "Gateway"},
        {"base_url", "https://gateway.example/v1"},
        {"proxy", "http://127.0.0.1:7890"},
        {"tls_verify", false},
        {"headers", {{"X-Project", "cosmo"}, {"X-Scope", "vlm"}}},
    };
    const auto restored = doc.get<cosmo::service::CloudProviderInfo>();
    REQUIRE(restored.proxy == "http://127.0.0.1:7890");
    REQUIRE_FALSE(restored.tls_verify);
    REQUIRE(restored.headers.size() == 2);
    REQUIRE(restored.headers[0].first == "X-Project");
    REQUIRE(restored.headers[0].second == "cosmo");

    const nlohmann::json serialized = restored;
    const auto second_pass           = serialized.get<cosmo::service::CloudProviderInfo>();
    REQUIRE(second_pass.headers == restored.headers);
    REQUIRE(second_pass.proxy == restored.proxy);
    REQUIRE(second_pass.tls_verify == restored.tls_verify);
}
