#!/usr/bin/env python3
"""Saved-report presentation tests. All model records here are synthetic fixtures."""
import copy
from html.parser import HTMLParser
import json
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]
BASE, HEAD = "a" * 40, "b" * 40


def review(file, concern=False):
    return dict(schema_version=1, scope=dict(file=file),
                input=dict(rule_excerpt="Print Save.\n", change_excerpt='--- a/code.c\n+++ b/code.c\n-puts("Delete");\n+puts("Save");\n'),
                choice=dict(verdict="CONCERN" if concern else "CLEAN", probabilities=dict(CONCERN=.75 if concern else .25, CLEAN=.25 if concern else .75)),
                source=dict(base_commit=BASE, head_commit=HEAD), fact=dict(repository="fixture/east"))


def report(rows):
    n = sum(r.get("verdict", r.get("choice", {}).get("verdict")) == "CONCERN" for r in rows)
    return dict(schema="jovovich.review-report/1", scope="all_changed_paths", base_commit=BASE, head_commit=HEAD,
                summary=dict(verdict="CONCERN" if n else "CLEAN", reviewed_files=len(rows), concern_files=n, clean_files=len(rows)-n), reviews=rows)


class Parsed(HTMLParser):
    def __init__(self, source):
        super().__init__(convert_charrefs=True)
        self.tags = []; self.content = []; self.source = []; self.in_source = False
        self.feed(source)

    def handle_starttag(self, tag, attrs):
        self.tags.append((tag, dict(attrs)))
        if dict(attrs).get("id") == "source-json": self.in_source = True

    def handle_endtag(self, tag):
        if tag == "pre": self.in_source = False

    def handle_data(self, data):
        self.content.append(data)
        if self.in_source: self.source.append(data)


