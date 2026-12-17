#!/usr/bin/env python3
"""Repository profiles through real Git/AML and explicitly synthetic model scores."""
import copy
import json
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def exercise(w):
    app = w / 'app'; (app / 'build').mkdir(parents=True)
    config = w / 'profiles with spaces'; config.mkdir()
    memory = w / 'memory'; memory.mkdir()
    model = w / 'model'; model.touch()
    calls = w / 'calls'
    for name in ('aml', 'models'): (app / name).symlink_to(ROOT / name)
    for name in ('jovovich-replay', 'jovovich-pack'):
        (app / 'build' / name).symlink_to(ROOT / 'build' / name)
    (app / 'build/jovovich-report').symlink_to(ROOT / 'build/report-signature-fixture')
    stub = app / 'build/jovovich'
    stub.write_text(f'''#!/usr/bin/env python3
import os,pathlib,subprocess,sys,tempfile
with open({str(calls)!r},'a') as f: f.write('call\\n')
with tempfile.NamedTemporaryFile() as f:
    f.write(sys.stdin.buffer.read()); f.flush()
    sys.stdout.buffer.write(subprocess.check_output([{str(ROOT/'build/batch-fixture')!r},'emit',f.name,os.getenv('VOTE','clean')]))
'''); stub.chmod(0o755)
    driver = w / 'driver $(touch PWNED).py'
    driver.write_text('''#!/usr/bin/env python3
import json,pathlib,subprocess,sys,tempfile
action,repo,commit,file,mode=sys.argv[1:6]
if action=='expect': print(json.dumps({'metric':'text','required':'Keep' if mode=='1' else 'Save'}))
else:
    with tempfile.TemporaryDirectory() as d:
        p=pathlib.Path(d);(p/'code.c').write_bytes(subprocess.check_output(['git','-C',repo,'show',commit+':'+file]))
        subprocess.run(['cc',str(p/'code.c'),'-o',str(p/'run')],check=True)
        print(json.dumps(subprocess.check_output([str(p/'run')]).decode().strip()))
'''); driver.chmod(0o755)
    file = 'output $(touch PWNED).c'
    profiles = {}; metadata = {}; commits = {}

    def run(args, ok=True, env=None):
        p = subprocess.run([str(x) for x in args], cwd=app, capture_output=True, env={**os.environ, **(env or {})})
        assert (p.returncode == 0) == ok, (args,p.returncode,p.stderr.decode())
        if not ok: assert not p.stdout
        return p.stdout

    for index,(scope,required) in enumerate((('east','Save'),('west','Keep'))):
        repo=w/scope; repo.mkdir()
        def git(*args): return run(['git','-C',repo,*args]).decode().strip()
        git('init','-q');git('config','user.name','Profile fixture');git('config','user.email','fixture@example.invalid')
        (repo/'RULES.md').write_text(f'The program must print {required}.\n')
        heads=[]
        for value in ('Delete',required):
            (repo/file).write_text(f'#include <stdio.h>\nint main(void) {{ puts("{value}"); }}\n')
            git('add','.');git('commit','-qm',value);heads.append(git('rev-parse','HEAD'))
        commits[scope]=heads
        meta=w/f'{scope}-pr.json'
        meta.write_text(json.dumps(dict(number=7,url=f'https://github.com/fixture/{scope}/pull/7',
            createdAt='2026-10-01T09:00:00Z',baseRefOid=heads[0],headRefOid=heads[1])))
        metadata[scope]=meta
        data=dict(schema='jovovich.repository-profile/1',repository=f'fixture/{scope}',checkout=f'../{scope}',
            memory='../memory',model='../model',tokenizer=str(model),rule=dict(key='output',path='RULES.md',first=1,last=1),
            probes=[dict(file=file,driver='../'+driver.name,mode=index)])
        profile=config/f'{scope}.json';profile.write_text(json.dumps(data,indent=2)+'\n');profiles[scope]=(profile,data)

    def args(name,scope='east',extra=()):
        return [ROOT/'build/jovovich-review','--profile',profiles[scope][0],metadata[scope],w/name,*extra]
    def snaps(): return {p.name:p.read_bytes() for p in memory.glob('*.checkpoint')}
    def count(): return calls.read_text().count('call') if calls.exists() else 0
    def history(scope): return json.loads(run([ROOT/'build/jovovich-replay','history',memory,f'fixture/{scope}',7]))

    # Seed once, then start explicit and profile commands from identical memory.
    run([ROOT/'build/jovovich-pack','--remember',memory,'fixture/east','output','--all',w/'east',*commits['east'],'RULES.md',1,1])
    initial=snaps()
    manual=[ROOT/'build/jovovich-review',config/'../east','fixture/east',metadata['east'],config/'../memory','output',
            config/'../model',model,w/'manual','--probe',file,config/('../'+driver.name),0]
    expected=json.loads(run(manual))
    for p in memory.glob('*.checkpoint'): p.unlink()
    for name,data in initial.items(): (memory/name).write_bytes(data)

    # Change the original profile during packing: only the captured bytes apply.
    pack=app/'build/jovovich-pack';pack.unlink()
    pack.write_text(f'''#!/usr/bin/env python3
import os,pathlib,sys
if os.environ.get('MUTATE_PROFILE'): pathlib.Path(os.environ['MUTATE_PROFILE']).write_text('changed after capture')
os.execv({str(ROOT/'build/jovovich-pack')!r},['jovovich-pack',*sys.argv[1:]])
''');pack.chmod(0o755)
    profile,config_data=profiles['east']; original=profile.read_bytes()
    actual=json.loads(run(args('profile',extra=['--probe',file]),env={'MUTATE_PROFILE':str(profile)}))
    assert profile.read_text()=='changed after capture';profile.write_bytes(original)
    assert (w/'profile/profile.json').read_bytes()==original
    assert json.loads((w/'profile/profile-request.json').read_text())[1:3]==['--profile',str(profile)]
    expanded=json.loads((w/'profile/request.json').read_text());want=[str(x) for x in manual];want[8]=str(w/'profile')
    assert expanded[1:]==want[1:]
    assert expanded[0]==json.loads((w/'manual/request.json').read_text())[0]
    assert expanded[0]==json.loads((w/'profile/profile-request.json').read_text())[0]
    assert (w/'manual/batch.jsonl').read_bytes()==(w/'profile/batch.jsonl').read_bytes()
    assert (w/'manual/answers.jsonl').read_bytes()==(w/'profile/answers.jsonl').read_bytes()
    for r in (expected,actual): r.pop('review_observation')
    assert actual==expected and actual['signatures'][0]['observed']=='Save'
    restarted=json.loads(run(args('restart',extra=['--probe',file])))
    # The fixture returns identical timestamped answers: reporting reuses their
    # existing observation instead of inserting a duplicate after restart.
    assert restarted==json.loads((w/'profile/report.json').read_text())
    assert len(history('east')['observations'])==1
    east_before=history('east')
    west=json.loads(run(args('west-run',scope='west',extra=['--remember','--probe',file])))
    assert west['review_comparison'] is None and west['signatures'][0]['observed']=='Keep'
    assert history('east')==east_before and len(history('west')['observations'])==1
    stable=snaps();n=count()
    profile.unlink()
    assert b'CLEAN' in run([ROOT/'build/jovovich-review','--show',w/'profile','--html'])
    assert snaps()==stable and count()==n
    profile.write_bytes(original)
    # A symlink uses the real profile's directory, independent of the caller CWD.
    alias=w/'alias.json';alias.symlink_to(profile)
    alias_args=args('alias');alias_args[2]=alias
    assert json.loads(run(alias_args))['summary']['verdict']=='CLEAN'
    stable=snaps();n=count()

    invalid=[]
    for key in ('schema','repository','checkout','memory','model','tokenizer','rule'):
        d=copy.deepcopy(config_data);del d[key];invalid.append(d)
    for key,val in (('schema','wrong/1'),('unexpected',True),('checkout',''),('model',None),
                    ('visual_memory',False),('probes',{}),('repository','fixture/west'),('model','../absent')):
        d=copy.deepcopy(config_data);d[key]=val;invalid.append(d)
    for key,val in (('first',0),('first',1.5),('last',0),('last',2147483648),('path',''),('key',''),('oops',1)):
        d=copy.deepcopy(config_data);d['rule'][key]=val;invalid.append(d)
    for key,val in (('mode',2147483648),('mode',-2147483649),('mode',1.5),('file',''),('driver',''),('oops',1)):
        d=copy.deepcopy(config_data);d['probes'][0][key]=val;invalid.append(d)
    d=copy.deepcopy(config_data);d['probes']*=2;invalid.append(d)
    d=copy.deepcopy(config_data);d['probes']=[dict(file=f'{i}.c',driver='../driver',mode=0) for i in range(65)];invalid.append(d)
    for i,d in enumerate(invalid):
        profile.write_text(json.dumps(d));run(args(f'bad-{i}'),ok=False)
        assert snaps()==stable and count()==n
    malformed=[b'[]',b'{}{}',b'\xff',b'\0',b' '*65537,
               original.replace(b'"schema":',b'"schema":"duplicate","schema":',1),
               original.replace(b'"repository":',b'"reposit\\u006fry":',1),
               original.replace(b'"../model"',b'"../mod\\u0000el"')]
    for i,raw in enumerate(malformed):
        profile.write_bytes(raw);run(args(f'malformed-{i}'),ok=False)
        assert snaps()==stable and count()==n
    profile.write_bytes(original)
    for i,extra in enumerate((['--remember','--remember'],['--probe'],['--probe','absent.c'],
                             ['--probe',file,'--probe',file],['--with-visual','requests.jsonl'],['--unknown'])):
        run(args(f'bad-options-{i}',extra=extra),ok=False)
        assert snaps()==stable and count()==n
    foreign=args('foreign');foreign[3]=metadata['west'];run(foreign,ok=False)
    assert snaps()==stable and count()==n and not list(w.rglob('PWNED'))

    # Use real source locations with identical wording. The quote alone
    # cannot tell us which rule won, or whether recall picked the right one.
    repo=w/'west';profile,data=profiles['west']
    (repo/'src/sub').mkdir(parents=True)
    (repo/'src2').mkdir()
    (repo/'src/RULES.md').write_text((repo/'RULES.md').read_text()*2)
    (repo/'COPY.md').write_bytes((repo/'src/RULES.md').read_bytes())
    exact='src/sub/'+file
    files=[exact,'src/sub/b.c','src/a.c','src2/a.c']
    for path in files: (repo/path).write_text('int value = 1;\n')
    def commit():
        git('add','.');git('commit','-qm','fixture')
        return git('rev-parse','HEAD')
    base=commit()
    def publish_head():
        meta=metadata['west']
        meta.write_text(json.dumps(dict(json.loads(meta.read_text()),baseRefOid=base,headRefOid=commit())))
    def change(*paths):
        git('checkout','-q','--detach',base)
        for path in paths: (repo/path).write_text('int value = 2;\n')
        publish_head()
    def rule(scope,key,line):
        return dict(scope=scope,key=key,path='src/RULES.md',first=line,last=line)
    rules=[rule(exact,'exact',2),rule('src/sub/','nested',1),rule('src/','source',2)]
    def configure(entries):
        profile.write_text(json.dumps(dict(data,scoped_rules=entries)))
    def scoped(name,remember=False,ok=True):
        return run(args(name,'west',['--remember'] if remember else []),ok=ok)
    def request(name):
        cmd=json.loads((w/name/'request.json').read_text())
        return [cmd[5],*cmd[9:]]

    configure(rules)
    for path,key,line in zip(files,['exact','nested','source','output'],[2,1,2,1]):
        change(path)
        source='RULES.md' if key=='output' else 'src/RULES.md'
        if key!='output': scoped('seed-'+key,True)
        scoped('recall-'+key)
        assert request('recall-'+key)==[key,'--require-rule',source,str(line),str(line)]
    change(exact,files[2])
    stable=snaps();n=count()
    mixed=json.loads(run(args('mixed','west'),env={'VOTE':'mixed'}))
    assert count()==n+1
    assert mixed['summary']==dict(verdict='CONCERN',reviewed_files=2,concern_files=1,clean_files=1)
    assert [r['fact']['key'] for r in mixed['reviews']]==['source','exact']
    assert [r['choice']['verdict'] for r in mixed['reviews']]==['CLEAN','CONCERN']
    assert mixed['review_observation']['rule_scope']=='per_file'
    assert 'fact' not in mixed['review_observation']
    html=run([ROOT/'build/jovovich-review','--show',w/'mixed','--html'])
    assert b'src/RULES.md' in html and b'exact' in html and b'source' in html
    stable=snaps();n=count()
    # The first write is valid, the second conflicts with a remembered origin.
    configure([rule('src/','fresh',1),rule(exact,'exact',1)])
    scoped('atomic',True,False)
    assert snaps()==stable and count()==n
    configure([rule('src/','fresh',1),rule(exact,'fresh-exact',2)])
    scoped('missing-many',ok=False)
    assert snaps()==stable and count()==n
    new=json.loads(scoped('remember-many',True))
    assert new['summary']['verdict']=='CLEAN'
    profile.unlink()
    run([ROOT/'build/jovovich-review','--resume',w/'missing-many',w/'retry-many'])
    assert (w/'retry-many/batch.jsonl').read_bytes()==(w/'remember-many/batch.jsonl').read_bytes()
    configure([rule('src/','fresh',1),rules[0]])
    compared=json.loads(scoped('changed-one'))['review_comparison']['files']
    assert [f['reasons'] for f in compared]==[[],['rule_changed']]
    stable=snaps()
    rows=[json.loads(s) for s in (w/'mixed/batch.jsonl').read_text().splitlines()]
    for i in range(3):
        broken=copy.deepcopy(rows)
        if i==0: broken[1]['fact']['key']='another'
        if i==1: broken[1]['fact']['repository']='fixture/east'
        if i==2: broken.reverse()
        bad=w/'tampered.jsonl'
        bad.write_text(''.join(json.dumps(r,separators=(',',':'))+'\n' for r in broken))
        answers=w/'tampered-answers.jsonl'
        answers.write_bytes(run([ROOT/'build/batch-fixture','emit',bad,'mixed']))
        run([ROOT/'build/jovovich-report',bad,answers,'--json'],ok=False)
    assert snaps()==stable
    configure([rules[0],dict(rules[0],scope='src/')])
    scoped('shared')
    assert len((w/'shared/batch.jsonl').read_text().splitlines())==2

    stable=snaps();n=count()
    configure(rules)
    git('checkout','-q','--detach',base)
    git('mv',exact,'src2/moved.c')
    publish_head()
    scoped('rename')
    assert len((w/'rename/batch.jsonl').read_text().splitlines())==2
    stable=snaps();n=count()
    configure([dict(rule('src/','new',1),path='src/NEW.md')])
    change('src/NEW.md')
    scoped('head-only',True,False)
    assert snaps()==stable and count()==n

    change(exact)
    stable=snaps();n=count()
    for i,entry in enumerate([dict(rules[0],path='COPY.md'),dict(rules[0],first=1,last=1),
                              dict(rules[0],first=1),dict(rules[0],last=3)]):
        configure([entry]);scoped('wrong-source-'+str(i),ok=False)
    for i,entries in enumerate([{},rules*2,[*rules,rule('other/','exact',1)],
            [rule('unused/','invalid key',1)], [dict(rules[0],path='x/../y')],
            [dict(rules[0],first=3)], [rule('src/','output',1)],
            [rule(str(j),'a',1) for j in range(65)], [dict(rules[0],typo=True)],
            *[[rule(s,'a',1)] for s in ('','/','./src/','src//','src/../',False)]]):
        configure(entries);scoped('bad-scope-'+str(i),True,False)
    assert snaps()==stable and count()==n
    configure([rule(exact,'late',2)])
    scoped('waiting',ok=False)
    assert request('waiting')==['late','--require-rule','src/RULES.md','2','2']
    scoped('seed-late',True)
    profile.unlink()
    run([ROOT/'build/jovovich-review','--resume',w/'waiting',w/'continued'])
    assert request('continued')==request('waiting')
    assert (w/'continued/batch.jsonl').read_bytes()==(w/'seed-late/batch.jsonl').read_bytes()
    print('PASS: scoped rule selection, shared and per-file rules, atomic writes, per-file history, source checks and pinned resume')
    print('PASS: repository profiles, explicit-command parity, compiled probes, captured config, restart, repository isolation, saved views, relative/symlink paths and invalid configuration (synthetic model scores)')


if __name__ == '__main__':
    # macOS TMPDIR sits behind the /var -> /private/var symlink; profiles expand to real paths.
    with tempfile.TemporaryDirectory(prefix='jov-profiles-') as tmp: exercise(Path(tmp).resolve())
