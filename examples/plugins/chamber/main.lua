-- HappyPlugins example: a tile, and a page behind it.
-- Everything that shows a temperature is bound to it, so the screen keeps it up to
-- date by itself. This file only runs when something is tapped.
local HEATER = "heater_generic chamber_heater"

local function heat(target)
  printer.gcode("SET_HEATER_TEMPERATURE HEATER=chamber_heater TARGET=" .. target)
end

local page = ui.page {title = "Chamber"}
page:graph {
  span = 600,
  series = {
    {HEATER, "temperature", "%.1f°", name = "Now", colour = "heat"},
    {HEATER, "target", "%.0f°", name = "Target", colour = "dim"},
  },
}
page:bar {text = "Heater power", format = "%.0f%%", bind = {value = {HEATER, "power", "%.0f%%", scale = 100}}}

local presets = page:row()
for _, target in ipairs {45, 60} do
  presets:button {text = target .. "°", colour = "heat", on_tap = function() heat(target) end}
end
presets:button {text = "Off", on_tap = function() heat(0) end}

ui.tile {
  id = "chamber", title = "Chamber", icon = "heater", colour = "#8e5bd0", page = page,
  bind = {
    value = {HEATER, "temperature", "%.0f°"},
    progress = {HEATER, "temperature", of = "target"},
  },
}
