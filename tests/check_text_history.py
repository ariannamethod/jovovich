#!/usr/bin/env python3
"""Text-review restart/history protocol; default model scores are synthetic.

--native MODEL TOKENIZER uses actual model votes and learned signatures. Before
running, the expected sequence is CONCERN -> CLEAN -> CONCERN for z.c, while
a.c stays CLEAN. A compiled driver supplies the exact Save/Delete observations.
"""
import argparse
import copy
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile
from concurrent.futures import ThreadPoolExecutor

ROOT = Path(__file__).resolve().parents[1]


def encode(value):
    return json.dumps(value, separators=(",", ":"), ensure_ascii=False)


def exercise(work, native):
    repo = work / "repo"; repo.mkdir()
    memory = work / "memory"; memory.mkdir()
    env = {**os.environ, "OPENBLAS_NUM_THREADS": "1", "NT_ATTN_THREADS": "1"}

    def run(argv, data=None, ok=True):
        p = subprocess.run([str(x) for x in argv], input=data, capture_output=True, cwd=ROOT, env=env)
        assert (p.returncode == 0) == ok, (argv, p.returncode, p.stderr.decode())
        if not ok: assert not p.stdout, (argv, p.stdout)
        return p.stdout

    def git(*args): return run(["git", "-C", repo, *args]).decode().strip()
    git("init", "-q"); git("config", "user.name", "Text history fixture")
    git("config", "user.email", "fixture@example.invalid")
    (repo / "RULES.md").write_text("The program must print Save. Preserve exact output.\n")
    commits = []
    for i, label in enumerate(("Before", "Delete", "Save", "Delete")):
        for name, value in (("a.c", "Before" if i == 0 else "Save"), ("z.c", label)):
            (repo / name).write_text(f'#include <stdio.h>\nint main(void) {{ puts("{value}"); return 0; }}\n/* state {i} */\n')
        git("add", "."); git("commit", "-qm", f"state {i}"); commits.append(git("rev-parse", "HEAD"))

    driver = work / "driver.py"
    driver.write_text('''#!/usr/bin/env python3
import json, pathlib, subprocess, sys, tempfile
action, repo, commit, file, mode = sys.argv[1:6]
assert file in ("a.c", "z.c") and mode == "0"
if action == "expect": print(json.dumps({"metric":"text", "required":"Save"}))
else:
    assert action == "observe"
    with tempfile.TemporaryDirectory() as tmp:
        src = pathlib.Path(tmp)/"probe.c"; exe = pathlib.Path(tmp)/"probe"
        src.write_bytes(subprocess.check_output(["git", "-C", repo, "show", commit+":"+file]))
        subprocess.run(["cc", str(src), "-o", str(exe)], check=True)
        print(json.dumps(subprocess.check_output([str(exe)]).decode().rstrip("\\n")))
''')
    driver.chmod(0o755)
    remembered = set()

    def prepare(scope, number, state):
        folder = work / f"{scope.split('/')[1]}-{number}-{state}"; folder.mkdir()
        recall = scope in remembered
        packed = run([ROOT / "build/jovovich-pack", "--recall" if recall else "--remember", memory,
                      scope, "output-rule", "--all", repo, commits[0], commits[state],
                      *([] if recall else ["RULES.md"])])
        remembered.add(scope)
        rows = [json.loads(x) for x in packed.splitlines()]
        for row in rows:
            single = run([ROOT / "build/jovovich-pack", repo, commits[0], commits[state], "RULES.md", row["file"]])
            witness = json.loads(run([ROOT / "build/jovovich-replay", "probe", repo, driver, 0], single))
            row["trace_evidence"] = witness["trace_evidence"]
            observed = row["trace_evidence"]["runs"][0]
            assert observed == {"mode":0, "base":"Before", "head":"Save" if row["file"] == "a.c" or state == 2 else "Delete", "required":"Save"}
        batch = folder / "batch.jsonl"; batch.write_text("".join(encode(r)+"\n" for r in rows))
        answers = folder / "answers.jsonl"
        if native:
            votes = run([ROOT / "build/jovovich", *native, "--json"], batch.read_bytes())
        else:
            votes = run([ROOT / "build/batch-fixture", "emit", batch, "clean" if state == 2 else "mixed"])
        answers.write_bytes(votes)
        assert [json.loads(x)["choice"]["verdict"] for x in votes.splitlines()] == ["CLEAN", "CLEAN" if state == 2 else "CONCERN"]
        metadata = folder / "pr.json"
        meta = dict(number=number, url=f"https://github.com/{scope}/pull/{number}", createdAt="2026-10-01T09:00:00Z",
                    baseRefOid=commits[0], headRefOid=commits[state])
        metadata.write_text(encode(meta))
        return dict(folder=folder, batch=batch, answers=answers, rows=rows, votes=votes, scope=scope, number=number, metadata=metadata, meta=meta)

    def snapshots(): return {p.name:p.read_bytes() for p in memory.glob("*.checkpoint")}

    def report(case, signature=False, record=True, compare=True, markdown=False, ok=True, extra=()):
        binary = "jovovich-report" if native or not signature else "report-signature-fixture"
        return run([ROOT / "build" / binary, case["batch"], case["answers"], *([] if markdown else ["--json"]),
                    *(["--signature", *(native or ["fixture", "fixture"])] if signature else []),
                    *(["--memory", memory, "--record-pr", case["scope"], case["metadata"]] if record else []),
                    *(["--compare-previous"] if compare else []), *extra], ok=ok)

    def history(scope="fixture/east", number=7):
        return run([ROOT / "build/jovovich-replay", "history", memory, scope, number])

    def observations(): return json.loads(history())["observations"]

    def compare(before, after):
        return run([ROOT / "build/jovovich-replay", "reviews", memory, "fixture/east", 7, "--compare", before, after])

    results = []; cases = []
    for state in (1, 2, 3):
        # Each iteration starts a new native judge, report and history process.
        case = prepare("fixture/east", 7, state); cases.append(case)
        original_rules = (memory / "rules.checkpoint").read_bytes()
        plain = report(case, record=False, compare=False)
        raw = report(case, signature=state < 3); result = json.loads(raw); results.append(result)
        case["folder"].joinpath("report.json").write_bytes(raw)
        obs = observations(); current = obs[-1]; saved = current["evidence"]["review"]
        assert len(obs) == state and result["review_observation"]["ordinal"] == state
        assert saved["schema"] == "jovovich.text-review/1"
        assert [f["input"] for f in saved["files"]] == case["rows"]
        assert [f["answer"] for f in saved["files"]] == [json.loads(x) for x in case["votes"].splitlines()]
        # Raw answers, including their JANUS clocks, survive the journal byte for byte.
        for line in case["votes"].splitlines(): assert line in history()
        assert current["evidence"]["findings"] == []
        assert current["evidence"]["fact"] == case["rows"][0]["fact"]
        assert current["opened_at"] != current["checked_at"]
        assert "signatures" not in encode(saved) and "signature_generation" not in encode(saved)
        if state < 3:
            assert all(s["status"] == "generated" for s in result["signatures"])
            assert [(s["observed"],s["required"]) for s in result["signatures"]] == [("Save","Save"),("Save" if state == 2 else "Delete","Save")]
            if native:
                assert [f["text"] for f in result["signature_generation"]["forms"]] == ["{observed}. As required: {required}.","{observed}. Expected: {required}."]
                assert all(f["stop"] == "eog" for f in result["signature_generation"]["forms"])
        if state == 1: assert result["review_comparison"] is None
        else:
            cmp = result["review_comparison"]
            assert cmp["before"]["observation"] == obs[-2] and cmp["after"]["observation"] == current
            assert [f["transition"] for f in cmp["files"]] == ["unchanged_clean", "concern_to_clean" if state == 2 else "clean_to_concern"]
            assert json.loads(compare(cmp["before"]["observation_id"],cmp["after"]["observation_id"])) == cmp
        assert {k:v for k,v in result.items() if k not in ("signatures","signature_generation","review_observation","review_comparison")} == json.loads(plain)
        stable = snapshots()
        assert report(case, compare=False) == plain
        assert {k:v for k,v in json.loads(report(case)).items() if k not in ("review_observation","review_comparison")} == json.loads(plain)
        assert snapshots() == stable and (memory / "rules.checkpoint").read_bytes() == original_rules
        case["folder"].joinpath("history.json").write_bytes(history())

    # Retry an older publication after a newer head: same predecessor and clock.
    stable = snapshots(); earlier = cases[1]
    expected = {k:v for k,v in results[1].items() if k not in ("signatures","signature_generation")}
    with ThreadPoolExecutor(max_workers=3) as pool:
        retries = list(pool.map(lambda _: report(earlier), range(3)))
    assert all(json.loads(r) == expected for r in retries) and snapshots() == stable
    assert b"No earlier model review in this PR." in report(cases[0], markdown=True)
    assert b"CONCERN | CLEAN" in report(earlier, markdown=True)

    # The same receipts in another PR and another repository remain separate.
    other = dict(cases[0], number=8, metadata=work / "other-pr.json")
    other["metadata"].write_text(encode(cases[0]["meta"] | {"number":8,"url":"https://github.com/fixture/east/pull/8"}))
    assert json.loads(report(other))["review_comparison"] is None
    west = prepare("fixture/west", 7, 2)
    assert json.loads(report(west))["review_comparison"] is None
    assert len(json.loads(history("fixture/west"))["observations"]) == 1
    assert len(json.loads(history(number=8))["observations"]) == 1
    assert len(observations()) == 3

    # A file reviewed before and over the native input limit now is "not reviewed this time".
    skip_results = []
    for state, mode in ((1, "clean"), (2, "skip0")):
        folder = work / f"east-9-{state}"; folder.mkdir()
        batch = folder / "batch.jsonl"
        batch.write_bytes(run([ROOT / "build/jovovich-pack", "--recall", memory, "fixture/east", "output-rule",
                               "--all", repo, commits[0], commits[state]]))
        answers = folder / "answers.jsonl"; answers.write_bytes(run([ROOT / "build/batch-fixture", "emit", batch, mode]))
        metadata = folder / "pr.json"
        metadata.write_text(encode(dict(number=9, url="https://github.com/fixture/east/pull/9", createdAt="2026-10-01T09:00:00Z",
                                        baseRefOid=commits[0], headRefOid=commits[state])))
        skip_results.append(json.loads(report(dict(batch=batch, answers=answers, scope="fixture/east", metadata=metadata))))
    skipped = skip_results[1]
    assert skipped["summary"]["unreviewed_files"] == 1 and [u["file"] for u in skipped["unreviewed"]] == ["a.c"]
    assert [(f["file"], f["transition"]) for f in skipped["review_comparison"]["files"]] == \
        [("a.c", "not_reviewed_after"), ("z.c", "unchanged_clean")]
    saved = json.loads(history(number=9))["observations"][-1]["evidence"]["review"]
    assert [f["file"] for f in saved["files"]] == ["z.c"] and [u["file"] for u in saved["unreviewed"]] == ["a.c"]

    stable = snapshots()
    for changes in ({"headRefOid":commits[0]}, {"url":"https://github.com/fixture/west/pull/7"}, {"createdAt":"2026-10-02T09:00:00Z"}):
        earlier["metadata"].write_text(encode(earlier["meta"] | changes)); report(earlier,ok=False)
        assert snapshots() == stable
    earlier["metadata"].write_text(encode(earlier["meta"]))
    earlier["answers"].write_bytes(earlier["votes"].splitlines(keepends=True)[0]); report(earlier,ok=False)
    earlier["answers"].write_bytes(earlier["votes"])
    for extra in (("--memory",memory),("--record-pr",earlier["scope"],earlier["metadata"]),("--compare-previous",)):
        report(earlier,record=False,compare=False,extra=extra,ok=False)
    report(earlier,extra=("--snapshot",repo,driver,"z.c"),ok=False)
    assert snapshots() == stable

    # Reject a text-only receipt pretending to be the existing mixed schema,
    # even with a recomputed evidence digest and a valid checkpoint container.
    journal = memory / ("pr-"+hashlib.sha256(b"fixture/east").hexdigest()+"-7.checkpoint")
    intact = journal.read_bytes(); wrong = copy.deepcopy(observations()[0])
    wrong["evidence"]["review"]["schema"] = "jovovich.mixed-review/1"
    run([ROOT / "build/review-history-fixture",journal,"fixture/east",7],(encode(wrong)+"\n").encode())
    damaged = snapshots(); report(earlier,ok=False); assert snapshots() == damaged
    journal.write_bytes(intact)
    before = results[0]["review_observation"]["observation_id"]
    after = results[1]["review_observation"]["observation_id"]
    expected_pair = compare(before,after); expected_history = history()
    repo.rename(work / "repo.offline")
    assert history() == expected_history and compare(before,after) == expected_pair
    assert snapshots() == stable
    (work / "results.json").write_text(encode(dict(native=bool(native),states=[r["summary"]["verdict"] for r in results],
        observations=len(observations()),restarted_processes=True,raw_answers_preserved=True,
        rules_unchanged_by_reports=True,signature_not_a_fact=True,scoped=True,idempotent_concurrent_retries=True))+"\n")
    print(f"PASS: text review restart, exact answers/clocks, signatures, both verdict transitions, scope, concurrent retry, atomic rejection and offline comparison; native={bool(native)}")


def main():
    ap = argparse.ArgumentParser(); ap.add_argument("--native",nargs=2); ap.add_argument("--save",type=Path); args = ap.parse_args()
    if args.save:
        args.save.mkdir(parents=True,exist_ok=False); exercise(args.save.resolve(),args.native)
    else:
        with tempfile.TemporaryDirectory(prefix="jov-text-history-") as temp: exercise(Path(temp),args.native)


if __name__ == "__main__": main()
