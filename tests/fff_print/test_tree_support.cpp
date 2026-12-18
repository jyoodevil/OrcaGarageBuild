#include <catch2/catch_all.hpp>

#include <algorithm>
#include <initializer_list>
#include "libslic3r/Config.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/Point.hpp"
#include <cstddef>
#include "libslic3r/libslic3r.h"

#include <catch2/catch_test_macros.hpp>
#include <catch2/catch_message.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include "libslic3r/Layer.hpp"
#include "libslic3r/TriangleMesh.hpp"

#include "test_helpers.hpp"
#include "libslic3r/ExtrusionEntityCollection.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/BoundingBox.hpp"
#include "libslic3r/ClipperUtils.hpp"
#include "libslic3r/ExtrusionEntity.hpp"
#include "libslic3r/GCodeReader.hpp"
#include "libslic3r/Polygon.hpp"
#include "libslic3r/TriangleMesh.hpp"
#include <cmath>
#include <functional>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

using namespace Slic3r::Test;
using namespace Slic3r;

namespace {

// The upper plate overhangs both the lower plate and open air, so branches land on the model and on
// the bed in the same slice.
TriangleMesh two_tier_mesh()
{
    TriangleMesh lower  = make_cube(30, 30, 3);
    TriangleMesh column = make_cube(8, 8, 15);
    TriangleMesh upper  = make_cube(50, 50, 3);
    // Each part overlaps the one below rather than resting on it; a coplanar join slices ambiguously.
    column.translate(11.f, 11.f, 2.f);
    upper.translate(-10.f, -10.f, 16.f);
    TriangleMesh mesh = lower;
    mesh.merge(column);
    mesh.merge(upper);
    return mesh;
}

// A 12 mm wide deck held up only at its ends, by two pillars 80 mm apart, so its bridge lines run
// the 80 mm between them.
TriangleMesh floating_deck_mesh()
{
    TriangleMesh front = make_cube(12, 10, 10);
    TriangleMesh back  = make_cube(12, 10, 10);
    TriangleMesh deck  = make_cube(12, 100, 3);
    back.translate(0.f, 90.f, 0.f);
    // The deck overlaps the pillars rather than resting on them; a coplanar join slices ambiguously.
    deck.translate(0.f, 0.f, 9.f);
    TriangleMesh mesh = front;
    mesh.merge(back);
    mesh.merge(deck);
    return mesh;
}

// A deck on two walls 8 mm apart. It is 70 mm long, but its bridge lines run the 8 mm across.
TriangleMesh slot_ceiling_mesh()
{
    TriangleMesh left  = make_cube(5, 70, 10);
    TriangleMesh right = make_cube(5, 70, 10);
    TriangleMesh deck  = make_cube(18, 70, 3);
    right.translate(13.f, 0.f, 0.f);
    deck.translate(0.f, 0.f, 9.f);
    TriangleMesh mesh = left;
    mesh.merge(right);
    mesh.merge(deck);
    return mesh;
}

// The floating deck with a 5 mm wide shelf reaching 12 mm out sideways from its front pillar, level
// with the deck, for waves to cover on the deck's first layer. It sits at the pillar's outer end so
// the two overhangs stay apart.
TriangleMesh deck_with_shelf_mesh()
{
    TriangleMesh mesh  = floating_deck_mesh();
    TriangleMesh shelf = make_cube(13, 5, 3);
    shelf.translate(-12.f, 0.f, 9.f);
    mesh.merge(shelf);
    return mesh;
}

// A 10 mm square column with a shelf reaching 40 mm out from one side of its top, for waves.
TriangleMesh wave_shelf_mesh()
{
    TriangleMesh mesh  = make_cube(10, 10, 10);
    TriangleMesh shelf = make_cube(50, 10, 3);
    shelf.translate(0.f, 0.f, 9.f);
    mesh.merge(shelf);
    return mesh;
}

// A 10 mm thick wall with a 6 mm wide doorway through it. Its top closes the way the top of a hole
// does: 0.6 mm in from each side on each of five 0.2 mm layers, from z = 10.
TriangleMesh stepped_slot_mesh()
{
    TriangleMesh mesh  = make_cube(10, 12, 20);
    TriangleMesh right = make_cube(10, 12, 20);
    right.translate(0.f, 18.f, 0.f);
    mesh.merge(right);
    for (int step = 1; step <= 5; ++step) {
        const float z     = 10.f + 0.2f * float(step - 1);
        const float reach = 0.6f * float(step);
        // Each step overlaps the wall beside it rather than touching it.
        TriangleMesh left_step  = make_cube(10, 1 + reach, 20 - z);
        TriangleMesh right_step = make_cube(10, 1 + reach, 20 - z);
        left_step.translate(0.f, 11.f, z);
        right_step.translate(0.f, 18.f - reach, z);
        mesh.merge(left_step);
        mesh.merge(right_step);
    }
    return mesh;
}

TriangleMesh scaled(TestMesh id, float scale)
{
    TriangleMesh mesh = Slic3r::Test::mesh(id);
    mesh.scale(scale);
    return mesh;
}

// `extra` is applied last, so a caller can add or override any key.
void slice_with_tree_support(const TriangleMesh &mesh, Slic3r::Print &print, const char *style,
                             int threshold_angle = 30, int build_plate_only = 0, int raft_layers = 0,
                             std::initializer_list<Slic3r::ConfigBase::SetDeserializeItem> extra = {})
{
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set_deserialize_strict({
        { "enable_support",              1 },
        { "support_type",                "tree(auto)" },
        { "support_style",               style },
        { "support_on_build_plate_only", build_plate_only },
        { "support_threshold_angle",     threshold_angle },
        { "raft_layers",                 raft_layers },
        { "layer_height",                0.2 },
    });
    config.set_deserialize_strict(extra);
    Slic3r::Test::init_and_process_print({ mesh }, print, config);
}

Points support_points(const Slic3r::Print &print)
{
    Points points;
    for (const SupportLayer *layer : print.objects().front()->support_layers())
        layer->support_fills.collect_points(points);
    return points;
}

size_t support_point_count(const TriangleMesh &mesh, const char *style, int threshold_angle = 30,
                           int build_plate_only = 0)
{
    Slic3r::Print print;
    slice_with_tree_support(mesh, print, style, threshold_angle, build_plate_only);
    return support_points(print).size();
}

// Index of the first differing point, or the common length when they match. An index keeps a
// failure readable; comparing the vectors themselves dumps thousands of points.
size_t first_difference(const Points &a, const Points &b)
{
    const size_t common = std::min(a.size(), b.size());
    for (size_t i = 0; i < common; ++i)
        if (a[i] != b[i])
            return i;
    return common;
}

// Slice `mesh` twice and require an identical support point sequence. Point counts and total
// length are order insensitive, so the sequence is what a reordering shows up in.
void sliced_twice_matches(const TriangleMesh &mesh, int build_plate_only, const char *style = "tree_slim",
                          std::initializer_list<Slic3r::ConfigBase::SetDeserializeItem> extra = {})
{
    Slic3r::Print first_print, second_print;
    slice_with_tree_support(mesh, first_print, style, 30, build_plate_only, 0, extra);
    slice_with_tree_support(mesh, second_print, style, 30, build_plate_only, 0, extra);
    const Points first  = support_points(first_print);
    const Points second = support_points(second_print);
    REQUIRE(first.size() > 1000); // without support the comparison below passes vacuously
    REQUIRE(second.size() == first.size());
    REQUIRE(first_difference(first, second) == first.size());
}

} // namespace

