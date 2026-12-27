"""tools/ci/prebuilt_plan.py: a change of a device script publishes a new version without building the kernel again."""
import importlib.util
import re
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
_spec = importlib.util.spec_from_file_location('prebuilt_plan', ROOT / 'tools/ci/prebuilt_plan.py')
plan = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(plan)


@pytest.mark.parametrize('event, changed, want', [
    ('push', ['device/holo-perf.sh'], (False, False, False)),
    ('push', ['src/q1led/q1led.c', 'docs/power-led.md'], (False, True, False)),
    ('push', ['kernel/fan-curve.patch'], (True, False, False)),
    ('push', ['installer/update.py'], (True, False, False)),
    ('push', ['initrd/q1charger.c'], (True, True, False)),
    ('push', ['tools/build-encore.sh'], (False, True, False)),
    ('push', ['app/src/gui.rs', 'docs/app.md'], (False, False, True)),
    ('push', ['tools/ci/app-tools.sh'], (False, False, True)),
    ('push', [], (False, False, False)),
    ('push', None, (True, True, True)),
    ('workflow_dispatch', [], (True, True, True)),
    ('pull_request', ['app/src/gui.rs', 'src/q1led/q1led.c'], (False, True, False)),  # pr-checks.yml builds it there
    ('pull_request', None, (True, True, False)),
])
def test_plan(event, changed, want):
    assert plan.plan(event, changed) == want


def test_a_test_version_without_the_apps_gets_them():
    assert plan.plan('push', ['device/holo-perf.sh'], apps=False) == (False, False, True)
    assert plan.plan('pull_request', ['device/holo-perf.sh'], apps=False) == (False, False, False)


def test_what_the_builds_run_is_in_the_plan():
    """Each build script the workflow starts: a change of one that is not listed publishes the old binaries under the new commit."""
    wf = (ROOT / '.github/workflows/prebuilt.yml').read_text(encoding='utf-8')
    jobs = wf[wf.index('\njobs:'):]
    scripts = set(re.findall(r'tools/build-[a-z]+\.sh', jobs))
    assert scripts and scripts <= set(plan.BOOT + plan.NATIVE)


def test_the_app_of_the_test_version_says_that_it_is_one():
    # without it the app is "dev", which never updates itself (app/src/update.rs, built_to_test)
    wf = (ROOT / '.github/workflows/prebuilt.yml').read_text(encoding='utf-8')
    assert 'sh app/build.sh "test-${GITHUB_SHA::7}"' in wf
    assert 'strip_prefix("test-")' in (ROOT / 'app/src/update.rs').read_text(encoding='utf-8')
    # a bundle's version is numbers only on macOS
    assert 'dev | test-*) N=0.0.0' in (ROOT / 'app/build.sh').read_text(encoding='utf-8')


def test_a_plan_that_crashes_fails_its_step():
    wf = (ROOT / '.github/workflows/prebuilt.yml').read_text(encoding='utf-8')
    step = wf[wf.index('- id: plan'):wf.index('\n  boot:')]
    assert '| tee' in step and 'shell: bash' in step


def test_every_path_exists_and_starts_the_workflow():
    wf = (ROOT / '.github/workflows/prebuilt.yml').read_text(encoding='utf-8')
    for p in plan.BOOT + plan.NATIVE + plan.APP + ('device/',):
        assert (ROOT / p).exists(), p
        top = p if p.endswith('/') else p.split('/')[0] + '/'
        assert f"- '{p.rstrip('/')}/**'" in wf or f"- '{p}'" in wf or f"- '{top}**'" in wf, p
