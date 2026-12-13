#!/bin/sh
set -eu
root=$(pwd)
work=$(mktemp -d "${TMPDIR:-/tmp}/jov-bench-XXXXXX")
trap 'rm -rf "$work"' EXIT
cd "$work"
mkdir build
ln -s "$root/examples" examples
cat > build/jovovich <<'SH'
#!/bin/sh
set -eu
test "$3" = --json && test "$4" = --canonical-boundaries || exit 1
ref=examples/run-selection/git-answer.jsonl
IFS= read -r fixture < examples/run-selection/git-input.jsonl
# The native reviewer consumes the entire batch before its first answer.
cat > batch.jsonl
count=0
while IFS= read -r row; do
    test "$row" = "$fixture"
    count=$((count + 1))
    case "$1:$count" in
        missing:4) exit 0 ;;
        probability:4) sed 's/"CLEAN":0\.[0-9]*/"CLEAN":0.9/' "$ref" ;;
        hash:4) sed 's/"prompt_sha256":"./"prompt_sha256":"x/g' "$ref" ;;
        truncated:6) tr -d '\n' < "$ref" ;;
        *) cat "$ref" ;;
    esac
done < batch.jsonl
test "$count" = 6
case "$1" in extra) cat "$ref" ;; failed) exit 1 ;; esac
SH
chmod +x build/jovovich
python3 - "$root/build/bench-review" <<'PY'
import json, statistics, subprocess, sys
from pathlib import Path

def run(case):
    # Bound the fixture test if the driver starts waiting for a reply before EOF.
    return subprocess.run([sys.argv[1], case, 'fixture'], capture_output=True, timeout=10)

p = run('ok')
assert p.returncode == 0, p.stderr
assert Path('batch.jsonl').read_bytes() == Path('examples/run-selection/git-input.jsonl').read_bytes() * 6
record = json.loads(p.stdout)
assert record['schema'] == 'jovovich.review-latency/2' and record['batch_size'] == 6
gaps = record['inter_answer_ms']
assert len(gaps) == 5 and min(gaps) >= 0 and record['first_answer_ms'] >= 0
assert statistics.median(gaps) == record['inter_answer_median_ms']
# The six intervals and total are separately rounded to 0.001 ms.
assert abs(record['first_answer_ms'] + sum(gaps) - record['batch_ms']) < 0.004
for case in ('missing', 'probability', 'hash', 'truncated', 'extra', 'failed'):
    p = run(case)
    assert p.returncode != 0 and not p.stdout, case
print('Verified EOF before answers, six-row batch timings and rejection of incomplete or changed runs')
PY
