#!/usr/bin/env python3
"""Compare archived physical diagnostic observations. No guest log or network I/O."""
import argparse
import ast
from bisect import bisect_right
from datetime import datetime, timezone
from hashlib import sha256
import json
from pathlib import Path
import re
import sys

HERE=Path(__file__).resolve().parent
TIMELINE='621126a9e19ba3598a02cf3bb0e1b6bdb60a5ba5e6558124a558776bf97fa32b'
COST='7f209a82a4dae582b9a6c6a6e069781763ab5bb3cab80ea7c5e972cc83e69383'
CLOSED={
    7:'ecff35511e9c6026943732ce9778bb57c1efbddccf2d12a6b8ab693cf509e3df',
    8:'eebd5b6c9db4eeba084c35efc8082ebbe54bc20a27f7de98e08b42230aadb9bb',
    9:'37d9f179c1bb887e1cc61c00b986ca185fef836c0eafd815e64e1af0eebaaae3'}
EXTRA={
  8:dict(setup='a641c3e6c018f71b61240a5200d61ebf9460bdc9757f233ff86fc3307d5cc699',
         dispatch='b22932aa0b7b2038660e32336cd697f0854c96dd67827081e5fff048727f672d',
         ready='f7d15a0cbb0963a37dd5e5aef5baf8b7e567a7a368330b74dc31a9a5dc67aa4c',
         authenticated='688280246f89eb47670d3fefdc47d23c04857fe3e5c02c0ffffbb9d01caa82dd'),
  9:dict(setup='34f03ff53ec67ea2ef44c2f4110e3299d798b82a01b8f16f3ffe45d8cc234c83',
         dispatch='571572c4f474a7acc581c8c7c336d5df889c75200b423490b2bb8c2f6282fc12',
         ready='d845028866d5cf1fe32fc7465f6c188b864af06b32ce55b3b33fc27977128373',
         authenticated='7197380d05330d54a1e23a1037eb404e340ec545c0d578c9c19586731b28500a')}
# Public G07 driver, readiness and dispatch reports. Last three times have 1 s resolution.
UTC7=['11:54:39.495151','12:09:19.231988','12:33:28.045206','12:36:47','12:40:33','13:11:57']
LABELS='prompt started readiness setup manifests dispatch ready authenticated'.split()
BUDGET=(b'graphics-boot-budget retired-limit=12000000000 call-limit=1650000 '
        b'requested=12000000000 max-calls=1650000')
VIEW=b'native-presenter view=hoag-virtual-v1 virtual=1280x720 flip_y=1 filter=linear-full-nearest-crop'
RAM=b'hosted-layout=installed1280 installer-capable=0 ram-mib=1280 '
OLD=b'native-presenter open native=720x1280 guest=1280x720 rotation=90 '
NEW=b'native-presenter open native=720x1280 guest=1280x720 rotation=0 '
HISTORY='6f28dc7c06457b8a069bdf3b4c179e33bf00baf66f6cae5565f3c7f7601bbe7e'


def need(ok,key):
    if not ok:
        raise ValueError(key)


def sha(raw):
    return sha256(raw).hexdigest()


def read(path,limit,digest=None):
    need(path.is_file() and not path.is_symlink() and 0<path.stat().st_size<=limit,'size')
    with path.open('rb') as f:
        data=f.read(limit+1)
    need(len(data)<=limit and (digest is None or sha(data)==digest),'seal')
    return data


def unique(items):
    need(len(items)==len(dict(items)),'duplicate key')
    return dict(items)


def decode(raw):
    return json.loads(raw,object_pairs_hook=unique)


def timeline(root):
    # Reuse only the audited, pure timeline parser. No owner-bound reader import.
    path=root/'docs/evidence/p1-g09-native17-physical-20261220/g09_timeline_02.py'
    decl=ast.parse(read(path,65536,TIMELINE))
    decl.body=[x for x in decl.body if (isinstance(x,ast.FunctionDef) and x.name in ('sequence','pairs'))
               or (isinstance(x,ast.Assign) and x.targets[0].id in ('CACHE','RUNTIME'))]
    need(len(decl.body)==4,'parser')
    lib=dict(re=re,check=need)
    exec(compile(decl,'timeline','exec'),lib)
    return lib


