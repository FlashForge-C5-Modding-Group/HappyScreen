-- HappyPlugins example: a Python app that draws. This file has the page and its
-- buttons, paint.py the picture. The touches go to it by themselves.
local page = ui.page {title = "Paint"}
local paint = page:app {run = "paint.py", share = 0.82}

local tools = page:row()
for _, colour in ipairs {"#f5f2ec", "#e8590c", "#f2b01e", "#22a699", "#6c7bff"} do
  tools:button {text = " ", colour = colour, on_tap = function() paint:send {colour = colour} end}
end
tools:button {text = "Brush", on_tap = function() paint:send {brush = true} end}
tools:button {text = "Clear", on_tap = function() paint:send {clear = true} end}

ui.tile {id = "paint", title = "Paint", icon = "tune", colour = "#e8590c", page = page}