TEST_CASE("Tree support is generated for an overhang and not for a plain cube", "[TreeSupport]")
{
    REQUIRE(support_point_count(scaled(TestMesh::overhang, 2.f), "tree_slim") > 1000);
    REQUIRE(support_point_count(Slic3r::Test::cube(20), "tree_slim") == 0);
}

TEST_CASE("Restricting tree support to the build plate changes what is generated", "[TreeSupport]")
{
    const TriangleMesh mesh = two_tier_mesh();
    const size_t anywhere    = support_point_count(mesh, "tree_slim", 30, 0);
    const size_t plate_only  = support_point_count(mesh, "tree_slim", 30, 1);
    REQUIRE(anywhere > 1000);
    REQUIRE(plate_only > 1000);
    // The upper plate overhangs the lower one, so some branches would land on the model.
    REQUIRE(plate_only != anywhere);
}

TEST_CASE("Tree support layers rise monotonically within the layer height limits", "[TreeSupport]")
{
    Slic3r::Print print;
    slice_with_tree_support(scaled(TestMesh::overhang, 2.f), print, "tree_slim");
    const double nozzle = print.config().nozzle_diameter.values.front();

    size_t checked = 0;
    double previous = 0;
    bool   previous_was_adjacent = false;
    for (const SupportLayer *layer : print.objects().front()->support_layers()) {
        if (layer->print_z <= 0 || layer->height <= 0) {
            // Layers with no nodes are left at zero. Skipping one leaves a hole, so the next pair
            // spans more than one layer and its gap says nothing about the layer height limit.
            previous_was_adjacent = false;
            continue;
        }
        if (previous > 0) {
            CAPTURE(previous, layer->print_z);
            REQUIRE(layer->print_z > previous);
            if (previous_was_adjacent)
                REQUIRE(layer->print_z - previous <= nozzle + EPSILON);
        }
        previous = layer->print_z;
        previous_was_adjacent = true;
        ++checked;
    }
    REQUIRE(checked > 10);
}

