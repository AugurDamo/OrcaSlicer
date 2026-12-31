#pragma once

#include <string>
#include <utility>
#include <vector>

namespace Slic3r {

class DynamicPrintConfig;
class Model;
namespace CustomGCode { struct Info; }

// A nozzle change (CustomGCode::NozzleChange) swaps the nozzle of a single hotend by hand between two layers:
// the print pauses after the layer at the item's print_z, and every layer above it, up to the next nozzle
// change, is sliced for that nozzle and the process settings stored with the item.

// The settings of a process preset that a nozzle change applies to its layers, as "key = value" lines:
// the per-region settings and layer_height. A region line width of 0 takes the preset's default line width.
std::string nozzle_change_settings(const DynamicPrintConfig &process_config);

bool has_nozzle_changes(const CustomGCode::Info &custom_gcodes);

// Turns the current plate's nozzle changes into height ranges of every object of `model`. A range carries the
// nozzle diameter and the settings that differ from `full_config`; a height range modifier of the object wins
// over them where the two overlap. The layer heights are fitted so that every nozzle change falls on a layer
// boundary, where the print pauses for the swap.
void apply_nozzle_changes(Model &model, const DynamicPrintConfig &full_config);

// Printer setting nozzle_change_z_offsets lists how far each nozzle size sits from where the printer is zeroed,
// as "<nozzle diameter> = <Z offset>" entries separated by commas, e.g. "0.4 = 0, 0.6 = +0.05, 0.2 = -0.03".
// Fills `offsets` with (diameter, offset) pairs; returns false if the text does not parse.
bool parse_nozzle_z_offsets(const std::string &text, std::vector<std::pair<double, double>> &offsets);

// How far to shift every Z move after swapping to `new_nozzle`: its offset less the offset of the printer's own
// nozzle, so that the layers below the first nozzle change print as before. An unlisted size has offset 0.
double nozzle_change_z_shift(const std::string &offsets_text, double printer_nozzle, double new_nozzle);

} // namespace Slic3r
