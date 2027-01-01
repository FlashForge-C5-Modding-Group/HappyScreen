"""The boxes that dry filament: a Creator 5's VDS (--vds) and the ACE of --creator5."""
import asyncio

from . import state as S
from .state import STATE, GcodeError

SPEED = 60  # a minute passes in a second


def build(a):
    if a.vds:
        STATE["creator5_dryer"] = {
            "connected": True, "in_bootloader": False, "firmware_version": "V1.0.1",
            "chambers": {name: {"drying": False, "state": 0, "mode": 0, "temperature": 24, "humidity": humidity,
                                "remaining_minutes": 0} for name, humidity in (("A", 30), ("B", 29))}}
    if a.creator5 and not a.no_ace and not a.vds:
        for i in range((len(a.ace_heads.split(",")) + 3) // 4):
            pro = a.ace_pro and i == 0
            STATE["AFC_ACE%s ACE_%d" % ("" if pro else "2", i + 1)] = {
                "ace_connected": True, "ace_status": "ready", "ace_temp": 24.0 + i,
                **({} if pro else {"ace_humidity": 41.0 - 6 * i, "ace_auto_dry": False,
                                   "ace_auto_dry_humidity": 40, "ace_auto_dry_temperature": 0, "ace_auto_dry_state": ""}),
                "ace_dryer": "stop", "ace_dryer_target": 0, "ace_dryer_remain": 0, "ace_dryer_duration": 0}


def ace_objects():
    return [name for name in STATE if name.startswith(("AFC_ACE ", "AFC_ACE2 "))]


async def handle(cmd):
    """True when a dryer took it."""
    if cmd.name in ("C5_DRYER_START", "C5_DRYER_STOP", "C5_DRYER_DEHUMIDIFY") and "creator5_dryer" in STATE:
        chambers = {k: dict(v) for k, v in STATE["creator5_dryer"]["chambers"].items()}
        for name in cmd.get("CHAMBER", "AB"):
            if cmd.name == "C5_DRYER_START":
                TARGETS[name] = cmd.get_float("TEMP", 50.0)
                chambers[name].update(drying=True, state=2, remaining_minutes=int(cmd.get_float("HOURS", 8.0) * 60))
            elif cmd.name == "C5_DRYER_STOP":
                chambers[name].update(drying=False, state=0, remaining_minutes=0)
        STATE["creator5_dryer"]["chambers"] = chambers
        S.mark("creator5_dryer")
        return True
    if cmd.name == "AFC_ACE_AUTO_DRY" and "AFC_ACE2 " + cmd.get("UNIT", "") in STATE:
        name = "AFC_ACE2 " + cmd.get("UNIT", "")
        STATE[name].update(ace_auto_dry=bool(int(cmd.get_float("ENABLE", 0))),
                           ace_auto_dry_humidity=int(cmd.get_float("HUMIDITY", 40)), ace_auto_dry_state="humid",
                           ace_auto_dry_temperature=int(cmd.get_float("TEMP", 0)))
        S.mark(name)
        return True
    if cmd.name in ("AFC_ACE_DRY", "AFC_ACE_DRY_STOP") and ace_objects():
        units = {name.split(" ", 1)[1]: name for name in ace_objects()}
        # with one unit Kalico does not need to be told which
        unit = cmd.get("UNIT", next(iter(units)) if len(units) == 1 else "")
        if unit not in units:
            raise GcodeError("%s needs to know which unit: %s" % (cmd.name, " or ".join("UNIT=" + u for u in units)))
        name = units[unit]
        minutes = cmd.get_float("DURATION", 90.0) if cmd.name == "AFC_ACE_DRY" else 0
        STATE[name].update(ace_dryer="drying" if minutes else "stop",
                           ace_dryer_duration=minutes * (60 if name.startswith("AFC_ACE2") else 1),
                           ace_dryer_target=cmd.get_float("TEMP", 50.0) if minutes else 0, ace_dryer_remain=minutes * 60)
        S.mark(name)
        return True
    return False


TARGETS = {"A": 55.0, "B": 55.0}


def toward(value, target, step):
    return min(target, value + step) if value < target else max(target, value - step)


async def tick():
    while True:
        await asyncio.sleep(2)
        if "creator5_dryer" in STATE:
            chambers = {k: dict(v) for k, v in STATE["creator5_dryer"]["chambers"].items()}
            for name, c in chambers.items():
                c["temperature"] = int(toward(c["temperature"], TARGETS[name] if c["drying"] else 24, 3))
                if c["drying"]:
                    c["humidity"] = int(toward(c["humidity"], 8, 1))
                    c["remaining_minutes"] = max(0, c["remaining_minutes"] - 2 * SPEED // 60)
                    c["drying"] = c["remaining_minutes"] > 0
            STATE["creator5_dryer"]["chambers"] = chambers
            S.mark("creator5_dryer")
        for name in ace_objects():
            ace = STATE[name]
            drying = ace["ace_dryer"] == "drying"
            ace["ace_temp"] = toward(ace["ace_temp"], ace["ace_dryer_target"] if drying else 24.0, 3.0)
            if drying:
                if "ace_humidity" in ace:
                    ace["ace_humidity"] = toward(ace["ace_humidity"], 9.0, 1.0)
                ace["ace_dryer_remain"] = max(0, ace["ace_dryer_remain"] - 2 * SPEED)
                if not ace["ace_dryer_remain"]:
                    ace["ace_dryer"] = "stop"
            S.mark(name)
