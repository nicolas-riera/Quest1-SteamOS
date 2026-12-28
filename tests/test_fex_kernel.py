"""The test kernel of issue #69: ID register reads, MAP_FIXED_NOREPLACE and the openat2 subset.
A release has none of these (docs/games-scouting.md). The Kryo itself is the headset's."""
import os
import re


def test_a_release_kernel_has_nothing_of_fex(root):
    build = open(os.path.join(root, "tools", "build-boot.sh"), encoding="utf-8").read()
    block = re.search(r"\n\tif \[ -n \"\$\{Q1_FEX:-\}\" \]; then\n(.*?)\n\tfi\n", build, re.S)
    assert block, "build-boot.sh has no Q1_FEX block"
    body = block.group(1)
    assert "cpuid_emul.c" in body and "cpuid-emul.patch" in body and "mmap-fixed-noreplace.patch" in body
    assert "openat2.patch" in body
    rest = re.sub(r"(?m)^\s*#.*$", "", build.replace(block.group(0), ""))
    assert "cpuid_emul.c" not in rest and "cpuid-emul.patch" not in rest
    assert "mmap-fixed-noreplace.patch" not in rest
    assert "openat2.patch" not in rest
    for folder in (".github", os.path.join("tools", "ci"), "installer"):
        for d, _, files in os.walk(os.path.join(root, folder)):
            for f in files:
                with open(os.path.join(d, f), encoding="utf-8", errors="replace") as h:
                    assert "Q1_FEX" not in h.read(), f


def test_id_register_reads_hide_the_emulated_atomics(root):
    text = open(os.path.join(root, "kernel", "cpuid_emul.c"), encoding="utf-8").read()
    assert "ID_AA64ISAR0_ATOMICS_SHIFT" in text
    assert re.search(r"SYS_ID_AA64ISAR0_EL1:.*?ATOMICS_SHIFT", text, re.S)
    patch = open(os.path.join(root, "kernel", "cpuid-emul.patch"), encoding="utf-8").read()
    added = [l for l in patch.splitlines() if l.startswith("+")]
    assert any("HWCAP_CPUID" in l for l in added)
    assert any("cpuid_emul.o" in l for l in added)
    # below Armv8.4 such a read is an undefined instruction. Taken as a trapped system register it stayed a SIGILL, and glibc
    # makes one in each program once HWCAP_CPUID is there: not even init started (QEMU, 2026-12-26; tools/vm/fexcheck.c)
    assert "register_undef_hook(&mrs_hook)" in text and "0xd5380000" in text
    assert not any("traps.c" in l for l in patch.splitlines())


def test_openat2_only_implements_resolve_in_root(root):
    patch = open(os.path.join(root, "kernel", "openat2.patch"), encoding="utf-8").read()
    assert "RESOLVE_IN_ROOT" in patch
    assert "do_file_open_root" in patch
    assert "__NR_openat2 437" in patch
    assert "RESOLVE_BENEATH" not in patch.split("+++ b/fs/open.c", 1)[1]
    # Other resolve bits must fail: glibc and systemd probe the syscall.
    assert "khow.resolve & ~(u64)RESOLVE_IN_ROOT" in patch
    assert "khow.flags & ~(u64)VALID_OPEN_FLAGS" in patch
    assert "khow.mode & ~07777ULL" in patch
    assert "O_CREAT | __O_TMPFILE" in patch
    assert "-EINVAL" in patch
    # FEX's RootFS fd is O_PATH; fdget() rejects FMODE_PATH and returns EBADF.
    assert "fdget_raw(dfd)" in patch
    assert "fdf = fdget(dfd)" not in patch


def test_hostcflags_stay_off_unless_the_caller_sets_them(root):
    build = open(os.path.join(root, "tools", "build-boot.sh"), encoding="utf-8").read()
    assert "HOSTCFLAGS_Q1=" not in build
    assert '${HOSTCFLAGS:+HOSTCFLAGS="$HOSTCFLAGS"}' in build
    assert "OPENSSL_ENGINE_STUBS" in build


