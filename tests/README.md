# Unit tests

`python3 -m pytest` from the repository root (needs `pip install pytest`; gcc and g++ for the native tests). They run
on any Linux PC and on GitHub Actions (`.github/workflows/tests.yml`), never on the headset: they check the logic of
a change, not its effect on the device, so they come in addition to the measurement on the headset that AGENTS.md
section 6 asks for, never instead of it.

- **Every new feature or fix comes with a test** in `tests/test_<area>.py` that fails without the change and passes
  with it. Say in the commit what the test covers and what only the headset can check.
- **Existing unit tests next to their code** (`installer/test_*.py`, stdlib `unittest`) are collected too: the one
  command runs them all. **Native tests** (`src/.../test_*.cpp`, exit 0 when everything passes) are built and run by
  `tests/test_native.py`: add one line to its table.
- **Python** (installer, tools): import the module from its folder (`conftest.py` puts `installer/` on the path) and
  test its functions; fake the device's files in `tmp_path` (sysfs, `/proc`) rather than reading the real ones.
- **Native code** (driver, layer, shim, Monado patch): the `build_native` fixture builds a small program with the
  host's compiler from source text the test makes. Take the functions under test from the repository's own file (cut
  out by markers in the test) so that the code tested is the code shipped, with minimal stand-ins for the SDK types
  around them. The test is skipped when the compiler is missing.
- **Shell scripts**: at least `sh -n`, and a short run with a time limit when the script can run off the headset.
- No headset, adb, fastboot, network or personal data in a test.

## Portability

The suite is meant to run on anything: Linux, macOS and Windows (the CI matrix in `.github/workflows/tests.yml`),
Python 3.9 and later. A test never fails for what the PC lacks; it is skipped, and `pytest -rs` says why:

- no C or C++ compiler (`g++`/`c++`/`clang++`): the native tests;
- no `fcntl` (Windows): the installer agent's tests; no POSIX `sh`, `timeout`, `tail`, `grep`, `cut`, `date`: the
  shell script tests (macOS has no `timeout` unless coreutils is installed);
- no `SEEK_DATA`, or a filesystem that keeps no holes: only what depends on the sparse file's holes.

Write new tests the same way: read and write files as UTF-8, build paths with `pathlib`, no fixed `/tmp` or absolute
paths, no fixed sleeps (wait for the condition, with a time limit), no test that depends on another's order.
