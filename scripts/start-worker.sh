#!/usr/bin/env bash
# Starts (or attaches to) the worker in a tmux session named dragonslayer.
#   bash scripts/start-worker.sh            attach, starting the worker when the session is new
#   bash scripts/start-worker.sh --stop     stop the worker (sends quit through the command queue, then ends the session)
# Detach with Ctrl+b then d. The worker keeps running when the terminal closes.
set -eu
[ -d "$HOME/.elan/bin" ] && case ":$PATH:" in *":$HOME/.elan/bin:"*) ;; *) PATH="$HOME/.elan/bin:$PATH"; export PATH;; esac
HERE="$(cd "$(dirname "$0")/.." && pwd)"
cd "$HERE"
if [ "${1:-}" = "--stop" ]; then
  (cd python && python3 -m dragonslayer cmd quit --config "$HERE/config/dragonslayer.json") || true
  sleep 3
  tmux kill-session -t dragonslayer 2>/dev/null || true
  echo "stopped"
  exit 0
fi
bash "$HERE/scripts/ensure-config.sh"
export PYTHONPATH="$HERE/python"
exec tmux new-session -A -s dragonslayer "export PATH='$PATH'; cd '$HERE/python' && python3 -m dragonslayer run --config '$HERE/config/dragonslayer.json'; echo 'worker ended; press Enter'; read -r _"