TEST_CASE("A raft is still generated under tree support", "[TreeSupport]")
{
    // The mesh supports itself, so a layer count alone passes with no raft at all.
    Slic3r::Print rafted, unrafted;
    slice_with_tree_support(scaled(TestMesh::overhang, 2.f), rafted, "tree_slim", 30, 0, 3);
    slice_with_tree_support(scaled(TestMesh::overhang, 2.f), unrafted, "tree_slim", 30, 0, 0);
    const PrintObject *rafted_object   = rafted.objects().front();
    const PrintObject *unrafted_object = unrafted.objects().front();
    REQUIRE(rafted_object->support_layers().size() > unrafted_object->support_layers().size());
    // The raft goes under the object.
    REQUIRE(rafted_object->layers().front()->print_z > unrafted_object->layers().front()->print_z);
}

// drop_nodes() decides the node merges and spawns the next layer's nodes in parallel. Every one of
// those decisions has to be applied in a fixed order, or the same model gives different branches on
// each slice.
TEST_CASE("Tree support toolpaths do not depend on thread scheduling", "[TreeSupport][Regression]")
{
    // Scaled up so that a layer holds enough nodes for the parallel range to be split. At stock
    // size it stays in one chunk and the order never varies.
    SECTION("overhang")            { sliced_twice_matches(scaled(TestMesh::overhang, 2.f), 0); }
    SECTION("bridge with hole")    { sliced_twice_matches(scaled(TestMesh::bridge_with_hole, 3.f), 0); }
    // Dropping every branch that cannot reach the bed leaves the survivors dense enough that the
    // neighbour merge fires in bulk.
    SECTION("on the build plate")  { sliced_twice_matches(scaled(TestMesh::overhang, 4.f), 1); }
    // Branches resting on the model are what put nodes in a part group other than 0, which is the
    // only way to reach the prune in the second pass. tree_hybrid additionally builds polygon
    // nodes, so it is the only style that exercises the overhang merge.
    SECTION("resting on the model") { sliced_twice_matches(two_tier_mesh(), 0); }
    SECTION("hybrid on the model")  { sliced_twice_matches(two_tier_mesh(), 0, "tree_hybrid"); }
}

// Prim breaks equal-distance ties by heap address. A 1 mm branch diameter puts neighbours close
// enough to tie, and an explicit line width pins max_move_dist, so the moved tie winner reaches
// the support toolpaths.
TEST_CASE("Tree support toolpaths do not depend on the MST tie order", "[TreeSupport][Regression]")
{
    sliced_twice_matches(two_tier_mesh(), 0, "tree_hybrid", {
        { "tree_support_branch_diameter", 1.0 },
        { "tree_support_branch_distance", 5.0 },
        { "tree_support_branch_angle",    40 },
        { "support_line_width",           0.4 },
    });
}

// Tree support points with every overhang supported but the bridges shorter than max_bridge_length.
static size_t bridge_limited_points(const TriangleMesh &mesh, double max_bridge_length)
{
    Slic3r::Print print;
    slice_with_tree_support(mesh, print, "tree_slim", 30, 0, 0, {
        { "support_critical_regions_only", 0 },
        { "support_remove_small_overhang", 1 },
        { "max_bridge_length",             max_bridge_length },
        // An automatic (0) line width leaves each layer's overhang its own cluster.
        { "line_width",                    0.42 },
    });
    return support_points(print).size();
}

