#!/usr/bin/env bash
# Makes sure this tree has config/dragonslayer.json and config/models.json,
# your settings and your model registry (neither is tracked by git nor in a
# source zip). A missing one is written from its example; nothing is
# overwritten.
#   bash scripts/ensure-config.sh             fill in what is missing
#   bash scripts/ensure-config.sh --from DIR  copy what is missing from another dense-dragonslayer tree
set -eu
HERE="$(cd "$(dirname "$0")/.." && pwd)"
CFG="$HERE/config/dragonslayer.json"
MODELS="$HERE/config/models.json"
if [ "${1:-}" = "--from" ]; then
  FROM="$(cd "${2:?--from needs a dense-dragonslayer tree}" && pwd)"
  for name in dragonslayer.json models.json; do
    if [ -f "$FROM/config/$name" ] && [ ! -f "$HERE/config/$name" ]; then
      cp "$FROM/config/$name" "$HERE/config/$name"
      echo "ensure-config: copied config/$name from $FROM"
    fi
  done
fi
if [ ! -f "$CFG" ]; then
  cp "$HERE/config/dragonslayer.example.json" "$CFG"
  echo "ensure-config: wrote config/dragonslayer.json from the example."
  echo "  Open the canvas (bash scripts/start-canvas.sh) and fill in the Setup plate (press S): your GitHub handle, the noreply address, the fork and the clone."
fi
if [ ! -f "$MODELS" ]; then
  cp "$HERE/config/models.example.json" "$MODELS"
  echo "ensure-config: wrote config/models.json from the example."
fi
