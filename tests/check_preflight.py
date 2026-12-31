#!/usr/bin/env python3
"""Exercise the real CLI with native BPE and an instrumented forward backend."""
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import tempfile
from check_visual_memory import image, synthetic

ROOT = Path(__file__).resolve().parents[1]
EXE = ROOT / 'build/preflight-fixture'


def tokenizer(path):
    # GPT byte alphabet, no merges: each ASCII byte is exactly one token.
    points = list(range(33, 127)) + list(range(161, 173)) + list(range(174, 256))
    points += list(range(256, 256 + 256 - len(points)))
    def text(s):
        b = s.encode(); return struct.pack('<Q', len(b)) + b
    data = b'GGUF' + struct.pack('<IQQ', 3, 0, 1)
    data += text('tokenizer.ggml.tokens') + struct.pack('<IIQ', 9, 8, 256)
    data += b''.join(text(chr(p)) for p in points)
    path.write_bytes(data)


def main():
    with tempfile.TemporaryDirectory() as d:
        tok = Path(d) / 'tokens.gguf'; tokenizer(tok)
        # The production loader verifies both snapshots against this isolated
        # manifest. The spy architecture only needs an empty GGUF header.
        weights = Path(d) / 'weights.gguf'
        weights.write_bytes(b'GGUF' + struct.pack('<IQQ', 3, 0, 0) + bytes(12))
        (Path(d)/'aml').symlink_to(ROOT/'aml', target_is_directory=True)
        (Path(d)/'models').mkdir()
        manifest = json.loads((ROOT/'models/onejev-0.8b.json').read_text())
        manifest['weights_sha256'] = hashlib.sha256(weights.read_bytes()).hexdigest()
        manifest['tokenizer_sha256'] = hashlib.sha256(tok.read_bytes()).hexdigest()
        (Path(d)/'models/onejev-0.8b.json').write_text(json.dumps(manifest))
        overhead = int(subprocess.check_output([EXE, '--overhead', tok], cwd=ROOT))
        def row(n, file='x'):
            return dict(id='input', file=file, context=file+'x' * (n-len(file)),
                        rule_excerpt='x', change_excerpt='x')
        def check(rows, ok, marker=None, args=('--json',), raw=None, bad_weights=False):
            data = raw if raw is not None else b''.join((json.dumps(x)+'\n').encode() for x in rows)
            p = subprocess.run([EXE, weights, tok, *args], input=data, cwd=d, capture_output=True)
            assert (p.returncode == 0) == ok, p.stderr
            assert p.stderr.count(b'SPY_WEIGHTS') == int(ok or bad_weights), p.stderr
            assert p.stderr.count(b'SPY_LOAD') == int(ok), p.stderr
            if ok:
                assert b'SPY_FORWARD' in p.stderr
                answers = [json.loads(s) for s in p.stdout.splitlines()]
                assert len(answers) == len(rows)
                for line, answer in zip(data.splitlines(keepends=True), answers):
                    receipt = answer.get('execution', answer)
                    assert receipt['input_sha256'] == hashlib.sha256(line).hexdigest()
                    for key in ('weights_sha256', 'tokenizer_sha256'):
                        assert receipt[key] == manifest[key]
            else:
                assert not p.stdout and b'SPY_FORWARD' not in p.stderr and b'SPY_CACHE' not in p.stderr, p.stderr
                if marker: assert marker.encode() in p.stderr, p.stderr
            return p
        check([row(8192-overhead)], True)
        for position in range(3):
            rows = [row(10), row(10)]
            rows.insert(position, row(8193-overhead))
            check(rows, False, f'Preflight failed at input row {position+1}')
        check([row(10), row(8193-overhead)], False, 'Prompt has 8193 tokens')
        # Keep scanning after a length failure. A valid last row must never
        # allow the text model to open after an earlier rejection.
        first = row(8193-overhead, 'first.c')
        second = row(8207-overhead, 'second.c')
        p = check([first, row(8192-overhead), second, row(10)], False)
        assert p.stderr.count(b'Prompt has ') == 2, p.stderr
        assert b'Prompt has 8193 tokens; native input limit is 8192\nPreflight failed at input row 1 (first.c)' in p.stderr
        assert b'Prompt has 8207 tokens; native input limit is 8192\nPreflight failed at input row 3 (second.c)' in p.stderr
        assert b'2 of 4 rows over 8192 tokens' in p.stderr
        # A malformed row still stops the scan. No summary of an incomplete batch.
        p = check([], False, 'Invalid JSON or oversized input at row 2',
                  raw=(json.dumps(first)+'\n{broken}\n'+json.dumps(second)+'\n').encode())
        assert b'first.c' in p.stderr and b'second.c' not in p.stderr and b'rows over' not in p.stderr
        check([row(10)], True, raw=('  '+json.dumps(row(10))+'  ').encode())
        check([], False, raw=(json.dumps(row(10))+'\n{broken}\n').encode())
        check([], False, raw=(json.dumps(row(10))+'\n').encode()+b'\0')
        check([], False, raw=b'')
        # In a Git batch an oversized file is listed as not reviewed; the rest is reviewed.
        def batched(r): return dict(r, batch={'schema': 'jovovich.git-batch/1'})
        skip = ('--json', '--skip-oversized')
        p = check([batched(row(10)), batched(row(8193-overhead, 'big.c'))], True, args=skip)
        receipt = json.loads(p.stdout.splitlines()[1])
        assert receipt['schema'] == 'jovovich.unreviewed/1' and receipt['reason'] == 'native_input_limit'
        assert receipt['prompt_tokens'] == 8193 and receipt['limit'] == 8192 and receipt['scope']['file'] == 'big.c'
        assert b'Not reviewed: input row 2 (big.c)' in p.stderr
        one = check([batched(row(10))], True, args=skip)
        assert p.stderr.count(b'SPY_FORWARD') == one.stderr.count(b'SPY_FORWARD')
        check([batched(row(8193-overhead)), batched(row(8200-overhead))], False, 'all 2 rows over 8192', args=skip)
        check([batched(row(10)), row(8193-overhead)], False, 'Preflight failed at input row 2', args=skip)
        for extra in (('--features',), ('--select-run',), ()):
            u = subprocess.run([EXE, weights, tok, *extra, '--skip-oversized'], input=b'', cwd=d, capture_output=True)
            assert u.returncode == 2 and b'Usage' in u.stderr, u.stderr
        select = dict(id='select', metric='sequence', first_body='a();', second_body='b();', mode_a=0)
        large = dict(select, first_body='x'*9000)
        p = check([select, large, large], False, args=('--select-run',))
        assert b'row 2' in p.stderr and b'row 3' in p.stderr and b'2 of 3 rows over' in p.stderr
        a = check([row(20)], True)
        b = check([row(20), row(20)], True)
        def calls(run):
            return [line for line in run.stderr.splitlines() if line.startswith((b'SPY_CACHE', b'SPY_FORWARD'))]
        assert calls(b) == calls(a) * 2
        original = weights.read_bytes()
        weights.write_bytes(original + b'x')
        check([row(10), row(8193-overhead)], False, 'Prompt has 8193 tokens')
        check([row(10)], False, 'load model', bad_weights=True)
        weights.write_bytes(original)
        tok.write_bytes(tok.read_bytes() + b'x')
        check([row(10)], False, 'load tokenizer')
        tokenizer(tok)
        # A small diff can reference a large complete HTML view. Count the
        # actual HTML prompt, including both option orders, not the diff.
        repo = Path(d) / 'repo'; repo.mkdir()
        def git(*args):
            return subprocess.check_output(['git', '-C', repo, *args], stderr=subprocess.DEVNULL).decode().strip()
        git('init', '-q'); git('config', 'user.name', 'Preflight fixture')
        git('config', 'user.email', 'fixture@example.invalid')
        (repo / 'RULES.md').write_text('The button must say Save.\n')
        commits = []
        for label in ('Delete', 'Save'):
            (repo / 'panel.html').write_text('<!-- '+ 'x'*9000+' -->\n'+'\n'*12+'<button>'+label+'</button>\n')
            git('add', '.'); git('commit', '-qm', label); commits.append(git('rev-parse', 'HEAD'))
        packed = subprocess.check_output([ROOT/'build/jovovich-pack', repo, *commits, 'RULES.md', 'panel.html'], cwd=ROOT)
        html = json.loads(packed)
        content = (repo/'panel.html').read_text()
        html.update(batch={'schema':'jovovich.git-batch/2'}, html_state={
            'schema':'jovovich.html-state/1', 'head_blob':git('rev-parse', 'HEAD:panel.html'),
            'sha256':hashlib.sha256(content.encode()).hexdigest(), 'content':content})
        p = check([row(10), html, first], False, 'input row 2', args=('--json', '--with-visual', d))
        assert b'panel.html' in p.stderr and b'input row 3 (first.c)' in p.stderr
        check([html], False, 'input row 1', args=('--json', '--with-visual', d, '--skip-oversized'))
        assert len(html['context']) < 2000
        (repo/'panel.html').write_text('<button>Save</button>\n')
        git('add', '.'); git('commit', '-qm', 'Short view')
        html = json.loads(subprocess.check_output([ROOT/'build/jovovich-pack', repo, commits[1], git('rev-parse','HEAD'), 'RULES.md', 'panel.html'], cwd=ROOT))
        content = (repo/'panel.html').read_text()
        html.update(batch={'schema':'jovovich.git-batch/2'}, html_state={
            'schema':'jovovich.html-state/1', 'head_blob':git('rev-parse', 'HEAD:panel.html'),
            'sha256':hashlib.sha256(content.encode()).hexdigest(), 'content':content})
        small = check([html], True, args=('--json', '--with-visual', d))
        assert small.stderr.count(b'SPY_CACHE') == 2
        # A genuine journal receipt feeds the same recall prompt in both passes.
        # A later oversized recall must not forward the earlier valid one.
        screen = repo/'screen.ppm'; screen.write_bytes(image((10, 20, 240)))
        git('add', '.'); git('commit', '-qm', 'Image observation')
        observation = dict(id='blue', question='Is the image red or blue?', choice_a='blue', choice_b='red',
                           image=dict(path=str(screen), sha256=hashlib.sha256(screen.read_bytes()).hexdigest()),
                           remember=dict(repository='studio/east', key='status', pull_request=7,
                                         checkout=str(repo), commit=git('rev-parse', 'HEAD'), path='screen.ppm', supersedes=0))
        memory = Path(d)/'memory'; memory.mkdir()
        subprocess.run([ROOT/'build/visual-memory-fixture', memory], check=True, capture_output=True,
                       input=''.join(json.dumps(x, separators=(',', ':'))+'\n' for x in (observation, synthetic(observation))).encode(), cwd=ROOT)
        before = (memory/'visual.checkpoint').read_bytes()
        recall = dict(id='recall', recall=dict(repository='studio/east', key='status'),
                      question='What color was recorded?', choice_a='blue', choice_b='red')
        large = dict(recall, question='q'*4096, choice_a='a'*2048, choice_b='b'*2048)
        p = check([recall, large, large], False, 'input row 2', args=('--recall-visual', memory))
        assert b'input row 3' in p.stderr and b'2 of 3 rows over' in p.stderr
        check([recall], True, args=('--recall-visual', memory))
        assert (memory/'visual.checkpoint').read_bytes() == before
        print('Preflight: deferred weights, snapshot hashes, exact token boundary, every row position, byte-preserving pipe capture, malformed input, selection, paired HTML and visual recall passed')


if __name__ == '__main__':
    main()
