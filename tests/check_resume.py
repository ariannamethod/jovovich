#!/usr/bin/env python3
"""Resume real Git/AML pipelines with synthetic model scores and injected exits."""
import fcntl
import json
import os
from pathlib import Path
import signal
import subprocess
import tempfile
import time

from check_review_command import ROOT, exercise as prepare
from check_mixed_command import exercise as prepare_mixed


def exercise(w):
    prepare(w)
    app=w/'app';memory=w/'memory';counter=w/'model-calls'
    def run(args,ok=True,env=None,cwd=app):
        p=subprocess.run([str(x) for x in args],cwd=cwd,capture_output=True,env={**os.environ,**(env or {})})
        assert (p.returncode==0)==ok,(args,p.returncode,p.stderr.decode())
        if not ok:assert not p.stdout
        return p.stdout
    def resume(old,new,ok=True,**kw):return run([ROOT/'build/jovovich-review','--resume',w/old,w/new],ok=ok,**kw)
    def calls():return counter.read_text().count('call')
    def snapshots(d):return {p.name:p.read_bytes() for p in d.iterdir() if p.is_file()}
    def journals():return {p.name:p.read_bytes() for p in memory.glob('*.checkpoint')}
    def args(name):
        return [ROOT/'build/jovovich-review',w/'repo with spaces','fixture/east',w/'metadata.json',memory,'output-rule',
                w/'model',w/'model',w/name,'--probe','z $(touch PWNED).c',w/'driver with spaces.py',0]

    for old in ('probe-failed','model-failed','model-killed','model-overflow','cancelled'):
        saved=snapshots(w/old);n=calls()
        result=json.loads(resume(old,'resumed-'+old))
        assert result['summary']['verdict']=='CONCERN' and calls()==n+1
        assert snapshots(w/old)==saved
        stable=journals();n=calls()
        assert json.loads(resume('resumed-'+old,'copied-'+old))==result
        assert calls()==n and journals()==stable
    # These answers had already been committed by the explicit reporting retry.
    saved=snapshots(w/'signature-failed');stable=journals();n=calls()
    raw=resume('signature-failed','resumed-report')
    assert calls()==n and journals()==stable and snapshots(w/'signature-failed')==saved
    assert (w/'resumed-report/answers.jsonl').read_bytes()==(w/'signature-failed/answers.jsonl').read_bytes()
    # A successful model exit with incomplete answers remains the same failed
    # evidence. Resume must not silently replace it with a new model answer.
    stable=journals();n=calls();resume('model-incomplete','still-incomplete',ok=False)
    assert calls()==n and journals()==stable

    # A packer can commit the rule and lose its stdout. Retrying is idempotent.
    pack=app/'build/jovovich-pack';pack.unlink()
    pack.write_text(f'''#!/usr/bin/env python3
import os,subprocess,sys
p=subprocess.run([{str(ROOT/'build/jovovich-pack')!r},*sys.argv[1:]],capture_output=True)
sys.stdout.buffer.write(p.stdout);sys.stderr.buffer.write(p.stderr)
sys.exit(7 if os.environ.get('RESUME_FAIL_PACK') else p.returncode)
''');pack.chmod(0o755)
    first=args('lost-pack');first[5]='resume-new-rule';first+=['--remember','RULES.md',1,1]
    run(first,ok=False,env={'RESUME_FAIL_PACK':'1'});rules=(memory/'rules.checkpoint').read_bytes()
    assert json.loads(resume('lost-pack','packed-again'))['summary']['reviewed_files']==2
    assert (memory/'rules.checkpoint').read_bytes()==rules

    # Keep the first completed probe when the second probe fails.
    probe_counter=w/'probe-calls';driver=w/'two-probes.py'
    driver.write_text(f'''#!/usr/bin/env python3
import os,pathlib,subprocess,sys
with open({str(probe_counter)!r},'a') as f:f.write(sys.argv[4]+'\\n')
if os.environ.get('RESUME_FAIL_SECOND') and sys.argv[4].startswith('z '):sys.exit(7)
os.execv({str(w/'driver with spaces.py')!r},[{str(w/'driver with spaces.py')!r},*sys.argv[1:]])
''');driver.chmod(0o755)
    first=args('two-probes')[:-4]+['--probe','a.c',driver,0,'--probe','z $(touch PWNED).c',driver,0]
    run(first,ok=False,env={'RESUME_FAIL_SECOND':'1'})
    before=probe_counter.read_text().splitlines();saved=(w/'two-probes/probe-01.jsonl').read_bytes()
    resume('two-probes','two-probes-resumed')
    after=probe_counter.read_text().splitlines()
    assert before.count('a.c')==after.count('a.c')==3
    assert (w/'two-probes-resumed/probe-01.jsonl').read_bytes()==saved

    # Every sealed byte matters, even when the report already exists.
    stable=journals();n=calls();source=w/'first'
    for i,name in enumerate(('pr.json','request.json','packed.jsonl','batch.jsonl','answers.jsonl','report.json','probe-01.jsonl')):
        p=source/name;original=p.read_bytes();p.write_bytes(original+b' ')
        resume('first',f'changed-{i}',ok=False);assert not (w/f'changed-{i}').exists()
        p.write_bytes(original)
    p=source/'answers.jsonl';original=p.read_bytes();p.unlink();p.symlink_to(w/'first/batch.jsonl')
    resume('first','symlink',ok=False);p.unlink();p.write_bytes(original)
    p=source/'resume.json';original=p.read_bytes();data=json.loads(original)
    for i,edited in enumerate(({},dict(data,schema='wrong/1'),dict(data,files=data['files']*2),
                              dict(data,files=[dict(name='../escape',sha256='0'*64)]))):
        p.write_text(json.dumps(edited));resume('first',f'bad-checkpoint-{i}',ok=False)
    p.write_bytes(original)
    lock=source/'run.lock';lock.unlink();os.mkfifo(lock)
    resume('first','fifo-lock',ok=False);lock.unlink();lock.touch()
    resume('first','wrong-cwd',ok=False,cwd=w)
    legacy=w/'legacy';legacy.mkdir();resume('legacy','legacy-retry',ok=False)
    assert calls()==n and journals()==stable

    # SIGKILL of the command must not unlock an orphaned inference process.
    (w/'pid').unlink(missing_ok=True)
    p=subprocess.Popen([str(x) for x in args('active')],cwd=app,stdout=subprocess.PIPE,stderr=subprocess.PIPE,
                       env={**os.environ,'JOV_COMMAND_TEST_FAULT':'cancel'})
    deadline=time.monotonic()+10
    while not (w/'pid').exists() and p.poll() is None and time.monotonic()<deadline:time.sleep(.02)
    assert (w/'pid').exists()
    resume('active','while-active',ok=False);assert not (w/'while-active').exists()
    p.kill();p.communicate(timeout=10)
    resume('active','while-orphan-active',ok=False);assert not (w/'while-orphan-active').exists()
    os.kill(int((w/'pid').read_text()),signal.SIGKILL)
    with (w/'active/run.lock').open() as lock:
        deadline=time.monotonic()+5
        while True:
            try:fcntl.flock(lock,fcntl.LOCK_EX|fcntl.LOCK_NB);break
            except BlockingIOError:
                assert time.monotonic()<deadline;time.sleep(.02)
    resume('active','after-orphan')
    # A completed run stays usable after the model and driver paths disappear.
    (w/'model').unlink();(w/'driver with spaces.py').unlink();n=calls();stable=journals()
    assert resume('resumed-report','complete-offline')==raw
    assert calls()==n and journals()==stable
    print('PASS: checkpoint resume at pack/probe/model/report, retained source attempts, exact answer reuse, rule/history idempotence, corruption refusal and active/orphan locks (synthetic scores)')


