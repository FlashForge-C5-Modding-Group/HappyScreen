"""Testbench-only gcode, for driving a flow on demand (tools/sim_send.py):

    SIM_PRINT [FILE=x]          start a print (quick_cube.gcode), or cancel the running one
    SIM_SHUTDOWN [MSG=text]     klipper faults; SIM_READY (or FIRMWARE_RESTART) brings it back
    SIM_READY                   restart klipper
    SIM_PROMPT                  raise a klipper action:prompt dialog
    SIM_RECOVERY                what OpenCreator asks after a power loss
    SIM_UPLOAD [FILE=x]         a new gcode file arrives, as an upload would
    SIM_DISCONNECT [SECONDS=5]  moonraker drops every client and refuses connections
    SIM_KLIPPER_STOP [SECONDS=10]  the klipper service stops, then starts again
    SIM_MESSAGE TEXT=.. [TYPE=warning|error]   queue an AFC message
    SIM_WARNING TEXT=.. [CLEAR=1]   klipper warns (configfile.warnings), or has nothing to warn of
    SIM_AFC_CONSOLE             AFC PREP, warning markup and Unicode debug timing samples
    SIM_HH_CONSOLE [SAMPLE=all|boot|thin|sensors]   replay Happy Hare HTML/Unicode captures
    SIM_RUNOUT [LANE=x]         AFC: the lane runs dry (backup lane, or pause)
    SIM_FAULT [LANE=x|GATE=n]   AFC: toggle a lane fault; HH: jam a gate
    SIM_ERROR                   Happy Hare: toggle a pause_locked failure on gate 2
"""
import asyncio
import json
import os

from . import state as S, files, klipper as K, moonraker as M, mmu
from .state import STATE
from .klipper import gcode


@gcode("SIM_PRINT")
async def sim_print(cmd):
    if K.SD.active() or STATE["print_stats"]["state"] == "paused":
        await K.g_cancel(cmd)
    else:
        await K.SD.print_file(cmd.get("FILE", "quick_cube.gcode"))


@gcode("SIM_SHUTDOWN")
async def sim_shutdown(cmd):
    await K.shutdown(cmd.get("MSG", "Heater extruder not heating at expected rate"))


@gcode("SIM_READY")
async def sim_ready(cmd):
    asyncio.create_task(K.restart())


@gcode("SIM_PROMPT")
async def sim_prompt(cmd):
    for line in ("// action:prompt_begin Filament runout",
                 "// action:prompt_text Lane 3 ran out mid-print. Load a new spool, then choose how to continue.",
                 "// action:prompt_button_group_start",
                 "// action:prompt_button Resume|RESUME|primary",
                 "// action:prompt_button Retry load|TOOL_LOAD LANE=lane3|secondary",
                 "// action:prompt_button_group_end",
                 "// action:prompt_footer_button Cancel print|CANCEL_PRINT|error",
                 "// action:prompt_show"):
        await S.console(line)


@gcode("SIM_RECOVERY")
async def sim_recovery(cmd):
    for line in ("// action:prompt_begin Print interrupted",
                 "// action:prompt_text The printer lost power or shut down during a print.",
                 "// action:prompt_text File: hex_knob_PLA_4m32s.gcode",
                 "// action:prompt_text Progress: 62.4%",
                 "// action:prompt_text Resuming restores Z from the saved height (Z is not homed, so the part stays safe), "
                 "lowers the bed, homes X and Y, then reheats and selects the saved tool. "
                 "Check the bed is clear of anything but the part.",
                 "// action:prompt_text The bed is kept at 60\u00b0C so the part stays stuck down until you resume. "
                 "Discard turns the heaters off.",
                 "// action:prompt_footer_button Discard|RESPOND MSG=discard|error",
                 "// action:prompt_footer_button Later|RESPOND MSG=later",
                 "// action:prompt_footer_button Resume print|RESPOND MSG=resume|primary",
                 "// action:prompt_show"):
        await S.console(line)


@gcode("SIM_UPLOAD")
async def sim_upload(cmd):
    src = cmd.get("FILE", "quick_cube.gcode")
    with open(os.path.join(S.ARGS.gcodes, src), "rb") as f:
        data = f.read()
    n = 1
    while os.path.exists(os.path.join(files.root(), "uploaded_%d.gcode" % n)):
        n += 1
    await files.add_file("uploaded_%d.gcode" % n, data)


@gcode("SIM_DISCONNECT")
async def sim_disconnect(cmd):
    asyncio.create_task(M.host_down(cmd.get_float("SECONDS", 5.0), "Moonraker connection dropped (sim)",
                                    klippy_restart=False))


@gcode("SIM_KLIPPER_STOP")
async def sim_klipper_stop(cmd):
    secs = cmd.get_float("SECONDS", 10.0)

    async def run():
        await M.service({"service": "klipper"}, "stop")
        await asyncio.sleep(secs)
        await M.service({"service": "klipper"}, "start")
    asyncio.create_task(run())


@gcode("SIM_MESSAGE")
async def sim_message(cmd):
    if mmu.BACKEND != "afc":
        await S.respond_info("SIM_MESSAGE needs --backend afc")
        return
    text = cmd.get("TEXT", "Test message")
    if cmd.get("TYPE", "warning") == "error":
        await mmu.afc_error(text)
    else:
        await mmu.afc_warning(text)


@gcode("SIM_WARNING")
async def sim_warning(cmd):
    old = [] if cmd.get("CLEAR", "") else S.STATE["configfile"]["warnings"]
    text = cmd.get("TEXT", "")
    S.STATE["configfile"]["warnings"] = old + ([{"type": "runtime_warning", "message": text}] if text else [])
    S.mark("configfile")


@gcode("SIM_AFC_CONSOLE")
async def sim_afc_console(cmd):
    """Console-only samples from AFC_logger and afcDeltaTime, without queueing warnings."""
    if mmu.BACKEND != "afc":
        await S.respond_info("SIM_AFC_CONSOLE needs --backend afc")
        return
    await mmu.afc_prep()
    await S.console('<span class=warning--text>WARNING: '
                    'Ram sensor enabled, confirm tool is loaded</span>')
    await S.console('Filament loaded to nozzle (Δt:0.125s, t:1.500)')


@gcode("SIM_HH_CONSOLE")
async def sim_hh_console(cmd):
    """Replay upstream formatting captures without changing the simulated MMU state."""
    if mmu.BACKEND != "hh":
        await S.respond_info("SIM_HH_CONSOLE needs --backend hh")
        return
    with open(os.path.join(os.path.dirname(__file__), "hh_console_samples.json"),
              encoding="utf-8") as f:
        samples = json.load(f)["samples"]
    sample = cmd.get("SAMPLE", "all").lower()
    if sample != "all" and sample not in samples:
        raise S.GcodeError("SAMPLE must be all, boot, thin or sensors")
    for name, messages in samples.items():
        if sample == "all" or sample == name:
            for message in messages:
                # MmuLogger.log_always/log_info use Klipper's respond_info.
                await S.respond_info(message)
