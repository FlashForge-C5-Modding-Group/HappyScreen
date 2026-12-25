#!/bin/bash

CURRENT_DIR="$( cd "$( dirname "${BASH_SOURCE[0]}" )" >/dev/null 2>&1 && pwd -P)"

PRINTER_IP=
SETUP=false
TARGET=mips

GIT_REVISION=$(git rev-parse HEAD)
GIT_BRANCH=$(git rev-parse --abbrev-ref HEAD)

function docker_make() {
    local makefile_type=$1

    makefile_arg=""
    if [ -n "$makefile_type" ] && [ -f "Makefile.${makefile_type}" ]; then
      makefile_arg="-f Makefile.${makefile_type}"
      shift
    fi

    MISC_ARGS=""

    MISC_ARGS+=" BUILD_DIR=$BUILD_DIR"

    if [ "$TARGET" = "mips" ] || [ "$TARGET" = "rpi" ]; then
      MISC_ARGS+=" CROSS_COMPILE=$CROSS_COMPILE"

      if [ "$CALIBRATE" = "true" ] || [ "$TARGET" = "rpi" ]; then
          MISC_ARGS+=" GUPPY_CALIBRATE=true"
      fi
    else
      MISC_ARGS+=" GUPPY_SDL=true"
    fi

    if [ "$COSMOS" = "true" ]; then
      MISC_ARGS+=" COSMOS=true"
    fi

    # Ingenic's SDK is only for x86 Linux and needs no container
    if [ "$TARGET" = "c5" ]; then
      make -j"$(nproc)" INGENIC_SDK="$INGENIC_SDK" BUILD_DIR="$BUILD_DIR" GUPPYSCREEN_VERSION="$GIT_REVISION" GUPPYSCREEN_BRANCH="$GIT_BRANCH" "$@"
      return
    fi

    echo "Args: $MISC_ARGS"
    docker run --name=grumpydev --rm --entrypoint /bin/bash -v $PWD:$PWD pellcorp/grumpydev -c "cd $PWD && $MISC_ARGS GUPPYSCREEN_VERSION=${GIT_REVISION} GUPPYSCREEN_BRANCH=$GIT_BRANCH make -j $makefile_arg $@"
}

TARGET=
CALIBRATE=false
COSMOS=false
SETUP=false
PI_USERNAME=pi
PASSWORD=
MAKE_ARGS=()

function is_build_target() {
    [ "$1" = "c5" ] || [ "$1" = "mips" ] || [ "$1" = "rpi" ] || [ "$1" = "sdl" ]
}

