#!/usr/bin/env python3
"""Checks of a change (a pull request, or local commits) against the repository's rules (AGENTS.md sections 3 and 7).

    python3 tools/ci/pr_checks.py BASE [HEAD]      e.g. origin/main HEAD, before a push or a PR

Only what the change adds is looked at (files added or modified between the merge base of BASE and HEAD, and the
lines it adds), so old files do not fail a new change. Run by .github/workflows/pr-checks.yml on every pull request,
where its messages become annotations on the PR's files; the result is informative (main does not require it).

Errors (exit 1):
  - personal data in added lines: e-mail addresses (other than no-reply and example ones, and the authors' in the
    copyright lines of vendored code, a folder with a NOTICE.md), Steam IDs, MAC addresses, home folders with a user
    name in them (AGENTS.md section 3);
  - binaries: ELF files, libraries, archives, disk images (no Meta or Valve software, no build outputs);
  - CRLF line endings outside .bat/.cmd (they break the scripts on the headset);
  - shell scripts that do not parse (sh -n / bash -n), Python files that do not compile.
Warnings: private network addresses other than the USB network's (192.168.77.x), other binary files, shellcheck's
errors, pyflakes, a component (tests/components.py) changed without a unit test.
"""
import os
import re
import shutil
import subprocess
import sys
import tempfile

ERRORS = 0
GH = os.environ.get("GITHUB_ACTIONS") == "true"


def report(level, path, line, msg):
    global ERRORS
    if level == "error":
        ERRORS += 1
    if GH:
        loc = "file=%s" % path + (",line=%d" % line if line else "")
        print("::%s %s::%s" % (level, loc, msg))
    else:
        print("%s: %s%s: %s" % (level.upper(), path, ":%d" % line if line else "", msg))


def git(*args):
    return subprocess.run(["git"] + list(args), capture_output=True, check=True).stdout


# --- personal data, in added lines ------------------------------------------------------------------------------
EMAIL = re.compile(r"[A-Za-z0-9._%+-]+@([A-Za-z0-9-]+\.)+(com|org|net|io|fr|de|uk|eu|dev|app|co|me|info)\b")
EMAIL_OK = re.compile(r"(noreply|no-reply)@|@users\.noreply\.github\.com|@example\.(com|org|net)|git@github\.com")
# a licence notice's author line (Copyright ..., @author ...): kept as upstream wrote it in vendored code
NOTICE_LINE = re.compile(r"\bCopyright\b|@author\b", re.I)
STEAMID = re.compile(r"\b7656119\d{10}\b")
WEBHOOK = re.compile(r"/webhooks/\d{15,}/[\w-]{20,}")
MAC = re.compile(r"\b[0-9A-Fa-f]{2}(:[0-9A-Fa-f]{2}){5}\b")
MAC_OK = {"00:00:00:00:00:00", "ff:ff:ff:ff:ff:ff"}
HOME = re.compile(r"(/home/|/Users/|[A-Za-z]:[\\/]+Users[\\/]+)([A-Za-z0-9._-]+)")
HOME_OK = {"steamos", "root", "runner", "deck", "user", "username", "you", "me", "shared", "public", "default"}
PRIVATE_IP = re.compile(r"\b(10\.\d{1,3}\.\d{1,3}\.\d{1,3}|172\.(1[6-9]|2\d|3[01])\.\d{1,3}\.\d{1,3}|192\.168\.\d{1,3}\.\d{1,3})\b")


def vendored(path):
    """True for a file in a folder (or under one) that holds a NOTICE.md: code taken from another project, whose
    licence notices must stay as they are"""
    d = os.path.dirname(path)
    while d:
        if os.path.isfile(os.path.join(d, "NOTICE.md")):
            return True
        d = os.path.dirname(d)
    return False


def scan_added_lines(base, head):
    diff = git("diff", "-U0", "--no-color", "--diff-filter=AMR", base + "..." + head).decode("utf-8", "replace")
    path, lineno = None, 0
    for l in diff.splitlines():
        if l.startswith("+++ "):
            path = l[6:] if l.startswith("+++ b/") else None
            continue
        m = re.match(r"@@ -\S+ \+(\d+)", l)
        if m:
            lineno = int(m.group(1))
            continue
        if not path or not l.startswith("+"):
            continue
        text = l[1:]
        upstream_credit = NOTICE_LINE.search(text) and vendored(path)
        for m in EMAIL.finditer(text):
            if not EMAIL_OK.search(m.group(0)) and not upstream_credit:
                report("error", path, lineno, "an e-mail address (personal data, AGENTS.md section 3): %s" % m.group(0))
        if STEAMID.search(text):
            report("error", path, lineno, "a Steam ID (personal data, AGENTS.md section 3)")
        if WEBHOOK.search(text):
            report("error", path, lineno, "a webhook's address, which is its password: a secret of the repository (tools/ci/discord.py)")
        for m in MAC.finditer(text):
            if m.group(0).lower() not in MAC_OK:
                report("error", path, lineno, "a MAC or Bluetooth address (personal data, AGENTS.md section 3)")
        for m in HOME.finditer(text):
            name = m.group(2)
            if name.lower() not in HOME_OK and not name.startswith("$") and not name.startswith("<"):
                report("error", path, lineno, "a home folder with a user name in it: %s%s" % (m.group(1), name))
        for m in PRIVATE_IP.finditer(text):
            if not m.group(0).startswith("192.168.77."):
                report("warning", path, lineno, "a private network address (%s): someone's own network?" % m.group(0))
        lineno += 1


