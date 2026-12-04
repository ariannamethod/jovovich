#!/usr/bin/env python3
"""Exercise the C entry point with real Git/AML/probes and explicit model fixtures."""
import json
import os
from pathlib import Path
import signal
import subprocess
import tempfile
import time

ROOT = Path(__file__).resolve().parents[1]


def exercise(work):
    repo = work / "repo with spaces"; repo.mkdir()
    memory = work / "memory"; memory.mkdir()
    app = work / "app"; app.mkdir(); (app / "build").mkdir()
    (app / "aml").symlink_to(ROOT / "aml")
    (app / "models").symlink_to(ROOT / "models")
    for name in ("jovovich-pack", "jovovich-replay"):
        (app / "build" / name).symlink_to(ROOT / "build" / name)
    (app / "build/jovovich-report").symlink_to(ROOT / "build/report-signature-fixture")
    model = work / "model"; model.touch()
    counter = work / "model-calls"
    stub = app / "build/jovovich"
    stub.write_text(f'''#!/usr/bin/env python3
import os, pathlib, signal, subprocess, sys, tempfile, time
with open({str(counter)!r}, "a") as f: f.write("call\\n")
data = sys.stdin.buffer.read()
fault = os.environ.get("JOV_COMMAND_TEST_FAULT")
if fault in ("failed", "killed", "cancel"):
    sys.stdout.buffer.write(b"retained partial answer\\n"); sys.stdout.buffer.flush()
    if fault == "killed": os.kill(os.getpid(), signal.SIGKILL)
    if fault == "cancel":
        pathlib.Path({str(work / 'pid')!r}).write_text(str(os.getpid()))
        time.sleep(20)
    sys.exit(7)
if fault == "overflow":
    sys.stdout.buffer.write(b"x" * (16 * 1024 * 1024 + 1)); sys.exit(0)
with tempfile.NamedTemporaryFile() as f:
    f.write(data); f.flush()
    votes = subprocess.check_output([{str(ROOT / 'build/batch-fixture')!r}, "emit", f.name, os.environ.get("JOV_COMMAND_TEST_VOTE", "mixed")])
if fault == "incomplete": votes = votes.splitlines(keepends=True)[0]
sys.stdout.buffer.write(votes)
''')
    stub.chmod(0o755)

    def run(args, data=None, ok=True, env=None):
        p = subprocess.run([str(x) for x in args], cwd=app, input=data, capture_output=True,
                           env={**os.environ, **(env or {})})
        assert (p.returncode == 0) == ok, (args, p.returncode, p.stderr.decode())
        if not ok: assert not p.stdout, (args, p.stdout[:100])
        return p.stdout

    def git(*args): return run(["git", "-C", repo, *args]).decode().strip()
    git("init", "-q"); git("config", "user.name", "Review command fixture")
    git("config", "user.email", "fixture@example.invalid")
    (repo / "RULES.md").write_text("The program must print Save. Preserve exact output.\n")
    special = "z $(touch PWNED).c"
    commits = []
    for i, label in enumerate(("Before", "Delete", "Save")):
        for name, value in (("a.c", "Before" if i == 0 else "Save"), (special, label)):
            (repo / name).write_text(f'#include <stdio.h>\nint main(void) {{ puts("{value}"); }}\n/* {i} */\n')
        git("add", "."); git("commit", "-qm", f"state {i}"); commits.append(git("rev-parse", "HEAD"))
    driver = work / "driver with spaces.py"
    driver.write_text('''#!/usr/bin/env python3
import json, os, pathlib, subprocess, sys, tempfile
if os.environ.get("JOV_COMMAND_TEST_FAULT") == "probe": sys.exit(4)
action, repo, commit, file, mode = sys.argv[1:6]
assert mode == "0"
if action == "expect": print(json.dumps({"metric":"text", "required":"Save"}))
else:
    with tempfile.TemporaryDirectory() as tmp:
        src = pathlib.Path(tmp)/"code.c"; exe = pathlib.Path(tmp)/"probe"
        src.write_bytes(subprocess.check_output(["git", "-C", repo, "show", commit+":"+file]))
        subprocess.run(["cc", str(src), "-o", str(exe)], check=True)
        print(json.dumps(subprocess.check_output([str(exe)]).decode().rstrip("\\n")))
''')
    driver.chmod(0o755)
    metadata = work / "metadata.json"

    def meta(state=1, scope="fixture/east", number=7, **changes):
        value = dict(number=number, url=f"https://github.com/{scope}/pull/{number}",
                     createdAt="2026-10-01T09:00:00Z", baseRefOid=commits[0], headRefOid=commits[state])
        value.update(changes); metadata.write_text(json.dumps(value))

    def args(folder, scope="fixture/east", remember=False, key="output-rule", extra=()):
        return [ROOT / "build/jovovich-review", repo, scope, metadata, memory, key, model, model, work / folder,
                *(["--remember", "RULES.md", 1, 1] if remember else []),
                "--probe", special, driver, 0, *extra]

    def snapshots(): return {p.name:p.read_bytes() for p in memory.glob("*.checkpoint")}
    def calls(): return counter.read_text().count("call") if counter.exists() else 0
    def history(scope="fixture/east", number=7):
        return run([ROOT / "build/jovovich-replay", "history", memory, scope, number])

    meta()
    first = json.loads(run(args("first", remember=True)))
    assert first["summary"]["verdict"] == "CONCERN" and first["review_comparison"] is None
    assert len(first["signatures"]) == 1 and first["signatures"][0]["observed"] == "Delete"
    saved_rules = (memory / "rules.checkpoint").read_bytes()
    assert (work / "first/pr.json").read_bytes() == metadata.read_bytes()
    packed = (work / "first/packed.jsonl").read_bytes().splitlines(keepends=True)
    batch = (work / "first/batch.jsonl").read_bytes().splitlines(keepends=True)
    assert packed[0] == batch[0] and "trace_evidence" in json.loads(batch[1])
    for line in (work / "first/answers.jsonl").read_bytes().splitlines(): assert line in history()
    assert not list(work.rglob("PWNED"))

    meta(2)
    second = json.loads(run(args("second"), env={"JOV_COMMAND_TEST_VOTE":"clean"}))
    assert second["summary"]["verdict"] == "CLEAN"
    assert [f["transition"] for f in second["review_comparison"]["files"]] == ["unchanged_clean", "concern_to_clean"]
    assert (memory / "rules.checkpoint").read_bytes() == saved_rules
    stable = snapshots(); n = calls()
    assert json.loads(run([ROOT / "build/jovovich-review", "--show", work / "first"])) == first
    html = run([ROOT / "build/jovovich-review", "--show", work / "first", "--html"])
    assert html.startswith(b"<!doctype html>") and b"fixture/east" in html and b"PR #7" in html
    assert html == run([ROOT / "build/jovovich-view", work / "first/report.json", work / "first/pr.json"])
    run(args("first"), ok=False)
    assert calls() == n and snapshots() == stable

    # Both the repository and PR number isolate the predecessor search.
    meta(scope="fixture/west")
    west = json.loads(run(args("west", scope="fixture/west", remember=True)))
    assert west["review_comparison"] is None
    meta(number=8)
    other = json.loads(run(args("other")[:-4]))
    assert other["review_comparison"] is None and other["signatures"] == []
    assert other["signature_generation"] is None
    assert len(json.loads(history())["observations"]) == 2
    stable = snapshots(); n = calls()

    for i, changes in enumerate(({"headRefOid":"HEAD"}, {"headRefOid":commits[0][:12]},
                                 {"url":"https://github.com/fixture/west/pull/7"},
                                 {"createdAt":"2026-02-30T00:00:00Z"})):
        meta(**changes); run(args(f"bad-meta-{i}"), ok=False)
        assert calls() == n and snapshots() == stable
    meta()
    run(args("missing-rule", key="absent"), ok=False)
    run(args("duplicate-probe", extra=("--probe", special, driver, 0)), ok=False)
    run(args("bad-mode", extra=("--probe", "a.c", driver, "0junk")), ok=False)
    run(args("unknown-probe", extra=("--probe", "missing.c", driver, 0)), ok=False)
    run(args("probe-failed"), ok=False, env={"JOV_COMMAND_TEST_FAULT":"probe"})
    assert calls() == n and snapshots() == stable

    for fault in ("failed", "killed", "overflow", "incomplete"):
        folder = "model-" + fault
        run(args(folder), ok=False, env={"JOV_COMMAND_TEST_FAULT":fault})
        assert not (work / folder / "report.json").exists() and snapshots() == stable
        if fault in ("failed", "killed"):
            assert (work / folder / "answers.jsonl.partial").read_bytes() == b"retained partial answer\n"
            record = json.loads((work / folder / "answers.jsonl.command.json").read_text())
            assert not record["complete"]
            assert record["signal"] == (signal.SIGKILL if fault == "killed" else 0)
        if fault != "incomplete": assert not (work / folder / "report.json.command.json").exists()

    run(args("signature-failed"), ok=False, env={"JOV_SIGNATURE_TEST_FAULT":"failure"})
    failed = work / "signature-failed"
    assert (failed / "answers.jsonl").exists() and not (failed / "report.json").exists()
    assert snapshots() == stable
    # Retry only reporting from the saved inputs/answers. No new judge invocation.
    n = calls()
    report_args = [ROOT / "build/report-signature-fixture", failed / "batch.jsonl", failed / "answers.jsonl",
                   "--json", "--signature", model, model, "--memory", memory,
                   "--record-pr", "fixture/east", failed / "pr.json", "--compare-previous"]
    raw = run(report_args); after_retry = snapshots()
    assert run(report_args) == raw and snapshots() == after_retry and calls() == n

    # SIGTERM reaches the active process group; no later stage is started.
    p = subprocess.Popen([str(x) for x in args("cancelled")], cwd=app, stdout=subprocess.PIPE,
                         stderr=subprocess.PIPE, env={**os.environ,"JOV_COMMAND_TEST_FAULT":"cancel"})
    deadline = time.monotonic() + 10
    while not (work / "pid").exists() and time.monotonic() < deadline and p.poll() is None:
        time.sleep(.02)
    assert (work / "pid").exists()
    p.terminate(); stdout, stderr = p.communicate(timeout=10)
    assert p.returncode != 0 and not stdout, stderr.decode()
    assert not (work / "cancelled/report.json.command.json").exists()
    assert snapshots() == after_retry
    print("PASS: one-command Git/AML pipeline, exact argv/receipts, scoped comparison, saved-report reuse, stage failures, bounded output, cancellation and reporting retry (synthetic model)")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="jov-command-") as temp: exercise(Path(temp))
