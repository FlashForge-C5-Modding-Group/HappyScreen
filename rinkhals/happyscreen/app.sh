#!/bin/sh
# HappyScreen on an Anycubic Kobra with Rinkhals, in place of Anycubic's K3SysUi.
#
# Only one program can draw on the screen. HappyScreen has it while real Klipper
# runs the printer. While Anycubic's GoKlipper does, or when HappyScreen won't
# stay up, K3SysUi gets it back.
#
# How the screen changes hands follows Rinkhals' HelixScreen app
# (https://github.com/rinkhals-community/Rinkhals.apps).

. /useremain/rinkhals/.current/tools.sh

APP_ROOT=$(dirname "$(realpath "$0")")

# HappyScreen runs from here and keeps its settings here. Not from the app's
# folder: an update copies over that, which fails for a program that is running.
HOME_DIR=$RINKHALS_HOME/happyscreen
STATE_DIR=/tmp/rinkhals/happyscreen
LOG=$RINKHALS_LOGS/app-happyscreen.log
SYSUI_ENV=$STATE_DIR/k3sysui.env
SUPERVISOR_PID=$STATE_DIR/supervisor.pid

KLIPPER_CONFIG=/userdata/app/gk/printer_data/config/printer.klipper.cfg
KLIPPER_VARIABLES=/userdata/app/gk/printer_data/config/saved_variables.cfg
VARIABLES_SEEN=$STATE_DIR/saved_variables.seen

# How the panel hangs, in quarter turns, and what turns its touches into pixels.
# Both are what Rinkhals' own touch UI uses (ScreenInfo in its ui/common.py).
case "$KOBRA_MODEL_CODE" in
    KS1|KS1M)
        # 800x480, upside down
        ROTATE=2
        TOUCH="1.0, 0.0, 0.0, 0.0, 1.0, 0.0"
        ;;
    K2P|K3|K3V2|K3M)
        # 480x272, upright: x from 25 to 460, y from 235 to 25
        ROTATE=3
        TOUCH="1.101149, 0.0, -27.528736, 0.0, -1.290476, 303.261905"
        ;;
    *)
        ROTATE=
        ;;
esac

# The processes with a name. This runs every few seconds on a slow processor, so
# it reads the names with the shell alone.
pids_named() {
    for PROC in /proc/[0-9]*; do
        { read -r COMM < $PROC/comm; } 2> /dev/null || continue
        case "$COMM" in
            $1) echo ${PROC#/proc/} ;;
        esac
    done
}
happy_pids() {
    echo $(pids_named "happyscreen")
}
sysui_pids() {
    echo $(pids_named "K3SysUi*")
}
supervisor_pid() {
    { read -r PID < $SUPERVISOR_PID; } 2> /dev/null || return
    case "$(cat /proc/$PID/cmdline 2> /dev/null | tr '\000' ' ')" in
        *"happyscreen/app.sh supervise"*) echo $PID ;;
    esac
}
# Rinkhals' other apps that draw on the screen
other_screen_running() {
    [ "$(pids_named "helix-screen")$(pids_named "fb-vnc-viewer")" != "" ]
}

stop_pids() {
    [ "$1" = "" ] && return
    kill $1 2> /dev/null
    msleep 1000
    for PID in $1; do
        [ -d /proc/$PID ] && kill -9 $PID 2> /dev/null
    done
}

save_environment() {
    tr '\000' '\n' < /proc/$1/environ | sed "s/'/'\\\\''/g; s/^\([^=]*\)=\(.*\)$/export \1='\2'/"
}

