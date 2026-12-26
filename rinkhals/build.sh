#!/bin/bash
# Packs the arm32 build as an app for Rinkhals, for each group of Kobra printers:
#   ./rinkhals/build.sh 0.6.6 happyscreen-arm32.tar.gz releases
# The file names are the ones Rinkhals' app store looks for.

set -e

if [ $# -ne 3 ]; then
  echo "Usage: $0 VERSION HAPPYSCREEN-ARM32.TAR.GZ OUTPUT-FOLDER" >&2
  exit 1
fi

HERE=$(cd "$(dirname "$0")" && pwd)
VERSION=$1
ARCHIVE=$(realpath "$2")
mkdir -p "$3"
OUT=$(realpath "$3")

WORK=$(mktemp -d)
trap 'rm -rf "$WORK"' EXIT

tar xzf "$ARCHIVE" -C "$WORK"
mkdir -p "$WORK/setup" "$WORK/update_swu"
cp "$HERE/update.sh" "$WORK/setup/"
cp -r "$HERE/happyscreen" "$WORK/setup/"
APP=$WORK/setup/happyscreen
mkdir "$APP/bin"
cp "$WORK/happyscreen/happyscreen" "$APP/bin/"
cp -r "$WORK/happyscreen/languages" "$APP/"
sed -i "s/\"version\": \"dev\"/\"version\": \"$VERSION\"/" "$APP/app.json"
grep -q "\"version\": \"$VERSION\"" "$APP/app.json"
chmod +x "$WORK/setup/update.sh" "$APP/app.sh" "$APP/bin/happyscreen"

tar czf "$WORK/update_swu/setup.tar.gz" --owner=0 --group=0 -C "$WORK/setup" .

# Anycubic's updater only takes a zip with the printer's own password. They are
# public: Rinkhals has them in its tools.sh.
pack() {
  rm -f "$OUT/app-happyscreen-$1.swu"
  (cd "$WORK" && zip -q -0 -P "$2" -r "$OUT/app-happyscreen-$1.swu" update_swu)
}
pack k2p-k3 'U2FsdGVkX19deTfqpXHZnB5GeyQ/dtlbHjkUnwgCi+w='
pack ks1 'U2FsdGVkX1+lG6cHmshPLI/LaQr9cZCjA8HZt6Y8qmbB7riY'
pack k3m '4DKXtEGStWHpPgZm8Xna9qluzAI8VJzpOsEIgd8brTLiXs8fLSu3vRx8o7fMf4h6'
