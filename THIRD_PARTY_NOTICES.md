# Licenses and third-party components

## dense-dragonslayer

dense-dragonslayer's own code and documentation are released under the
MIT License (`LICENSE`): the worker (`python/`), the canvas (`src/app/`,
`src/view/`), the tests, the scripts and the documentation. The view
layer in `src/view/` is the author's "dense plates" canvas, shared with
the author's other projects and under the same license here.

The components below are not covered by that license. Each keeps its own
terms.

## Bundled third-party components

- **cJSON** (`third_party/cjson/`): MIT License, copyright Dave Gamble and
  cJSON contributors. The notice is in `third_party/cjson/LICENSE` and in
  the source files.
- **Liberation Serif and Liberation Mono** (embedded in
  `src/view/view_font_data.h`, used by the canvas only): ASCII subsets,
  renamed "Dense Plate Serif" and "Dense Plate Mono" because "Liberation"
  is a reserved font name. SIL Open Font License 1.1; the license and the
  copyright notice are in `third_party/fonts/OFL.txt`.

## libdense

libdense is a separate project under its own license, the Dense Community
Source License 1.0. Its source is not included here; the worker loads
`libdense_sched.so` when one is installed or configured (`sched.library`,
`LIBDENSE_SCHED`, `LIBDENSE_SRC`) and runs without it otherwise. `python/dragonslayer/sched.py` mirrors the
public header `dense_sched.h` of libdense 0.4.9.8 in ctypes declarations.

## pequalnp-proofs

The fork of `open-goat/pequalnp-proofs` is the operator's checkout, under
that project's license (Apache License 2.0). The worker reads it, runs its
`lake` project and its checker, and commits one file to a branch of the
operator's fork on the operator's command. Nothing of it is included here.

## Browsers

Chromium, Xephyr (X.Org) and Lightpanda (AGPL-3.0) are programs the
worker starts from the host when configured; none is included here. The
DevTools protocol client in `python/dragonslayer/cdp.py` is this
project's own code.

## Programs the worker runs

The worker runs `lake`, `lean` (through elan), `git`, `gh`, `unshare`,
`python3`, optionally `node`, `nvidia-smi` and `notify-send` from the
host, and talks to Ollama and the configured HTTPS endpoints. The canvas
links SDL3 and FreeType from the host. None of them is included here.
