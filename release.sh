#!/bin/bash

RELEASES_DIR=./releases/happyscreen
rm -rf $RELEASES_DIR
mkdir -p $RELEASES_DIR

ASSET_NAME=$1
BUILD_DIR=${2:-./build}

TIMESTAMP=$(date +%s)

cp "$BUILD_DIR/bin/happyscreen" $RELEASES_DIR/
cp happyscreen.cfg $RELEASES_DIR/
if [ "$COSMOS" != "true" ]; then
  cp -r languages $RELEASES_DIR/
fi

echo "Timestamp was $TIMESTAMP"

if [ "$ASSET_NAME" = "happyscreen-rpi" ]; then
  sed -i 's:/etc/init.d/S99grumpyscreen restart:sudo systemctl restart grumpyscreen:g' $RELEASES_DIR/happyscreen.cfg
  sed -i 's:/usr/data/pellcorp/tools/support.sh:$HOME/pellcorp/tools/support.sh:g' $RELEASES_DIR/happyscreen.cfg
  sed -i 's:/sbin/halt:sudo systemctl poweroff:g' $RELEASES_DIR/happyscreen.cfg
  # rpi does not have factory reset
  sed -i 's:/etc/init.d/S58factoryreset reset::g' $RELEASES_DIR/happyscreen.cfg
  # rpi does not have switch to stock
  sed -i 's:/usr/data/pellcorp/k1/switch-to-stock.sh::g' $RELEASES_DIR/happyscreen.cfg
  # rpi does not have a restart wifi tool
  sed -i 's:/usr/data/pellcorp/k1/tools/restart_wifi.sh::g' $RELEASES_DIR/happyscreen.cfg
fi
# any Linux board with a screen of its own, talking to a printer over Moonraker
if [ "$ASSET_NAME" = "happyscreen-arm64" ] || [ "$ASSET_NAME" = "happyscreen-arm32" ]; then
  # none of the printer's own scripts are there
  sed -i 's/^gui_restart_cmd:.*/gui_restart_cmd: systemctl restart happyscreen/' $RELEASES_DIR/happyscreen.cfg
  sed -i 's/^\(factory_reset_cmd\|support_zip_cmd\|restart_wifi_cmd\):.*/\1:/' $RELEASES_DIR/happyscreen.cfg
  sed -i 's/^display_rotate:.*/display_rotate: 0/' $RELEASES_DIR/happyscreen.cfg
fi
tar czf $ASSET_NAME.tar.gz -C releases .
