"""tools/ci/prebuilt_plan.py: a change of a device script publishes a new version without building the kernel again."""
import importlib.util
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
