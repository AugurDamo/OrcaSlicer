#include "NozzleChanges.hpp"

#include "Config.hpp"
#include "CustomGCode.hpp"
#include "Model.hpp"
#include "Point.hpp"
#include "Print.hpp"
#include "PrintConfig.hpp"
#include "Slicing.hpp"
#include "libslic3r.h"

#include <algorithm>
#include <cmath>
#include <memory>
#include <sstream>
#include <utility>
#include <vector>

namespace Slic3r {

// The filaments printing an object stay its own: a nozzle change takes none of the process preset's
// filament assignments, and its own range_nozzle_diameter comes from the item.
static bool nozzle_change_takes(const std::string &key)
{
    return key.find("filament") == std::string::npos && key != "range_nozzle_diameter";
}

std::string nozzle_change_settings(const DynamicPrintConfig &process_config)
{
    // A region line width of 0 falls back on line_width, which is an object setting a height range can't carry.
    static const std::vector<std::string> default_width_keys = { "outer_wall_line_width", "inner_wall_line_width",
        "sparse_infill_line_width", "internal_solid_infill_line_width", "top_surface_line_width" };
    const ConfigOption *line_width = process_config.option("line_width");
    std::string out;
    const auto append = [&out](const std::string &key, const ConfigOption &opt) { out += key + " = " + opt.serialize() + "\n"; };
    for (const std::string &key : PrintRegionConfig().keys()) {
        const ConfigOption *opt = process_config.option(key);
        if (opt == nullptr || ! nozzle_change_takes(key))
            continue;
        const bool default_width = line_width != nullptr &&
            std::find(default_width_keys.begin(), default_width_keys.end(), key) != default_width_keys.end() && opt->getFloat() == 0.;
        append(key, default_width ? *line_width : *opt);
    }
    if (const ConfigOption *opt = process_config.option("layer_height"))
        append("layer_height", *opt);
    return out;
}

static DynamicPrintConfig parse_nozzle_change_settings(const std::string &settings)
{
    DynamicPrintConfig config;
    ConfigSubstitutionContext context(ForwardCompatibilitySubstitutionRule::EnableSilent);
    std::istringstream in(settings);
    for (std::string line; std::getline(in, line);) {
        const size_t pos = line.find(" = ");
        if (pos == std::string::npos)
            continue;
        const std::string key = line.substr(0, pos);
        // A key this version doesn't know is one the project's slicer had, so it is left out.
        if (print_config_def.get(key) == nullptr)
            continue;
        try {
            config.set_deserialize(key, line.substr(pos + 3), context);
        } catch (const std::exception &) {
        }
    }
    return config;
}

bool has_nozzle_changes(const CustomGCode::Info &custom_gcodes)
{
    return std::any_of(custom_gcodes.gcodes.begin(), custom_gcodes.gcodes.end(),
                       [](const CustomGCode::Item &item) { return item.type == CustomGCode::NozzleChange; });
}

void apply_nozzle_changes(Model &model, const DynamicPrintConfig &full_config)
{
    struct Change
    {
        double             print_z;
        DynamicPrintConfig config;
    };
    std::vector<Change> changes;
    const CustomGCode::Info custom_gcodes = model.get_curr_plate_custom_gcodes();
    for (const CustomGCode::Item &item : custom_gcodes.gcodes) {
        if (item.type != CustomGCode::NozzleChange || item.nozzle_diameter <= 0.)
            continue;
        const DynamicPrintConfig settings = parse_nozzle_change_settings(item.settings);
        DynamicPrintConfig config;
        // Only what differs from the plate's process, so that an object's own settings stay where the
        // nozzle's process agrees with the plate's.
        for (const std::string &key : settings.keys()) {
            const ConfigOption *opt = settings.option(key);
            const ConfigOption *base = full_config.option(key);
            if (key == "layer_height" || (nozzle_change_takes(key) && (base == nullptr || *base != *opt)))
                config.set_key_value(key, opt->clone());
        }
        config.set_key_value("range_nozzle_diameter", new ConfigOptionFloat(item.nozzle_diameter));
        changes.push_back({ item.print_z, std::move(config) });
    }
    if (changes.empty())
        return;
    std::stable_sort(changes.begin(), changes.end(), [](const Change &l, const Change &r) { return l.print_z < r.print_z; });

    // Height ranges are in object Z without the Z shrinkage compensation, while print_z and the layer heights are
    // compensated. All filaments are taken to shrink alike, as the layer heights are shared by them.
    const auto  *shrinkage = full_config.option<ConfigOptionPercents>("filament_shrinkage_compensation_z");
    const double shrink_z  = shrinkage != nullptr && shrinkage->get_at(0) > 0. ? 100. / shrinkage->get_at(0) : 1.;

    for (ModelObject *object : model.objects) {
        const SlicingParameters params = PrintObject::slicing_parameters(full_config, *object, 0.f, Vec3d(1., 1., shrink_z));
        const double top = params.object_print_z_uncompensated_height();
        // The first layer is fixed, so the layers above it start counting at its top.
        const double first_layer_top = params.first_object_layer_height_fixed() ? params.first_object_layer_height : 0.;

        // Nozzle changes in uncompensated object Z, with their settings.
        std::vector<std::pair<double, const DynamicPrintConfig *>> segments;
        for (const Change &change : changes) {
            const double z = (change.print_z - params.object_print_z_min) / shrink_z;
            if (z > EPSILON && z < top - EPSILON)
                segments.emplace_back(z, &change.config);
        }
        if (segments.empty())
            continue;
        const double last_change = segments.back().first;

        // The object's own height ranges, trimmed one by the other as PrintObject trims them.
        std::vector<std::pair<t_layer_height_range, const ModelConfig *>> own_ranges;
        double last_z = 0.;
        for (const auto &[range, config] : object->layer_config_ranges) {
            const double lo = std::max(range.first, last_z);
            const double hi = std::min(range.second, top);
            if (hi > lo + EPSILON) {
                own_ranges.push_back({ { lo, hi }, &config });
                last_z = hi;
            }
        }

        std::vector<double> cuts { 0., top };
        for (const auto &segment : segments)
            cuts.push_back(segment.first);
        for (const auto &range : own_ranges) {
            cuts.push_back(range.first.first);
            cuts.push_back(range.first.second);
        }
        std::sort(cuts.begin(), cuts.end());
        cuts.erase(std::unique(cuts.begin(), cuts.end(), [](double l, double r) { return r - l < EPSILON; }), cuts.end());

        t_layer_config_ranges ranges;
        for (size_t i = 0; i + 1 < cuts.size(); ++ i) {
            const double lo  = cuts[i];
            const double hi  = cuts[i + 1];
            const double mid = 0.5 * (lo + hi);
            const DynamicPrintConfig *segment = nullptr;
            for (const auto &s : segments)
                if (s.first < mid)
                    segment = s.second;
            const ModelConfig *own = nullptr;
            for (const auto &range : own_ranges)
                if (range.first.first < mid && mid < range.first.second)
                    own = range.second;
            // Above the last nozzle change, a piece needs neither settings nor a fitted layer height.
            if (segment == nullptr && own == nullptr && lo > last_change - EPSILON)
                continue;

            ModelConfig config;
            if (segment != nullptr)
                config.assign_config(*segment);
            // A height range modifier is the user's choice for these very layers, so it wins.
            if (own != nullptr)
                config.apply(*own);
            double layer_height = config.has("layer_height") ? config.get().opt_float("layer_height") : params.layer_height;
            if (layer_height <= 0.)
                layer_height = params.layer_height;
            if (hi < last_change + EPSILON) {
                // Fit a whole number of layers in, so that a layer ends right where the nozzle is swapped.
                const double lo_print = std::max(lo * shrink_z, first_layer_top);
                const double hi_print = hi * shrink_z;
                if (hi_print > lo_print + EPSILON)
                    layer_height = (hi_print - lo_print) / std::max(1., std::round((hi_print - lo_print) / layer_height));
            }
            config.set("layer_height", layer_height);
            ranges.emplace(t_layer_height_range(lo, hi), std::move(config));
        }
        object->layer_config_ranges = std::move(ranges);
    }
}

} // namespace Slic3r
