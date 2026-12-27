#!/usr/bin/env bash
set -euo pipefail

repo_dir="$(cd "$(dirname "$0")/../.." && pwd)"
test_dir="$(mktemp -d)"
trap 'rm -rf "$test_dir"' EXIT
javac --release 11 -d "$test_dir" \
    "$repo_dir/android/app/src/main/java/io/github/opencreatorcfw/happyscreen/PrinterConfig.java" \
    "$repo_dir/android/app/src/main/java/io/github/opencreatorcfw/happyscreen/PrinterConnectionCheck.java" \
    "$repo_dir/android/app/src/main/java/io/github/opencreatorcfw/happyscreen/PrinterAddress.java" \
    "$repo_dir/android/tests/PrinterConfigTest.java" \
    "$repo_dir/android/tests/PrinterConnectionCheckTest.java"
java -cp "$test_dir" io.github.opencreatorcfw.happyscreen.PrinterConfigTest "$repo_dir/happyscreen.cfg"
java -cp "$test_dir" io.github.opencreatorcfw.happyscreen.PrinterConnectionCheckTest
