-- What a plugin written in Lua sees. It only says what there is and what should
-- happen: drawing, moving, graphs, formatting and following the printer's values
-- are HappyScreen's own, on the other side of send(). Built into the program.
local send, set_timer, read_store, write_store, load_module, log = ...

local objects, watches, replies, timers = {}, {}, {}, {}
local last_id = 0
local function new_id()
  last_id = last_id + 1
  return last_id
end

-- Lua 5.2's own, which LuaJIT does not have: bit's numbers go below zero, these do not
do
  local bit = bit
  local function plain(x) return x % 4294967296 end
  bit32 = {
    band = function(...) return plain(select("#", ...) > 0 and bit.band(...) or -1) end,
    bor = function(...) return plain(select("#", ...) > 0 and bit.bor(...) or 0) end,
    bxor = function(...) return plain(select("#", ...) > 0 and bit.bxor(...) or 0) end,
    bnot = function(x) return plain(bit.bnot(x)) end,
    btest = function(...) return bit32.band(...) ~= 0 end,
    lrotate = function(x, by) return plain(bit.rol(x, by % 32)) end,
    rrotate = function(x, by) return plain(bit.ror(x, by % 32)) end,
  }
  -- the other way below zero, and nothing is left after 32
  function bit32.lshift(x, by)
    return by < 0 and bit32.rshift(x, -by) or by > 31 and 0 or plain(bit.lshift(x, by))
  end
  function bit32.rshift(x, by)
    return by < 0 and bit32.lshift(x, -by) or by > 31 and 0 or plain(bit.rshift(x, by))
  end
  function bit32.arshift(x, by)
    return by < 0 and bit32.lshift(x, -by) or plain(bit.arshift(x, math.min(by, 31)))
  end
  function bit32.extract(x, field, width)
    width = width or 1
    if field < 0 or width < 1 or field + width > 32 then
      error("trying to access non-existent bits", 2)
    end
    return bit32.rshift(x, field) % 2 ^ width
  end
  function bit32.replace(x, value, field, width)
    return plain(x) + (value % 2 ^ (width or 1) - bit32.extract(x, field, width)) * 2 ^ field
  end
end

local EVENTS = {
  on_tap = "tap", on_change = "change", on_open = "open", on_close = "close", on_frame = "frame",
  on_touch = "touch", on_swipe = "swipe", on_hit = "hit", on_edge = "edge", on_message = "message", on_exit = "exit",
}

local function need(fn, what)
  if type(fn) ~= "function" then
    error(what .. " has to be a function", 3)
  end
  return fn
end

-- {"heater_bed", "temperature", "%.0f°", of = "target", scale = 100}
local function binding(b)
  return {object = b.object or b[1], field = b.field or b[2], format = b.format or b[3],
          of = b.of, scale = b.scale, offset = b.offset}
end

local Widget = {}
Widget.__index = Widget