def counters(raw,lib,wide):
    lines=raw.splitlines(keepends=True)
    need(lines.count(BUDGET+b'\n')==1 and sum(l.startswith(RAM) for l in lines)==1 and
         sum(l.startswith(b'native-presenter open ') for l in lines)==1 and
         sum(l.startswith(NEW if wide else OLD) for l in lines)==1 and
         lines.count(VIEW+b'\n')==int(wide),'profile')
    need(not any(l.startswith((b'stop=',b'guest-code-fingerprint ',b'fault-',b'native replay total',
             b'native-presenter close',b'native-presenter error',b'native-presenter capture=failed'))
             or b' final=1' in l for l in lines),'terminal evidence')
    n=sum(l.startswith(b'fixed-cache-stats ') for l in lines)
    lib['sequence'](raw,n)
    rows=[dict(pair=0,retired=0,calls=0,elapsed_ns=0)]
    offsets=[0]
    end=0
    for i,line in enumerate(lines):
        end+=len(line)
        if line.startswith(b'fixed-cache-stats '):
            q=lib['pairs'](lines[i-1].rstrip(b'\n'))
            rows.append(dict(pair=len(rows),retired=q['retired'],calls=q['calls'],elapsed_ns=q['elapsed-ns']))
            offsets.append(end)
    need(len(rows)==n+1 and rows[-1]['retired']<=12000000000 and rows[-1]['calls']<=1650000,'budget')
    return rows,offsets


def stamp(value):
    dt=datetime.fromisoformat(value.replace('Z','+00:00'))
    need(dt.tzinfo==timezone.utc,'timezone')
    return dt


def metadata(raw,identity):
    m=decode(raw)
    start,finish=map(stamp,(m['observed_utc'],m['finished_utc']))
    need(start<=finish and m['snapshot_atomic'] is False and m['terminal_checkpoint'] is False and
         m['terminal_records']==dict(raw_status=None,end_utc=None,both_observed=False),'open or ended snapshot')
    key=m['identity_sha256']
    need(re.fullmatch('[a-f0-9]{64}',key) and key==identity,'owner')
    pin=m['files']['runner.log']
    need(set(pin)=={'size','sha256'} and type(pin['size']) is int and 0<pin['size']<=16<<20
         and re.fullmatch('[a-f0-9]{64}',pin['sha256']),'prefix')
    return start,finish,pin


def archive(number,folder,closure,lib):
    pins={**closure['milestone_snapshot_sha256'],**EXTRA[number]}
    need(set(pins)==set(LABELS) and closure['authenticated_client_verified'] is True and
         closure['xorg_ready_verified'] is True,'closure stage')
    files=sorted(folder.glob('proof-*/snapshot.json'))
    need(len(files)==closure['observations'] and len(files)<=128,'archive size')
    found={}
    for path in files:
        need(not path.parent.is_symlink(),'snapshot link')
        data=read(path,65536)
        h=sha(data)
        if h in pins.values():
            need(h not in found,'repeated snapshot')
            found[h]=(data,path)
    need(len(found)==len(LABELS),'missing snapshot')
    data,path=found[pins['authenticated']]
    key=decode(data)['identity_sha256']
    _,_,endpoint=metadata(data,key)
    raw=read(path.with_name('runner.log'),endpoint['size'],endpoint['sha256'])
    rows,ends=counters(raw,lib,False)
    cuts={}
    launch=last=stamp(closure['start_utc'])
    prev=0
    for label in LABELS:
        data,path=found[pins[label]]
        start,finish,pin=metadata(data,key)
        n=pin['size']
        need(start>last and finish<stamp(closure['end_utc']) and 0<n<=len(raw)
             and raw[n-1]==10 and sha(memoryview(raw)[:n])==pin['sha256'],'nested prefix')
        idx=bisect_right(ends,n)-1
        need(prev<idx and idx<len(rows),'sample order')
        cuts[label]=dict(**rows[idx],observed_s=round((start-launch).total_seconds(),6))
        last,prev=finish,idx
    need(prev==len(rows)-1,'end')
    # Early periodic rows retain only counters. Do not retain guest text, RIP or owner details.
    early=[[r['pair'],r['retired'],r['elapsed_ns']] for r in rows[:273:8]]
    return dict(stages=cuts,early=early)


def seventh(root,closure):
    data=decode(read(root/'docs/evidence/p1-native15-g07-profile-20261220/cost.json',65536,COST))
    need(data['closure_sha256']==CLOSED[7] and closure['xorg_ready_verified'] is False,'G07')
    launch=stamp(closure['start_utc'])
    totals=dict(retired=0,calls=0,elapsed_ns=0)
    cuts={}
    for label,utc,stage in zip(LABELS[:6],UTC7,data['stages'][:6],strict=True):
        info=data['cuts'][label]
        need(stage['end']==label and stage['last_pair']==info['pair'] and
             info['snapshot_sha256']==closure['milestone_snapshot_sha256'][label],'G07 stage')
        totals={k:v+stage[k] for k,v in totals.items()}
        when=stamp('2026-12-20T'+utc+'Z')
        cuts[label]=dict(**totals,pair=info['pair'],observed_s=(when-launch).total_seconds())
    return dict(stages=cuts)


def history(args,lib):
    result={}
    for n in (7,8,9):
        path=args.exoboot/f'docs/evidence/p1-g0{n}-native{n+8}-physical-20261220/g0{n}-closure.json'
        closure=decode(read(path,65536,CLOSED[n]))
        result[f'G0{n}']=seventh(args.skrillex,closure) if n==7 else archive(n,getattr(args,f'g0{n}'),closure,lib)
    return result