// The limit is compared with how far a bridge's lines run, not with the longer side of the area
// it covers.
TEST_CASE("Max bridge length measures a bridge along its lines", "[TreeSupport][BridgeLength]")
{
    // A 1000 mm limit leaves every bridge here unsupported, so it is the baseline to compare with.
    // The deck's lines run 80 mm, past a 30 mm limit.
    const size_t deck_limited   = bridge_limited_points(floating_deck_mesh(), 30.);
    const size_t deck_unlimited = bridge_limited_points(floating_deck_mesh(), 1000.);
    REQUIRE(deck_limited > 1000);
    REQUIRE(deck_limited > deck_unlimited);

    // The slot is 70 mm long, but its lines run 8 mm, so a 30 mm limit leaves it unsupported too.
    REQUIRE(bridge_limited_points(slot_ceiling_mesh(), 30.) == bridge_limited_points(slot_ceiling_mesh(), 1000.));
}

// No layer of the doorway's top holds a bridge surface, but together its steps bridge the 6 mm.
TEST_CASE("Max bridge length counts the stepped top of a doorway as a bridge across it", "[TreeSupport][BridgeLength]")
{
    REQUIRE(bridge_limited_points(stepped_slot_mesh(), 3.) > 0);
    REQUIRE(bridge_limited_points(stepped_slot_mesh(), 30.) == 0);
}

// An overhang this close to the bed gets its contact and both interface layers straight down to the
// bed, with no tree under them. Those interface layers must still be printed.
TEST_CASE("Organic support under an overhang just above the bed reaches the bed", "[TreeSupport][OrganicBedRoof]")
{
    // A 10 mm column with a 20 mm shelf off its side whose underside is 0.8 mm above the bed.
    TriangleMesh mesh  = make_cube(10, 10, 10);
    TriangleMesh shelf = make_cube(21, 10, 2);
    // The shelf overlaps the column rather than touching it; a coplanar join slices ambiguously.
    shelf.translate(9.f, 0.f, 0.8f);
    mesh.merge(shelf);

    // Layers are 0.2 mm, so the shelf starts on the layer printed at z = 1.0. One empty 0.2 mm gap
    // layer puts the contact at z = 0.6, and the two interface layers under it at z = 0.4 and 0.2.
    Slic3r::Print print;
    slice_with_tree_support(mesh, print, "organic", 30, 1, 0, {
        { "initial_layer_print_height",       0.2 },
        { "support_top_z_distance",           0.2 },
        { "support_interface_top_layers",     2 },
        { "independent_support_layer_height", 0 },
    });

    for (const double z : { 0.2, 0.4, 0.6 }) {
        CAPTURE(z);
        size_t points = 0;
        for (const SupportLayer *layer : print.objects().front()->support_layers())
            if (std::abs(layer->print_z - z) < EPSILON) {
                Points layer_points;
                layer->support_fills.collect_points(layer_points);
                points += layer_points.size();
            }
        REQUIRE(points > 0);
    }
}

// Waves on one overhang take the support only from the area they cover, not from the rest of their layer.
TEST_CASE("Tree support holds up a long bridge on a layer where waves cover another overhang", "[TreeSupport][WaveSupport]")
{
    const auto slice = [](Slic3r::Print &print, int waves) {
        slice_with_tree_support(deck_with_shelf_mesh(), print, "tree_slim", 30, 0, 0, {
            { "support_critical_regions_only",                0 },
            { "max_bridge_length",                            30 },
            { "line_width",                                   0.42 },
            { "wave_overhangs",                               waves },
            { "support_remaining_areas_after_wave_overhangs", 1 },
        });
    };
    Slic3r::Print with_waves, without_waves;
    slice(with_waves, 1);
    slice(without_waves, 0);

    // The waves have to cover the shelf, which shares its first layer with the deck's bridge.
    bool has_waves = false;
    for (const Layer *layer : with_waves.objects().front()->layers())
        has_waves |= !layer->wave_overhang_covered_polygons.empty();
    REQUIRE(has_waves);

    // The deck's 80 mm bridge is not covered by the waves, so it keeps its support beside them.
    INFO("without waves: " << support_points(without_waves).size() << " points");
    REQUIRE(support_points(with_waves).size() > 1000);
}

// The highest layer that holds support.
static double top_support_z(const Slic3r::Print &print)
{
    double top = 0.;
    for (const SupportLayer *layer : print.objects().front()->support_layers())
        if (!layer->support_fills.entities.empty())
            top = std::max(top, layer->print_z);
    return top;
}

