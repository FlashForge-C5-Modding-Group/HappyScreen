# HappyPlugins: how they work

What a plugin can do and how to write one is on
[the website](https://opencreatorcfw.github.io/happyscreen/plugins/). This is for work on HappyScreen itself, and
for apps in languages that `adapters/` has nothing for.

## Turning one on

A plugin that is found is only listed. It runs once it was turned on in Settings, and `[ui] plugins_on` in the config
has those, each with what it was allowed: `plugins_on: bricks,chamber gcode,`. Turning it off, or taking its folder
away, forgets that.

- `src/plugin_uses.cpp` reads the Lua code for G-code, Moonraker calls and apps, and names them in the question.
- Code can hide them, so `Plugins::apply_one()` checks each of them against what was allowed. What was not is not done:
  the plugin stops, and asks. The same goes for an update that uses more.
- Apps are not scanned, and have the rights of the screen. The question says so.

## Processes

Each plugin is Lua in a process of its own, started by the screen from a folder in `plugins/`. That process is
`happyplugins <main.lua>`, a small program with LuaJIT in it. The Python and native apps of a plugin are processes of
the screen too, not of the plugin.

`happyplugins` comes inside of the `happyscreen` file: `make` puts it behind the end of the program, followed by
`HappyPlugins` and its size in 12 digits. Linux does not load what is there, so it takes no memory. The first plugin
that starts gets it unpacked to `plugins/.data/happyplugins`, and so does an update that brings another one. There is
one file to install and to update, and the two always fit. `strip` takes it off, so that comes first.

| File | What it is |
| --- | --- |
| `src/plugins.cpp` | Finds, starts, limits and ends plugins, and passes messages. One thread for all, none without a plugin that is on |
| `src/plugin_ui.cpp` | Their tiles and pages, and the values bound to them |
| `src/plugin_stage.cpp` | What moves |
| `src/plugin_app.cpp` | Python and native apps: their pictures, touches and limits |
| `src/plugin_process.cpp` | Starting a process, and lines of JSON to and from it |
| `src/plugin_program.cpp` | Unpacks `happyplugins` |
| `src/happyplugins/main.cpp` | That program, the plugin's side: Lua and its limits |
| `src/happyplugins/api.lua` | What Lua code sees |
| `src/plugins_page.cpp` | The section in Settings |
| `adapters/` | The apps' side, for Python and for C and C++. The Python one is built into the program |

`make test-plugins` runs good and bad ones. `make PLUGINS=0` leaves all of it out.

A plugin is ended when it does not answer for 5 s (15 s the first time) or uses more than 32 MB. The screen never
waits for one.

## Talking to the screen as an app

An app is started in the plugin's folder. File descriptor 3 is a socket, with one JSON object on each line in both
directions. When it is closed, the app has a second to end.

File descriptor 4, for an app with an area, is its picture: `width * height` pixels to `mmap()` shared, each a
little-endian 32 bit `0x00RRGGBB`, row after row without gaps. Its size cannot be changed. The screen copies from it
only after a `show`. When `start` has `palette`, 256 colours like that come first and each pixel is a byte, the number
of its colour.

| From the screen, `e` | With |
| --- | --- |
| `start` | Always the first. `api` (2), `width` and `height` (0 without an area), `printing`, `screen`, `open`, `data`: a folder for files, `palette` |
| `draw` | The screen is ready for a picture. Comes again after the next `show` |
| `touch` | `x`, `y`, `down`, and `finger`: which one, for an app with `fingers`. While the finger moves it comes again, and positions that were not read in time are left out |
| `message` | `value`: what Lua sent |
| `open`, `close` | The page, for an app with `background` |
| `print` | `value`: whether one runs |
| `screen` | `value`: `awake`, `screensaver` or `sleep` |

| From the app, `op` | With |
| --- | --- |
| `show` | The picture is ready. `area`: `[x, y, w, h]` when only that has changed |
| `message` | `value`, for Lua's `on_message` |

A `show` that was not asked for is fine. It is shown when it is time for the next picture, together with others that
came meanwhile.
