"""kernel/sec-*.patch (issue #179, docs/kernel-security.md): published kernel fixes. The build applies each of them, each names
the published commits it holds, and the protocols that nothing uses stay off in kernel/steamos.config."""
import re
from pathlib import Path

from conftest import ROOT

KERNEL = Path(ROOT) / "kernel"
PATCHES = sorted(KERNEL.glob("sec-*.patch"))
BUILD = (Path(ROOT) / "tools/build-boot.sh").read_text(encoding="utf-8")
DOC = (Path(ROOT) / "docs/kernel-security.md").read_text(encoding="utf-8")


def header(patch):
    return patch.read_text(encoding="utf-8").split("\ndiff --git", 1)[0]


def test_the_kernel_is_built_with_each_of_them():
    names = re.search(r"\n\tfor s in ([a-z0-9 \\\n\t-]+); do\n\t\tgit -C kernel apply \"\$P/kernel/sec-\$s\.patch\"\n\tdone\n", BUILD)[1]
    names = names.replace("\\", " ").split()
    assert sorted("sec-%s.patch" % n for n in names) == [p.name for p in PATCHES]
    assert len(names) == len(set(names))


def test_each_names_the_published_commits_it_holds():
    for p in PATCHES:
        h = header(p)
        assert "Published fix" in h, p.name
        # the table: a line per commit, "  <upstream or vendor id> <backport id or -> <CVE or -> ..."
        rows = re.findall(r"^  ([0-9a-f]{12}|-) +([0-9a-f]{9,12}|-) ", h, re.M)
        assert rows and all(a != "-" or b != "-" for a, b in rows), p.name
        assert "@" not in h, p.name  # authors by name: the commits have the rest
        assert p.name in DOC, p.name


def test_two_patches_do_not_touch_the_same_file():
    """So that one can be left out alone (CIP's per-area files after 4.4.302 excepted: they apply in order)."""
    seen = {}
    for p in [p for p in PATCHES if not p.name.startswith("sec-cip-")]:
        for f in re.findall(r"^\+\+\+ b/(\S+)", p.read_text(encoding="utf-8"), re.M):
            assert f not in seen, "%s: %s and %s" % (f, seen.get(f), p.name)
            seen[f] = p.name


def test_the_unused_protocols_are_off():
    config = (KERNEL / "steamos.config").read_text(encoding="utf-8").splitlines()
    for off in ("BT_HS", "L2TP", "NET_KEY", "PPPOLAC", "PPPOPNS"):
        assert "# CONFIG_%s is not set" % off in config
        assert "CONFIG_%s=y" % off not in config
    assert "CONFIG_BPF_UNPRIV_DEFAULT_OFF=y" in config
    # what Steam, bubblewrap, FEX and the containers need stays on
    for on in ("USER_NS", "BPF_SYSCALL", "CHECKPOINT_RESTORE", "BINFMT_MISC"):
        assert "CONFIG_%s=y" % on in config


def test_linux_4_4_302_comes_from_the_published_incrementals():
    """kernel/stable-4.4.302.sha256: kernel.org's 97 incremental patches, in order and pinned; the build checks each, applies
    them before our patches, then the resolution patch."""
    rows = [ln.split() for ln in (KERNEL / "stable-4.4.302.sha256").read_text(encoding="utf-8").splitlines()]
    assert [r[1] for r in rows] == ["patch-4.4.%d-%d.xz" % (i, i + 1) for i in range(205, 302)]
    assert all(re.fullmatch(r"[0-9a-f]{64}", r[0]) for r in rows)
    assert "https://cdn.kernel.org/pub/linux/kernel/v4.x/incr" in BUILD
    assert 'sha256sum -c --status || { echo "stable/$f: not the published file"; exit 1; }' in BUILD
    order = [BUILD.index(s) for s in ('"$P/kernel/stable-4.4.302.sha256"', '"$P/kernel/stable-4.4.302-resolution.patch"',
                                      '"$P/kernel/quest1-kernel.patch"')]
    assert order == sorted(order)
    assert "futex-pi-livelock" not in BUILD  # 4.4.302 holds it
    assert "stable-4.4.302-resolution.patch" in DOC