# --- files ---------------------------------------------------------------------------------------------------------
BINARY_EXT = (".so", ".a", ".o", ".ko", ".img", ".simg", ".apk", ".zip", ".zst", ".xz", ".gz", ".bz2", ".tar", ".7z",
              ".bin", ".exe", ".dll", ".dylib", ".jar", ".dex", ".odex", ".vdex", ".oat", ".core", ".ppm")


def check_file(path, data, tmp):
    low = path.lower()
    binary = b"\0" in data[:8192]
    if data[:4] == b"\x7fELF" or low.endswith(BINARY_EXT) or re.search(r"\.so\.\d", low):
        report("error", path, 0, "a binary or archive: no build outputs and no Meta or Valve files (AGENTS.md section 3)")
        return
    if binary:
        report("warning", path, 0, "a binary file: make sure it is ours to publish")
        return
    if b"\r\n" in data and not low.endswith((".bat", ".cmd")):
        line = data[: data.index(b"\r\n")].count(b"\n") + 1
        report("error", path, line, "CRLF line endings (LF only, except .bat/.cmd: AGENTS.md section 3)")
    first = data.split(b"\n", 1)[0]
    if low.endswith(".sh") or (first.startswith(b"#!") and re.search(rb"\b(ba|da)?sh\b", first) and b"python" not in first):
        sh = "bash" if b"bash" in first else "sh"
        r = subprocess.run([sh, "-n", tmp], capture_output=True, text=True)
        if r.returncode:
            report("error", path, 0, "%s -n: %s" % (sh, r.stderr.strip().replace("\n", " | ")[:400]))
        if shutil.which("shellcheck"):
            r = subprocess.run(["shellcheck", "-S", "error", "-f", "gcc", tmp], capture_output=True, text=True)
            for l in r.stdout.splitlines():
                m = re.match(r"[^:]+:(\d+):\d+: \w+: (.*)", l)
                if m:
                    report("warning", path, int(m.group(1)), "shellcheck: " + m.group(2))
    if low.endswith(".py") or (first.startswith(b"#!") and b"python" in first):
        try:
            compile(data.decode("utf-8"), path, "exec")
        except SyntaxError as e:
            report("error", path, e.lineno or 0, "Python syntax: %s" % e.msg)
        except UnicodeDecodeError:
            report("error", path, 0, "not UTF-8")
        else:
            r = subprocess.run([sys.executable, "-m", "pyflakes", tmp], capture_output=True, text=True)
            if r.returncode and "No module named pyflakes" not in r.stderr:
                src = data.decode("utf-8").splitlines()
                for l in r.stdout.splitlines():
                    m = re.match(r"[^:]+:(\d+):(?:\d+:)? (.*)", l)
                    # pyflakes ignores flake8's "# noqa" marks; a line marked so is meant as it is
                    if m and not (0 < int(m.group(1)) <= len(src) and "# noqa" in src[int(m.group(1)) - 1]):
                        report("warning", path, int(m.group(1)), "pyflakes: " + m.group(2))


def check_tests(names):
    """A warning for each component (tests/components.py) the change touches without touching any test: every
    feature or fix comes with a unit test, unless only the headset can check it (say so in the pull request)."""
    sys.path.insert(0, os.path.join(os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__)))),
                                    "tests"))
    try:
        from components import COMPONENTS, owner, untested_changes
    except ImportError:
        return
    for name in untested_changes(names):
        path = next(n for n in names if owner(n) == name)
        tests = ", ".join(COMPONENTS[name]["tests"]) or "none yet"
        report("warning", path, 0, "%s changed without a unit test (its tests: %s). Add one that fails without the "
               "change (tests/README.md), or say in the pull request why only the headset can check it" % (name, tests))


def main():
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    base, head = sys.argv[1], sys.argv[2] if len(sys.argv) > 2 else "HEAD"
    names = git("diff", "--name-only", "-z", "--diff-filter=AMR", base + "..." + head).decode().split("\0")
    names = [n for n in names if n]
    print("%d files changed since the merge base with %s" % (len(names), base))
    with tempfile.TemporaryDirectory() as d:
        for n in names:
            try:
                data = git("show", "%s:%s" % (head, n))  # the change's own copy, whatever the work tree holds
            except subprocess.CalledProcessError:
                continue
            tmp = os.path.join(d, os.path.basename(n))
            with open(tmp, "wb") as f:
                f.write(data)
            check_file(n, data, tmp)
            os.unlink(tmp)
    scan_added_lines(base, head)
    check_tests(names)
    print("%d error(s)" % ERRORS)
    return 1 if ERRORS else 0


if __name__ == "__main__":
    sys.exit(main())