-- the functions stay here, the rest goes to the screen
local function data_of(widget, props)
  local data = {}
  for key, value in pairs(props) do
    if EVENTS[key] then
      widget.handlers[EVENTS[key]] = need(value, key)
      data.events = data.events or {}
      data.events[#data.events + 1] = EVENTS[key]
    elseif key == "bind" then
      data.bind = {}
      for property, b in pairs(value) do
        data.bind[property] = binding(b)
      end
    elseif key == "series" then
      data.series = {}
      for i, s in ipairs(value) do
        local b = binding(s)
        b.name, b.colour = s.name, s.colour or s.color
        data.series[i] = b
      end
    elseif key == "page" then
      data.page = value.id
    elseif key == "color" then
      data.colour = value
    else
      data[key] = value
    end
  end
  return data
end

local function new(kind, parent, props)
  if type(props) ~= "table" then
    props = {text = props}
  end
  local widget = setmetatable({id = new_id(), handlers = {}, x = props.x, y = props.y}, Widget)
  objects[widget.id] = widget
  send {op = "new", id = widget.id, kind = kind, parent = parent and parent.id, props = data_of(widget, props)}
  return widget
end

for _, kind in ipairs {"text", "button", "switch", "slider", "bar", "graph", "list", "image", "row", "column", "stage",
                       "rect", "circle", "app"} do
  Widget[kind] = function(self, props) return new(kind, self, props) end
end

-- widget:set("value", 5) or widget:set {value = 5, colour = "danger"}
function Widget:set(props, value)
  if type(props) ~= "table" then
    props = {[props] = value}
  end
  self.x, self.y = props.x or self.x, props.y or self.y
  send {op = "set", id = self.id, props = data_of(self, props)}
  return self
end
function Widget:show() return self:set("hidden", false) end
function Widget:hide() return self:set("hidden", true) end
function Widget:open() send {op = "open", id = self.id} end
function Widget:close() send {op = "close", id = self.id} end
-- sprite:animate({x = 10, y = 20}, 0.3): the screen moves it, not the plugin
function Widget:animate(to, seconds)
  self.x, self.y = to.x or self.x, to.y or self.y
  send {op = "animate", id = self.id, to = data_of(self, to), ms = math.floor((seconds or 0.3) * 1000)}
end
-- an app: a Python or native program, page:app for one that draws, app for one that does not
function Widget:send(value) send {op = "send", id = self.id, value = value} end
function Widget:start() send {op = "start", id = self.id} end
function Widget:stop() send {op = "stop", id = self.id} end
function Widget:remove()
  objects[self.id] = nil
  send {op = "remove", id = self.id}
end

ui = {
  tile = function(props) return new("tile", nil, props) end,
  page = function(props) return new("page", nil, props) end,
  notify = function(text, is_error) send {op = "notify", text = tostring(text), error = is_error and true or false} end,
}

-- fn(state) when the screen goes to its screensaver, goes to sleep or is awake again:
-- "screensaver", "sleep" or "awake". ui.screen is which it is now
local on_screen = {}
function ui.on_screen(fn)
  on_screen[#on_screen + 1] = need(fn, "the argument")
end

function app(props) return new("app", nil, props) end

printer = {printing = false}

-- fn(values) when one of the fields changes, at most every so many seconds
function printer.watch(object, fields, fn, every)
  if type(fields) == "string" then
    fields = {fields}
  end
  local id = new_id()
  watches[id] = need(fn, "the third argument")
  send {op = "watch", id = id, object = object, fields = fields, every = every}
  return {stop = function()
    watches[id] = nil
    send {op = "remove", id = id}
  end}
end

-- fn(result, error), both of these
function printer.gcode(text, fn)
  local id
  if fn then
    id = new_id()
    replies[id] = need(fn, "the second argument")
  end
  send {op = "gcode", id = id, text = tostring(text)}
end
-- any of Moonraker's methods, also one that the plugin's own Python part has there
function printer.call(method, params, fn)
  local id
  if fn then
    id = new_id()
    replies[id] = need(fn, "the third argument")
  end
  send {op = "call", id = id, method = tostring(method), params = params or {}}
end

local function timer(seconds, fn, again)
  local id = new_id()
  timers[id] = {fn = need(fn, "the second argument"), again = again}
  set_timer(id, seconds, again)
  return {stop = function()
    timers[id] = nil
    set_timer(id)
  end}
end
function after(seconds, fn) return timer(seconds, fn, false) end
function every(seconds, fn) return timer(seconds, fn, true) end

-- kept over a restart
local store
storage = {
  get = function(key, default)
    store = store or read_store()
    local value = store[key]
    if value == nil then
      return default
    end
    return value
  end,
  set = function(key, value)
    store = store or read_store()
    store[key] = value
    write_store(store)
  end,
}

function print(...)
  local words = {}
  for i = 1, select("#", ...) do
    words[i] = tostring((select(i, ...)))
  end
  log(table.concat(words, " "))
end

local loaded = {}
function require(name)
  if loaded[name] == nil then
    local value = load_module(name)(name)
    loaded[name] = value == nil and true or value
  end
  return loaded[name]
end

-- called with everything that happens
return function(event)
  local kind = event.e
  for _, at in ipairs(event.at or {}) do  -- where the screen has moved things to
    local sprite = objects[at[1]]
    if sprite then
      sprite.x, sprite.y = at[2], at[3]
    end
  end
  if kind == "timer" then
    local t = timers[event.id]
    if t then
      if not t.again then
        timers[event.id] = nil
      end
      t.fn()
    end
  elseif kind == "watch" then
    if watches[event.id] then
      watches[event.id](event.value)
    end
  elseif kind == "reply" then
    local fn = replies[event.id]
    replies[event.id] = nil
    if fn then
      fn(event.result, event.error)
    end
  elseif kind == "print" then
    printer.printing = event.value
  elseif kind == "screen" then
    ui.screen = event.value
    for _, fn in ipairs(on_screen) do
      fn(event.value)
    end
  elseif kind == "start" then
    ui.width, ui.height, ui.tall, ui.api, ui.arch = event.width, event.height, event.tall, event.api, event.arch
    ui.screen = event.screen
    printer.printing = event.printing
  else
    local widget = objects[event.id]
    local fn = widget and widget.handlers[kind]
    if not fn then
      return
    end
    if kind == "hit" then
      fn(widget, objects[event.a], objects[event.b])
    elseif kind == "edge" then
      fn(widget, objects[event.a], event.side)
    elseif kind == "touch" then
      fn(widget, event.x, event.y, event.down, event.finger)
    else
      fn(widget, event.value)
    end
  end
end
