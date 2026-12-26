#!/bin/sh
# Runs on the printer when it installs the .swu: from a USB stick, or through Rinkhals.

APPS=/useremain/home/rinkhals/apps
BUILTIN_APPS=/useremain/rinkhals/.current/home/rinkhals/apps
SOURCE=$(dirname "$(realpath "$0")")/happyscreen

beep() {
    echo 1 > /sys/class/pwm/pwmchip0/pwm0/enable
    usleep $(($1 * 1000))
    echo 0 > /sys/class/pwm/pwmchip0/pwm0/enable
}

fail() {
    echo "$1"
    # Nothing shows a message during an install from a stick, so leave it there
    if grep -q ' /mnt/udisk ' /proc/mounts 2> /dev/null; then
        echo "$1" >> /mnt/udisk/rinkhals-app-install.log
    fi
    for i in 1 2 3; do
        beep 150
        usleep 150000
    done
    exit 1
}

FOUND=
for APP in vanilla-klipper tunneled-klipper lan-tunneled-klipper; do
    [ -f $APPS/$APP/app.json ] || [ -f $BUILTIN_APPS/$APP/app.json ] && FOUND=1
done
[ "$FOUND" = "" ] && fail "Can't install HappyScreen. Install Klipper (vanilla) or a tunneled Klipper first"

mkdir -p $APPS/happyscreen && cp -r $SOURCE/* $APPS/happyscreen/ || fail "Can't install HappyScreen. Is the storage full?"
chmod +x $APPS/happyscreen/app.sh $APPS/happyscreen/bin/happyscreen
sync

beep 500
# Rinkhals takes anything else for a failed install, and the buzzer isn't one
exit 0
