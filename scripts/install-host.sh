#!/usr/bin/env bash
# dense-dragonslayer: check (and optionally prepare) a Debian-family host
# (Debian, Ubuntu, Devuan and their derivatives) for the worker and the canvas.
#
#   bash scripts/install-host.sh            check everything and say what is missing
#   bash scripts/install-host.sh --apply    install what it can (apt needs sudo; elan runs as you)
#
# Idempotent: every step checks before it acts. Nothing here starts the worker,
# takes a step, forks, clones or sends anything to the desk: the Setup plate in
# the canvas does the GitHub side (fork, clone, Mathlib cache) on your click.
# On another distribution, install the same programs by hand (README.md).
set -u
[ -d "$HOME/.elan/bin" ] && case ":$PATH:" in *":$HOME/.elan/bin:"*) ;; *) PATH="$HOME/.elan/bin:$PATH"; export PATH;; esac
APPLY=0
[ "${1:-}" = "--apply" ] && APPLY=1
HERE="$(cd "$(dirname "$0")/.." && pwd)"
CFG="$HERE/config/dragonslayer.json"
[ -f "$CFG" ] || CFG="$HERE/config/dragonslayer.example.json"
# the handle and the clone from the config (the Setup plate writes them)
read -r HANDLE REPO OLLAMA < <(python3 - "$CFG" <<'PY'
import json, os, sys
cfg = json.load(open(sys.argv[1]))
repo = os.path.expanduser(cfg.get("repo") or "~/pequalnp-proofs")
url = (cfg.get("ollama") or {}).get("base_url") or "http://127.0.0.1:11434"
print(cfg.get("handle") or "-", repo, url.rstrip("/"))
PY
)
missing=0
ok() { printf '  ok      %s\n' "$1"; }
no() { printf '  MISSING %s\n' "$1"; missing=$((missing + 1)); }
note() { printf '  note    %s\n' "$1"; }

echo "== packages"
if ! command -v dpkg >/dev/null 2>&1; then
  note "no dpkg: not a Debian-family host; check the programs below by hand"
else
  for p in build-essential pkg-config git curl python3 libfreetype-dev tmux util-linux; do
    if dpkg -s "$p" >/dev/null 2>&1; then ok "$p"; else no "$p (apt install $p)"; fi
  done
  if [ "$APPLY" = 1 ]; then
    sudo apt-get install -y build-essential pkg-config git curl python3 libfreetype-dev tmux util-linux libnotify-bin || true
  fi
fi
if pkg-config --exists sdl3 2>/dev/null; then ok "SDL3 $(pkg-config --modversion sdl3)"; else
  no "SDL3 development files (libsdl3-dev where the distribution has it; otherwise build SDL3 3.2 or later and set PKG_CONFIG_PATH)"
  if [ "$APPLY" = 1 ] && command -v apt-get >/dev/null 2>&1; then sudo apt-get install -y libsdl3-dev || true; fi
fi
if command -v gh >/dev/null 2>&1; then ok "gh $(gh --version | head -1 | awk '{print $3}')"; else no "gh, the GitHub CLI (https://cli.github.com)"; fi
if command -v node >/dev/null 2>&1; then ok "node $(node --version) (the project's checker runs locally)"; else note "node is absent: the project's checker is skipped locally; the local Lean check and the verifiers still gate"; fi
if command -v notify-send >/dev/null 2>&1; then ok "notify-send"; else note "notify-send absent (libnotify-bin): alerts show in the canvas and the log only"; fi

echo "== containment"
if unshare -r -n true 2>/dev/null; then ok "user and network namespaces (unshare -r -n): sandboxed runs have no network"; else
  no "unshare -r -n refused: sandboxed runs would have the host network (on Ubuntu 24.04 and later see README.md, 'User namespaces')"
