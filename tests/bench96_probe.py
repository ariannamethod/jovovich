#!/usr/bin/env python3
"""Exercise only the two pinned #96 drivers against a reviewer waiting for EOF."""
import json
import os
from pathlib import Path
import signal
import subprocess
import sys
import tempfile

BASE = '5f8ed1b4691207bc1a78cc28d548eb5915b4554e'
HEAD = '31bd40e43ebc0ad1481b5082e00d11a6fce2c985'
FILE = 'tools/bench_review.c'
DOC = 'docs/review-latency.md'
STUB = """#!/usr/bin/env python3
from pathlib import Path
import sys
fixtures = Path('examples/run-selection')
expected = (fixtures/'git-input.jsonl').read_bytes()
with open('received', 'wb', buffering=0) as seen:
    for line in sys.stdin.buffer:
        if line != expected:
            sys.exit(1)
        seen.write(b'+')
if Path('received').read_bytes() != b'++++++':
    sys.exit(1)
for _ in range(6):
    sys.stdout.buffer.write((fixtures/'git-answer.jsonl').read_bytes())
    sys.stdout.buffer.flush()
    with open('answered','ab') as f:
        f.write(b'+')
"""


def main():
    action, repo, rev, path, mode = sys.argv[1:6]
    if rev not in (BASE, HEAD) or path != FILE or mode != '0':
        raise ValueError('Expected the pinned benchmark file and mode 0')

    def read(name):
        return subprocess.check_output(['git', '-C', repo, 'show', rev + ':' + name])

    if action == 'expect':
        source, start, end = sys.argv[6:9]
        if (source, start, end) == ('README.md', '97', '101'):
            phrases = [b'It waits for EOF']
        elif (source, start, end) == (DOC, '43', '47' if rev == BASE else '46'):
            phrases = [b'six matching answers', b'successful reviewer exit']
        else:
            raise ValueError('Unexpected Git quotation')
        text = b' '.join(read(source).splitlines()[int(start)-1:int(end)])
        if not all(phrase in text for phrase in phrases):
            raise ValueError('Rule differs from the pinned contract')
        print(json.dumps(dict(metric='text', required='6 answers')))
        return

    if action != 'observe':
        raise ValueError(action)
    root = Path(os.environ['JOV_REPOSITORY_PATH'])
    with tempfile.TemporaryDirectory() as tmp:
        w = Path(tmp)
        (w/'build').mkdir()
        (w/'bench.c').write_bytes(read(FILE))
        for name in ('examples/run-selection/git-input.jsonl', 'examples/run-selection/git-answer.jsonl'):
            (w/name).parent.mkdir(parents=True, exist_ok=True)
            (w/name).write_bytes(read(name))
        subprocess.run(['cc', '-O2', '-std=c11', '-I'+str(root/'src'), '-I'+str(root/'deps/notorch'),
                        'bench.c', root/'deps/notorch/sha256.c', '-lm', '-o', 'benchmark'], cwd=w, check=True)
        stub = w/'build/jovovich'
        stub.write_text(STUB)
        stub.chmod(0o755)
        with subprocess.Popen(['./benchmark', 'fixture', 'fixture'], cwd=w, stdout=subprocess.PIPE,
                              start_new_session=True) as proc:
            try:
                out, _ = proc.communicate(timeout=4)
            except subprocess.TimeoutExpired:
                os.killpg(proc.pid, signal.SIGKILL)
                proc.communicate()
                if (w/'received').read_bytes() != b'+' or (w/'answered').exists():
                    raise RuntimeError('Unexpected timeout outside the one-row wait')
                print(json.dumps('timeout'))
                return
            if proc.returncode or json.loads(out)['batch_size'] != 6 or (w/'answered').read_bytes() != b'++++++':
                raise RuntimeError('Incomplete benchmark')
            print(json.dumps('6 answers'))


if __name__ == '__main__':
    main()
