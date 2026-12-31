#include <catch2/catch_message.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <catch2/catch_test_macros.hpp>
#include <catch2/matchers/catch_matchers_floating_point.hpp>
#include <catch2/matchers/catch_matchers_string.hpp>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>
#include "libslic3r/Config.hpp"
#include "libslic3r/CustomGCode.hpp"
#include "libslic3r/Flow.hpp"
#include "libslic3r/GCodeReader.hpp"
#include "libslic3r/Layer.hpp"
#include "libslic3r/Model.hpp"
#include "libslic3r/NozzleChanges.hpp"
#include "libslic3r/Print.hpp"
#include "libslic3r/PrintConfig.hpp"
#include "libslic3r/libslic3r.h"
#include "test_helpers.hpp"

using namespace Slic3r;
using namespace Slic3r::Test;
using Catch::Matchers::ContainsSubstring;
using Catch::Matchers::WithinAbs;

namespace {

DynamicPrintConfig nozzle_change_config()
{
    DynamicPrintConfig config = DynamicPrintConfig::full_print_config();
    config.set_deserialize_strict({
        { "nozzle_diameter", "0.4" },
        { "layer_height", 0.2 },
        { "initial_layer_print_height", 0.2 },
        { "outer_wall_line_width", 0.42 },
        { "machine_pause_gcode", "M601" },
        { "enable_prime_tower", false },
        { "layer_change_gcode", "G92 E0\n" },
    });
    return config;
}

// The settings of a process preset for a 0.6 mm nozzle: 0.3 mm layers and 0.62 mm outer walls.
std::string process_for_06_nozzle(const DynamicPrintConfig &base)
{
    DynamicPrintConfig process = base;
    process.set_deserialize_strict({ { "layer_height", 0.3 }, { "outer_wall_line_width", 0.62 } });
    return nozzle_change_settings(process);
}

CustomGCode::Item nozzle_change(double print_z, double nozzle_diameter, std::string settings)
{
    CustomGCode::Item item{ print_z, CustomGCode::NozzleChange, 1, "", "" };
    item.nozzle_diameter = nozzle_diameter;
    item.settings        = std::move(settings);
    return item;
}

// The flow of the outer walls the layer prints: the region of its height range, the one holding the slices.
Flow outer_wall_flow(const Layer &layer)
{
    for (const LayerRegion *region : layer.regions())
        if (!region->slices.empty())
            return region->flow(frExternalPerimeter);
    return Flow();
}

const Layer *layer_ending_at(const PrintObject &object, double print_z)
{
    for (const Layer *layer : object.layers())
        if (std::abs(layer->print_z - print_z) < EPSILON)
            return layer;
    return nullptr;
}

} // namespace

TEST_CASE("The layers above a nozzle change are sliced for the new nozzle and its process", "[NozzleChanges]")
{
    const double change_z = 10.;
    DynamicPrintConfig config = nozzle_change_config();
    Print print;
    Model model;
    init_print({ cube(20) }, print, model, config);
    model.plates_custom_gcodes[model.curr_plate_index].gcodes.push_back(nozzle_change(change_z, 0.6, process_for_06_nozzle(config)));
    print.apply(model, config);
    REQUIRE_THAT(print.validate().string, Catch::Matchers::Equals(""));
    print.process();

    const PrintObject &object = *print.objects().front();
    // 0.2 mm layers up to the change, which ends a layer, then 0.3 mm layers.
    const Layer *last_before = layer_ending_at(object, change_z);
    REQUIRE(last_before != nullptr);
    CHECK_THAT(last_before->height, WithinAbs(0.2, EPSILON));
    REQUIRE(last_before->upper_layer != nullptr);
    const Layer &first_after = *last_before->upper_layer;
    CHECK_THAT(first_after.height, WithinAbs(0.3, EPSILON));

    // The walls above are as wide as the 0.6 mm nozzle's process sets them, with the 0.6 mm nozzle's flow.
    const Flow below = outer_wall_flow(*last_before);
    const Flow above = outer_wall_flow(first_after);
    CHECK_THAT(below.width(), WithinAbs(0.42, EPSILON));
    CHECK_THAT(below.nozzle_diameter(), WithinAbs(0.4, EPSILON));
    CHECK_THAT(above.width(), WithinAbs(0.62, EPSILON));
    CHECK_THAT(above.nozzle_diameter(), WithinAbs(0.6, EPSILON));
}