fi
if unshare -r -n -m true 2>/dev/null; then ok "mount namespaces (unshare -r -m): the home is read-only inside sandboxed runs"; else no "unshare -r -m refused: the read-only home layer is off"; fi
(cd "$HERE" && python3 - <<'PY'
import sys
sys.path.insert(0, "python")
from dragonslayer.sandbox import landlock_abi
abi = landlock_abi()
if not abi:
    print("  MISSING Landlock (kernel 5.13+ with CONFIG_SECURITY_LANDLOCK); the sandbox would only have rlimits and the read-only home")
elif abi < 3:
    print("  ok      Landlock ABI %d (truncate is covered by the read-only home layer, not by Landlock, before ABI 3)" % abi)
else:
    print("  ok      Landlock ABI %d" % abi)
PY
)

echo "== GitHub"
if command -v gh >/dev/null 2>&1; then
  login="$(gh api user --jq .login 2>/dev/null)" || login=""
  case "$login" in *[!A-Za-z0-9-]*) login="";; esac
  if [ -z "$login" ]; then no "gh is not signed in (gh auth login, then gh auth setup-git so git push uses it)"
  elif [ "$HANDLE" = "-" ]; then ok "gh signed in as $login (the Setup plate can fill in the handle and the noreply address from it)"
  elif [ "$login" = "$HANDLE" ]; then ok "gh signed in as $HANDLE"
  else no "gh is signed in as $login, the config's handle is $HANDLE"; fi
fi

echo "== Lean"
if command -v elan >/dev/null 2>&1; then ok "elan $(elan --version 2>/dev/null | head -1)"; else
  no "elan (curl https://raw.githubusercontent.com/leanprover/elan/master/elan-init.sh -sSf | sh -s -- -y)"
  if [ "$APPLY" = 1 ]; then curl https://raw.githubusercontent.com/leanprover/elan/master/elan-init.sh -sSf | sh -s -- -y; fi
fi
if [ -d "$REPO/.git" ]; then
  ok "project clone $REPO"
  if [ -d "$REPO/lean/.lake/packages/mathlib/.lake/build" ]; then ok "Mathlib cache present"; else note "no Mathlib cache yet (the Setup plate fetches it; about 6 GB)"; fi
else
  note "no project clone at $REPO yet (the Setup plate forks and clones it)"
fi

echo "== models (Ollama)"
if curl -fsS --max-time 5 "$OLLAMA/api/tags" >/dev/null 2>&1; then
  ok "ollama answers on $OLLAMA"
  MODELS="$HERE/config/models.json"
  [ -f "$MODELS" ] || MODELS="$HERE/config/models.example.json"
  tags="$(curl -fsS --max-time 5 "$OLLAMA/api/tags")"
  while IFS= read -r m; do
    [ -n "$m" ] || continue
    if printf '%s' "$tags" | grep -q "\"$m\""; then ok "$m pulled"; else no "$m is not pulled (ollama pull $m, or pick other models on the Agents plate)"; fi
  done < <(python3 - "$MODELS" <<'PY'
import json, sys
for m in json.load(open(sys.argv[1])).get("models", []):
    if m.get("provider") == "ollama" and m.get("enabled", True):
        print(m.get("model", ""))
PY
)
else
  no "ollama is not answering on $OLLAMA (https://ollama.com; then ollama serve)"
fi

echo "== libdense_sched (optional; the Python scheduler is used without it)"
if (cd "$HERE/python" && python3 -c "import sys; from dragonslayer import sched; p = sched.find_library(); print(p); sys.exit(0 if p else 1)") >/dev/null 2>&1; then
  ok "libdense_sched found"
else
  note "no libdense_sched.so (optional: set LIBDENSE_SCHED or sched.library to use it)"
fi

echo "== dragonslayer"
bash "$HERE/scripts/ensure-config.sh"
(cd "$HERE" && python3 -I tests/test_daemon.py >/dev/null 2>&1) && ok "the worker's tests pass" || no "the worker's tests fail: python3 -I tests/test_daemon.py"
if [ -x "$HERE/build/bin/dense-dragonslayer" ]; then ok "the canvas is built"; else note "build the canvas: make (needs SDL3 and FreeType)"; fi

echo
if [ "$missing" = 0 ]; then echo "everything checked is in place. Next: bash scripts/start-worker.sh, then bash scripts/start-canvas.sh and the Setup plate."
else echo "$missing items missing (see above). Rerun with --apply to install what the script can."; fi