// The deck's lines run 80 mm, so with a 30 mm limit 1% keeps two rows of support across it.
TEST_CASE("Span support density keeps rows of support under a long bridge", "[TreeSupport][SpanSupport]")
{
    const auto points = [](int density) {
        Slic3r::Print print;
        slice_with_tree_support(floating_deck_mesh(), print, "tree_slim", 30, 0, 0, {
            { "support_critical_regions_only", 0 },
            { "max_bridge_length",             30 },
            { "line_width",                    0.42 },
            { "support_span_density",          density },
        });
        return support_points(print).size();
    };
    const size_t rows = points(1);
    REQUIRE(rows > 0);
    REQUIRE(rows < points(100));
    REQUIRE(points(0) == 0);
}

// 0.8 mm against a 0.2 mm top Z distance moves the deck's support three 0.2 mm layers down.
TEST_CASE("Bridge top Z distance lowers the support under a bridge", "[TreeSupport][SpanSupport]")
{
    const auto top = [](double gap) {
        Slic3r::Print print;
        slice_with_tree_support(floating_deck_mesh(), print, "tree_slim", 30, 0, 0, {
            { "support_critical_regions_only", 0 },
            { "max_bridge_length",             30 },
            { "line_width",                    0.42 },
            { "layer_height",                  0.2 },
            { "thick_bridges",                 0 },
            { "support_top_z_distance",        0.2 },
            { "support_bridge_top_z_distance", gap },
        });
        return top_support_z(print);
    };
    REQUIRE(top(0.8) < top(0.) - 0.5);
}

// The shelf's waves reach 40 mm; a 20 mm max wave reach keeps a row of support under them.
TEST_CASE("Max wave reach keeps rows of support under waves past it", "[TreeSupport][SpanSupport]")
{
    const auto slice = [](Slic3r::Print &print, int reach) {
        slice_with_tree_support(wave_shelf_mesh(), print, "tree_slim", 30, 0, 0, {
            { "support_critical_regions_only",                0 },
            { "line_width",                                   0.42 },
            { "wave_overhangs",                               1 },
            { "support_remaining_areas_after_wave_overhangs", 1 },
            { "support_wave_max_reach",                       reach },
            { "support_span_density",                         1 },
        });
    };
    Slic3r::Print unlimited, limited;
    slice(unlimited, 0);
    slice(limited, 20);

    bool has_waves = false;
    for (const Layer *layer : limited.objects().front()->layers())
        has_waves |= !layer->wave_overhang_covered_polygons.empty();
    REQUIRE(has_waves);
    REQUIRE(support_points(limited).size() > support_points(unlimited).size());
}

static size_t count_occurrences(const std::string &text, const std::string &needle)
{
    size_t n = 0;
    for (size_t pos = text.find(needle); pos != std::string::npos; pos = text.find(needle, pos + needle.size()))
        ++n;
    return n;
}

// Smart prints each wave line as its own path, so a per-line override would keep switching the hotend.
TEST_CASE("Wave nozzle temperature is held for the whole run of wave lines", "[WaveOverhang][WaveTemp]")
{
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set_deserialize_strict({
        { "layer_height",               0.2 },
        { "line_width",                 0.42 },
        { "nozzle_temperature",         215 },
        { "wave_overhangs",             1 },
        { "wave_overhang_pattern",      "smart" },
        { "wave_overhang_nozzle_temp",  190 },
        { "wave_overhang_debug_gcode",  1 },
    });
    Slic3r::Print print;
    Slic3r::Model model;
    Slic3r::Test::init_print(std::vector<TriangleMesh>{ wave_shelf_mesh() }, print, model, config);
    const std::string gcode = Slic3r::Test::gcode(print);

    const size_t wave_paths = count_occurrences(gcode, "; WAVE_OVERHANG_START");
    const size_t overrides  = count_occurrences(gcode, "M104 S190 ; wave-overhang temp override");
    const size_t restores   = count_occurrences(gcode, "M104 S215 ; wave-overhang temp restore");
    INFO(wave_paths << " wave paths, " << overrides << " overrides, " << restores << " restores");
    REQUIRE(wave_paths > 3);
    CHECK(overrides >= 1);
    CHECK(overrides < wave_paths);
    CHECK(restores == overrides);
    // The hotend is turned down while the first wave line is printed, not after it.
    CHECK(gcode.find("wave-overhang temp override") < gcode.find("; WAVE_OVERHANG_END"));
}