TEST_CASE("The print pauses for a nozzle change between its layer and the next", "[NozzleChanges]")
{
    const double change_z = 10.;
    DynamicPrintConfig config = nozzle_change_config();
    Print print;
    Model model;
    init_print({ cube(20) }, print, model, config);
    model.plates_custom_gcodes[model.curr_plate_index].gcodes.push_back(nozzle_change(change_z, 0.6, process_for_06_nozzle(config)));
    print.apply(model, config);
    REQUIRE_THAT(print.validate().string, Catch::Matchers::Equals(""));
    const std::string output = gcode(print);

    const size_t message = output.find("M117 Change nozzle to 0.60 mm");
    REQUIRE(message != std::string::npos);
    CHECK_THAT(output.substr(message), ContainsSubstring("M601"));
    // The pause comes after the layer change into the first layer of the new nozzle.
    const size_t layer_z = output.rfind(";Z:", message);
    REQUIRE(layer_z != std::string::npos);
    CHECK_THAT(std::atof(output.c_str() + layer_z + 3), WithinAbs(change_z + 0.3, EPSILON));
}

TEST_CASE("Nozzle changes keep the layers in between ending on the next change", "[NozzleChanges]")
{
    // 10 mm don't divide into 0.3 mm layers, so the 0.6 mm nozzle's layers are made slightly thinner.
    const double to_06 = 5.;
    const double back_to_04 = 15.;
    DynamicPrintConfig config = nozzle_change_config();
    Print print;
    Model model;
    init_print({ cube(20) }, print, model, config);
    auto &gcodes = model.plates_custom_gcodes[model.curr_plate_index].gcodes;
    gcodes.push_back(nozzle_change(to_06, 0.6, process_for_06_nozzle(config)));
    gcodes.push_back(nozzle_change(back_to_04, 0.4, ""));
    print.apply(model, config);
    REQUIRE_THAT(print.validate().string, Catch::Matchers::Equals(""));
    print.process();

    const PrintObject &object = *print.objects().front();
    const Layer *top_of_06 = layer_ending_at(object, back_to_04);
    REQUIRE(top_of_06 != nullptr);
    CHECK_THAT(top_of_06->height, WithinAbs((back_to_04 - to_06) / 33., EPSILON));
    CHECK_THAT(outer_wall_flow(*top_of_06).nozzle_diameter(), WithinAbs(0.6, EPSILON));
    REQUIRE(top_of_06->upper_layer != nullptr);
    CHECK_THAT(top_of_06->upper_layer->height, WithinAbs(0.2, EPSILON));
    CHECK_THAT(outer_wall_flow(*top_of_06->upper_layer).nozzle_diameter(), WithinAbs(0.4, EPSILON));
}

TEST_CASE("A height range modifier wins over a nozzle change's process on its layers", "[NozzleChanges]")
{
    DynamicPrintConfig config = nozzle_change_config();
    Print print;
    Model model;
    init_print({ cube(20) }, print, model, config);
    ModelConfig range;
    range.set("layer_height", 0.25);
    range.set("outer_wall_line_width", 0.7);
    model.objects.front()->layer_config_ranges[{ 12., 14. }] = range;
    model.plates_custom_gcodes[model.curr_plate_index].gcodes.push_back(nozzle_change(10., 0.6, process_for_06_nozzle(config)));
    print.apply(model, config);
    REQUIRE_THAT(print.validate().string, Catch::Matchers::Equals(""));
    print.process();

    const PrintObject &object = *print.objects().front();
    const Layer *in_range = nullptr;
    for (const Layer *layer : object.layers())
        if (layer->slice_z > 12.5 && layer->slice_z < 13.5)
            in_range = layer;
    REQUIRE(in_range != nullptr);
    CHECK_THAT(in_range->height, WithinAbs(0.25, EPSILON));
    const Flow flow = outer_wall_flow(*in_range);
    CHECK_THAT(flow.width(), WithinAbs(0.7, EPSILON));
    // The nozzle is still the one the change put on.
    CHECK_THAT(flow.nozzle_diameter(), WithinAbs(0.6, EPSILON));
}

TEST_CASE("A model without nozzle changes keeps its height ranges as they are", "[NozzleChanges]")
{
    DynamicPrintConfig config = nozzle_change_config();
    Model model;
    model.add_object("cube", "", cube(20));
    ModelConfig range;
    range.set("layer_height", 0.25);
    model.objects.front()->layer_config_ranges[{ 3., 7. }] = range;
    REQUIRE_FALSE(has_nozzle_changes(model.get_curr_plate_custom_gcodes()));
    apply_nozzle_changes(model, config);
    REQUIRE(model.objects.front()->layer_config_ranges.size() == 1);
    CHECK_THAT(model.objects.front()->layer_config_ranges.begin()->second.get().opt_float("layer_height"), WithinAbs(0.25, EPSILON));
}

