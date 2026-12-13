#!/usr/bin/env python3
"""Opt-in native acceptance on JOVOVICH's historical #46 and #72 code.

#46 covers src/pack.c in both directions. #72 covers its final corrective
commit, whose complete changed-path set is one shell test. Reverse pairs are
explicit regression controls, not historical PR submissions. Requires a full
clone, the native build, original weights, and an explicit jq 1.8.1 executable.
"""
import argparse
import hashlib
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

IS_DRIVER=len(sys.argv)>1 and sys.argv[1] in ('observe','expect')
# Replay executes the captured driver through /dev/fd; its environment carries
# the original checkout explicitly, independently of the executable pathname.
ROOT=Path(os.environ['JOV_REPOSITORY_PATH']).resolve() if IS_DRIVER else Path(__file__).resolve().parents[1]
SCOPE='ariannamethod/jovovich'
PACK_BASE='6e9b243ced13ca26d0aba54a1d8dfeaabdd6f818'
PACK_HEAD='ca6c2493c47034d513ad9100728fad39108b46b1'
TEST_BASE='67d3ba5dfae5236d53111e6c5ae633571062b262'
TEST_HEAD='019a72b2c96983271463e3a2255781eb71d3ae40'
TEST_FILE='tests/check_snapshot_history.sh'


def sha(path):
    h=hashlib.sha256()
    with Path(path).open('rb') as f:
        for b in iter(lambda:f.read(1024*1024),b''):h.update(b)
    return h.hexdigest()


def driver():
    action,repo,rev,file,mode=sys.argv[1:6]
    assert file==TEST_FILE and mode=='0' and rev in (TEST_BASE,TEST_HEAD)
    if action=='expect':
        assert sys.argv[6:9]==[TEST_FILE,'82','82']
        quote=subprocess.check_output(['git','-C',repo,'show',rev+':'+file]).splitlines()[81]
        assert quote==b'# A saved view of the exact fix stays reproducible after a new receipt arrives.'
        print(json.dumps({'metric':'text','required':'exit 0'}));return
    assert action=='observe'
    code=subprocess.check_output(['git','-C',repo,'show',rev+':'+file])
    with tempfile.TemporaryDirectory() as d:
        script=Path(d)/'check.sh';script.write_bytes(code)
        p=subprocess.run(['sh',script],cwd=ROOT,capture_output=True)
    if p.returncode:
        assert p.returncode==5 and b'Cannot index boolean with string "before"' in p.stderr,p.stderr
    else:assert b'Snapshot history:' in p.stdout,p.stdout
    w=Path(os.environ['JOV_HISTORY_WORK'])/'probes';w.mkdir(exist_ok=True)
    (w/(rev+'.stdout')).write_bytes(p.stdout);(w/(rev+'.stderr')).write_bytes(p.stderr)
    print(json.dumps('exit '+str(p.returncode)))


