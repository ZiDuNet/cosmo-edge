#include "catch_amalgamated.hpp"

#include <cstdint>
#include <memory>
#include <vector>

#include "nn/node/dfine_decode_node.h"
#include "nn/node/node_type_utils.h"
#include "nn/utils/op.h"

namespace cosmo::nn {
namespace {

std::shared_ptr<Blob> MakeFloatBlob(const DimsVector& dims) {
    BlobDesc desc;
    desc.name        = "dfine_test";
    desc.device_type = DEVICE_NAIVE;
    desc.data_type   = DATA_TYPE_FLOAT;
    desc.dims        = dims;
    return std::make_shared<Blob>(desc, true);
}

std::shared_ptr<Blob> MakeInt64Blob(const DimsVector& dims) {
    BlobDesc desc;
    desc.name        = "dfine_labels";
    desc.device_type = DEVICE_NAIVE;
    desc.data_type   = DATA_TYPE_INT64;
    desc.dims        = dims;
    return std::make_shared<Blob>(desc, true);
}

TEST_CASE("D-FINE postprocess name resolves to the D-FINE decoder", "[nn][dfine]") {
    CHECK(NodeTypeUtils::NodeTypeFromStr("dfine_postprocess") == NODE_DFINE_DECODE);
    CHECK(NodeTypeUtils::NodeTypeFromStr("yolo_postprocess") == NODE_YOLO_DECODE);
}

TEST_CASE("D-FINE decoder filters, sorts and keeps original pixel coordinates", "[nn][dfine]") {
    YoloPost op("dfine_postprocess");
    op.nms_threshold      = 0.f;
    op.nms_detection_conf = 0.25f;
    op.top_k              = 3;

    DfineDecodeNode node;
    node.SetMaxBatch(1);
    node.LoadParam(&op);
    REQUIRE(static_cast<int>(node.InferTopShapes()) == COSMO_NN_OK);

    auto labels = MakeInt64Blob({1, 4});
    auto boxes  = MakeFloatBlob({1, 4, 4});
    auto scores = MakeFloatBlob({1, 4});
    auto top    = MakeFloatBlob({1, 3, 6});

    auto* label_data = static_cast<int64_t*>(labels->GetHandle().base);
    auto* box_data   = static_cast<float*>(boxes->GetHandle().base);
    auto* score_data = static_cast<float*>(scores->GetHandle().base);
    REQUIRE(label_data != nullptr);
    REQUIRE(box_data != nullptr);
    REQUIRE(score_data != nullptr);

    label_data[0] = 0;
    label_data[1] = 2;
    label_data[2] = 1;
    label_data[3] = 3;

    const float input_boxes[4][4] = {
        {10.f, 20.f, 30.f, 40.f},
        {30.f, 30.f, 50.f, 60.f},
        {70.f, 60.f, 50.f, 80.f},
        {90.f, 100.f, 120.f, 140.f},
    };
    for (int i = 0; i < 4; ++i) {
        for (int j = 0; j < 4; ++j) {
            box_data[i * 4 + j] = input_boxes[i][j];
        }
    }
    score_data[0] = 0.90f;
    score_data[1] = 0.80f;
    score_data[2] = 0.20f;
    score_data[3] = 0.95f;

    std::vector<std::shared_ptr<Blob>> bottoms{labels, boxes, scores};
    std::vector<std::shared_ptr<Blob>> tops{top};
    REQUIRE(static_cast<int>(node.Forward(bottoms, tops)) == COSMO_NN_OK);

    const auto* rows = static_cast<const float*>(top->GetHandle().base);
    REQUIRE(rows != nullptr);
    CHECK(rows[4] == Catch::Approx(0.95f));
    CHECK(rows[5] == Catch::Approx(3.f));
    CHECK(rows[0] == Catch::Approx(90.f));
    CHECK(rows[1] == Catch::Approx(100.f));
    CHECK(rows[2] == Catch::Approx(120.f));
    CHECK(rows[3] == Catch::Approx(140.f));

    CHECK(rows[6 + 4] == Catch::Approx(0.90f));
    CHECK(rows[6 + 5] == Catch::Approx(0.f));
    CHECK(rows[12 + 4] == Catch::Approx(0.80f));
    CHECK(rows[12 + 5] == Catch::Approx(2.f));
    CHECK(rows[12] == Catch::Approx(30.f));
    CHECK(rows[12 + 1] == Catch::Approx(30.f));
}

}  // namespace
}  // namespace cosmo::nn