TEST_CASE("Nozzle change Z offsets are read from the printer setting", "[NozzleChanges]")
{
    std::vector<std::pair<double, double>> offsets;
    CHECK(parse_nozzle_z_offsets("", offsets));
    CHECK(offsets.empty());
    REQUIRE(parse_nozzle_z_offsets(" 0.4 = 0, 0.6 = +0.05; 0.2=-0.03 ", offsets));
    REQUIRE(offsets.size() == 3);
    CHECK_THAT(offsets[1].first, WithinAbs(0.6, EPSILON));
    CHECK_THAT(offsets[1].second, WithinAbs(0.05, EPSILON));
    CHECK_THAT(offsets[2].second, WithinAbs(-0.03, EPSILON));
    CHECK_FALSE(parse_nozzle_z_offsets("0.6 0.05", offsets));
    CHECK_FALSE(parse_nozzle_z_offsets("0.6 = ", offsets));

    // Relative to the printer's own nozzle; an unlisted size sits where the printer's nozzle does.
    CHECK_THAT(nozzle_change_z_shift("0.4 = 0.1, 0.6 = 0.15", 0.4, 0.6), WithinAbs(0.05, EPSILON));
    CHECK_THAT(nozzle_change_z_shift("0.6 = 0.05", 0.4, 0.8), WithinAbs(0., EPSILON));
    CHECK_THAT(nozzle_change_z_shift("0.6 = 0.05", 0.4, 0.4), WithinAbs(0., EPSILON));
}

TEST_CASE("The layers after a nozzle change print shifted by the new nozzle's Z offset", "[NozzleChanges]")
{
    // Changes to the 0.6 mm nozzle at 10 mm and back to the 0.4 mm nozzle at 16 mm, a whole number of 0.3 mm layers above.
    DynamicPrintConfig config = nozzle_change_config();
    const std::string z_offsets = GENERATE(std::string("0.6 = +0.05"), std::string("0.4 = 0.1, 0.6 = 0.15"));
    config.set_deserialize_strict({ { "nozzle_change_z_offsets", z_offsets } });
    Print print;
    Model model;
    init_print({ cube(20) }, print, model, config);
    auto &changes = model.plates_custom_gcodes[model.curr_plate_index].gcodes;
    changes.push_back(nozzle_change(10., 0.6, process_for_06_nozzle(config)));
    changes.push_back(nozzle_change(16., 0.4, nozzle_change_settings(config)));
    print.apply(model, config);
    REQUIRE_THAT(print.validate().string, Catch::Matchers::Equals(""));

    // The Z of the first extrusion above each height.
    std::vector<double> extrusion_z;
    GCodeReader reader;
    reader.apply_config(print.config());
    reader.parse_buffer(gcode(print), [&extrusion_z](GCodeReader &self, const GCodeReader::GCodeLine &line) {
        if (line.extruding(self) && line.dist_XY(self) > 0.)
            extrusion_z.push_back(self.z());
    });
    const auto first_above = [&extrusion_z](double z) {
        for (double ez : extrusion_z)
            if (ez > z + EPSILON)
                return ez;
        return 0.;
    };
    CHECK_THAT(first_above(0.), WithinAbs(0.2, EPSILON));
    CHECK_THAT(first_above(9.9), WithinAbs(10., EPSILON));
    CHECK_THAT(first_above(10.), WithinAbs(10.35, EPSILON));
    CHECK_THAT(first_above(15.9), WithinAbs(16.05, EPSILON));
    // Back on the printer's own nozzle.
    CHECK_THAT(first_above(16.1), WithinAbs(16.2, EPSILON));
}

TEST_CASE("Nozzle change Z offsets that don't parse stop the slice", "[NozzleChanges]")
{
    DynamicPrintConfig config = nozzle_change_config();
    config.set_deserialize_strict({ { "nozzle_change_z_offsets", "0.6 +0.05" } });
    Print print;
    Model model;
    init_print({ cube(20) }, print, model, config);
    model.plates_custom_gcodes[model.curr_plate_index].gcodes.push_back(nozzle_change(10., 0.6, process_for_06_nozzle(config)));
    print.apply(model, config);
    CHECK_THAT(print.validate().string, ContainsSubstring("Nozzle change Z offsets"));
}
