# Repository instructions

HappyScreen, based on Pellcorp/GrumpyScreen: the printer's touchscreen, in C++ in `src/`.

## Clarifying requests

- Check requested constraints against known technical limits and existing valid
  use cases before implementing them. If a request appears to rest on a mistaken
  assumption or would unnecessarily exclude valid inputs, explain the issue,
  recommend a correction, and ask whether the restriction is intentional before
  making the affected change.
- For example, if asked to limit ports to four digits, point out that valid
  ports extend to 65535 and ask whether to allow five digits instead.
- Keep questions focused on meaningful correctness or compatibility concerns;
  use judgment for routine implementation choices. Once the user confirms an
  intentional restriction, honor it without repeatedly asking.

## Coding style

- Use braces for every C/C++ `if`, `else`, `for`, `while` and `do`
  body, even a single statement. Every `else if` branch body needs braces too.
- Conventional `} else if (condition) { ... }` chains are allowed. This does
  not permit `else if (condition) statement;`.
- Match nearby indentation and keep unrelated formatting out of a change.

## Quality checks

Run the braces check before finishing changes to `src/`.
From the repository root, set up a virtual environment (or reuse an existing
one with `tools/requirements-braces.txt` installed):

```sh
python3 -m venv /tmp/grumpyscreen-braces
/tmp/grumpyscreen-braces/bin/pip install -r tools/requirements-braces.txt
/tmp/grumpyscreen-braces/bin/python tools/check_braces.py
```

When changing the checker or its dependencies, also run:

```sh
/tmp/grumpyscreen-braces/bin/python -m unittest discover -s tools -p 'test_check_braces.py'
```

Run relevant existing tests for behavior changes. The native C++ suite is
`make GUPPY_SDL=true BUILD_DIR=build/sdl test`. Report which checks ran and any
checks that could not run, with the reason.
