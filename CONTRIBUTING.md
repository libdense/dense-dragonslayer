# Contributing

Issues and pull requests are welcome. A change is easiest to take when it
is small, says what it fixes or adds, and comes with a test.

## Building and testing

```sh
make                 # the canvas: build/bin/dense-dragonslayer (needs SDL3, FreeType, pkg-config)
make test            # the worker's tests, the canvas's command and snapshot tests, and the canvas build
make check-ascii     # every source and doc file is plain ASCII
python3 -m pyflakes python/dragonslayer/*.py scripts/*.py tests/*.py
```

The worker's tests need no desk, no model, no Lean and no browser: they
run a fake desk, fake models, a fake Lean and a fake DevTools server, with
the real sandbox and real git. They do need unprivileged user namespaces
(README.md, "User namespaces").

A sanitizer build of the canvas:

```sh
make BUILD=build-asan OPT="-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer" LDFLAGS="-fsanitize=address,undefined"
```

## Rules of the code

- ASCII only, everywhere: code, comments, docs, JSON.
- The worker is Python 3.10+ with the standard library only. The canvas
  is C11 and builds with `-Werror` under the warnings in the Makefile.
- A setting gets a default in `python/dragonslayer/config.py`; unknown
  keys are refused. A setting new users need goes into
  `config.SETUP_FIELDS` too, and the Setup plate shows it without canvas
  code.
- The snapshot is the interface between the worker and the canvas
  (docs/PROTOCOL.md). Add fields rather than renaming them; the canvas
  tolerates missing fields.
- The worker never pushes on its own (except with `publish.auto_push`),
  never opens a pull request, and never tells the desk a step is
  submitted. Keep it that way.
- API keys come only from environment variables named in `api_key_env`.
- The precheck in `python/dragonslayer/lean.py` mirrors the project's
  rules (https://pequalnp.com/join.txt and the project's CONTRIBUTING.md).
  Change it only to follow a change there, and say which.

## Screenshots

The README's screenshots come from a demo state:

```sh
make && python3 -I scripts/screenshots.py
```

## License

By contributing you agree that your contribution is released under the
project's MIT License (LICENSE).