def exercise(work):
    source = work / "report.json"; meta = work / "pr.json"
    metadata = dict(number=7, url="https://github.com/fixture/east/pull/7", baseRefOid=BASE, headRefOid=HEAD)
    meta.write_text(json.dumps(metadata))

    def render(value, ok=True, metadata_path=None):
        raw = value if isinstance(value, bytes) else (json.dumps(value, ensure_ascii=False)+"\n").encode()
        source.write_bytes(raw)
        p = subprocess.run([ROOT / "build/jovovich-view", source, *([metadata_path] if metadata_path else [])], capture_output=True, cwd=work)
        assert (p.returncode == 0) == ok, p.stderr.decode()
        assert source.read_bytes() == raw
        if not ok: assert p.stdout == b""; return
        result = Parsed(p.stdout.decode())
        assert "".join(result.source).encode() == raw
        assert not any(tag in ("script", "img", "iframe", "link", "object") for tag, _ in result.tags)
        assert not any(k.startswith("on") for _, attrs in result.tags for k in attrs)
        return result, p.stdout

    original = report([review("a.c"), review("z.c", True)])
    original["signatures"] = [dict(file="z.c", verdict="CONCERN", observed="Delete", required="Save", text='CONCERN: "Delete". Expected: "Save".', status="generated")]
    original["execution_changes"] = [dict(file="z.c", mode=0, metric="text", base="Before", head="Delete", required="Save", head_matches_required=False)]
    original["execution_summary"] = dict(selected_runs=1, met=0, failed=1)
    original["review_comparison"] = None
    parsed, html = render(original, metadata_path=meta)
    visible = "".join(parsed.content)
    assert "fixture/east · PR #7" in visible and "First saved review" in visible
    assert 'CONCERN: "Delete". Expected: "Save".' in visible
    assert "Execution checks · 0 met · 1 failed" in visible
    assert "75.0%" in visible and "25.0%" in visible
    assert render(original, metadata_path=meta)[1] == html
    assert all("open" not in attrs for tag, attrs in parsed.tags if tag == "details")

    nasty = '</pre><script>alert(1)</script><img src="https://invalid/" onerror="x"> & \' Unicode: ё < >\r\t'
    injected = copy.deepcopy(original)
    for r in injected["reviews"]: r["input"]["rule_excerpt"] = nasty
    injected["reviews"][1]["scope"]["file"] = nasty
    injected["reviews"][1]["input"]["change_excerpt"] = nasty
    injected["signatures"][0].update(file=nasty, text=nasty, status="fallback_unfinished")
    injected["execution_changes"][0].update(file=nasty, head=nasty)
    parsed, _ = render(injected)
    assert nasty in "".join(parsed.content) and "Factual fallback" in "".join(parsed.content)

    bad_cases = []
    for mutate in (
        lambda r: r["summary"].update(verdict="CLEAN"),
        lambda r: r["summary"].update(reviewed_files=1),
        lambda r: r["reviews"][0]["choice"]["probabilities"].update(CLEAN=.8),
        lambda r: r["reviews"][0]["source"].update(head_commit="c"*40),
        lambda r: r["signatures"][0].update(file="absent.c"),
        lambda r: r["signatures"].append(r["signatures"][0]),
        lambda r: r["signatures"][0].update(verdict="CLEAN"),
        lambda r: r["signatures"][0].update(status="invented"),
        lambda r: r.update(reviews={}),
        lambda r: r.update(schema="jovovich.review-report/999"),
        lambda r: r["execution_summary"].update(met=2),
        lambda r: r["execution_summary"].update(met=1, failed=0),
        lambda r: r["execution_summary"].update(met=9223372036854775807, failed=9223372036854775807),
        lambda r: r.pop("execution_summary"),
        lambda r: r["execution_changes"][0].update(head_matches_required="false"),
    ):
        value=copy.deepcopy(original); mutate(value); bad_cases.append(value)
    bad_cases += [b"{}\n{}", b'{"schema":1,"schema":1}', b'{"schema":"\xff"}', b'{}\x00', b'']
    bad_cases += [report([review(str(i)) for i in range(65)])]
    for value in bad_cases: render(value, ok=False)
    for changes in (dict(number=8), dict(headRefOid="c"*40), dict(url="https://github.com/fixture/west/pull/7")):
        meta.write_text(json.dumps(metadata | changes)); render(original, ok=False, metadata_path=meta)
    meta.write_text(json.dumps(metadata))

    # Every historical transition has a visible label, including changed conditions
    # and a path which no longer has a current model answer.
    states = ["concern_to_clean", "clean_to_concern", "unchanged_concern", "unchanged_clean", "first_review", "not_reviewed_after", "not_comparable"]
    current=[]; history=[]
    for i, state in enumerate(states):
        name=f"file-{i}.c"; old="CONCERN" if i in (0, 2) else "CLEAN"
        now="CONCERN" if i in (1, 2) else "CLEAN"
        after = None if i == 5 else dict(file_index=len(current), verdict=now)
        if i != 5: current.append(review(name, now == "CONCERN"))
        history.append(dict(file=name, transition=state, before=None if i == 4 else dict(file_index=i,verdict=old), after=after, reasons=["rule_changed"] if i == 6 else []))
    compared=report(current)
    compared["review_comparison"]=dict(schema="jovovich.mixed-review-comparison/1", repository="fixture/east", number=7, files=history, summary={s:1 for s in states})
    parsed, _ = render(compared, metadata_path=meta)
    for label in ("Conditions changed", "Not reviewed after", "First review", "rule_changed", "2 unchanged", "2 verdict changes"):
        assert label in "".join(parsed.content)
    for changes in (dict(transition="unknown"), dict(after=dict(file_index=0,verdict="CONCERN")), dict(file="foreign.c")):
        value=copy.deepcopy(compared);value["review_comparison"]["files"][0].update(changes);render(value,ok=False)
    # A self-consistent count is insufficient if the transition contradicts its votes.
    value=copy.deepcopy(compared)
    value["review_comparison"]["files"][0]["before"]["verdict"]="CLEAN"
    render(value,ok=False)
    for index, key, replacement in ((0,"after",None), (5,"before",None), (6,"reasons",[])):
        value=copy.deepcopy(compared);value["review_comparison"]["files"][index][key]=replacement;render(value,ok=False)
    value=copy.deepcopy(compared)
    value["review_comparison"]["files"].pop(0)
    value["review_comparison"]["summary"]["concern_to_clean"]=0
    render(value,ok=False)

    origin=lambda commit, label: dict(source=dict(path="screen.png",commit=commit),observation=dict(letter="A",choice_a=label,choice_b="Other"))
    visual=dict(schema="jovovich.visual-review/1", verdict="CLEAN",concern=.1,clean=.9,
                comparison=dict(repository="fixture/east",rule=dict(quote="Print Save.\n"),before=dict(origin=origin(BASE,"Delete")),after=dict(origin=origin(HEAD,"Save"))))
    mixed=report([review("a.c"),visual]);mixed.update(schema="jovovich.review-report/2",repository="fixture/east",pull_request=7,visual_summary=dict(reviewed_files=1,concern_files=0,clean_files=1))
    parsed, _ = render(mixed,metadata_path=meta)
    assert "VISUAL · CLEAN" in "".join(parsed.content) and "Image observations" in "".join(parsed.content)
    mixed["visual_summary"]["clean_files"]=0; render(mixed,ok=False)
    extra=copy.deepcopy(original);extra["verified_findings"]=[dict(status="regression",file="z.c")]
    parsed, _ = render(extra)
    assert any("open" in attrs for tag, attrs in parsed.tags if tag == "details")
    print("PASS: saved HTML text/visual views, exact source record, literal hostile text, signatures/fallbacks, all history transitions, metadata binding and atomic rejection (synthetic fixtures)")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="jov-html-") as temp: exercise(Path(temp))