def exercise(w,model,tokenizer,jq):
    assert subprocess.check_output([jq,'--version']).strip()==b'jq-1.8.1'
    w.mkdir(parents=True,exist_ok=False)
    for name in ('bin','memory','tmp'):(w/name).mkdir()
    (w/'bin/jq').symlink_to(jq)
    memory=w/'memory'
    env={**os.environ,'PATH':str(w/'bin')+':'+os.environ['PATH'],'JOV_HISTORY_WORK':str(w),
         'OPENBLAS_NUM_THREADS':'1','NT_ATTN_THREADS':'1','NT_GGUF_MMAP':'lazy','TMPDIR':str(w/'tmp')}
    def run(args,name,data=None,ok=True,cwd=ROOT):
        p=subprocess.run([str(x) for x in args],cwd=cwd,env=env,input=data,capture_output=True)
        (w/(name+'.stdout')).write_bytes(p.stdout);(w/(name+'.stderr')).write_bytes(p.stderr)
        (w/(name+'.command.json')).write_text(json.dumps({'argv':[str(x) for x in args],'cwd':str(cwd),'returncode':p.returncode})+'\n')
        assert (p.returncode==0)==ok,(name,p.returncode,p.stderr.decode())
        return p.stdout
    def journals():return {p.name:p.read_bytes() for p in memory.glob('*.checkpoint')}
    def history():return json.loads(run([ROOT/'build/jovovich-replay','history',memory,SCOPE,72],'history'))['observations']
    # The prerequisite native build supplies the libraries in the chosen backend.
    # Build this test-only executable without reconfiguring those dependencies.
    run(['make','-o','native-deps','build/batch-fixture'],'build-fixture')
    protocol={'source_commit':subprocess.check_output(['git','rev-parse','HEAD'],cwd=ROOT).decode().strip(),
              'test_sha256':sha(__file__),
              'model_sha256':sha(model),'tokenizer_sha256':sha(tokenizer),'jq_sha256':sha(jq),
              'pr46':{'base':PACK_BASE,'head':PACK_HEAD,'file':'src/pack.c','expected':['CLEAN','CONCERN']},
              'pr72':{'base':TEST_BASE,'head':TEST_HEAD,'scope':'complete final corrective commit',
                      'expected':['CONCERN','CLEAN','CLEAN'],'execution':['exit 5','exit 0','exit 0']},
              'checks':['rule facts retained across PRs','exact saved answers and report after resume',
                        'one observation per completed inference','read-only HTML and completed copy',
                        'oversized historical prompt rejected with explicit token limit']}
    (w/'protocol.json').write_text(json.dumps(protocol,indent=2)+'\n')
    pack=ROOT/'build/jovovich-pack';review=ROOT/'build/jovovich-review'
    # The archived packer really executes with Git configured to hide gitlinks.
    inputs=[]
    for i,(base,head) in enumerate(((PACK_BASE,PACK_HEAD),(PACK_HEAD,PACK_BASE))):
        row=run([pack,'--remember' if i==0 else '--recall',memory,SCOPE,'all-paths',ROOT,base,head,
                 *(['docs/batch-review.md','src/pack.c',3,4] if i==0 else ['src/pack.c'])],f'pack46-{i}')
        measured=run([ROOT/'build/jovovich-replay','probe',ROOT,ROOT/'examples/voice-pilot/probe.sh',3],f'probe46-{i}',row)
        evidence=json.loads(measured)['trace_evidence']['runs']
        assert evidence==[{'mode':3,'base':'a.c' if i==0 else 'a.c,lib','head':'a.c,lib' if i==0 else 'a.c','required':'a.c,lib'}]
        inputs.append(measured)
    first_fact=json.loads(inputs[0])['fact']
    raw=run([ROOT/'build/jovovich',model,tokenizer,'--json'],'native46',b''.join(inputs))
    answers=[json.loads(s) for s in raw.splitlines()]
    assert [a['choice']['verdict'] for a in answers]==protocol['pr46']['expected']
    assert all(a['fact']==first_fact for a in answers)
    for line,answer in zip(inputs,answers):
        assert answer['source']==json.loads(line)['source']
        assert answer['execution']['input_sha256']==hashlib.sha256(line).hexdigest()
        assert answer['execution']['weights_sha256']==protocol['model_sha256']
        assert answer['execution']['tokenizer_sha256']==protocol['tokenizer_sha256']
    print('PASS native #46 source repair/reverse with actual missing-gitlink execution',flush=True)
    # Capture the #72 rule before reviewing its reverse control, so the fact's
    # original base remains an ancestor of every selected review base.
    assert subprocess.check_output(['git','diff','--name-only',TEST_BASE,TEST_HEAD],cwd=ROOT).decode().splitlines()==[TEST_FILE]
    run([pack,'--remember',memory,SCOPE,'snapshot-cutoff',ROOT,TEST_BASE,TEST_HEAD,TEST_FILE,TEST_FILE,82,82],'rule72')
    rules=(memory/'rules.checkpoint').read_bytes()
    profile={'schema':'jovovich.repository-profile/1','repository':SCOPE,'checkout':str(ROOT),'memory':str(memory),
             'model':str(model),'tokenizer':str(tokenizer),'rule':{'key':'snapshot-cutoff','path':TEST_FILE,'first':82,'last':82},
             'probes':[{'file':TEST_FILE,'driver':str(Path(__file__).resolve()),'mode':0}]}
    (w/'profile.json').write_text(json.dumps(profile)+'\n')
    app=w/'app';(app/'build').mkdir(parents=True)
    for name in ('aml','models'):(app/name).symlink_to(ROOT/name,target_is_directory=True)
    for name in ('jovovich-pack','jovovich-replay'):(app/'build'/name).symlink_to(ROOT/'build'/name)
    judge=app/'build/jovovich'
    judge.write_text(f'''#!/usr/bin/env python3
import os,sys
with open({str(w/'judge-calls')!r},'a') as f:f.write('call\\n')
os.execv({str(ROOT/'build/jovovich')!r},[{str(ROOT/'build/jovovich')!r},*sys.argv[1:]])
''');judge.chmod(0o755)
    reporter=app/'build/jovovich-report'
    reporter.write_text(f'''#!/usr/bin/env python3
import os,subprocess,sys
p=subprocess.run([{str(ROOT/'build/jovovich-report')!r},*sys.argv[1:]],capture_output=True)
sys.stdout.buffer.write(p.stdout);sys.stderr.buffer.write(p.stderr)
sys.exit(7 if p.returncode==0 and os.path.exists({str(w/'lose-report')!r}) else p.returncode)
''');reporter.chmod(0o755)
    reports=[]
    for i,(label,base,head) in enumerate((('regression',TEST_HEAD,TEST_BASE),('repair',TEST_BASE,TEST_HEAD),('restart',TEST_BASE,TEST_HEAD))):
        meta={'number':72,'url':'https://github.com/'+SCOPE+'/pull/72','createdAt':'2026-11-09T21:46:25Z','baseRefOid':base,'headRefOid':head}
        (w/'pr.json').write_text(json.dumps(meta)+'\n')
        folder=w/label
        if i==1:(w/'lose-report').touch()
        raw=run([review,'--profile',w/'profile.json',w/'pr.json',folder,'--probe',TEST_FILE],label,ok=i!=1,cwd=app)
        if i==1:
            assert not raw and len(history())==2
            (w/'lose-report').unlink()
            stable=journals();calls=(w/'judge-calls').read_bytes()
            saved=(folder/'answers.jsonl').read_bytes();lost=(folder/'report.json.partial').read_bytes()
            raw=run([review,'--resume',folder,w/'repair-resumed'],'repair-resumed',cwd=app)
            assert journals()==stable and (w/'judge-calls').read_bytes()==calls
            assert raw==lost and (w/'repair-resumed/answers.jsonl').read_bytes()==saved
            folder=w/'repair-resumed'
        report=json.loads(raw);reports.append(report)
        assert report['summary']['reviewed_files']==1 and report['summary']['verdict']==protocol['pr72']['expected'][i]
        assert report['signatures'][0]['observed']==protocol['pr72']['execution'][i]
        assert report['signatures'][0]['required']=='exit 0' and report['signatures'][0]['status']=='generated'
        assert report['review_observation']['ordinal']==i+1 and len(history())==i+1
        if i:
            assert [x['transition'] for x in report['review_comparison']['files']]==['concern_to_clean' if i==1 else 'unchanged_clean']
        else:assert report['review_comparison'] is None
        assert (memory/'rules.checkpoint').read_bytes()==rules
        stable=journals()
        run([review,'--show',folder,'--html'],label+'-view',cwd=app)
        assert journals()==stable
        print('PASS native #72',label,report['summary']['verdict'],report['signatures'][0]['text'],flush=True)
    stable=journals();calls=(w/'judge-calls').read_bytes()
    assert run([review,'--resume',w/'restart',w/'copied'],'copied',cwd=app)==(w/'restart/report.json').read_bytes()
    assert journals()==stable and (w/'judge-calls').read_bytes()==calls
    recalled=json.loads(run([pack,'--fact',memory,SCOPE,'all-paths'],'rule46-after'))
    assert recalled==first_fact
    # Real #46 contains two archived answer dumps beyond the native bound.
    packed=run([pack,'--recall',memory,SCOPE,'all-paths','--all',ROOT,PACK_BASE,PACK_HEAD],'whole46')
    assert run([ROOT/'build/jovovich',model,tokenizer,'--json'],'oversized',packed,ok=False)==b''
    errors=(w/'oversized.stderr').read_text()
    for index,name,tokens in ((7,'baseline',20880),(10,'candidate',21410)):
        assert (f'Prompt has {tokens} tokens; native input limit is 8192\n'
                f'Preflight failed at input row {index} (examples/quality-20261106/{name}-answers.jsonl)') in errors,errors
    assert '2 of 21 rows over 8192 tokens' in errors
    assert journals()==stable and sha(model)==protocol['model_sha256'] and sha(tokenizer)==protocol['tokenizer_sha256']
    (w/'results.json').write_text(json.dumps({'passed':True,'pr46':[a['choice'] for a in answers],
        'pr72':[r['reviews'][0]['choice'] for r in reports],'observations':3,'judge_calls':3,
        'resume_answers_and_report_exact':True,'rules_unchanged':True,'weights_unchanged':True},indent=2)+'\n')
    print('PASS native historical acceptance, source facts, recovery and explicit oversized-input refusal',flush=True)


if __name__=='__main__':
    if IS_DRIVER:driver()
    else:
        ap=argparse.ArgumentParser(description=__doc__)
        ap.add_argument('--work',type=Path,required=True);ap.add_argument('--model',type=Path,required=True)
        ap.add_argument('--tokenizer',type=Path,required=True);ap.add_argument('--jq',type=Path,required=True)
        a=ap.parse_args();exercise(a.work.resolve(),a.model.resolve(),a.tokenizer.resolve(),a.jq.resolve())
