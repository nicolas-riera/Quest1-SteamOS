#!/usr/bin/env python3
"""A small local stand-in for GitHub's runner: runs a workflow's jobs the way an ubuntu-24.04 runner would, inside a
throwaway machine (tools/ci/local-ci.sh makes one, runs this in it, and deletes it). See tools/ci/README.md.

  miniact.py --bundle REPO.bundle --workflow X.yml --event pull_request|push --base SHA --head SHA [JOB ...]

What it does: `run:` steps through `bash --noprofile --norc -eo pipefail` as the runner does, with `env:` (job and
step), `working-directory`, `if:` (jobs and steps), `timeout-minutes`, `${{ }}` expressions for the contexts the
workflows here use (github.event_name, github.event.*, github.sha, steps.<id>.outputs, hashFiles), GITHUB_OUTPUT,
GITHUB_ENV, GITHUB_WORKSPACE and GITHUB_ACTIONS=true. actions/checkout: for pull_request the checked-out commit is a merge of
HEAD into BASE (as refs/pull/N/merge), shallow unless fetch-depth is 0. actions/cache: always a miss.
actions/upload-artifact: copied to ~/artifacts. Any other `uses:` is reported and skipped. Jobs run one after the
other, in the file's order (a job whose `if:` is false is skipped, but one asked for by name)."""
import argparse, os, re, shutil, subprocess, sys, time

import yaml

ap = argparse.ArgumentParser()
ap.add_argument("--bundle", required=True)
ap.add_argument("--workflow", required=True)
ap.add_argument("--event", choices=("pull_request", "push"), default="pull_request")
ap.add_argument("--base", required=True)
ap.add_argument("--head", required=True)
ap.add_argument("jobs", nargs="*")
A = ap.parse_args()

HOME = os.path.expanduser("~")
WS_ROOT = os.path.join(HOME, "work", "repo")
WS = os.path.join(WS_ROOT, "repo")
ART = os.path.join(HOME, "artifacts")


class D(dict):
    """A context object: missing keys read as an empty value, as in GitHub's expressions."""
    def __getattr__(self, k):
        v = self.get(k)
        return D(v) if isinstance(v, dict) else (D() if v is None else v)

    def __str__(self):
        return "" if not self else dict.__str__(self)


def git(*a, cwd=WS):
    return subprocess.run(["git", *a], cwd=cwd, check=True, capture_output=True, text=True).stdout.strip()


def evaluate(expr, ctx):
    e = expr.strip()
    if e.startswith("${{") and e.endswith("}}"):
        e = e[3:-2].strip()
    e = re.sub(r"hashFiles\([^)]*\)", "'hash'", e)
    e = e.replace("&&", " and ").replace("||", " or ").replace("!=", " \0 ").replace("!", " not ").replace(" \0 ", " != ")
    return eval(e, {"__builtins__": {}}, ctx)


def subst(s, ctx):
    return re.sub(r"\$\{\{(.*?)\}\}", lambda m: str(evaluate(m.group(1), ctx)), s) if isinstance(s, str) else s


def checkout(st, gh):
    depth = int((st.get("with") or {}).get("fetch-depth", 1))
    subprocess.run(["sudo", "rm", "-rf", WS_ROOT])
    os.makedirs(WS)
    git("init", "-q")
    # HEAD too: from a detached HEAD (a worktree) or a BASE given as a SHA, the bundle has no ref under refs/
    git("fetch", "-q", A.bundle, "+refs/*:refs/bundle/*", "+HEAD:refs/bundle/HEAD")
    if A.event == "pull_request":
        git("checkout", "-q", "--detach", A.base)
        git("-c", "user.name=GitHub", "-c", "user.email=noreply@github.com", "merge", "-q", "--no-ff", "-m",
            "Merge the pull request into its base", A.head)
    else:
        git("checkout", "-q", "--detach", A.head)
    gh["sha"] = git("rev-parse", "HEAD")
    if depth:
        # a shallow clone, as actions/checkout makes by default: the checked-out commit only
        git("branch", "-f", "ci-head", "HEAD")
        tmp = WS + ".shallow"
        subprocess.run(["git", "clone", "-q", f"--depth={depth}", "--branch", "ci-head", f"file://{WS}", tmp], check=True)
        shutil.rmtree(WS)
        os.rename(tmp, WS)
        git("remote", "remove", "origin")
    print(f"    {git('rev-parse', '--short', 'HEAD')}, {git('rev-list', '--count', 'HEAD')} commit(s)", flush=True)


def upload(st):
    w = st.get("with") or {}
    dst = os.path.join(ART, str(w.get("name", "artifact")))
    os.makedirs(dst, exist_ok=True)
    ok = True
    for p in str(w.get("path", "")).split():
        src = os.path.join(WS, p)
        if os.path.exists(src):
            shutil.copy(src, dst)
            print(f"    uploaded {p} ({os.path.getsize(src)} bytes)", flush=True)
        else:
            ok = False
            print(f"    missing {p}", flush=True)
    return ok or w.get("if-no-files-found") != "error"