while [ $# -gt 0 ]; do
    if [ "$1" = "--setup" ]; then
        shift
        if [ -z "$1" ]; then
          echo "ERROR: --setup requires a target"
          exit 1
        fi
        SETUP=true
        TARGET=$1
        shift
    elif [ "$1" = "--calibrate" ]; then
        CALIBRATE=true
        shift
    elif [ "$1" = "--cosmos" ]; then
        export COSMOS=true
        shift
    elif [ "$1" = "--username" ]; then
        if [ -z "$2" ]; then
          echo "ERROR: --username requires a value"
          exit 1
        fi
        export PI_USERNAME=$2
        shift
        shift
    elif [ "$1" = "--password" ]; then
        if [ -z "$2" ]; then
          echo "ERROR: --password requires a value"
          exit 1
        fi
        export PASSWORD=$2
        shift
        shift
    elif [ "$1" = "--printer" ]; then
        if [ -z "$2" ]; then
          echo "ERROR: --printer requires a value"
          exit 1
        fi
        shift
        PRINTER_IP=$1
        shift
    elif is_build_target "$1"; then
        TARGET=$1
        shift
    else
        MAKE_ARGS+=("$1")
        shift
    fi
done

if [ -n "$TARGET" ] && ! is_build_target "$TARGET"; then
  echo "ERROR: c5, mips, rpi or sdl target must be specified"
  exit 1
fi

if [ -z "$TARGET" ]; then
  TARGET=sdl
fi

BUILD_DIR=build/$TARGET

if [ "$TARGET" = "c5" ] && [ ! -x "$INGENIC_SDK/bin/mips-xburst2-linux-gnu-g++" ]; then
  echo "ERROR: set INGENIC_SDK to where mips-xburst2-linux-toolchain-r6.0.0 is"
  exit 1
elif [ "$TARGET" = "rpi" ]; then
  export CROSS_COMPILE=armv8-rpi3-linux-gnueabihf-
elif [ "$TARGET" = "mips" ]; then
  export CROSS_COMPILE=mipsel-buildroot-linux-musl-
fi

if [ -n "$PRINTER_IP" ] && [ "$TARGET" = "mips" ] && [ -z "$PASSWORD" ]; then
  echo "ERROR: --password is required when deploying to a mips printer"
  exit 1
fi

if [ "$SETUP" = "true" ]; then
    docker_make clean || exit $?
    #docker_make "bootstrap" clean || exit $?

    docker_make libhv.a || exit $?
    docker_make wpaclient || exit $?
fi

docker_make "${MAKE_ARGS[@]}" || exit $?
#docker_make "bootstrap" $1 || exit $?

cp $CURRENT_DIR/happyscreen.cfg "$BUILD_DIR/bin/"

if [ -n "$PRINTER_IP" ] && [ -f "$BUILD_DIR/bin/happyscreen" ] && { [ "$TARGET" = "mips" ] || [ "$TARGET" = "rpi" ]; }; then
  if [ "$TARGET" = "mips" ]; then
    echo "Copying to root@$PRINTER_IP (Password is $PASSWORD) ..."
    sshpass -p $PASSWORD scp "$BUILD_DIR/bin/happyscreen" root@$PRINTER_IP:
    sshpass -p $PASSWORD ssh root@$PRINTER_IP "mv /root/happyscreen /usr/data/grumpyscreen/grumpyscreen"

    cp happyscreen.cfg /tmp

    if [ "$COSMOS" = "true" ]; then
      if ! grep -q 'cosmos_update_cmd' /tmp/happyscreen.cfg; then
          sed -i '/^\[commands\]/a cosmos_update_cmd: /bin/true' /tmp/happyscreen.cfg
      fi
    fi

    sshpass -p $PASSWORD scp /tmp/happyscreen.cfg root@$PRINTER_IP:
    sshpass -p $PASSWORD ssh root@$PRINTER_IP "mv /root/happyscreen.cfg /usr/data/grumpyscreen/happyscreen.cfg"
    sshpass -p $PASSWORD ssh root@$PRINTER_IP "/etc/init.d/S99grumpyscreen restart"
  else # rpi - assumes passwordless ssh i guess oops
    echo "Uploading to ${PI_USERNAME}@$PRINTER_IP ..."
    cp happyscreen.cfg /tmp
    scp "$BUILD_DIR/bin/happyscreen" $PI_USERNAME@$PRINTER_IP:/tmp/
    sed -i 's:/etc/init.d/S99grumpyscreen restart:sudo systemctl restart grumpyscreen:g' /tmp/happyscreen.cfg
    sed -i 's:/usr/data/pellcorp/tools/support.sh:/home/$PI_USERNAME/pellcorp/tools/support.sh:g' /tmp/happyscreen.cfg
    sed -i 's:/sbin/halt:sudo systemctl poweroff:g' /tmp/happyscreen.cfg

    # rpi does not have factory reset
    sed -i 's:/etc/init.d/S58factoryreset reset::g' /tmp/happyscreen.cfg

    scp /tmp/happyscreen.cfg $PI_USERNAME@$PRINTER_IP:/tmp/
    ssh $PI_USERNAME@$PRINTER_IP "mv /tmp/happyscreen /home/$PI_USERNAME/grumpyscreen/grumpyscreen"
    ssh $PI_USERNAME@$PRINTER_IP "mv /tmp/happyscreen.cfg /home/$PI_USERNAME/grumpyscreen/happyscreen.cfg"
    ssh $PI_USERNAME@$PRINTER_IP "sudo systemctl restart grumpyscreen"
  fi
fi
