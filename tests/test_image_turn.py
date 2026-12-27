"""tools/ci/image_turn.py: which full-image runs build the image, and which leave it to the run prebuilt starts.

A run that starts for nothing is cancelled by the next one, and GitHub shows a cancelled run as a failed one.
"""
import importlib.util
from pathlib import Path

import pytest

ROOT = Path(__file__).resolve().parent.parent
_spec = importlib.util.spec_from_file_location('image_turn', ROOT / 'tools/ci/image_turn.py')
image_turn = importlib.util.module_from_spec(_spec)
_spec.loader.exec_module(image_turn)


def after(conclusion, event='push'):
    return {'workflow_run': {'conclusion': conclusion, 'event': event}}


@pytest.mark.parametrize('event, payload, runs, run', [
    ('push', {}, [], True),
    ('push', {}, [{'status': 'queued', 'conclusion': None}], False),
    ('push', {}, [{'status': 'in_progress', 'conclusion': None}], False),
    ('push', {}, [{'status': 'completed', 'conclusion': 'success'}], False),
    # no image run follows a prebuilt build that failed: this one is the only one
    ('push', {}, [{'status': 'completed', 'conclusion': 'failure'}], True),
    ('workflow_run', after('success'), [], True),
    ('workflow_run', after('failure'), [], False),
    ('workflow_run', after('success', 'pull_request'), [], False),
    ('schedule', {}, [], True),
    ('workflow_dispatch', {}, [], True),
])
def test_turn(event, payload, runs, run):
    assert image_turn.turn(event, payload, runs)[0] is run


def test_nothing_on_main_is_cancelled():
    """main's runs wait for each other or run side by side: only a pull request's new push cancels anything."""
    wf = {n: (ROOT / f'.github/workflows/{n}.yml').read_text(encoding='utf-8')
          for n in ('full-image', 'prebuilt', 'pr-checks')}
    assert 'cancel-in-progress: false' in wf['full-image'] and 'cancel-in-progress: true' not in wf['full-image']
    assert "cancel-in-progress: ${{ github.event_name == 'pull_request' }}" in wf['prebuilt']
    assert 'group: pr-checks-${{ github.event.pull_request.number || github.sha }}' in wf['pr-checks']


def _prebuilt(**changed):
    return {'workflow_run': {'head_repository': {'full_name': 'o/r'}, 'head_branch': 'main', 'event': 'push', 'head_sha': 'built',
                             'conclusion': 'success', **changed}}


@pytest.mark.parametrize('changed, sha', [
    ({}, 'built'),
    ({'event': 'workflow_dispatch'}, 'built'),
    ({'event': 'pull_request'}, None),
    ({'head_repository': {'full_name': 'someone/r'}}, None),
    ({'head_repository': None}, None),  # a deleted fork
    ({'head_branch': 'feat/x'}, None),
])
def test_only_a_commit_of_our_own_main_is_tested(changed, sha):
    assert image_turn.commit('workflow_run', _prebuilt(**changed), 'o/r', 'mine') == sha


def test_the_other_runs_test_their_own_commit():
    assert image_turn.commit('schedule', {}, 'o/r', 'mine') == 'mine'


def test_the_jobs_check_out_only_that_commit():
    text = (ROOT / '.github/workflows/full-image.yml').read_text(encoding='utf-8')
    assert 'workflow_run.head_sha' not in text
    assert text.count('ref: ${{ needs.turn.outputs.sha }}') == 4