def mixed(w):
    prepare_mixed(w,profile=True)
    app=w/'app';calls=w/'calls'
    source=w/'failed';saved={p.name:p.read_bytes() for p in source.iterdir() if p.is_file()}
    before=calls.read_text().count('call')
    for p in ('profile.json','pr.json','comparisons.jsonl'):(w/p).unlink()
    p=subprocess.run([str(ROOT/'build/jovovich-review'),'--resume',str(source),str(w/'resumed')],cwd=app,capture_output=True)
    assert p.returncode==0,p.stderr.decode()
    report=json.loads(p.stdout)
    assert report['summary']['reviewed_files']==3 and report['visual_summary']['reviewed_files']==1
    assert calls.read_text().count('call')==before+1
    assert {p.name:p.read_bytes() for p in source.iterdir() if p.is_file()}==saved
    for name in ('batch.jsonl','visual-requests.jsonl','profile.json','pr.json'):
        assert (source/name).read_bytes()==(w/'resumed'/name).read_bytes()
    print('PASS: mixed profile resume uses captured PR/profile/image requests after original inputs are removed')


if __name__=='__main__':
    with tempfile.TemporaryDirectory(prefix='jov-resume-') as d:exercise(Path(d))
    with tempfile.TemporaryDirectory(prefix='jov-resume-mixed-') as d:mixed(Path(d))
