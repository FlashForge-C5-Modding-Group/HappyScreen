-- HappyPlugins example: a native app that draws. plasma.c says how to build it.
local page = ui.page {title = "Plasma"}
local speed

local plasma = page:app {
  run = "plasma-" .. ui.arch,  -- plasma-mips on a Creator 5 or K1, plasma-arm64 on a Pi
  width = 200, height = 100, fps = 60, share = 0.82,
  on_message = function(_, pictures) speed:set("value", pictures) end,
}
speed = page:bar {text = "Frames per second", max = 60, value = 0}

ui.tile {id = "plasma", title = "Plasma", icon = "flow", colour = "#6c7bff", page = page}
