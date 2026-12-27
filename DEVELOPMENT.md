# Development

This repository contains the Guppy Screen source code and all its external dependencies.

## Build Environment

### Install Docker

You can follow the instructions to get docker on Ubuntu:
https://docs.docker.com/engine/install/ubuntu/#install-using-the-repository

1. `sudo apt-get update && sudo apt-get install ca-certificates curl gnupg`
2. `sudo install -m 0755 -d /etc/apt/keyrings`
3. `curl -fsSL https://download.docker.com/linux/ubuntu/gpg | sudo gpg --dearmor -o /etc/apt/keyrings/docker.gpg`
4. `sudo chmod a+r /etc/apt/keyrings/docker.gpg`
3. `echo "deb [arch=$(dpkg --print-architecture) signed-by=/etc/apt/keyrings/docker.gpg] https://download.docker.com/linux/ubuntu $(lsb_release -cs) stable" | sudo tee /etc/apt/sources.list.d/docker.list > /dev/null`
4. `sudo apt-get update`
5. `sudo apt-get install docker-ce docker-ce-cli containerd.io docker-buildx-plugin`

## Building

Clone the HappyScreen repo and its submodules. LVGL (9.6) is the upstream one, without patches. What it is built with is in `lv_conf.h`.

1. `git clone --recursive https://github.com/FlashForge-C5-Modding-Group/HappyScreen && cd HappyScreen`

### Build for the Creator 5 and Creator 5 Pro

This one uses Ingenic's own SDK (`mips-xburst2-linux-toolchain-r6.0.0`, GCC 12.1), for the SIMD of the printer's X2600. It needs no Docker.

```
INGENIC_SDK=/path/to/mips-xburst2-linux-toolchain-r6.0.0 ./build.sh c5
```

With the driver of [c5-2d-module](https://github.com/FlashForge-C5-Modding-Group/c5-2d-module) on the printer, its 2D engine draws too. `src/c5_2d.h` is a copy of the driver's.

The K1 and K1 Max have a processor with the same SIMD, but an older C library. This makes a static build for them, which scrolls about twice as fast as the one below:

```
make -j INGENIC_SDK=/path/to/mips-xburst2-linux-toolchain-r6.0.0 INGENIC_STATIC=true BUILD_DIR=build/k1
```

### Build for Creality OS (K1, K1M, Ender 3 V3 KE, etc) 

```
./build.sh mips [--calibrate]
./build.sh mips [--calibrate] --printer IP_ADDRESS_OF_PRINTER --password PRINTER_PASSWORD
```

The second form directly deploys it to your printer or dev box.
`--calibrate` asks for a touch calibration on the first start.

### Build for RPI

```
./build.sh rpi
./build.sh rpi --printer IP_ADDRESS_OF_PRINTER [--username USERNAME]
```

The second form directly deploys it to your rpi based printer or dev box.

### Build for arm64 and arm32

The release's static builds use Bootlin's musl toolchains
(`aarch64--musl--stable-2024.05-1`, `armv7-eabihf--musl--stable-2024.05-1`):

```
make -j BUILD_DIR=build/arm64 GUPPY_CALIBRATE=true DEPS_KEY=arm64 CROSS_COMPILE=/path/to/bin/aarch64-buildroot-linux-musl-
./release.sh happyscreen-arm64 build/arm64
```

For arm32 the prefix is `arm-buildroot-linux-musleabihf-`, and the name
`happyscreen-arm32`.

The app for Anycubic Kobra printers with Rinkhals is the arm32 build with the files in
`rinkhals/` around it. This makes the three `.swu` files for a release:

```
./rinkhals/build.sh 0.6.6 happyscreen-arm32.tar.gz releases
```

### Build Locally (SDL2)

Mostly this is about getting good screenshots for the moment but you can build HappyScreen locally with SDL2.

```
./build.sh sdl
build/sdl/bin/happyscreen
```

The same build fits every screen. `SDL_RES=480x272` in front of it opens a window of another size than 800x480.

Add `--setup` before the target when you want to clean that target before building, for example `./build.sh --setup mips`.

## Testing Without a Printer

`tools/fake_moonraker.py` is a fake printer behind Moonraker's API: it heats, homes, prints real gcode files, and has an AFC or Happy Hare filament changer. `tools/fake_wpa_supplicant.py` fakes the wifi side. Both need only Python 3.

`sim.sh` runs both with a local build:

```
./build.sh sdl
./sim.sh
SIM_BACKEND=hh SIM_LANES=8 ./sim.sh
```

Everything happens in `/tmp/happy-sim-7125`, so deleting files, factory reset or shutdown never touch your machine. See [docs/simulator.md](docs/simulator.md) for the options, test prints and commands.

## Code quality

Use braces for every `if`, `else`, `for`, `while` and `do` body, including
single statements. Ordinary `else if` chains are allowed. The check covers C/C++ sources and headers
in `src/` and needs Python 3.10 or newer:

```sh
python3 -m venv /tmp/grumpyscreen-braces
/tmp/grumpyscreen-braces/bin/pip install -r tools/requirements-braces.txt
/tmp/grumpyscreen-braces/bin/python tools/check_braces.py
/tmp/grumpyscreen-braces/bin/python -m unittest discover -s tools -p 'test_check_braces.py'
```

The check needs no submodules or firmware toolchain.