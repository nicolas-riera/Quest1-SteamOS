"""tools/ci/prebuilt_plan.py: a change of a device script publishes a new version without building the kernel again."""
import importlib.util
import json
import subprocess
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
_spec = importlib.util.spec_from_file_location('prebuilt_plan', ROOT / 'tools/ci/prebuilt_plan.py')
plan = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(plan)


@pytest.mark.parametrize('event, changed, want', [
    ('push', ['device/holo-perf.sh'], (False, False)),
    ('push', ['src/q1led/q1led.c', 'docs/power-led.md'], (False, True)),
    ('push', ['kernel/fan-curve.patch'], (True, False)),
    ('push', ['installer/update.py'], (True, False)),
    ('push', ['initrd/q1charger.c'], (True, True)),
    ('push', [], (False, False)),
    ('push', None, (True, True)),
    ('workflow_dispatch', [], (True, True)),
])
def test_plan(event, changed, want):
    assert plan.plan(event, changed) == want


def test_every_path_exists_and_starts_the_workflow():
    wf = (ROOT / '.github/workflows/prebuilt.yml').read_text(encoding='utf-8')
    for p in plan.BOOT + plan.NATIVE + ('device/',):
        assert (ROOT / p).exists(), p
        top = p if p.endswith('/') else p.split('/')[0] + '/'
        assert f"- '{p.rstrip('/')}/**'" in wf or f"- '{p}'" in wf or f"- '{top}**'" in wf, p


def git(d, *a):
    return subprocess.run(['git', '-c', 'user.name=t', '-c', 'user.email=t@example.com', *a], cwd=d, check=True,
                          capture_output=True, text=True).stdout.strip()


def test_publish_then_keep_what_did_not_change(tmp_path, monkeypatch):
    """The real script makes the branch from three files; the next run takes back from it what it did not build."""
    remote, repo, files = tmp_path / 'remote.git', tmp_path / 'repo', tmp_path / 'files'
    git(tmp_path, 'init', '-q', '--bare', str(remote))
    git(tmp_path, 'init', '-q', str(repo))
    (repo / 'tools').mkdir()
    (repo / 'tools/publish-prebuilt.sh').write_bytes((ROOT / 'tools/publish-prebuilt.sh').read_bytes())
    (repo / 'a').write_text('1')
    git(repo, 'add', '.')
    git(repo, 'commit', '-qm', 'x')
    git(repo, 'config', 'user.name', 't')
    git(repo, 'config', 'user.email', 't@example.com')
    git(repo, 'remote', 'add', 'origin', str(remote))
    files.mkdir()
    for f in plan.FILES:
        (files / f).write_bytes(f.encode())
    import shutil
    import sys
    if sys.platform == 'win32' or not shutil.which('bash'):
        pytest.skip('needs a POSIX shell')
    subprocess.run(['sh', 'tools/publish-prebuilt.sh', str(files)], cwd=repo, check=True, capture_output=True)
    man = json.loads(git(repo, 'show', 'prebuilt:manifest.json'))
    assert man['commit'] == git(repo, 'rev-parse', 'HEAD') and set(man['files']) == set(plan.FILES) | {'tree.zip'}
    git(repo, 'push', '-q', 'origin', 'prebuilt')
    monkeypatch.chdir(repo)
    out = tmp_path / 'next'
    out.mkdir()
    (out / 'installer.img').write_bytes(b'built again')
    monkeypatch.setattr(sys, 'argv', ['x', 'keep', str(out)])
    plan.main()
    assert (out / 'installer.img').read_bytes() == b'built again'
    assert (out / 'native-arm64.tar.zst').read_bytes() == b'native-arm64.tar.zst'
    (repo / 'device').mkdir()
    (repo / 'device/x.sh').write_text('1')
    git(repo, 'add', '.')
    git(repo, 'commit', '-qm', 'y')
    assert plan.changed_since(plan.published()['commit']) == ['device/x.sh']
