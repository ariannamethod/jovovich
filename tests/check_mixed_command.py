#!/usr/bin/env python3
"""One-command mixed review with real Git/AML and explicitly synthetic model scores."""
import copy
import json
import os
from pathlib import Path
import subprocess
import tempfile

from check_visual_batch import ROOT, encode
from check_visual_memory import digest, synthetic


def exercise(work, profile=False):
    repo, memory, visual, app = (work / n for n in ('repo', 'memory', 'visual memory', 'app'))
    for p in (repo, memory, visual, app, app / 'build'): p.mkdir()
    for name in ('aml', 'models'): (app / name).symlink_to(ROOT / name)
    for name in ('jovovich-pack', 'jovovich-replay'): (app / 'build' / name).symlink_to(ROOT / 'build' / name)
    (app / 'build/jovovich-report').symlink_to(ROOT / 'build/report-signature-fixture')
    model = work / 'model'; model.touch()
    counter = work / 'calls'
    stub = app / 'build/jovovich'
    stub.write_text(f'''#!/usr/bin/env python3
import json, os, pathlib, subprocess, sys, tempfile
sys.path.insert(0, {str(ROOT / 'tests')!r})
from check_visual_batch import fake_visual
assert sys.argv[3:5] == ['--json', '--with-visual']
memory = pathlib.Path(sys.argv[5])
with open({str(counter)!r}, 'a') as f: f.write('call\\n')
lines = sys.stdin.buffer.readlines()
fault = os.environ.get('JOV_MIXED_FAULT')
if fault == 'failed': sys.stdout.write('partial answer\\n'); sys.exit(7)
for index, line in enumerate(lines):
    row = json.loads(line)
    if 'visual_request' in row:
        data = fake_visual(row['visual_request'], memory, os.environ.get('JOV_VISUAL_CONCERN') == '1')
        if fault == 'altered':
            value = json.loads(data); value['prompt_sha256'] = '0' * 64
            data = (json.dumps(value) + '\\n').encode()
    else:
        with tempfile.NamedTemporaryFile() as f:
            f.write(line); f.flush()
            data = subprocess.check_output([{str(ROOT / 'build/batch-fixture')!r}, 'emit', f.name, 'clean'])
    sys.stdout.buffer.write(data)
    if fault == 'incomplete': break
''')
    stub.chmod(0o755)

    def run(args, data=None, ok=True, env=None):
        p = subprocess.run([str(x) for x in args], cwd=app, input=data, capture_output=True, env={**os.environ, **(env or {})})
        assert (p.returncode == 0) == ok, (args, p.returncode, p.stderr.decode())
        if not ok: assert not p.stdout
        return p.stdout

    def git(*args): return run(['git', '-C', repo, *args]).decode().strip()
    git('init', '-q'); git('config', 'user.name', 'Mixed command fixture'); git('config', 'user.email', 'fixture@example.invalid')
    (repo / 'RULES.md').write_text('Buttons and program output must say Save.\n')
    (repo / 'COPY.md').write_bytes((repo / 'RULES.md').read_bytes())
    commits, receipts = [], []
    image_path = 'a-screen $(touch PWNED).ppm'
    for i, label in enumerate(('Delete', 'Save', 'Save')):
        (repo / image_path).write_bytes(b'P6\n1 1\n255\n' + bytes((i * 50, 0, 0)))
        (repo / 'panel.html').write_text(f'<button>{label}</button>\n')
        (repo / 'z.c').write_text(f'#include <stdio.h>\nint main(void) {{ puts("{label}"); }}\n')
        git('add', '.'); git('commit', '-qm', f'state {i}'); commits.append(git('rev-parse', 'HEAD'))
        row = dict(id=f'image-{i}', question='Which label?', choice_a='Save', choice_b='Delete',
                   image=dict(path=str(repo / image_path), sha256=digest((repo / image_path).read_bytes())),
                   remember=dict(repository='fixture/east', key='screen', pull_request=7, checkout=str(repo),
                                 commit=commits[i], path=image_path, supersedes=receipts[-1]['sequence'] if receipts else 0))
        receipt = run([ROOT / 'build/visual-memory-fixture', visual], (encode(row)+'\n'+encode(synthetic(row))+'\n').encode())
        receipts.append(json.loads(receipt))
    request = dict(id='screen-change', compare=dict(repository='fixture/east', key='screen', checkout=str(repo),
                   before=receipts[0]['sequence'], after=receipts[1]['sequence'], rules=dict(path='RULES.md',first=1,last=1)))
    requests = work / 'comparisons.jsonl'; requests.write_text(' \t' + encode(request) + ' \n')
    # Mutating the caller's file after capture must not change this run's request.
    pack = app / 'build/jovovich-pack'; pack.unlink()
    pack.write_text(f'''#!/usr/bin/env python3
import os, pathlib, sys
if os.environ.get('JOV_ALTER_REQUESTS'):
    pathlib.Path(os.environ['JOV_ALTER_REQUESTS']).write_text('changed after capture')
os.execv({str(ROOT / 'build/jovovich-pack')!r}, ['jovovich-pack', *sys.argv[1:]])
''')
    pack.chmod(0o755)
    metadata = work / 'pr.json'
    meta = dict(number=7, url='https://github.com/fixture/east/pull/7', createdAt='2026-10-01T09:00:00Z', baseRefOid=commits[0], headRefOid=commits[1])
    metadata.write_text(encode(meta))
    driver = work / 'probe.py'
    driver.write_text('''#!/usr/bin/env python3
import json, subprocess, sys
if sys.argv[1] == 'expect': print('{"metric":"text","required":"Save"}')
else:
    source = subprocess.check_output(['git', '-C', sys.argv[2], 'show', sys.argv[3]+':'+sys.argv[4]]).decode()
    print(json.dumps('Save' if 'puts("Save")' in source or '<button>Save</button>' in source else 'Delete'))
''')
    driver.chmod(0o755)
    config = work / 'profile.json'
    config.write_text(encode(dict(schema='jovovich.repository-profile/1',repository='fixture/east',
        checkout=str(repo),memory=str(memory),model=str(model),tokenizer=str(model),visual_memory=str(visual),
        rule=dict(key='output-rule',path='RULES.md',first=1,last=1),
        probes=[dict(file=f,driver=str(driver),mode=0) for f in ('z.c','panel.html',image_path)])))

    def args(name, remember=False, probe=True):
        if profile:
            return [ROOT/'build/jovovich-review','--profile',config,metadata,work/name,
                    '--with-visual',requests,*(['--remember'] if remember else []),
                    *(['--probe','z.c','--probe','panel.html'] if probe else [])]
        return [ROOT / 'build/jovovich-review', repo, 'fixture/east', metadata, memory, 'output-rule', model, model, work / name,
                '--with-visual', visual, requests, *(['--remember','RULES.md',1,1] if remember else []),
                *(['--probe','z.c',driver,0,'--probe','panel.html',driver,0] if probe else [])]

    def snapshots(): return {str(p):p.read_bytes() for d in (memory,visual) for p in d.glob('*.checkpoint')}
    def calls(): return counter.read_text().count('call') if counter.exists() else 0
    original_visual = (visual / 'visual.checkpoint').read_bytes()
    captured_requests = requests.read_bytes()
    first = json.loads(run(args('first', remember=True), env={'JOV_VISUAL_CONCERN':'1','JOV_ALTER_REQUESTS':str(requests)}))
    assert requests.read_text() == 'changed after capture'
    requests.write_bytes(captured_requests)
    assert first['schema'] == 'jovovich.review-report/2' and first['summary']['verdict'] == 'CONCERN'
    assert first['summary']['reviewed_files'] == 3 and first['visual_summary']['concern_files'] == 1
    assert first['review_comparison'] is None and len(first['signatures']) == 2
    packed = (work / 'first/packed.jsonl').read_bytes().splitlines(keepends=True)
    batch = (work / 'first/batch.jsonl').read_bytes().splitlines(keepends=True)
    assert packed[0] == batch[0] and 'html_state' in json.loads(batch[1])
    for i in (1,2):
        measured = json.loads(batch[i]); assert measured.pop('trace_evidence')
        assert measured == json.loads(packed[i])
        assert batch[i].startswith(packed[i].rstrip()[:-1] + b',"trace_evidence":')
    assert (work / 'first/visual-requests.jsonl').read_bytes() == requests.read_bytes()
    assert [r['scope']['file'] if 'scope' in r else r['comparison']['after']['origin']['source']['path'] for r in first['reviews']] == [image_path,'panel.html','z.c']
    assert first['reviews'][1]['execution']['file_view']['policy'] == 'html-head-paired/1'
    second = json.loads(run(args('second')))
    assert second['summary']['verdict'] == 'CLEAN'
    assert [x['transition'] for x in second['review_comparison']['files']] == ['concern_to_clean','unchanged_clean','unchanged_clean']
    stable = snapshots(); n = calls()
    assert b'VISUAL' in run([ROOT / 'build/jovovich-review','--show',work/'second','--html'])
    assert calls() == n and snapshots() == stable and (visual/'visual.checkpoint').read_bytes() == original_visual
    assert not list(work.rglob('PWNED'))

    # A missing/foreign/duplicate/misbound visual request must stop before inference.
    for i, values in enumerate(([],[request,request],[dict(request, compare=request['compare'] | {'after':receipts[2]['sequence']})],
                               [dict(request, compare=request['compare'] | {'repository':'fixture/west'})])):
        requests.write_text(''.join(encode(r)+'\n' for r in values))
        run(args(f'bad-{i}'),ok=False)
        assert not (work/f'bad-{i}/answers.jsonl.command.json').exists()
        assert calls() == n and snapshots() == stable
    requests.write_text(encode(request)+'\n')
    for name, extra in (('duplicate-option',['--with-visual',*([requests] if profile else [visual,requests])]),
                        ('image-probe',['--probe',image_path,*([] if profile else [driver,0])])):
        run([*args(name),*extra],ok=False)
        assert calls() == n and snapshots() == stable
    metadata.write_text(encode(meta | {'number':8,'url':'https://github.com/fixture/east/pull/8'}))
    run(args('foreign-pr'),ok=False); metadata.write_text(encode(meta))
    assert calls() == n and snapshots() == stable
    for fault in ('failed','incomplete','altered'):
        run(args(fault),ok=False,env={'JOV_MIXED_FAULT':fault})
        assert not (work/fault/'report.json').exists() and snapshots() == stable

    if profile:
        # Bind the image and its comparison to the same source. The two
        # measured rows keep their individual traces and signatures.
        n = calls()
        original = json.loads(config.read_text())
        other = dict(scope='panel.html',key='panel',path='COPY.md',first=1,last=1)
        wrong = dict(other,scope=image_path,key='image')
        config.write_text(encode(dict(original,scoped_rules=[wrong])))
        run(args('wrong-image',remember=True),ok=False)
        assert b'different scoped rule' in (work/'wrong-image/packed.jsonl.stderr').read_bytes()
        assert snapshots()==stable and calls()==n
        config.write_text(encode(dict(original,scoped_rules=[other])))
        scoped = json.loads(run(args('several',remember=True)))
        assert scoped['rule_scope']=='per_file' and len(scoped['signatures'])==2
        assert scoped['visual_facts'][0]['file']==image_path
        assert scoped['visual_facts'][0]['fact']['key']=='output-rule'
        assert [f['reasons'] for f in scoped['review_comparison']['files']]==[[],['rule_changed'],[]]
        assert json.loads(run(args('several-again')))['summary']==scoped['summary']
        assert b'COPY.md' in run([ROOT/'build/jovovich-review','--show',work/'several','--html'])
        config.write_text(encode(original))

    # A PR with only a modified image also runs, without a text/signature pass.
    only = copy.deepcopy(request); only['compare'].update(before=receipts[1]['sequence'],after=receipts[2]['sequence'])
    requests.write_text(encode(only)+'\n'); metadata.write_text(encode(meta | {'baseRefOid':commits[1],'headRefOid':commits[2]}))
    result = json.loads(run(args('image-only',probe=False)))
    assert result['summary']['reviewed_files'] == result['visual_summary']['reviewed_files'] == 1
    assert result['signature_generation'] is None and result['signatures'] == []
    assert (visual/'visual.checkpoint').read_bytes() == original_visual
    print('PASS: one-command mixed text/HTML/image and image-only review, probes/signatures, exact paths, saved requests, restart/history, scoped and failed-stage rejection (synthetic model scores)')


if __name__ == '__main__':
    import sys
    with tempfile.TemporaryDirectory(prefix='jov-mixed-command-') as tmp: exercise(Path(tmp), profile='--profile' in sys.argv)