// A wave line printed faster than the min wave time waits out the rest at its end. The nozzle lifts by the Z hop for
// that wait, so it does not rest on the soft end of the line and melt it into a ball.
TEST_CASE("The nozzle lifts off the end of a wave line for the min wave time dwell", "[WaveOverhang][WaveDwell]")
{
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set_deserialize_strict({
        { "layer_height",                     0.2 },
        { "line_width",                       0.42 },
        { "wave_overhangs",                   1 },
        { "wave_overhang_pattern",            "smart" },
        { "wave_overhang_min_wave_time",      30 },
        { "wave_overhang_end_retract_length", 0.5 },
        { "z_hop",                            "0.4" },
        { "retract_lift_above",               "0" },
        { "retract_lift_below",               "0" },
    });
    Slic3r::Print print;
    Slic3r::Model model;
    Slic3r::Test::init_print(std::vector<TriangleMesh>{ wave_shelf_mesh() }, print, model, config);
    const std::string gcode = Slic3r::Test::gcode(print);

    int    dwells          = 0;
    double last_extrusion_z = 0.;
    GCodeReader reader;
    reader.parse_buffer(gcode, [&](GCodeReader &self, const GCodeReader::GCodeLine &line) {
        if (line.extruding(self) && line.dist_XY(self) > EPSILON)
            last_extrusion_z = self.z();
        else if (line.cmd_is("G4") && line.comment().find("min_wave_time dwell") != std::string_view::npos) {
            ++ dwells;
            CHECK_THAT(self.z() - last_extrusion_z, Catch::Matchers::WithinAbs(0.4, 0.01));
        }
    });
    REQUIRE(dwells > 3);
}

// The shelf reaches 40 mm past the cube, so a 20 mm reach puts rows at 20 mm and under the tip.
TEST_CASE("Max wave reach puts the last row of support under the tip of the waves", "[TreeSupport][SpanSupport][WaveTip]")
{
    Slic3r::Print print;
    slice_with_tree_support(wave_shelf_mesh(), print, "tree_slim", 30, 0, 0, {
        { "support_critical_regions_only",                0 },
        { "line_width",                                   0.42 },
        { "wave_overhangs",                               1 },
        { "support_remaining_areas_after_wave_overhangs", 1 },
        { "support_wave_max_reach",                       20 },
        { "support_span_density",                         1 },
    });
    BoundingBox object_box;
    for (const Layer *layer : print.objects().front()->layers())
        object_box.merge(get_extents(layer->lslices));
    const Points supports = support_points(print);
    REQUIRE(! supports.empty());
    const BoundingBox support_box(supports);
    INFO("support reaches x = " << unscale<double>(support_box.max.x()) << ", shelf tip at x = " << unscale<double>(object_box.max.x()));
    CHECK(support_box.max.x() > object_box.max.x() - scale_(3.));
}

// Wave paths, or the paths of a role, anywhere under an extrusion entity.
static void collect_paths(const ExtrusionEntity *entity, const std::function<bool(const ExtrusionPath &)> &keep,
                          std::vector<const ExtrusionPath *> &out)
{
    if (const auto *collection = dynamic_cast<const ExtrusionEntityCollection *>(entity)) {
        for (const ExtrusionEntity *child : collection->entities)
            collect_paths(child, keep, out);
    } else if (const auto *path = dynamic_cast<const ExtrusionPath *>(entity)) {
        if (keep(*path))
            out.push_back(path);
    } else if (const auto *multi = dynamic_cast<const ExtrusionMultiPath *>(entity)) {
        for (const ExtrusionPath &p : multi->paths)
            if (keep(p))
                out.push_back(&p);
    } else if (const auto *loop = dynamic_cast<const ExtrusionLoop *>(entity)) {
        for (const ExtrusionPath &p : loop->paths)
            if (keep(p))
                out.push_back(&p);
    }
}