def estimates(archive,anchor):
    """Use one reference run and one already completed periodic row."""
    goal=archive['stages']['prompt']
    k=anchor['pair']
    need(8<=k<=264 and k%8==0 and 8000000*k<=anchor['retired']<8008192*k and
         anchor['elapsed_ns']>0,'pre-prompt reference range')
    ref,_,reference_t=archive['early'][k//8]
    need(ref==k and 0<reference_t<goal['elapsed_ns'],'anchor')
    residual=(goal['elapsed_ns']-reference_t)/1e9
    elapsed=anchor['elapsed_ns']
    return dict(flat=(goal['retired']-anchor['retired'])*elapsed/anchor['retired']/1e9,
                matched=residual, scaled=residual*elapsed/reference_t)


def progress(history,rows):
    row=rows[-1]
    k=row['pair']
    need(8<=k<272 and k==len(rows)-1,'pre-prompt estimate range')
    anchor=rows[k-k%8]
    used=(row['elapsed_ns']-anchor['elapsed_ns'])/1e9
    analogs={}
    for run in ('G08','G09'):
        data=history[run]
        remaining=estimates(data,anchor)
        analogs[run]=dict(estimated_remaining_s={key:round(value-used,3) for key,value in remaining.items()},
                          historical_prompt_retired_minus_current=data['stages']['prompt']['retired']-row['retired'])
    return dict(observed=row,anchor_pair=anchor['pair'],analogues=analogs,
                prompt_verified=False,confidence_bounds=False)


def assess(history):
    table={}
    for label in LABELS:
        samples=[d['stages'][label] for d in history.values() if label in d['stages']]
        def bounds(k,scale=1):
            values=[q[k] for q in samples]
            return [x if k=='retired' else round(x/scale,3) for x in (min(values),max(values),max(values)-min(values))]
        table[label]=dict(n=len(samples),retired=bounds('retired'),elapsed_s=bounds('elapsed_ns',1e9),
                          observed_s=bounds('observed_s'))
    # Hold a run out. Only its already observed row enters that forecast.
    errors={key:[] for key in ('flat','matched','scaled')}
    for target,other in (('G08','G09'),('G09','G08')):
        test=history[target]
        for k in range(8,272,8):
            pair,retired,t=test['early'][k//8]
            need(pair==k,'test anchor')
            est=estimates(history[other],dict(pair=k,retired=retired,elapsed_ns=t))
            actual=(test['stages']['prompt']['elapsed_ns']-t)/1e9
            for key,seconds in est.items():
                errors[key].append(seconds-actual)
    def score(values):
        return dict(samples=len(values),underestimates=sum(x<0 for x in values),
                    mean_abs_s=round(sum(map(abs,values))/len(values),3),max_abs_s=round(max(map(abs,values)),3))
    return dict(bounds_min_max_spread=table,held_out_prompt={k:score(v) for k,v in errors.items()})


def saved(folder,digest,identity,lib,history):
    need(not folder.is_symlink() and folder.is_dir() and re.fullmatch('[a-f0-9]{64}',digest) and
         re.fullmatch('[a-f0-9]{64}',identity),'sealed directory')
    raw=read(folder/'snapshot.json',65536,digest)
    start,_,pin=metadata(raw,identity)
    need(start>stamp('2026-12-20T23:26:16Z') and
         folder.name==start.strftime('proof-%Y%m%dT%H%M%S.%fZ'),'snapshot time')
    runner=read(folder/'runner.log',pin['size'],pin['sha256'])
    rows,_=counters(runner,lib,True)
    return progress(history,rows)


def main():
    parser=argparse.ArgumentParser(description=__doc__,allow_abbrev=False)
    sub=parser.add_subparsers(dest='mode',required=True)
    rebuild=sub.add_parser('rebuild')
    for key in ('exoboot','skrillex','g08','g09'):
        rebuild.add_argument('--'+key,type=Path,required=True)
    sub.add_parser('compare')
    check=sub.add_parser('progress')
    check.add_argument('--exoboot',type=Path,required=True)
    check.add_argument('--folder',type=Path,required=True)
    check.add_argument('--snapshot-sha256',required=True)
    check.add_argument('--identity-sha256',required=True)
    args=parser.parse_args()
    if args.mode=='rebuild':
        result=history(args,timeline(args.exoboot))
    else:
        data=decode(read(HERE/'history.json',32768,HISTORY))
        result=(assess(data) if args.mode=='compare' else
                saved(args.folder,args.snapshot_sha256,args.identity_sha256,timeline(args.exoboot),data))
    print(json.dumps(result,indent=2,sort_keys=True,allow_nan=False))


if __name__=='__main__':
    try:
        main()
    except (ValueError,TypeError,KeyError,IndexError,OSError,RecursionError,OverflowError):
        sys.exit('Rejected incomplete, changed, incompatible or out-of-range evidence.')
