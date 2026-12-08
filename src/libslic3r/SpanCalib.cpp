#include "SpanCalib.hpp"

#include "I18N.hpp"
#include "format.hpp"

#include <algorithm>

namespace Slic3r {

namespace {

// Length of each pillar along the span, which also holds the waves.
constexpr double pillar_length = 8.;
// Room between pieces, and between the pieces and the edge of the bed.
constexpr double piece_gap = 8.;
constexpr double bed_margin = 10.;
// The bumps that count a gap test piece's place: their side, height and pitch along the piece.
constexpr double bump_size = 1.5;
constexpr double bump_height = 1.;
constexpr double bump_pitch = 3.;

TriangleMesh box(double x0, double y0, double z0, double x1, double y1, double z1)
{
    TriangleMesh mesh(its_make_cube(x1 - x0, y1 - y0, z1 - z0));
    mesh.translate(float(x0), float(y0), float(z0));
    return mesh;
}

// A piece at the origin: pillars rise into the span rather than meet it, since a coplanar join
// slices ambiguously. bumps on top count its place in a gap test.
TriangleMesh make_piece(const SpanCalibParams &params, bool waves, double length, int bumps)
{
    const double top    = params.clearance + params.thickness;
    const double extent = waves ? pillar_length + length : 2. * pillar_length + length;
    TriangleMesh mesh   = box(0., 0., 0., pillar_length, params.width, params.clearance + 1.);
    if (!waves)
        mesh.merge(box(pillar_length + length, 0., 0., extent, params.width, params.clearance + 1.));
    mesh.merge(box(0., 0., params.clearance, extent, params.width, top));
    for (int i = 0; i < bumps; ++i) {
        const double x = 2. + i * bump_pitch;
        const double y = 0.5 * (params.width - bump_size);
        mesh.merge(box(x, y, top - 0.5, x + bump_size, y + bump_size, top + bump_height));
    }
    return mesh;
}

bool valid_list(const std::vector<double> &values, double min, double max)
{
    return !values.empty() && values.size() <= 12 &&
           std::all_of(values.begin(), values.end(), [min, max](double v) { return v >= min && v <= max; });
}

} // namespace

std::optional<std::vector<SpanCalibPiece>> span_calib_pieces(const SpanCalibParams &params, const Vec2d &bed_min,
                                                             const Vec2d &bed_max, std::string *error)
{
    const auto fail = [error](const std::string &message) -> std::optional<std::vector<SpanCalibPiece>> {
        if (error)
            *error = message;
        return std::nullopt;
    };
    if (params.width < 3. || params.width > 50.)
        return fail(_u8L("The width has to be between 3 and 50 mm."));
    if (params.clearance < 2. || params.clearance > 100.)
        return fail(_u8L("The height under the spans has to be between 2 and 100 mm."));
    if (params.thickness < 0.5 || params.thickness > 10.)
        return fail(_u8L("The thickness has to be between 0.5 and 10 mm."));

    struct Spec { bool waves; double length; double gap; };
    std::vector<Spec> specs;
    switch (params.test) {
    case SpanCalibTest::Reach:
        if (!valid_list(params.bridge_spans, 1., 300.) || !valid_list(params.wave_reaches, 1., 300.))
            return fail(_u8L("Use 1 to 12 bridge spans and 1 to 12 wave reaches, each between 1 and 300 mm."));
        for (double span : params.bridge_spans)
            specs.push_back({false, span, 0.});
        for (double reach : params.wave_reaches)
            specs.push_back({true, reach, 0.});
        break;
    case SpanCalibTest::BridgeGap:
    case SpanCalibTest::WaveGap: {
        const bool   waves  = params.test == SpanCalibTest::WaveGap;
        const double length = waves ? params.gap_reach : params.gap_span;
        if (length < 1. || length > 300.)
            return fail(waves ? _u8L("The wave reach has to be between 1 and 300 mm.") :
                                _u8L("The bridge span has to be between 1 and 300 mm."));
        if (!valid_list(params.gaps, 0.01, 3.))
            return fail(_u8L("Use 1 to 12 gaps, each between 0.01 and 3 mm."));
        for (double gap : params.gaps)
            specs.push_back({waves, length, gap});
        break;
    }
    }

    // Columns from the front left corner, each as long as its longest piece.
    std::vector<SpanCalibPiece> pieces;
    const double left = bed_min.x() + bed_margin, front = bed_min.y() + bed_margin;
    const double right = bed_max.x() - bed_margin, back = bed_max.y() - bed_margin;
    double       x = left, y = front, column_length = 0.;
    for (size_t i = 0; i < specs.size(); ++i) {
        const Spec  &spec   = specs[i];
        const double extent = spec.waves ? pillar_length + spec.length : 2. * pillar_length + spec.length;
        if (y + params.width > back) {
            x += column_length + piece_gap;
            y             = front;
            column_length = 0.;
        }
        if (y + params.width > back || x + extent > right)
            return fail(_u8L("The test pieces do not fit on the bed. Use fewer or shorter spans, or a narrower width."));
        const bool      gap_test = params.test != SpanCalibTest::Reach;
        SpanCalibPiece  piece;
        piece.waves  = spec.waves;
        piece.length = spec.length;
        piece.gap    = spec.gap;
        piece.mesh   = make_piece(params, spec.waves, spec.length, gap_test ? int(i) + 1 : 0);
        piece.mesh.translate(float(x), float(y), 0.f);
        // TRN: Names of the test pieces. %1% is the bridge's span or the waves' reach, %2% the support gap, in mm.
        piece.name = gap_test ? format(spec.waves ? _u8L("wave gap %2% mm, reach %1% mm") : _u8L("bridge gap %2% mm, span %1% mm"),
                                       spec.length, spec.gap) :
                                format(spec.waves ? _u8L("wave reach %1% mm") : _u8L("bridge span %1% mm"), spec.length);
        pieces.emplace_back(std::move(piece));
        y += params.width + piece_gap;
        column_length = std::max(column_length, extent);
    }
    return pieces;
}

} // namespace Slic3r
