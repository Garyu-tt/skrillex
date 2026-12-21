"""Public aggregate and synthetic contract checks. No recordings required."""
import json
import os
from pathlib import Path
import tempfile
import unittest

import timing as t


class Timing(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.lib=t.timeline(Path(os.environ['EXOBOOT_ROOT']))
        cls.data=t.decode(t.read(t.HERE/'history.json',32768,t.HISTORY))

    def test_public_totals(self):
        out=t.assess(self.data)
        rows=out['bounds_min_max_spread']
        self.assertEqual(rows['dispatch']['retired'],[4610224234,4610275623,51389])
        self.assertEqual(rows['prompt']['observed_s'],[3068.253,3208.411,140.158])
        self.assertEqual([rows[k]['n'] for k in t.LABELS],[3]*6+[2,2])
        self.assertEqual(out['held_out_prompt']['flat']['underestimates'],66)
        self.assertEqual(out['held_out_prompt']['scaled']['mean_abs_s'],45.831)
        for run in self.data.values():
            self.assertEqual(run['stages']['dispatch']['pair'],576)
            for key in ('retired','calls','elapsed_ns','observed_s','pair'):
                values=[run['stages'][name][key] for name in t.LABELS if name in run['stages']]
                self.assertEqual(values,sorted(set(values)))

    def test_no_future_target_in_estimator(self):
        reference=self.data['G08']
        k,count,elapsed=reference['early'][8]
        result=t.estimates(reference,dict(pair=k,retired=count,elapsed_ns=elapsed))
        self.assertAlmostEqual(result['matched'],result['scaled'])
        # At twice the elapsed time, only the corrected historical model doubles.
        slower=t.estimates(reference,dict(pair=k,retired=count,elapsed_ns=2*elapsed))
        self.assertAlmostEqual(slower['scaled'],2*result['scaled'])
        self.assertEqual(slower['matched'],result['matched'])
        for pair in (0,7,9,272):
            with self.assertRaises(ValueError):
                t.estimates(reference,dict(pair=pair,retired=8000000*pair,elapsed_ns=elapsed))

    def runner(self,n):
        lines=[t.RAM+b'fixture',t.BUDGET,t.VIEW,t.NEW+b'fixture']
        def row(name,items):
            return (name+' '+' '.join(f'{k}={v}' for k,v in items.items())).encode()
        for i in range(1,n+1):
            values=dict(retired=i*8000000,calls=i*1000,rip='0'*16)
            lines.append(row('progress',values))
            runtime=dict.fromkeys(self.lib['RUNTIME'],0)
            runtime.update(values,results=values['calls'],status=6,mode='native')
            runtime.update({'clock-valid':1,'elapsed-ns':i*8000000000})
            lines.append(row('runtime-stats',runtime))
            fixed=dict.fromkeys(self.lib['CACHE'],0)
            fixed.update(version=2,final=0,overflow=0,calls=values['calls'],retired=values['retired'])
            lines.append(row('fixed-cache-stats',fixed))
        return b'\n'.join(lines)+b'\n'

    def test_negative_rows(self):
        data=self.runner(9)
        rows,_=t.counters(data,self.lib,True)
        view=t.progress(self.data,rows)
        self.assertFalse(view['prompt_verified'])
        self.assertEqual(view['anchor_pair'],8)
        analog=view['analogues']['G08']['estimated_remaining_s']['matched']
        self.assertAlmostEqual(analog,t.estimates(self.data['G08'],rows[8])['matched']-8,places=3)
        for bad in (data[:-1], data.replace(t.NEW,t.OLD),data.replace(t.VIEW,b''),
                    data.replace(b'clock-valid=1',b'clock-valid=0',1),
                    data.replace(b'retired=8000000 ',b'retired=7 ',1),
                    data.replace(b'counter-overflow=0',b'counter-overflow=1',1),
                    data+b'stop=terminal\n',data.replace(b'calls=9000',b'calls=8000')):
            with self.assertRaises(ValueError):
                t.counters(bad,self.lib,True)

    def test_synthetic_closed_snapshot(self):
        data=self.runner(8)
        identity=t.sha(b'synthetic identity')
        meta=dict(observed_utc='2026-12-21T11:00:00+00:00',finished_utc='2026-12-21T11:00:01+00:00',
                  snapshot_atomic=False,terminal_checkpoint=False,identity_sha256=identity,
                  terminal_records=dict(raw_status=None,end_utc=None,both_observed=False),
                  files={'runner.log':dict(size=len(data),sha256=t.sha(data))})
        with tempfile.TemporaryDirectory(dir=t.HERE) as root:
            folder=Path(root)/'proof-20261221T110000.000000Z'
            folder.mkdir()
            (folder/'runner.log').write_bytes(data)
            def call(obj,key=identity,seal=None):
                raw=json.dumps(obj).encode()
                (folder/'snapshot.json').write_bytes(raw)
                return t.saved(folder,seal or t.sha(raw),key,self.lib,self.data)
            self.assertEqual(call(meta)['observed']['pair'],8)
            for bad in (dict(terminal_checkpoint=True),dict(snapshot_atomic=True),
                        dict(finished_utc='2026-12-20T11:00:00+00:00')):
                with self.assertRaises(ValueError):
                    call(dict(meta,**bad))
            with self.assertRaises(ValueError):
                call(meta,key='0'*64)
            with self.assertRaises(ValueError):
                call(meta,seal='0'*64)
            (folder/'runner.log').write_bytes(data[:-2]+bytes([data[-2]^1,10]))
            with self.assertRaises(ValueError):
                call(meta)


if __name__=='__main__':
    unittest.main()