// The extra bridge layer was put over the waves as thick bridge lines; over them it is floor.
TEST_CASE("The layer over the waves is floor, not an extra bridge layer", "[WaveOverhang][WaveFloor]")
{
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set_deserialize_strict({
        { "layer_height",               0.2 },
        { "line_width",                 0.42 },
        { "wave_overhangs",             1 },
        { "wave_overhang_floor_layers", 2 },
        { "enable_extra_bridge_layer",  "external_bridge_only" },
    });
    Slic3r::Print print;
    Slic3r::Test::init_and_process_print({ wave_shelf_mesh() }, print, config);

    const auto &layers  = print.objects().front()->layers();
    size_t      checked = 0;
    for (size_t i = 0; i + 1 < layers.size(); ++i) {
        if (layers[i]->wave_overhang_covered_polygons.empty())
            continue;
        ++checked;
        const Polygons waves = shrink(layers[i]->wave_overhang_covered_polygons, float(scale_(1.)));
        std::vector<const ExtrusionPath *> bridges;
        for (const LayerRegion *layerm : layers[i + 1]->regions())
            collect_paths(&layerm->fills, [](const ExtrusionPath &p) { return p.role() == erBridgeInfill; }, bridges);
        size_t over_waves = 0;
        for (const ExtrusionPath *path : bridges)
            for (const Point &pt : path->polyline.to_polyline().points)
                over_waves += contains(waves, pt) ? 1 : 0;
        INFO("layer " << i + 1 << ": " << bridges.size() << " bridge paths");
        CHECK(over_waves == 0);
    }
    REQUIRE(checked > 0);
}

// Directions of the wave lines in G-code with the wave debug markers, one per wave path.
static std::vector<Vec2d> wave_line_directions(const std::string &gcode)
{
    std::vector<Vec2d> out;
    std::istringstream in(gcode);
    std::string        line;
    Vec2d              pos = Vec2d::Zero(), start = Vec2d::Zero(), end = Vec2d::Zero();
    bool               inside = false, extruded = false;
    while (std::getline(in, line)) {
        if (line.rfind("; WAVE_OVERHANG_START", 0) == 0) {
            inside   = true;
            extruded = false;
        } else if (line.rfind("; WAVE_OVERHANG_END", 0) == 0) {
            if (inside && extruded)
                out.emplace_back(end - start);
            inside = false;
        } else if (line.rfind("G1 ", 0) == 0) {
            Vec2d              next = pos;
            double             e    = 0.;
            std::istringstream words(line.substr(0, line.find(';')));
            std::string        word;
            while (words >> word) {
                if (word[0] == 'X')
                    next.x() = std::stod(word.substr(1));
                else if (word[0] == 'Y')
                    next.y() = std::stod(word.substr(1));
                else if (word[0] == 'E')
                    e = std::stod(word.substr(1));
            }
            if (inside && e > 0. && next != pos) {
                if (! extruded)
                    start = pos;
                extruded = true;
                end      = next;
            }
            pos = next;
        }
    }
    return out;
}

// Neighbouring long wave lines that run opposite ways, and the same way.
static std::pair<int, int> wave_line_turns(const char *seam_mode)
{
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set_deserialize_strict({
        { "layer_height",              0.2 },
        { "line_width",                0.42 },
        { "use_relative_e_distances",  1 },
        { "wave_overhangs",            1 },
        { "wave_overhang_pattern",     "smart" },
        { "wave_overhang_seam_mode",   seam_mode },
        { "wave_overhang_debug_gcode", 1 },
    });
    Slic3r::Print print;
    Slic3r::Model model;
    Slic3r::Test::init_print(std::vector<TriangleMesh>{ wave_shelf_mesh() }, print, model, config);
    int                  opposite = 0, same = 0;
    std::optional<Vec2d> previous;
    for (const Vec2d &dir : wave_line_directions(Slic3r::Test::gcode(print))) {
        // Only the lines across the shelf, not the short ones at its corners.
        if (dir.norm() < 5.)
            continue;
        if (previous)
            ++(previous->dot(dir) < 0. ? opposite : same);
        previous = dir;
    }
    return { opposite, same };
}

TEST_CASE("Smart waves across a straight shelf follow the seam mode", "[WaveOverhang][WaveSeam]")
{
    const std::pair<int, int> alternating = wave_line_turns("alternating");
    INFO("alternating: " << alternating.first << " turned, " << alternating.second << " kept their direction");
    REQUIRE(alternating.first + alternating.second > 10);
    CHECK(alternating.first > 4 * alternating.second);

    const std::pair<int, int> aligned = wave_line_turns("aligned");
    INFO("aligned: " << aligned.first << " turned, " << aligned.second << " kept their direction");
    CHECK(aligned.second > 4 * aligned.first);
}

