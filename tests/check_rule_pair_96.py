#!/usr/bin/env python3
"""Repeat both directions of #96. Use --prepare-only for Git/AML and real probes alone."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import tempfile

from bench96_probe import BASE, HEAD, FILE, DOC

ROOT = Path(__file__).resolve().parents[1]
PROBE = ROOT/'tests/bench96_probe.py'
PACK = ROOT/'build/jovovich-pack'
REPLAY = ROOT/'build/jovovich-replay'
SCOPE = 'ariannamethod/jovovich'


def sha(data):
    return hashlib.sha256(data).hexdigest()


def run(*args, data=b''):
    return subprocess.check_output(list(map(str, args)), input=data, cwd=ROOT)


def prepare(w):
    cases, rows = [], []
    for direction, base, head, expected in [('repair', BASE, HEAD, 'CLEAN'), ('reversal', HEAD, BASE, 'CONCERN')]:
        memory = w/direction
        memory.mkdir()
        examined = {}
        for label, path, first, last in [('R', 'README.md', 97, 101), ('D', DOC, 43, 47 if base == BASE else 46)]:
            saved = run(PACK, '--remember', memory, SCOPE, label, ROOT, base, head, path, FILE, first, last)
            recalled = run(PACK, '--recall', memory, SCOPE, label, '--require-rule', path, first, last,
                           ROOT, base, head, FILE)
            if recalled != saved:
                raise RuntimeError('Fresh AML read differs for ' + label)
            inp = run(REPLAY, 'probe', ROOT, PROBE, 0, data=recalled)
            obs = json.loads(inp)['trace_evidence']['runs']
            before, after = ('timeout', '6 answers') if base == BASE else ('6 answers', 'timeout')
            if obs != [dict(mode=0, base=before, head=after, required='6 answers')]:
                raise RuntimeError('Execution differs from the declared control')
            examined[label] = inp
        for order in ('R', 'D', 'RD', 'DR'):
            row = examined.get(order)
            if not row:
                row = run(REPLAY, 'pair', ROOT, '--memory', memory,
                          data=b''.join(examined[x] for x in order))
            cases.append(dict(direction=direction, order=order, expected=expected, input_sha256=sha(row)))
            rows.append(row)
    (w/'batch.jsonl').write_bytes(b''.join(rows))
    protocol = dict(file=FILE, base=BASE, head=HEAD, probe_sha256=sha(PROBE.read_bytes()),
                    model=json.loads((ROOT/'models/onejev-0.8b.json').read_bytes()), cases=cases)
    (w/'protocol.json').write_text(json.dumps(protocol, indent=2)+'\n')
    return rows, cases, protocol['model']


def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--work', type=Path, help='new output directory')
    ap.add_argument('--weights', type=Path, default=Path(os.getenv('JOVOVICH_WEIGHTS', Path.home()/'Downloads')))
    ap.add_argument('--prepare-only', action='store_true')
    ap.add_argument('--each', action='store_true', help='load one reviewer process per input')
    args = ap.parse_args()
    weights = args.weights.expanduser().resolve()
    model, tok = weights/'jovovich.gguf', weights/'tokenizer.gguf'
    if not args.prepare_only and not (model.is_file() and tok.is_file()):
        ap.error('Set --weights to a directory containing jovovich.gguf and tokenizer.gguf')
    if args.work:
        w = args.work.resolve()
        w.mkdir(parents=True)
    else:
        w = Path(tempfile.mkdtemp(prefix='pair96-', dir=ROOT/'build'))
    print('Run directory:', w, flush=True)
    rows, cases, manifest = prepare(w)
    print('Verified both Git sources, AML recall and the four execution probes.', flush=True)
    if args.prepare_only:
        return
    cmd = [ROOT/'build/jovovich', model, tok, '--json']
    print('R = README, D = benchmark documentation. Columns show P(CONCERN) and the file verdict.', flush=True)
    results = []
    with (w/'answers.jsonl').open('wb') as out:
        groups = [[r] for r in rows] if args.each else [rows]
        for group in groups:
            target = len(results) + len(group)
            with tempfile.TemporaryFile() as inp:
                inp.write(b''.join(group))
                inp.seek(0)
                with subprocess.Popen(cmd, cwd=ROOT, stdin=inp, stdout=subprocess.PIPE) as proc:
                    for line in proc.stdout:
                        index = len(results)
                        if index >= len(rows):
                            raise RuntimeError('Unexpected extra answer')
                        answer, row, case = json.loads(line), json.loads(rows[index]), cases[index]
                        receipt = answer['execution']
                        choice = answer['choice']
                        if (answer['id'] != row['id'] or answer['source'] != row['source']
                                or receipt['input_sha256'] != case['input_sha256']
                                or any(receipt[key] != manifest[key] for key in ('weights_sha256','tokenizer_sha256'))
                                or any(answer['input'][k] != row[k] for k in ('context','change_excerpt','rule_excerpt'))
                                or answer.get('fact') != row.get('fact')):
                            raise RuntimeError('Answer provenance mismatch')
                        trace = receipt['trace_witness']
                        actual = row['trace_evidence']['runs'][0]['head']
                        if (trace['runs'] != 1 or trace['differing'] != 1 or
                                f'Observed output text = "{actual}"' not in trace['observation']):
                            raise RuntimeError('Probe observation missing from the model input')
                        out.write(line)
                        out.flush()
                        score = choice['probabilities']['CONCERN']
                        print(f"{case['direction']:8}  {case['order']:2}  {score:.6%}  {choice['verdict']}", flush=True)
                        results.append(dict(**case, **choice))
                    if proc.wait() or len(results) != target:
                        raise RuntimeError('Incomplete inference')
    (w/'results.json').write_text(json.dumps(results, indent=2)+'\n')
    for order in ('R','D','RD','DR'):
        correct = sum(c['expected']==c['verdict'] for c in results if c['order']==order)
        print(f'{order}: {correct}/2 expected decisions')


if __name__ == '__main__':
    main()
