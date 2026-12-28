import happyapp

PAPER = 0x10151E
BRUSHES = [12, 28, 5]  # pixels across, one after the other

app = happyapp.connect()
colour = 0xF5F2EC
brush = 0
before = None


def clear():
    app.rect(0, 0, app.width, app.height, PAPER)
    app.show()


def round_rows(size):
    """A round brush, row by row: how far down, and half as wide as it is there"""
    r = size / 2
    return [(y, int((r * r - (y + 0.5 - r) ** 2) ** 0.5 + 0.5)) for y in range(size)]


def line(x1, y1, x2, y2):
    size = BRUSHES[brush]
    rows = round_rows(size)
    steps = max(abs(x2 - x1), abs(y2 - y1)) // max(1, size // 4) + 1
    for i in range(steps + 1):
        x, y = x1 + (x2 - x1) * i // steps, y1 + (y2 - y1) * i // steps - size // 2
        for down, half in rows:
            app.rect(x - half, y + down, 2 * half, 1, colour)
    app.show((min(x1, x2) - size, min(y1, y2) - size, abs(x2 - x1) + 2 * size, abs(y2 - y1) + 2 * size))


clear()
for event in app:
    if event["e"] == "touch":
        at = event["x"], event["y"]
        line(*(before or at), *at)
        before = at if event["down"] else None
    elif event["e"] == "message":
        if event["value"].get("clear"):
            clear()
        elif event["value"].get("brush"):
            brush = (brush + 1) % len(BRUSHES)
        else:
            colour = int(event["value"]["colour"][1:], 16)
