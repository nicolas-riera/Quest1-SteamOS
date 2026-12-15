# tools/ci

- `pr_checks.py BASE [HEAD]`: the repository rules on what a change adds (personal data, binaries, CRLF, shell and
  Python syntax; shellcheck and pyflakes as warnings). Run by `.github/workflows/pr-checks.yml`; run it yourself before
  committing: `python3 tools/ci/pr_checks.py origin/main`.
- `local-ci.sh` and `miniact.py`: run a workflow of `.github/workflows` on the PC before pushing, as GitHub would.

## Running a workflow locally (`local-ci.sh`)

From Git Bash on Windows with WSL 2:

```sh
tools/ci/local-ci.sh pr-checks              # both jobs, as a pull request of HEAD into the branch's upstream
tools/ci/local-ci.sh -e push pr-checks rules
tools/ci/local-ci.sh prebuilt boot          # the kernel, boot and installer images (~5 min of build)
```

It downloads Ubuntu 24.04's WSL root file system (the release of GitHub's `ubuntu-24.04` runner; hash checked
against Ubuntu's `SHA256SUMS`), imports it as a WSL distribution with a one-off name, sets it up as the runner image
is (a `runner` user with sudo without a password, the usual tools), and runs the workflow's jobs in it with
`miniact.py`. On exit, also after an error or Ctrl-C, the distribution is unregistered and its folder deleted, and the
script checks that both are gone ("nothing left"). `CI_ROOTFS=FILE` reuses a root file system you downloaded (that
file is left alone).

What `miniact.py` plays: `run:` steps with GitHub's shell (`bash --noprofile --norc -eo pipefail`), `env:`,
`working-directory`, `if:`, `timeout-minutes`, the `${{ }}` expressions the workflows here use, `GITHUB_OUTPUT` and
`steps.<id>.outputs`; `actions/checkout` (a pull request is checked out as the merge of HEAD into its base, shallow
unless `fetch-depth: 0`); `actions/cache` always misses; `actions/upload-artifact` copies the files. Other actions are
skipped and named. Jobs run one after the other.

Limits: only committed work is run (a git bundle of HEAD and the base). The jobs on `ubuntu-24.04-arm` (prebuilt's
`native`) can't run on an x86 PC; name the other jobs. The machine is close to GitHub's runner, not the same image:
a green run here is a good sign, not a promise.

Found this way before the first push (2026-12-15): Ubuntu 24.04 refuses `pip install --user` (PEP 668), and
`gcc-aarch64-linux-gnu` without its recommended packages has no arm64 C library headers.
