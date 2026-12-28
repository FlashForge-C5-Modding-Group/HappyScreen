-- HappyPlugins example: a game. The stage moves the ball, bounces it off what it
-- hits and lets the paddle follow the finger. This file is told what was hit.
local W, H = 320, 180
local COLOURS = {"#e8590c", "#f2b01e", "#22a699", "#6c7bff"}

local page = ui.page {title = "Bricks"}
local bricks, left, score, lives = {}, 0, 0, 3
local best = storage.get("best", 0)
local ball, paddle, words, message, tile

local function show_score()
  words:set("text", ("%d   best %d   %s"):format(score, best, ("o "):rep(lives)))
end

local function serve()
  message:hide()
  ball:set {x = W / 2, y = 120, vx = math.random(2) == 1 and 70 or -70, vy = -110}
end

local function new_game()
  score, lives, left = 0, 3, #bricks
  for _, brick in ipairs(bricks) do
    brick:show()
  end
  show_score()
  serve()
end

local function stop(text)
  ball:set {vx = 0, vy = 0, x = W / 2, y = 120}
  message:set {text = text, hidden = false}
  if score > best then
    best = score
    storage.set("best", best)
    tile:set("value", best)
  end
end

local waiting = true
local stage = page:stage {
  width = W, height = H, colour = "#10151e",
  hits = {{"ball", "paddle", "bounce"}, {"ball", "brick", "bounce"}},
  on_hit = function(_, _, other)
    if other == paddle then
      ball:set("vx", (ball.x + 4 - paddle.x - 28) * 5)  -- where it was hit decides where it goes
      return
    end
    other:hide()
    score, left = score + 10, left - 1
    show_score()
    if left == 0 then
      waiting = true
      stop("You did it! Tap to play again")
    end
  end,
  on_edge = function(_, _, side)
    if side ~= "bottom" then
      return
    end
    lives, waiting = lives - 1, true
    show_score()
    stop(lives > 0 and "Tap to go on" or "Game over. Tap for another")
  end,
  on_touch = function(_, _, _, down)
    if waiting and down then
      waiting = false
      if lives == 0 or left == 0 then new_game() else serve() end
    end
  end,
}

for row = 1, 4 do
  for column = 0, 7 do
    bricks[#bricks + 1] = stage:rect {
      x = 6 + column * 39, y = 14 + row * 13, w = 35, h = 9, radius = 2, colour = COLOURS[row], group = "brick",
    }
  end
end
paddle = stage:rect {x = 132, y = 164, w = 56, h = 7, radius = 3, colour = "text", group = "paddle", follow = "x"}
ball = stage:circle {x = W / 2, y = 120, r = 4, colour = "warning", group = "ball", edge = "bounce"}
words = stage:text {x = 6, y = 4, size = 10, colour = "dim"}
message = stage:text {x = W / 2, y = 100, size = 14, align = "center", text = "Tap to play"}
left = #bricks
tile = ui.tile {id = "bricks", title = "Bricks", icon = "egg", colour = "#22a699", page = page, value = best}
show_score()
