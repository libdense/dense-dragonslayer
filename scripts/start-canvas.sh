#!/usr/bin/env bash
# Opens the canvas on the worker's state directory (from config/dragonslayer.json).
#   bash scripts/start-canvas.sh [--view step|overview|...] [--font large] [--fullscreen]
set -eu
HERE="$(cd "$(dirname "$0")/.." && pwd)"
cd "$HERE"
[ -x build/bin/dense-dragonslayer ] || make
bash "$HERE/scripts/ensure-config.sh"
exec build/bin/dense-dragonslayer --config config/dragonslayer.json "$@"
