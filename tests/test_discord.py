"""tools/ci/discord.py: what the project's Discord is told of a release, and that a release is all it is told of."""
import io
import json
import os
import re
import sys
import urllib.error

import pytest

ROOT = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..")
sys.path.insert(0, os.path.join(ROOT, "tools", "ci"))
import discord
import releases

HOOK = "https://discord.com/api/webhooks/" + "1" * 18 + "/" + "a" * 60


def _text(new, fixed):
    return releases.text_for(discord.REPO, "v0.2.0", "a" * 40, "v0.1.1", new, ["somebody"], [(7, "a pull request @everyone", "kd00r")], fixed)


def _boxes(said):
    """The texts of a message, one for each of its boxes."""
    assert said["flags"] == 1 << 15 and not {"content", "embeds"} & set(said)  # (Discord refuses both beside components)
    assert all(c["type"] == 17 for c in said["components"])
    return ["\n".join(x["content"] for x in c["components"] if x["type"] == 10) for c in said["components"]]


def test_a_release_with_little_is_told_whole():
    first, second = discord.messages("v0.2.0", _text(["**One**: a thing", "**Two**"], ["a fault"]), list(releases.APPS) + ["tree.zip"])
    hello, news, get = _boxes(first)
    assert hello.splitlines()[1] == "# Version 0.2.0 has been released!"
    assert news == "## What's new\n- **One**: a thing\n- **Two**" and _boxes(second) == ["## Fixes\n- a fault"]
    assert all("/releases/download/v0.2.0/" + f in get for f in releases.APPS) and "tree.zip" not in get
    assert not re.search("pull request|Made by|<!--", json.dumps([first, second]))
    assert len(discord.messages("v0.2.0", _text(["one"], []), [])) == 1


def test_the_real_notes_fit_into_what_discord_takes():
    with open(os.path.join(ROOT, releases.NOTES), encoding="utf-8") as f:
        text = f.read()
    new, fixed = releases.features(text), releases.features(text, fixes=True)
    cases = [(new, fixed)] + [(["x" * 300] * n, ["y" * 290] * n) for n in (1, 13, 400)] + [(["x" * 5000], ["y" * 5000])]
    for case in cases:
        for said in discord.messages("v10.20.30", _text(*case), list(releases.APPS)):
            assert sum(len(b) for b in _boxes(said)) <= 4000
    said = discord.messages("v9.9.9", _text(new, fixed), list(releases.APPS))
    assert "more](https://github.com/" in _boxes(said[1])[0]  # what is left out is a link away


def test_only_the_role_is_pinged_once_and_nobody_by_a_test():
    text = _text(["@everyone <@&1> look"], ["@here"])
    real, trial = (discord.messages("v0.2.0", text, [], test=t) for t in (False, True))
    assert "<@&%s>" % discord.ROLE in _boxes(real[0])[0]
    assert [m["allowed_mentions"] for m in real] == [{"parse": [], "roles": [discord.ROLE]}, {"parse": [], "roles": []}]
    assert discord.ROLE not in json.dumps(trial) and all(m["allowed_mentions"] == {"parse": [], "roles": []} for m in trial)


def test_a_text_that_the_maintainer_wrote_anew():
    said = discord.messages("v0.2.0", "Hello!\r\n\r\n## What's new\r\n\r\nA word.\r\n- one\r\n\r\n## Install\r\n- no\r\n", [])
    assert [_boxes(m)[1] for m in said] == ["## What's new\n- one"]
    assert "On GitHub" in _boxes(discord.messages("v0.2.0", "nothing of ours", [])[0])[1]


def test_the_fixes_that_do_not_arrive_are_no_reason_to_ping_again(monkeypatch, capsys):
    monkeypatch.setattr(discord, "release", lambda tag: (_text(["one"], ["two"]), []))
    monkeypatch.setenv("DISCORD_WEBHOOK", HOOK)
    sent = []

    def send(hook, said):
        sent.append(said)
        if len(sent) > 1:
            raise SystemExit("Discord says 500")
        return 200

    monkeypatch.setattr(discord, "send", send)
    assert discord.main(["v0.2.0"]) == 0 and len(sent) == 2
    assert "::warning::" in capsys.readouterr().out


def test_a_test_version_or_a_draft_is_told_to_nobody(monkeypatch):
    for r in ({"draft": True, "prerelease": False}, {"draft": False, "prerelease": True}):
        out = json.dumps(dict(r, body="", assets=[])).encode()
        monkeypatch.setattr(discord.subprocess, "run", lambda *a, **k: type("R", (), {"stdout": out}))
        with pytest.raises(SystemExit, match="nobody is told"):
            discord.release("test")


def test_discord_is_asked_again_when_it_says_so_and_the_address_is_never_said():
    asked, slept = [], []

    def opener(ask, timeout):
        asked.append(ask)
        if len(asked) < 3:
            raise urllib.error.HTTPError(HOOK, 429, "x", {"Retry-After": "2"}, io.BytesIO(b"slower"))
        return type("R", (), {"status": 200, "__enter__": lambda s: s, "__exit__": lambda *a: None})()

    assert discord.send(HOOK, {}, opener, slept.append) == 200 and slept == [2, 2]

    def refuses(ask, timeout):
        asked.append(ask)
        raise urllib.error.HTTPError(HOOK, 400, "x", {}, io.BytesIO(b"bad embed"))

    def silent(ask, timeout):
        asked.append(ask)
        raise TimeoutError(HOOK)

    for way in (refuses, silent):
        asked.clear()
        with pytest.raises(SystemExit) as e:
            discord.send(HOOK, {}, way, slept.append)
        assert len(asked) == 1 and "a" * 20 not in str(e.value)
    with pytest.raises(SystemExit) as e:
        discord.send(HOOK.replace("discord.com", "example.com"), {}, silent, slept.append)
    assert "a" * 20 not in str(e.value)


def test_the_workflow_tells_after_the_checks_alone():
    with open(os.path.join(ROOT, ".github", "workflows", "release.yml"), encoding="utf-8") as f:
        flow = f.read()
    assert "types: [released]" in flow  # (never for the test version, a prerelease)
    job = flow[flow.index("\n  discord:\n"):]
    assert "needs: published" in job and "secrets.DISCORD_WEBHOOK }}" in job and "--test" not in job
    trial = flow[flow.index("\n  try-discord:\n"):flow.index("\n  published:\n")]
    assert "--test" in trial and "secrets.DISCORD_WEBHOOK_TEST }}" in trial and "secrets.DISCORD_WEBHOOK }}" not in trial


def test_a_webhook_in_a_change_is_found():
    import pr_checks
    assert pr_checks.WEBHOOK.search(HOOK) and not pr_checks.WEBHOOK.search("https://discord.com/api/webhooks/ID/TOKEN")
