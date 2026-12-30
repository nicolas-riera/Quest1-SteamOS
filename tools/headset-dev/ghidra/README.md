# Ghidra scripts for the SyncBoss MCU firmware (Touch Plus pairing RE)

Headless Ghidra scripts used to reverse-engineer the SyncBoss nRF52832 firmware for the Touch Plus
pairing work (docs/controllers-native.md §10, issue #78). The firmware is Meta's and is **not** in the
repository: get it from the headset (`/vendor/firmware/syncboss.bin`) or a public OTA, keep it out of
the repo, and analyse it locally.

- **Q1Dump.java** — dumps every function (entry, size, name) and, for a set of keyword strings
  (`pulsar_dm`, `pair`, `whitelist`, `ecdh`, `crypto`, …), the code that references each. The firmware
  uses token-based logging (format strings are reached through descriptor structs, not a direct code
  reference), so the script also does a two-hop little-endian pointer search (string → descriptor →
  code) to find the logging/asserting functions.
- **Q1Decomp.java** — decompiles the functions containing a comma-separated list of addresses
  (`argv[0]`) to `argv[1]`, and lists each function's callees so the call chain can be followed.
- **Q1Xref.java** — the reverse of the callee list: for a comma-separated list of addresses (`argv[0]`),
  writes to `argv[1]` every reference *to* each address (callers of a function, code that reads a global),
  with the containing function. Used to walk up a call chain, e.g. to find which function registers a set
  of handlers.
- **Q1Force.java** — for code Ghidra left unanalyzed because it is reached only through a function pointer
  (common in the HSM-driven controller firmware): for each address in `argv[0]` it removes any stray
  tail-functions in range, force-disassembles Thumb, creates a function there and decompiles it to
  `argv[1]`. Pair it with `findfn.py`, which finds the real function start to pass here.
- **findfn.py** (capstone) — finds the enclosing Thumb function's start for a target address by scanning
  backward for a `push {…,lr}` prologue and rejecting any candidate that returns before the target. Set
  `FWBIN` to the image and `FWBASE` to its load address (`0x14000` for the Touch Plus `elk-app.bin`, `0`
  for the Quest 1 `syncboss.bin`). The firmware is Meta's — supply your own copy, keep it out of the repo.
- **ctx.py** (no deps) — dumps bytes, resolves a 32-bit data cross-reference (`xref <value>`) or reads a
  string (`str <vaddr>`) in the raw image, to check a literal pool or pointer by hand. Same `FWBIN`/`FWBASE`.

The workflow for a function pointer target: `Q1Xref.java` or a string search finds the reference site →
`findfn.py <site>` finds the function start → `Q1Force.java <start>` force-decompiles it.

## Running (Ghidra 12.2 needs JDK 25)

```sh
GHIDRA=/path/to/ghidra_12.2_PUBLIC
export JAVA_HOME=/path/to/jdk-25      # 12.2 requires JDK 25 (application.java.min=25)
# import + auto-analyse once (Cortex-M, raw binary at flash base 0x0):
"$GHIDRA/support/analyzeHeadless" ./proj q1 -import syncboss.bin \
    -processor ARM:LE:32:Cortex -loader BinaryLoader -loader-baseAddr 0x0 \
    -scriptPath . -postScript Q1Dump.java ./dump.txt
# then re-run scripts on the saved project without re-analysing:
"$GHIDRA/support/analyzeHeadless" ./proj q1 -process syncboss.bin -noanalysis \
    -scriptPath . -postScript Q1Decomp.java "0x10f44,0x12b50,0xeb1c" ./decomp.txt
```

The load base is 0x0: the on-device SWD flash read matched `syncboss.bin` byte for byte, and the
vector table at 0 holds valid Thumb handlers.
