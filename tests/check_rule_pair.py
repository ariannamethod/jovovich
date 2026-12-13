#!/usr/bin/env python3
"""Two independent Git quotations, the real AML prompt and a spy forward pass."""
import hashlib
import json
from pathlib import Path
import subprocess
import tempfile

from check_preflight import tokenizer

ROOT = Path(__file__).resolve().parents[1]
PACK = ROOT / 'build/jovovich-pack'
REPLAY = ROOT / 'build/jovovich-replay'
SPY = ROOT / 'build/preflight-fixture'


def encoded(obj):
    return (json.dumps(obj, separators=(',', ':'), ensure_ascii=False) + '\n').encode()


def invoke(args, data=b'', ok=True, cwd=ROOT):
    result = subprocess.run(list(map(str, args)), cwd=cwd, input=data, capture_output=True)
    assert (result.returncode == 0) == ok, (args, result.stderr)
    if not ok:
        assert not result.stdout, args
    return result


def check(w):
    repo = w / 'two sources'
    mem = w / 'memory'
    mem.mkdir()
    invoke(['git', 'init', '-q', repo])

    def git(*args):
        return invoke(['git', '-C', repo, *args]).stdout.decode().strip()

    git('config', 'user.email', 'test@example.org')
    git('config', 'user.name', 'Reviewer')
    (repo/'README').write_text('Keep a newline.\nRead to EOF.\n')
    (repo/'SPEC').write_text('Keep a newline.\nReturn six answers.\n')
    for x in ('a', 'b'):
        (repo/x).write_text('before\n')
    git('add', '.')
    git('commit', '-qm', 'base')
    base = git('rev-parse', 'HEAD')
    for x in ('a', 'b'):
        (repo/x).write_text('after\n')
    git('commit', '-qam', 'head')
    head = git('rev-parse', 'HEAD')

    def pack(path, line, file='a', remember=None, recall=False, scope='demo/repo'):
        opts = [] if not remember else ['--recall' if recall else '--remember', mem, scope, remember]
        tail = [file] if recall else [path, file, line, line]
        return invoke([PACK, *opts, repo, base, head, *tail]).stdout

    def pair(*rows, memory=False, ok=True):
        options = ['--memory', mem] if memory else []
        return invoke([REPLAY, 'pair', repo, *options], b''.join(rows), ok=ok).stdout

    a, b = pack('README', 2), pack('SPEC', 2)
    plain = pair(a, b)
    joint = json.loads(plain)
    assert joint['rule_excerpt'] == 'Read to EOF.\n\nReturn six answers.\n'
    assert joint['source']['first']['source'] == json.loads(a)['source']
    assert joint['source']['second']['source'] == json.loads(b)['source']
    assert json.loads(pair(b, a))['id'] != joint['id']
    # Same text from distinct sources keeps separate identities.
    c, d = pack('README', 1), pack('SPEC', 1)
    left, right = json.loads(pair(c, d)), json.loads(pair(d, c))
    assert left['context'] == right['context'] and left['id'] != right['id']
    pair(a, c)
    for rows in ((), (a,), (a,b,a), (a,a), (a,pack('SPEC', 2, 'b')),
                 (a,invoke([PACK, repo, head, base, 'SPEC', 'a', 2, 2]).stdout)):
        pair(*rows, ok=False)
    forged = json.loads(b)
    forged['source']['rule_last_line'] = 3
    pair(a, encoded(forged), ok=False)
    modified = json.loads(b)
    modified['source']['rules_blob'] = 'f' * len(head)
    pair(a, encoded(modified), ok=False)
    batch = invoke([PACK, '--all', repo, base, head, 'SPEC', 2, 2]).stdout
    pair(a, batch.splitlines(keepends=True)[0], ok=False)

    first, second = pack('README', 2, remember='eof'), pack('SPEC', 2, remember='count')
    remembered = pair(first, second, memory=True)
    assert pair(pack(None,None,remember='eof',recall=True),
                pack(None,None,remember='count',recall=True), memory=True) == remembered
    pair(first, second, ok=False)
    pair(first, b, memory=True, ok=False)
    other = pack('SPEC', 2, remember='count',scope='demo/other')
    pair(first, other, memory=True, ok=False)
    bad = json.loads(second)
    bad['fact']['sequence'] += 1
    pair(first, encoded(bad), memory=True, ok=False)

    driver = w / 'probe'
    driver.write_text("""#!/bin/sh
if [ "$1" = expect ]; then echo '{"metric":"text","required":"six"}'
elif [ "$3" = '""" + base + """' ]; then echo '"timeout"'
else echo '"six"'
fi
""")
    driver.chmod(0o755)
    probe = [REPLAY, 'probe', repo, driver, 0]
    x, y = (invoke(probe, row).stdout for row in (first, second))
    both = pair(x, y, memory=True)
    pair(x, second, memory=True, ok=False)
    for field in ('head', 'required', 'mode', 'harness_sha256'):
        bad = json.loads(y)
        tr = bad['trace_evidence']
        if field == 'harness_sha256':
            tr[field] = '0' * 64
        else:
            tr['runs'][0][field] = 1 if field == 'mode' else 'different'
        pair(x, encoded(bad), memory=True, ok=False)

    # Real preflight, with a tiny GGUF fixture. Corruption in row two must
    # stop the entire batch before the model is even opened.
    tok, weights = w/'tokens.gguf', w/'model.gguf'
    tokenizer(tok)
    weights.write_bytes(b'GGUF' + (3).to_bytes(4, 'little') + bytes(28))
    (w/'aml').symlink_to(ROOT/'aml',target_is_directory=True)
    (w/'models').mkdir()
    manifest = json.loads((ROOT/'models/onejev-0.8b.json').read_bytes())
    for key, path in [('weights_sha256', weights), ('tokenizer_sha256', tok)]:
        manifest[key] = hashlib.sha256(path.read_bytes()).hexdigest()
    (w/'models/onejev-0.8b.json').write_bytes(encoded(manifest))
    run = [SPY, weights, tok, '--json']
    answers = invoke(run, plain + both, cwd=w).stdout.splitlines()
    assert len(answers) == 2
    for inp, ans in zip((plain, both), answers):
        data, answer = json.loads(inp), json.loads(ans)
        assert answer['source'] == data['source'] and answer['id'] == data['id']
        assert answer['input']['rule_excerpt'] == data['rule_excerpt']
        assert answer['execution']['input_sha256'] == hashlib.sha256(inp).hexdigest()
    md = invoke(run[:-1], both, cwd=w).stdout
    assert b'README' in md and b'SPEC' in md and b'receipt 2' in md
    trace = json.loads(answers[1])['execution']['trace_witness']
    assert trace['runs'] == trace['differing'] == 1
    assert 'Observed output text = "six"' in trace['observation']
    for keys in ('id', 'context', 'change_excerpt', 'rule_excerpt', 'source.second.rule_excerpt',
                 'source.second.source.rules_path','source.second.fact.key',
                 'source.first.source.rules_blob','source.base_commit','trace_evidence.review_id'):
        bad = json.loads(both)
        obj = bad
        *parts, key = keys.split('.')
        for part in parts:
            obj = obj[part]
        obj[key] = 'changed'
        rejected = invoke(run, plain + encoded(bad), ok=False, cwd=w)
        assert b'SPY_WEIGHTS' not in rejected.stderr
    for drop in (False, True):
        bad = json.loads(both)
        if drop:
            del bad['source']
        else:
            bad['source']['third'] = bad['source']['first']
        assert b'SPY_WEIGHTS' not in invoke(run, encoded(bad), ok=False, cwd=w).stderr
    print('PASS joint Git rules, AML recall, probe agreement and atomic preflight')


if __name__ == '__main__':
    with tempfile.TemporaryDirectory() as temp:
        check(Path(temp))