def test_no_sleep_in_a_notification_with_interrupts_off():
    """Meta's kernfs_notify() looked the inode up at once wherever it was called from, and slept under cgroup_file_notify()'s spinlock when memory was
    short: the headset froze and started again (2026-12-27). tools/vm/notify.sh does it in a virtual machine."""
    build = open("%s/tools/build-boot.sh" % ROOT, encoding="utf-8").read()
    assert build.index('apply "$P/kernel/sec-$s.patch"') < build.index('apply "$P/kernel/kernfs-notify-atomic.patch"')
    patch = open("%s/kernel/kernfs-notify-atomic.patch" % ROOT, encoding="utf-8").read()
    assert "\n-\tif (!in_interrupt() && mutex_trylock(&kernfs_mutex)) {" in patch
    assert "\n+\tif (!in_atomic() && !irqs_disabled() && mutex_trylock(&kernfs_mutex)) {" in patch
    assert '"$HERE/notify.sh"' in open("%s/tools/vm/scenarios.sh" % ROOT, encoding="utf-8").read()


def test_a_message_that_was_not_sent_is_not_waited_for():
    """One allocation that failed, and the storage slept for good: the headset stood still until it was switched off (worn, 2026-12-27, issue #280)."""
    build = open("%s/tools/build-boot.sh" % ROOT, encoding="utf-8").read()
    assert 'apply "$P/kernel/rpm-no-memory.patch"' in build
    patch = open("%s/kernel/rpm-no-memory.patch" % ROOT, encoding="utf-8").read()
    assert "\n+\t\tif (ret != -EBUSY && ret != -ENOSPC && ret != -ENOMEM)\n+\t\t\tbreak;" in patch
    assert "\n+\tif (ret < 0) {" in patch and "\n-\twait_for_completion(&elem->ack);" in patch
    assert "\n+\tif (!wait_for_completion_timeout(&elem->ack, HZ / 10)) {" in patch
    assert "q1_fail" not in patch  # the failures made on purpose stay out


def test_a_buffer_of_the_gpu_waits_for_memory():
    """A small buffer was refused when the atomic reserve was empty for an instant: Qualcomm's Vulkan driver writes to what it did not get, and SteamVR
    is gone (2026-12-28, issue #292). Nothing of the GPU's own notes is allocated under its lock any more, and each kind of mapping tries again."""
    build = open("%s/tools/build-boot.sh" % ROOT, encoding="utf-8").read()
    assert build.index('apply "$P/kernel/sec-$s.patch"') < build.index('apply "$P/kernel/kgsl-addr-sleep.patch"')
    patch = open("%s/kernel/kgsl-addr-sleep.patch" % ROOT, encoding="utf-8").read()
    assert patch.count("\n+\tnew = kmem_cache_alloc(addr_entry_cache, GFP_KERNEL);") == 2 and patch.count("\n+\t\tkmem_cache_free(addr_entry_cache, new);") == 2
    assert "\n-\t\tkmem_cache_alloc(addr_entry_cache, GFP_ATOMIC);" in patch
    assert open("%s/kernel/kgsl-map-retry.patch" % ROOT, encoding="utf-8").read().count("\n+\t\tgoto retry;") == 2


def test_no_memory_is_kept_for_protected_video():
    """156 MB that only new anonymous pages could use stood empty while the headset ran out of memory (2026-12-27, issue #211)."""
    build = open("%s/tools/build-boot.sh" % ROOT, encoding="utf-8").read()
    assert build.index('apply "$P/kernel/quest1-kernel.patch"') < build.index('apply "$P/kernel/cma-for-everyone.patch"')
    patch = open("%s/kernel/cma-for-everyone.patch" % ROOT, encoding="utf-8").read()
    assert "\n+\t\t/delete-node/ secure_region;" in patch and "\n+\t\t/delete-node/ qcom,ion-heap@10;" in patch
    assert "\n+\t\t\t\t\tGFP_HIGHUSER_MOVABLE | __GFP_CMA, vma, address);" in patch