def read_env_file(path):
    """GITHUB_ENV's format: NAME=value lines, or NAME<<DELIMITER, the value's lines, DELIMITER"""
    out, lines = {}, open(path).read().splitlines()
    while lines:
        l = lines.pop(0)
        if "<<" in l and ("=" not in l or l.index("<<") < l.index("=")):
            k, delim = l.split("<<", 1)
            val = []
            while lines and lines[0] != delim:
                val.append(lines.pop(0))
            lines = lines[1:]
            out[k] = "\n".join(val)
        elif "=" in l:
            k, v = l.split("=", 1)
            out[k] = v
    return out


NEEDS = D()  # the jobs that ran: {name: {"result", "outputs"}}


def run_job(name, job):
    ev = ({"pull_request": {"number": 1, "base": {"sha": A.base}, "head": {"sha": A.head}}}
          if A.event == "pull_request" else {"before": A.base})
    gh = D(event_name=A.event, sha=A.head, ref="refs/heads/main", workspace=WS, event=ev)
    ctx = {"github": gh, "steps": D(), "runner": D(os="Linux", temp="/tmp"), "env": D(), "needs": NEEDS,
           "cancelled": lambda: False}
    # a job asked for by name runs even when the job that decides on it (prebuilt's plan) was not asked for
    asked = name in A.jobs and "needs." in str(job.get("if"))
    if job.get("if") is not None and not asked and not evaluate(str(job["if"]), ctx):
        print(f"=== job {name}: skipped (if: {job['if']})", flush=True)
        return True
    print(f"=== job {name}: {job.get('name', '')} ({job.get('runs-on')})", flush=True)
    jenv = {k: subst(str(v), ctx) for k, v in (job.get("env") or {}).items()}
    limit = int(job.get("timeout-minutes", 360)) * 60
    t0 = time.time()
    genv = {}  # what earlier steps wrote to GITHUB_ENV
    for i, st in enumerate(job["steps"]):
        sname = st.get("name") or st.get("uses") or st["run"].strip().splitlines()[0]
        if st.get("if") is not None and not evaluate(str(st["if"]), ctx):
            print(f"--- {sname}: skipped", flush=True)
            continue
        print(f"--- {sname}", flush=True)
        t1 = time.time()
        uses = st.get("uses", "")
        if uses.startswith("actions/checkout"):
            checkout(st, gh)
            continue
        if uses.startswith("actions/cache"):
            print("    cache: miss", flush=True)
            continue
        if uses.startswith("actions/upload-artifact"):
            if not upload(st):
                print(f"=== job {name}: FAILED at {sname}", flush=True)
                return False
            continue
        if uses:
            print(f"    not simulated: {uses}", flush=True)
            continue
        outf, envf = f"/tmp/ci_output_{i}", f"/tmp/ci_env_{i}"
        open(outf, "w").close()
        open(envf, "w").close()
        env = dict(os.environ, CI="true", GITHUB_ACTIONS="true", GITHUB_WORKSPACE=WS, GITHUB_SHA=gh.sha,
                   GITHUB_EVENT_NAME=A.event, GITHUB_OUTPUT=outf, GITHUB_ENV=envf, RUNNER_OS="Linux",
                   RUNNER_TEMP="/tmp")
        env.update(jenv)
        env.update(genv)
        env.update({k: subst(str(v), ctx) for k, v in (st.get("env") or {}).items()})
        script = f"/tmp/ci_step_{i}.sh"
        with open(script, "w") as f:
            f.write(subst(st["run"], ctx))
        try:
            rc = subprocess.run(["bash", "--noprofile", "--norc", "-eo", "pipefail", script],
                                cwd=os.path.join(WS, st.get("working-directory", ".")), env=env,
                                timeout=max(limit - (time.time() - t0), 1)).returncode
        except subprocess.TimeoutExpired:
            print(f"=== job {name}: TIMED OUT (timeout-minutes: {limit // 60})", flush=True)
            return False
        genv.update(read_env_file(envf))
        if st.get("id"):
            with open(outf) as f:
                ctx["steps"][st["id"]] = {"outputs": dict(l.split("=", 1) for l in f.read().splitlines() if "=" in l)}
        print(f"    exit {rc}, {time.time() - t1:.0f} s", flush=True)
        if rc:
            print(f"=== job {name}: FAILED at {sname}", flush=True)
            return False
    NEEDS[name] = {"result": "success", "outputs": {k: subst(str(v), ctx) for k, v in (job.get("outputs") or {}).items()}}
    print(f"=== job {name}: OK, {time.time() - t0:.0f} s", flush=True)
    return True


wf = yaml.safe_load(open(A.workflow))
ok = True
for name, job in wf["jobs"].items():
    if not A.jobs or name in A.jobs:
        ok = run_job(name, job) and ok
print("ALL OK" if ok else "SOME JOBS FAILED", flush=True)
sys.exit(0 if ok else 1)
