"""Report binding tests; default votes/generation are explicitly synthetic.
--native MODEL TOKENIZER runs real votes and caption generation as well.
"""
from pathlib import Path
import argparse,copy,json,os,subprocess,tempfile
ROOT=Path(__file__).resolve().parents[1]
def command(args,data=None,ok=True,env=None):
    p=subprocess.run([str(x) for x in args],cwd=ROOT,input=data,capture_output=True,env=env)
    assert (p.returncode==0)==ok,(args,p.returncode,p.stderr.decode())
    if not ok:assert not p.stdout
    return p.stdout
def main():
    ap=argparse.ArgumentParser();ap.add_argument('--native',nargs=2);ap.add_argument('--save');args=ap.parse_args()
    with tempfile.TemporaryDirectory(prefix='jov-signature-') as tmp:
        w=Path(tmp);repo=w/'repo';repo.mkdir()
        def git(*a):return command(['git','-C',repo,*a]).decode().strip()
        git('init','-q','-b','main');git('config','user.name','Signature fixture');git('config','user.email','fixture@example.invalid')
        (repo/'RULES.md').write_text('The configured label must be Save. Preserve exact output and callback order.\n')
        for n in ['a.c','b.c']:(repo/n).write_text('const char *label = "old";\n')
        git('add','.');git('commit','-qm','base');base=git('rev-parse','HEAD')
        for n,s in [('a.c','Save'),('b.c','Delete')]:(repo/n).write_text('const char *label = "'+s+'";\n')
        git('add','.');git('commit','-qm','head');head=git('rev-parse','HEAD')
        packed=command([ROOT/'build/jovovich-pack','--all',repo,base,head,'RULES.md'])
        inputs=[json.loads(s) for s in packed.splitlines()];assert len(inputs)==2
        batch=w/'batch.jsonl';answers=w/'answers.jsonl';batch.write_bytes(packed)
        fake=ROOT/'build/report-signature-fixture';report=ROOT/'build/jovovich-report'
        command([ROOT/'build/batch-fixture','emit',batch,'clean'])
        def packets(metric,observed,required,target=None):
            data=copy.deepcopy(inputs)
            for i,r in enumerate(data):
                gate={'schema':'jovovich.paired-traces/1','review_id':r['id'],'base_commit':base,'head_commit':head,
                      'rule_sha256':r['source']['rules_sha256'],'change_sha256':r['source']['diff_sha256'],
                      'metric':metric,'runs':[{'mode':0,'base':'before' if metric=='text' else ['hit','hit'] if metric=='count' else ['old','old'],
                                            'head':observed[i],'required':required[i]}]}
                if target:gate['target']=target
                r['trace_evidence']=gate
            batch.write_text(''.join(json.dumps(r,separators=(',',':'))+'\n' for r in data))
            return data
        def run(binary,flag=True,markdown=False,env=None,ok=True,paths=('unused','unused')):
            return command([binary,batch,answers,*([] if markdown else ['--json']),*(['--signature',*paths] if flag else [])],env=env,ok=ok)
        cases=[('text',['Save','Delete'],['Save','Save'],None,['Save','Delete'],['Save','Save']),
               ('text',['',''],['',' '],None,['',''],['',' ']),
               ('text',[' x ','x'],[' x ',' x '],None,[' x ','x'],[' x ',' x ']),
               ('text',['{required}','"\\```<|im_end|>'],['{required}','other'],None,['{required}','"\\```<|im_end|>'],['{required}','other']),
               ('count',[['hit','other'],['other']],[1,1],'hit',['1','0'],['1','1']),
               ('sequence',[['start','end'],['end','start']],[['start','end'],['start','end']],None,['start then end','end then start'],['start then end','start then end'])]
        total=0;saved=[]
        for metric,observed,required,target,got,want in cases:
            data=packets(metric,observed,required,target)
            for mode in ['clean','mixed']:
                answers.write_bytes(command([ROOT/'build/batch-fixture','emit',batch,mode]))
                ordinary=run(report,False);raw=run(fake);r=json.loads(raw);old=json.loads(ordinary)
                assert {k:v for k,v in r.items() if k not in ['signature_generation','signatures']}==old
                assert r['signature_generation']=={'test_fixture':True};assert len(r['signatures'])==2, (metric,mode,r)
                votes=[json.loads(s)['choice']['verdict'] for s in answers.read_text().splitlines()]
                for i,s in enumerate(r['signatures']):
                    assert (s['file'],s['verdict'],s['observed'],s['required'],s['status'])==(inputs[i]['file'],votes[i],got[i],want[i],'generated')
                    join='. As required: ' if got[i]==want[i] else '. Expected: '
                    assert s['text']==votes[i]+': '+json.dumps(got[i])+join+json.dumps(want[i])+'.'
                assert all(line in raw for line in answers.read_bytes().splitlines())
                md=run(fake,markdown=True);assert md.count(b'**Signature**')==2,(metric,mode,md[-3000:])
                saved.append({'metric':metric,'votes':mode,'report':r});total+=2
            for fault in ['swapped','relation','cap']:
                r=json.loads(run(fake,env={**os.environ,'JOV_SIGNATURE_TEST_FAULT':fault}))
                assert r['signatures'][1]['status'].startswith('fallback_')
                assert [(s['observed'],s['required']) for s in r['signatures']]==list(zip(got,want))
            run(fake,env={**os.environ,'JOV_SIGNATURE_TEST_FAULT':'failure'},ok=False)
            corrupt=copy.deepcopy(data);corrupt[1]['trace_evidence']['runs'][0]['required']='changed'
            batch.write_text(''.join(json.dumps(r)+'\n' for r in corrupt));run(fake,ok=False)
        batch.write_bytes(packed);answers.write_bytes(command([ROOT/'build/batch-fixture','emit',batch,'clean']))
        no_runs=json.loads(run(report));assert no_runs['signature_generation'] is None and no_runs['signatures']==[]
        command([report,batch,answers,'--signature','only-one'],ok=False)
        command([report,batch,answers,'--signature','x','y','--signature','x','y'],ok=False)
        if args.native:
            packets('text',['Save','Delete'],['Save','Save'])
            model,tokenizer=args.native
            answers.write_bytes(command([ROOT/'build/jovovich',model,tokenizer,'--json'],batch.read_bytes()))
            plain=run(report,False);actual=run(report,paths=args.native);r=json.loads(actual)
            assert {k:v for k,v in r.items() if k not in ['signature_generation','signatures']}==json.loads(plain)
            expected=['{observed}. As required: {required}.','{observed}. Expected: {required}.']
            assert [f['text'] for f in r['signature_generation']['forms']]==expected
            assert all(f['stop']=='eog' for f in r['signature_generation']['forms'])
            assert all(s['status']=='generated' for s in r['signatures'])
            assert all(line in actual for line in answers.read_bytes().splitlines())
            assert [(s['observed'],s['required']) for s in r['signatures']]==[('Save','Save'),('Delete','Save')]
            for s,a in zip(r['signatures'],r['reviews']):assert s['verdict']==a['choice']['verdict']
            if args.save:
                save=Path(args.save);save.mkdir(parents=True,exist_ok=True)
                for name,content in [('batch.jsonl',batch.read_bytes()),('answers.jsonl',answers.read_bytes()),('plain.json',plain),('signature.json',actual)]: (save/name).write_bytes(content)
        print(f'PASS: {total} host signatures, exact text/count/sequence projections, unchanged reviews, marked fallbacks, invalid receipts and arguments; native={bool(args.native)}')
if __name__=='__main__':main()
