#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>

#include "libslic3r/BoundingBox.hpp"
#include "libslic3r/SpanCalib.hpp"

#include <cstddef>
#include <string>

using namespace Slic3r;
using Catch::Matchers::WithinAbs;

// A 250 x 210 mm bed, a Prusa MK4's.
static const Vec2d bed_min(0., 0.);
static const Vec2d bed_max(250., 210.);

TEST_CASE("The reach test lays out every bridge and wave on the bed without overlaps", "[SpanCalib]")
{
    const SpanCalibParams params;
    std::string           error;
    const auto            pieces = span_calib_pieces(params, bed_min, bed_max, &error);
    REQUIRE(pieces.has_value());
    REQUIRE(pieces->size() == params.bridge_spans.size() + params.wave_reaches.size());

    std::vector<BoundingBoxf3> boxes;
    for (const SpanCalibPiece &piece : *pieces)
        boxes.push_back(piece.mesh.bounding_box());
    for (size_t i = 0; i < boxes.size(); ++i) {
        CHECK(boxes[i].min.x() >= bed_min.x());
        CHECK(boxes[i].max.x() <= bed_max.x());
        CHECK(boxes[i].min.y() >= bed_min.y());
        CHECK(boxes[i].max.y() <= bed_max.y());
        CHECK_THAT(boxes[i].min.z(), WithinAbs(0., 1e-6));
        for (size_t j = i + 1; j < boxes.size(); ++j) {
            const bool apart = boxes[i].max.x() < boxes[j].min.x() || boxes[j].max.x() < boxes[i].min.x() ||
                               boxes[i].max.y() < boxes[j].min.y() || boxes[j].max.y() < boxes[i].min.y();
            CHECK(apart);
        }
    }
}

TEST_CASE("A bridge piece is as long as its span and two pillars, a wave piece its reach and one", "[SpanCalib]")
{
    SpanCalibParams params;
    params.bridge_spans = {40.};
    params.wave_reaches = {30.};
    std::string error;
    const auto  pieces = span_calib_pieces(params, bed_min, bed_max, &error);
    REQUIRE(pieces.has_value());
    REQUIRE(pieces->size() == 2);
    // The pillars are 8 mm long; the span sits 10 mm up and is 2 mm thick.
    CHECK_FALSE((*pieces)[0].waves);
    CHECK_THAT((*pieces)[0].mesh.bounding_box().size().x(), WithinAbs(56., 1e-4));
    CHECK((*pieces)[1].waves);
    CHECK_THAT((*pieces)[1].mesh.bounding_box().size().x(), WithinAbs(38., 1e-4));
    CHECK_THAT((*pieces)[1].mesh.bounding_box().max.z(), WithinAbs(12., 1e-4));
}

TEST_CASE("The bridge gap test prints one bridge of the gap span per gap, in order", "[SpanCalib]")
{
    SpanCalibParams params;
    params.test = SpanCalibTest::BridgeGap;
    std::string error;
    const auto  pieces = span_calib_pieces(params, bed_min, bed_max, &error);
    REQUIRE(pieces.has_value());
    REQUIRE(pieces->size() == params.gaps.size());
    for (size_t i = 0; i < pieces->size(); ++i) {
        CHECK_FALSE((*pieces)[i].waves);
        CHECK_THAT((*pieces)[i].length, WithinAbs(params.gap_span, 1e-9));
        CHECK_THAT((*pieces)[i].gap, WithinAbs(params.gaps[i], 1e-9));
    }
}

TEST_CASE("Span calibration refuses pieces longer than the bed", "[SpanCalib]")
{
    SpanCalibParams params;
    params.test     = SpanCalibTest::BridgeGap;
    params.gap_span = 280.;
    std::string error;
    CHECK_FALSE(span_calib_pieces(params, bed_min, bed_max, &error).has_value());
    CHECK_FALSE(error.empty());
}
