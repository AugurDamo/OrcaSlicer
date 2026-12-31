# Nozzle changes — High Level Design

## Purpose and scope

A printer with a single hotend can still print one object with several nozzles
when the nozzle is swapped by hand between layers: a fine nozzle for detailed
bottom and top layers, a large one for the fast middle. A nozzle change is a
layer code on the preview's layer slider, beside pauses and custom G-code. The
print pauses after the layer it sits on, and every layer above it, up to the
next nozzle change, is sliced for the new nozzle with the settings of a process
preset chosen for it. The filaments printing the object do not change.

## Data

A nozzle change is a `CustomGCode::Item` of type `NozzleChange`, appended after
the existing types because 3MF projects store the type as its number. On top of
the common fields it holds the nozzle diameter, the name of the process preset
(empty keeps the plate's process) and that preset's settings as `key = value`
lines. The settings travel with the project, so that it slices the same where
the preset is missing; where the preset is present, the plater takes its saved
settings again before every apply, so that editing the preset reaches the print.
The 3MF stores the three fields as attributes of the layer code.

`nozzle_change_settings()` picks the settings a nozzle change can carry: every
region setting and `layer_height`, without the filament assignments. A region
line width of 0 falls back on `line_width`, an object setting that a layer range
cannot carry, so it is written as the preset's `line_width` instead.

## Slicing

Nozzle changes become height ranges, which already give a band of layers its own
layer height and region settings. `Print::apply()` copies the model, keeping its
IDs, and `apply_nozzle_changes()` merges the plate's nozzle changes into each
object's ranges. The model of the plater is never changed, and a plate without
nozzle changes takes the model as before.

Each band between two changes gets the settings of its change that differ from
the plate's config, so that an object's own setting stays where the nozzle's
process agrees with the plate's, plus `layer_height` and `range_nozzle_diameter`.
Where an object's height range modifier overlaps a band, its settings win, since
the user set them for those very layers.

`range_nozzle_diameter` is a hidden region setting, only ever set on these
ranges. `nozzle_diameter_for_region()` returns it in place of the extruder's
nozzle, and the flow, bridge, ironing, perimeter and infill-combination code
asks it for the nozzle of a region, so that widths given in percent and the
bridging flow follow the swapped nozzle. Arachne's minimum feature sizes still
follow the smallest nozzle of the printer.

A nozzle change must fall between two layers, or one layer would be printed with
one nozzle and sliced for the other. Below the last change, each band's layer
height is therefore fitted to a whole number of layers between its ends (from the
top of the first layer for the lowest band). An object with a variable layer
height profile ignores the heights of its ranges, so there the boundary is only
as exact as the profile makes it.

## G-code

`ToolOrdering::assign_custom_gcodes()` moves each nozzle change to the first
layer above its print_z, and the layer emits a pause tag, an `M117` message
naming the nozzle, and `machine_pause_gcode`. The preview shows it as a pause.
Custom G-codes are placed for layer-by-layer printing only, so `Print::validate()`
refuses nozzle changes with the by-object print sequence.

A nozzle screwed in by hand rarely sits at exactly the height of the one it
replaces. The printer setting `nozzle_change_z_offsets` lists the offset of each
nozzle size as `0.4 = 0, 0.6 = +0.05`. At a nozzle change, `GCode` shifts every
Z coordinate from that layer on by the new nozzle's offset less the offset of the
printer's own nozzle, so that the layers below the first change print as they
would without the setting and an unlisted size is not shifted. The shift adds to
`z_offset` through `GCode::z_offset()`, and `layer_z` in custom G-code stays the
layer's own height. The layer change only sets the target Z, so the shift lands
on the first travel after the pause. The G-code marks the shift with a
`NOZZLE_Z_OFFSET` comment, which `GCodeProcessor` takes out of the preview's Z
the way it takes out `z_offset`, so that the layers keep their heights there and
the layer slider's ticks stay on them.

## User interface

The slider's add menu offers *Add Nozzle Change*, which opens an ImGui dialog to
pick the nozzle size and the process: the processes compatible with the printer
and the user's own, which may have been made for another of its nozzles. The
process last picked for a size is kept in the app config and offered again with
that size. A nozzle change tick can be edited or deleted from its menu. The
dialog also shows the Z offset that the printer settings give the chosen nozzle.