stop_sysui() {
    PIDS=$(sysui_pids)
    [ "$PIDS" = "" ] && return

    # It needs its Qt settings to start again, and whoever restarts it may not have them
    save_environment ${PIDS%% *} > $SYSUI_ENV
    stop_pids "$PIDS"
    kill_by_name rinkhals-ui > /dev/null 2>&1
}
start_sysui() {
    [ "$(sysui_pids)" != "" ] && return
    other_screen_running && return

    # HappyScreen may have been stopped while the light was off
    for LIGHT in /sys/class/backlight/*; do
        [ -f $LIGHT/max_brightness ] && cat $LIGHT/max_brightness > $LIGHT/brightness
    done

    # The patched one has the Rinkhals menu
    SYSUI=K3SysUi
    [ -f /userdata/app/gk/K3SysUi.patch ] && SYSUI=K3SysUi.patch

    if [ ! -f $SYSUI_ENV ]; then
        # Not stopped by us since the printer started: gkapi has the same settings
        GKAPI=$(echo $(pids_named "gkapi*"))
        [ "$GKAPI" != "" ] && save_environment ${GKAPI%% *} > $SYSUI_ENV
    fi
    (
        [ -f $SYSUI_ENV ] && . $SYSUI_ENV
        cd /userdata/app/gk
        setsid ./$SYSUI < /dev/null >> $RINKHALS_LOGS/K3SysUi.log 2>&1 &
    )
}

# Gives Klipper the STOCK_SCREEN macro. A tunneled Klipper keeps its config on
# the other machine, so there is none there.
install_macro() {
    [ -f $KLIPPER_CONFIG ] || return

    cp -f "$APP_ROOT/stock_screen.cfg" $(dirname $KLIPPER_CONFIG)/stock_screen.cfg
    grep -q '^\[include stock_screen.cfg\]' $KLIPPER_CONFIG && return
    sed -i 's/^\[include printer_generic_macros.cfg\][[:space:]]*$/&\n[include stock_screen.cfg]/' $KLIPPER_CONFIG
    if grep -q '^\[include stock_screen.cfg\]' $KLIPPER_CONFIG; then
        log "happyscreen: added the STOCK_SCREEN macro to printer.klipper.cfg. It works after Klipper restarts"
    fi
}

# How often STOCK_SCREEN was run
stock_requests() {
    COUNT=0
    while IFS=' =' read -r KEY VALUE; do
        [ "$KEY" = "happyscreen_stock_screen" ] && COUNT=$VALUE
    done 2> /dev/null < $KLIPPER_VARIABLES
    echo $COUNT
}

install_program() {
    mkdir -p $HOME_DIR $STATE_DIR

    if ! cmp -s "$APP_ROOT/bin/happyscreen" $HOME_DIR/happyscreen; then
        cp -f "$APP_ROOT/bin/happyscreen" $HOME_DIR/happyscreen.new &&
            chmod +x $HOME_DIR/happyscreen.new &&
            mv -f $HOME_DIR/happyscreen.new $HOME_DIR/happyscreen || return 1
    fi
    rm -f $HOME_DIR/languages  # up to 0.9.5 a link: they are in the program now

    # happyscreen.cfg is written by HappyScreen at its first start. What is set
    # here or on the screen goes in this second file, on top of it.
    if [ ! -f $HOME_DIR/settings.cfg ]; then
        cat > $HOME_DIR/settings.cfg << SETTINGS
[ui]
display_rotate: $ROTATE
display_sleep_backlight: true
SETTINGS
    fi
    # Without this file HappyScreen would ask to touch three points first
    if [ ! -f $HOME_DIR/calibration.json ]; then
        echo "{\"version\": 2.0, \"display_rotate\": $ROTATE, \"calibrations\": [$TOUCH]}" > $HOME_DIR/calibration.json
    fi
}

run_happy() {
    # It is in memory, so don't let it grow for ever
    [ "$(wc -c 2> /dev/null < $LOG || echo 0)" -gt 1000000 ] && mv -f $LOG $LOG.1

    # HappyScreen restarts itself, for another language for example. It keeps
    # its process id then, so that isn't an exit.
    cd $HOME_DIR
    CONFIG_FILE=$HOME_DIR/happyscreen.cfg \
    CONFIG_OVERRIDE_FILE=$HOME_DIR/settings.cfg \
    LVGL_EVDEV_DEV=/dev/input/event0 \
        ./happyscreen < /dev/null >> $LOG 2>&1 &
}

# Decides who has the screen, every 3 seconds. A change has to be seen twice, so
# that a Klipper app that restarts doesn't flip the screen back and forth.
supervise() {
    echo $$ > $SUPERVISOR_PID

    REQUESTS=$(stock_requests)
    : > $VARIABLES_SEEN
    FAILURES=0
    STARTED=0
    SEEN=0
    OWNER=

    while true; do
        if other_screen_running; then
            log "happyscreen: another app has the screen, so HappyScreen stops. Disable one of the two"
            stop_pids "$(happy_pids)"
            return
        fi

        # The Klipper apps all stop gklib, and it comes back without them
        if [ "$(pids_named "gklib")" != "" ]; then WANT=sysui; else WANT=happy; fi

        if [ "$WANT" = "$OWNER" ]; then
            SEEN=0
        else
            SEEN=$((SEEN + 1))
        fi
        if [ $SEEN -ge 2 ]; then
            if [ "$WANT" = "happy" ]; then
                log "happyscreen: Klipper runs the printer, taking the screen"
                stop_sysui
            else
                log "happyscreen: Anycubic's GoKlipper runs the printer, leaving the screen to K3SysUi"
                stop_pids "$(happy_pids)"
                start_sysui
            fi
            OWNER=$WANT
            SEEN=0
            FAILURES=0
            STARTED=0
        fi

        if [ $KLIPPER_VARIABLES -nt $VARIABLES_SEEN ]; then
            : > $VARIABLES_SEEN
            NOW_REQUESTS=$(stock_requests)
            if [ "$OWNER" = "happy" ] && [ "$NOW_REQUESTS" -gt "$REQUESTS" ] 2> /dev/null; then
                log "happyscreen: STOCK_SCREEN was run, K3SysUi has the screen until the app is started again"
                stop_pids "$(happy_pids)"
                start_sysui
                return
            fi
            REQUESTS=$NOW_REQUESTS
        fi

        if [ "$OWNER" = "happy" ] && [ "$(happy_pids)" = "" ]; then
            NOW=$(date +%s)
            if [ $STARTED -ne 0 ] && [ $((NOW - STARTED)) -lt 60 ]; then
                FAILURES=$((FAILURES + 1))
            else
                FAILURES=0
            fi
            if [ $FAILURES -ge 3 ]; then
                log "happyscreen: HappyScreen keeps exiting, giving the screen back to K3SysUi (see $LOG)"
                start_sysui
                return
            fi
            STARTED=$NOW
            run_happy
        fi

        sleep 3
    done
}

stop_happy() {
    # The supervisor first, or it would start HappyScreen again
    PID=$(supervisor_pid)
    [ "$PID" != "" ] && kill $PID 2> /dev/null
    rm -f $SUPERVISOR_PID
    stop_pids "$(happy_pids)"
}

start() {
    if [ "$ROTATE" = "" ]; then
        log "happyscreen: this printer model (${KOBRA_MODEL_CODE:-unknown}) isn't supported, not starting"
        return
    fi

    stop_happy
    if ! install_program; then
        log "happyscreen: couldn't copy HappyScreen to $HOME_DIR, not starting. Is the storage full?"
        start_sysui
        return 1
    fi
    install_macro

    # Detached, with no output of ours, so that a caller waiting on it isn't held up
    setsid sh "$APP_ROOT/app.sh" supervise < /dev/null > /dev/null 2>&1 &
}

stop() {
    stop_happy
    [ "$ROTATE" != "" ] && start_sysui
    return 0
}

status() {
    PIDS=$(echo $(happy_pids) $(supervisor_pid))
    if [ "$PIDS" = "" ]; then
        report_status $APP_STATUS_STOPPED
    else
        report_status $APP_STATUS_STARTED "$PIDS" $LOG
    fi
}

case "$1" in
    status) status ;;
    start) start ;;
    stop) stop ;;
    # exit here: an update may have written over this file in the meantime
    supervise) supervise; exit ;;
    version) jq -r .version "$APP_ROOT/app.json" ;;
    *)
        echo "Usage: $0 {status|start|stop}" >&2
        exit 1
        ;;
esac
