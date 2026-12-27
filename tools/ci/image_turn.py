#!/usr/bin/env python3
"""image_turn.py: does this full-image run build the image, or leave it to a later run? Prints run=true or run=false, and
sha=, the commit to test.

A push that touches both prebuilt.yml's paths and full-image.yml's starts both workflows, and prebuilt's end starts
full-image again, with the new binaries. The first image run then worked for nothing and ended cancelled, which GitHub
shows as a failure (5 of the 7 cancelled runs of 2026-12-20/21). So a push's run looks for a prebuilt run of its commit
and steps aside for it. Any doubt (GitHub's API does not answer) builds the image.

Environment: GITHUB_EVENT_NAME, GITHUB_EVENT_PATH, GITHUB_REPOSITORY, GITHUB_SHA, GITHUB_TOKEN (actions: read).
"""
import json
import os
import sys
import time
import urllib.request


def commit(event, payload, repo, sha):
    """The commit to test: after prebuilt the one it built, only when that was a run of this repository's own main and not of a pull request
    or a fork (their code never runs here); else the commit of this run. None: nothing to test."""
    if event != 'workflow_run':
        return sha
    w = payload['workflow_run']
    own = (w.get('head_repository') or {}).get('full_name') == repo and w['head_branch'] == 'main' and w['event'] != 'pull_request'
    return w['head_sha'] if own else None


def turn(event, payload, prebuilt_runs):
    """(run?, why) for an event name, its payload and the prebuilt runs GitHub lists for the pushed commit."""
    if event == 'workflow_run':
        w = payload['workflow_run']
        ok = w['conclusion'] == 'success' and w['event'] != 'pull_request'
        return ok, f"prebuilt ended with {w['conclusion']} ({w['event']})"
    if event != 'push':
        return True, event
    for r in prebuilt_runs:
        if r['status'] != 'completed':
            return False, 'prebuilt is building this commit: the image is built when it ends'
        if r['conclusion'] == 'success':
            return False, 'prebuilt built this commit: its end starts the image build'
    return True, 'no prebuilt build for this commit'


def list_prebuilt_runs(repo, sha, token):
    url = f'https://api.github.com/repos/{repo}/actions/workflows/prebuilt.yml/runs?event=push&head_sha={sha}'
    q = urllib.request.Request(url, headers={'Authorization': f'Bearer {token}', 'Accept': 'application/vnd.github+json'})
    with urllib.request.urlopen(q, timeout=30) as r:
        return json.load(r)['workflow_runs']


def main():
    env = os.environ
    event, runs = env['GITHUB_EVENT_NAME'], []
    with open(env['GITHUB_EVENT_PATH'], encoding='utf-8') as f:
        payload = json.load(f)
    if event == 'push':
        # one push creates both runs, in no given order: look for a while before saying there is none
        for wait in (5, 10, 15):
            time.sleep(wait)
            try:
                runs = list_prebuilt_runs(env['GITHUB_REPOSITORY'], env['GITHUB_SHA'], env['GITHUB_TOKEN'])
            except (OSError, ValueError, KeyError) as e:
                print(f'the list of prebuilt runs: {e}', file=sys.stderr)
            if runs:
                break
    run, why = turn(event, payload, runs)
    sha = commit(event, payload, env['GITHUB_REPOSITORY'], env['GITHUB_SHA'])
    if run and not sha:
        run, why = False, 'prebuilt ran for a commit that is not on this repository\'s main'
    print(why, file=sys.stderr)
    print(f'run={str(run).lower()}')
    print(f"sha={sha or ''}")


if __name__ == '__main__':
    main()
