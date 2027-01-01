"""A Python app inside of HappyScreen: messages with its plugin's Lua code, and an
area of the touchscreen to draw in. HappyScreen puts this file where "import
happyapp" finds it.

    import happyapp

    app = happyapp.connect()
    for event in app:
        if event["e"] == "draw":        # the screen is ready for a picture
            app.rect(0, 0, app.width, app.height, 0x10151E)
            app.show()
        elif event["e"] == "touch":     # x, y, and down: False when the finger leaves
            print(event["x"], event["y"])
        elif event["e"] == "message":   # from Lua: app:send(...)
            app.send({"answer": 42})    # to Lua: on_message

The loop ends when the screen wants the app to. What it prints is in the screen's log.
"""
import json
import mmap
import os
import select

TALK_FD = 3
PICTURE_FD = 4


class App:
    def __init__(self):
        self._fd = TALK_FD
        self._in = b""
        self._events = []
        start = self.next()
        if start is None or start["e"] != "start":
            raise RuntimeError("this has to be started by HappyScreen")
        self.width, self.height = start["width"], start["height"]
        self.printing = start["printing"]
        self.screen = start.get("screen", "awake")  # or "screensaver" or "sleep"
        self.open = start["open"]     # its page is
        self.data = start["data"]     # a folder for the plugin's own files
        # 4 bytes for each pixel: blue, green, red and one that is not used
        self.pixels = self.palette = None
        size = self.width * self.height
        if size and start.get("palette"):
            # "palette = true" in Lua: a byte for each pixel, which of 256 colours 0xRRGGBB it has
            both = memoryview(mmap.mmap(PICTURE_FD, 1024 + size))
            self.palette, self.pixels = both[:1024].cast("I"), both[1024:]
        elif size:
            self.pixels = mmap.mmap(PICTURE_FD, size * 4)

    def next(self, timeout=None):
        """The next event. None: nothing came within so many seconds, or self.ended."""
        while not self._events:
            if self._fd is None or not select.select([self._fd], [], [], timeout)[0]:
                return None
            part = os.read(self._fd, 65536)
            if not part:
                self._fd = None
                return None
            *lines, self._in = (self._in + part).split(b"\n")
            self._events = [json.loads(line) for line in lines]
        event = self._events.pop(0)
        if event["e"] == "print":
            self.printing = event["value"]
        elif event["e"] == "screen":
            self.screen = event["value"]
        elif event["e"] in ("open", "close"):
            self.open = event["e"] == "open"
        return event

    @property
    def ended(self):
        return self._fd is None

    def __iter__(self):
        while True:
            event = self.next()
            if event is None:
                return
            yield event

    def _say(self, op):
        text = json.dumps(op).encode() + b"\n"
        try:
            while text and self._fd is not None:
                text = text[os.write(self._fd, text):]
        except (BrokenPipeError, ConnectionResetError):
            self._fd = None

    def send(self, value):
        """To Lua's on_message: anything json can hold."""
        self._say({"op": "message", "value": value})

    def show(self, area=None):
        """The picture is ready. area: (x, y, w, h) when only that has changed."""
        self._say({"op": "show", "area": area} if area else {"op": "show"})

    def rect(self, x, y, w, h, colour):
        """Fills one, colour 0xRRGGBB or its number in the palette. What is outside of the
        picture is left out."""
        left, right = max(0, int(x)), min(self.width, int(x + w))
        top, bottom = max(0, int(y)), min(self.height, int(y + h))
        if left >= right:
            return
        size = 1 if self.palette else 4
        line = colour.to_bytes(size, "little") * (right - left)
        for row in range(top, bottom):
            at = (row * self.width + left) * size
            self.pixels[at:at + len(line)] = line


def connect():
    return App()