// A 10 x 30 mm pillar under a beam whose long sides slope out at 25° from horizontal for 3 mm, between two
// end walls like the underside of a trough: 0.34 mm a 0.16 mm layer, less than the walls are wide, so
// waves never reach it on their own. The end walls hold both ends of every strip of slope, which the
// bridge check takes for a bridge.
static TriangleMesh sloped_beam_mesh()
{
    // The parts overlap rather than meeting; a coplanar join slices ambiguously.
    TriangleMesh       mesh = make_cube(10, 30, 10.5);
    const float        out  = float(3. / std::tan(25. * PI / 180.));
    for (float y : { -3.f, 29.5f }) {
        TriangleMesh end_wall = make_cube(10. + 2. * out + 4., 3.5, 16.);
        end_wall.translate(-out - 2.f, y, 0.f);
        mesh.merge(end_wall);
    }
    std::vector<Vec3f> corners;
    for (float y : { 0.f, 30.f })
        for (const Vec2f &xz : { Vec2f(0.f, 10.f), Vec2f(10.f, 10.f), Vec2f(-out, 13.f), Vec2f(10.f + out, 13.f),
                                 Vec2f(-out, 16.f), Vec2f(10.f + out, 16.f) })
            corners.emplace_back(xz.x(), y, xz.y());
    mesh.merge(TriangleMesh(its_convex_hull(corners)));
    return mesh;
}

static size_t layers_with_waves(const Slic3r::Print &print, double z_from, double z_to)
{
    size_t count = 0;
    for (const Layer *layer : print.objects().front()->layers()) {
        if (layer->print_z <= z_from || layer->print_z >= z_to)
            continue;
        std::vector<const ExtrusionPath *> waves;
        for (const LayerRegion *layerm : layer->regions())
            collect_paths(&layerm->perimeters, [](const ExtrusionPath &p) { return p.wave_overhang; }, waves);
        count += waves.empty() ? 0 : 1;
    }
    return count;
}

// With the angle at the support threshold, as it is meant to be used, a layer counts as too flat by only
// the few hundredths of a millimetre it steps out past 0.16 / tan(30°) = 0.28 mm.
TEST_CASE("Walls sloping out flatter than the sloped wall angle get waves instead of support", "[WaveOverhang][WaveSlope]")
{
    const auto slice = [](double angle, Slic3r::Print &print) {
        slice_with_tree_support(sloped_beam_mesh(), print, "tree_slim", 30, 0, 0, {
            { "layer_height",                                 0.16 },
            { "support_critical_regions_only",                0 },
            { "line_width",                                   0.42 },
            { "wave_overhangs",                               1 },
            { "support_remaining_areas_after_wave_overhangs", 1 },
            { "wave_overhang_sloped_wall_angle",              angle },
        });
    };
    Slic3r::Print plain, sloped;
    slice(0., plain);
    slice(30., sloped);

    // The slope spans the 18 layers from z = 10 to 13.
    CHECK(layers_with_waves(plain, 10.5, 13.) == 0);
    CHECK(layers_with_waves(sloped, 10.5, 13.) >= 10);

    const size_t supported = support_points(plain).size();
    const size_t waved     = support_points(sloped).size();
    INFO(supported << " support points with walls on the slope, " << waved << " with waves");
    REQUIRE(supported > 0);
    CHECK(waved < supported / 4);
}

// The sloped wall waves skip the bridge check, so a deck's first layer, which steps out over air much
// further than any slope, has to be kept from them: it stays a bridge.
TEST_CASE("Sloped wall waves leave a bridge alone", "[WaveOverhang][WaveSlope]")
{
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set_deserialize_strict({
        { "layer_height",                    0.16 },
        { "line_width",                      0.42 },
        { "wave_overhangs",                  1 },
        { "wave_overhang_sloped_wall_angle", 30 },
    });
    Slic3r::Print print;
    Slic3r::Test::init_and_process_print({ floating_deck_mesh() }, print, config);

    size_t bridge_layers = 0;
    for (const Layer *layer : print.objects().front()->layers()) {
        if (layer->print_z < 8.9 || layer->print_z > 12.)
            continue;
        std::vector<const ExtrusionPath *> bridges;
        for (const LayerRegion *layerm : layer->regions())
            collect_paths(&layerm->fills, [](const ExtrusionPath &p) { return p.role() == erBridgeInfill; }, bridges);
        bridge_layers += bridges.empty() ? 0 : 1;
    }
    CHECK(bridge_layers >= 1);
    CHECK(layers_with_waves(print, 8.9, 12.) == 0);
}
