#pragma once

#include "Point.hpp"
#include "TriangleMesh.hpp"

#include <optional>
#include <string>
#include <vector>

namespace Slic3r {

// OrcaGarageBuild: test pieces for the span supports of tree support (see TreeSupport::detect_overhangs).
// The reach test finds how far bridges and waves go without support, which sets max_bridge_length and
// support_wave_max_reach. The gap tests print one span per gap with a row of support in its middle, to
// find the bridge and wave top Z distances that hold a span up without sticking to it.
enum class SpanCalibTest { Reach, BridgeGap, WaveGap };

struct SpanCalibParams
{
    SpanCalibTest       test = SpanCalibTest::Reach;
    std::vector<double> bridge_spans{20., 30., 40., 50., 60., 80.};
    std::vector<double> wave_reaches{10., 20., 30., 40., 50.};
    std::vector<double> gaps{0.2, 0.3, 0.4, 0.5, 0.6};
    double              gap_span  = 80.; // of the bridges in the bridge gap test
    double              gap_reach = 40.; // of the waves in the wave gap test
    double              width     = 10.; // across each span
    double              clearance = 10.; // height under each span
    double              thickness = 2.;  // of each span
};

// A bridge between two pillars, or waves reaching out from one, running along x.
struct SpanCalibPiece
{
    std::string  name;
    TriangleMesh mesh;          // in bed coordinates, standing on the bed
    bool         waves  = false;
    double       length = 0.;   // the bridge's span or the waves' reach
    double       gap    = 0.;   // support gap in the gap tests, 0 in the reach test
};

// Lays the pieces out in columns on a bed spanning bed_min..bed_max. Returns nullopt and sets *error
// (translated) when the parameters are invalid or the pieces do not fit.
std::optional<std::vector<SpanCalibPiece>> span_calib_pieces(const SpanCalibParams &params, const Vec2d &bed_min,
                                                             const Vec2d &bed_max, std::string *error);

} // namespace Slic3r