def test_map_fixed_noreplace_fails_when_the_range_is_taken(root):
    patch = open(os.path.join(root, "kernel", "mmap-fixed-noreplace.patch"), encoding="utf-8").read()
    added = [l for l in patch.splitlines() if l.startswith("+")]
    assert any("MAP_FIXED_NOREPLACE" in l and "0x100000" in l for l in added)
    assert any("find_vma_intersection" in l for l in added)
    assert any("-EEXIST" in l for l in added)


def _hunk_counts_match(patch):
    """A hunk header whose counts are wrong is a corrupt patch: git apply then refuses the file."""
    lines = patch.splitlines()
    i = 0
    hunks = 0
    while i < len(lines):
        m = re.match(r"@@ -(\d+)(?:,(\d+))? \+(\d+)(?:,(\d+))? @@", lines[i])
        if not m:
            i += 1
            continue
        old_want = int(m.group(2) or "1")
        new_want = int(m.group(4) or "1")
        i += 1
        old = new = 0
        while i < len(lines) and not lines[i].startswith("@@") and not lines[i].startswith("diff "):
            line = lines[i]
            if line.startswith("\\"):
                pass
            elif line.startswith("+"):
                new += 1
            elif line.startswith("-"):
                old += 1
            else:
                old += 1
                new += 1
            i += 1
        assert (old, new) == (old_want, new_want), (m.group(0), old, new)
        hunks += 1
    assert hunks


def test_the_kernel_patches_are_well_formed(root):
    for name in ("cpuid-emul.patch", "mmap-fixed-noreplace.patch", "openat2.patch"):
        _hunk_counts_match(open(os.path.join(root, "kernel", name), encoding="utf-8").read())


def _sides(patch):
    """{file: ([the lines before, a list a hunk], [the lines after])}"""
    out, name = {}, None
    for line in patch.split("\n"):
        if line.startswith("+++ b/"):
            name = line[6:]
            out[name] = ([], [])
        elif line.startswith("diff --git"):
            name = None
        elif line.startswith("@@") and name:
            out[name][0].append([])
            out[name][1].append([])
        elif name and out[name][0] and line[:1] in (" ", "-", "+") and not line.startswith("--- "):
            if line[0] != "+":
                out[name][0][-1].append(line[1:])
            if line[0] != "-":
                out[name][1][-1].append(line[1:])
    return out


def _stale(first, then):
    """The places where `then` takes two lines for neighbours that `first`, applied before it, has put a line between."""
    bad = []
    a, b = _sides(first), _sides(then)
    for name in a.keys() & b.keys():
        for old, new in zip(*a[name]):
            were = set(zip(old, old[1:])) - set(zip(new, new[1:]))
            were = {p for p in were if all(line in new and line.strip() for line in p)}
            bad += [(name, p) for hunk in b[name][0] for p in zip(hunk, hunk[1:]) if p in were]
    return bad


def test_a_kernel_patch_knows_what_those_before_it_put_between_its_lines(root):
    # 2026-12-28: a32-run.patch added a line to a Makefile just where cpuid-emul.patch, applied after it, had its context. Every release's build
    # was right, and the test kernel for PC games (Q1_FEX=1), which nobody builds on GitHub, no longer applied
    script = open(os.path.join(root, "tools", "build-boot.sh"), encoding="utf-8").read()
    names = re.findall(r'git -C kernel apply "\$P/kernel/([\w-]+\.patch)"', script)
    assert "a32-run.patch" in names and names.index("cpuid-emul.patch") > names.index("a32-run.patch")
    text = {n: open(os.path.join(root, "kernel", n), encoding="utf-8").read() for n in names}
    for i, first in enumerate(names):
        for then in names[i + 1:]:
            assert not _stale(text[first], text[then]), (first, then)
