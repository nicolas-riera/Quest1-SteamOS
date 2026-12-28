# Contributing to Quest1-SteamOS

Thank you for your interest. This project runs on real hardware, and there is no spare headset: please read this
page, then [AGENTS.md](AGENTS.md), before your first change.

## Read AGENTS.md first

[AGENTS.md](AGENTS.md) is the guide for everyone who works on the repository, whether by hand or with an AI agent
(Claude Code, Codex, Gemini, Cursor...). It covers:

- the headset's safety rules: what hangs, crashes or damages it, and how to recover;
- what may and may not go into the repository (no Meta or Valve files, no personal data);
- how to build, install and restart things on the headset;
- how a change is verified there: a build that compiles proves nothing, every change is measured on the headset.

Also read the [docs/](docs/) page of the area you touch: most "obvious" fixes were already tried, and the page says
why they failed.

## Finding something to work on

Open work is in the [GitHub issues](https://github.com/nicolas-riera/Quest1-SteamOS/issues), one issue per item.
Each issue links to the doc page that holds its measurements. If you start on one, open a draft pull request for it at
once (below), so work is not done twice.

To report a problem or propose something new, open an issue and pick a template (Bug, Feature, or Test or task, in
`.github/ISSUE_TEMPLATE/`). Each one gives the format:

- title `type: what`, where the type is `fix`, `feat`, `perf`, `test`, `chore` or `refactor`;
- a body with `**Area:** ... · **Type:** ... · **Priority:** P1-P4`, then the template's sections.

A pull request fills in `.github/pull_request_template.md`: what changed, why, the required checks (branch, issue,
headset, tests, rules, docs), those that apply, and how it was verified.

Issues are public. Never paste device serial numbers, Steam IDs, account names, Wi-Fi names, host names, camera
images or vrlink connection IDs into them (AGENTS.md, section 3).

## Making a change

- **Find the cause, then fix it once for every case.** Do not tune a symptom you can't explain.
- **Measure before and after** on the headset, with the same test, and say in the commit what you checked and what
  you didn't.
- **Everything committed is in English**: code, comments, docs and commit messages.
- **Docs move with the code**: update the area's page in `docs/` with a dated section (what, why, measured how).
- **Commits** are small. Subject line `area: what changed`, then a body that explains the cause, the fix and what was
  checked on the headset (see `git log`). A commit that fixes an issue closes it with `Fixes #N` in its body.
- Line endings are LF, except `.bat`/`.cmd` (CRLF). Don't commit build outputs.
- Test-only patches and knobs (flag files, environment switches, debug dumps) stay out of committed code.
- **Add a unit test** for each new feature or fix (`tests/`, `python3 -m pytest`; see [tests/README.md](tests/README.md)).
  It checks the logic off the headset and comes in addition to the measurement on the headset, not instead of it.

Pull requests are welcome. Keep each one to one subject and describe how it was tested on the headset.

**Open the pull request as a draft when you start, not when you are done.** The maintainer follows the work there, and
others see that it is taken:

1. Make your branch and push its first commit, however small (`git commit --allow-empty -m "area: start of ..."` will do).
2. Open the pull request as a draft: `gh pr create --draft`, or "Create draft pull request" on GitHub. Say what you want
   to do and link the issue. The boxes of the template stay unticked for now.
3. Push as you go, and keep the description true to what is there.
4. When it is finished and its boxes are filled in, press "Ready for review" (`gh pr ready`). It is reviewed from then on.
   If it needs a lot of work again, turn it back into a draft.

`main` is the maintainer's: only the maintainer commits, merges and pushes there. Work on a branch of your own
(`feat/…`, `fix/…`, `perf/…`, `test/…` or `chore/…`, as the pull request template says), push it and open a pull
request against `main`. A ruleset requires an approving review from the code owner (`.github/CODEOWNERS`) before
anything is merged; a push after the review asks for a new one.

Each pull request gets automatic checks (`.github/workflows/pr-checks.yml`, informative): personal data, binaries, line
endings and shell/Python syntax in what it adds, the unit tests that need no headset, and, when it touches the sources
of the binaries, the full builds of `prebuilt.yml` (nothing is published from a pull request). They also check the
workflows and build the PC app. They inform the review;
they don't replace it. Run the rules yourself
before pushing: `python3 tools/ci/pr_checks.py origin/main`.

## License

By contributing, you agree that your contribution is published under the project's licenses: MIT
([LICENSE](LICENSE)), except the kernel changes (`kernel/`, GPL-2.0-only) and the Monado changes (`src/monado/`,
`src/qbridge/monado/`, BSL-1.0), as [README.md](README.md#license) says.
