# G02 fixed-cache index analysis — 2026-12-19

Offline independent research only; no G03 execution or hardware control. Native11 frozen at eb8e343d44fd297e2dee77eefabb5450288d1913. G02 native10 source 212fe0ea3f0a2e3991fc3c0904e645c66b532a04; both commits have identical source/x64_native_fixed_cache.h blob bfdfe0bfdc445a35d814382ccb542dd8b9a9bd4e.

Physical counters were transcribed from the final G02 runner.log on the laptop (receipt SHA256 b59c99c560095f31d66d7c2709643fa7c4d700576448b4ac476d93e2b956cf3d). The counter partitions were verified. miss_pc means the selected entry had a different PC, NOT a proven conflict-miss classification. No physical PC trace collected.

The deterministic model uses 1536 PC-only LRU entries and eight repeated synthetic address sequences. The original 2-way geometry is modeled using the exact source index. Mixed index (MurmurHash3-style finalizer), four-way geometry, and fully associative LRU are research alternatives. It does not model guest byte/mode validation, variable lift lengths, oversized blocks, sync or ARM execution cost. Rates exclude the first pass and are not measured speedups.

| Pattern | Current 2-way | Mixed 2-way | Current 4-way | Mixed 4-way | Fully assoc LRU |
|---|---:|---:|---:|---:|---:|
| aligned16 | 75% | 38.4766% | 0% | 26.2695% | 0% |
| page4K_same_offset | 100% | 39.3555% | 100% | 27.4414% | 0% |
| page4K_varied_offset | 45.5078% | 34.1797% | 29.4922% | 25.5859% | 0% |
| region4G_alias | 100% | 36.9141% | 100% | 26.0742% | 0% |
| stride2M | 100% | 36.6211% | 100% | 29.8828% | 0% |
| capacity3072 | 91.6667% | 90.2995% | 100% | 95.1172% | 100% |

Identical offsets in 1024 distinct 4-KiB pages use 24/768 original sets versus 570/768 mixed. 2-MiB spacing uses 3/768 versus 573/768. The original four-way model wins over mixed two-way for aligned16; capacity overflow remains substantial. Do not pick a production hash or geometry on these synthetic results alone. Future gate: bounded representative guest-PC sampling in a separate diagnostic experiment; trace replay, unchanged guest architectural-state comparisons, and actual AArch64 CPU cost measurements. Do not rebuild native11 or delay G03.

## Reproduce using BigInt-capable Node.js

```js
function runModel() {
 const slots=1536, base=0x00007f0040000000n, mask=(1n<<64n)-1n;
 function original(pc,sets){return Number(((pc>>1n)^(pc>>7n))%1536n)%sets}
 function mixed(pc,sets){let x=pc&mask;x=((x^(x>>33n))*0xff51afd7ed558ccdn)&mask;x=((x^(x>>33n))*0xc4ceb9fe1a85ec53n)&mask;return Number((x^(x>>33n))%BigInt(sets))}
 function model(pcs,rounds,ways,index){
   const sets=slots/ways,lists=Array.from({length:sets},()=>[]);
   let misses=0,warmMisses=0,coldMisses=0,seen=new Set(),used=new Set();
   for(let r=0;r<rounds;r++)for(const pc of pcs){
     let s=index(pc,sets),l=lists[s],i=l.indexOf(pc);used.add(s);
     if(i<0){misses++;if(r)warmMisses++;else coldMisses++;if(l.length===ways)l.shift()}else l.splice(i,1);
     l.push(pc);seen.add(pc)
   }
   return {setsUsed:used.size,distinct:seen.size,lookups:pcs.length*rounds,misses,coldMisses,warmMisses,warmMissRate:+(warmMisses/Math.max(1,pcs.length*(rounds-1))*100).toFixed(4)}
 }
 const range=(n,f)=>Array.from({length:n},(_,i)=>f(BigInt(i)));
 const patterns={aligned16:range(1024,i=>base+16n*i),page4K_same_offset:range(1024,i=>base+4096n*i+0x128n),page4K_varied_offset:range(1024,i=>base+4096n*i+16n*((i*71n)%256n)),region4G_alias:range(1024,i=>base+(i/256n)*0x100000000n+16n*(i%256n)),stride2M:range(1024,i=>base+0x200000n*i+0x128n),capacity3072:range(3072,i=>base+16n*i)};
 const results={};for(const [name,pcs] of Object.entries(patterns)){results[name]={original2way:model(pcs,8,2,original),mixed2way:model(pcs,8,2,mixed),original4way:model(pcs,8,4,original),mixed4way:model(pcs,8,4,mixed),fullyAssociative:model(pcs,8,1536,()=>0)}}
 const a={lookups:1262507383,hit_prefix:597782128,hit_full:271132284,misses:393592971,miss_empty:2733184,miss_pc:390778913,miss_span:1,miss_budget:79586,miss_system:0,miss_bytes:1287,lift_attempts:393592971,lift_failures:1,emit_attempts:393586258,emit_success:393586258,emit_failures:0,emitter_calls:396317903,overflow_retries:2731645,overflow_executions:2731645,elapsed_ns:4356236820943,retired:2841849721};
 if(a.hit_prefix+a.hit_full+a.misses!==a.lookups||a.miss_empty+a.miss_pc+a.miss_span+a.miss_budget+a.miss_system+a.miss_bytes!==a.misses||a.emit_attempts+a.overflow_retries!==a.emitter_calls||a.emit_attempts!==a.emit_success+a.emit_failures)throw Error("physical counter partition");
 if(results.aligned16.fullyAssociative.warmMisses!==0||results.capacity3072.fullyAssociative.warmMisses!==3072*7||Object.values(results).some(row=>Object.values(row).some(x=>x.misses!==x.coldMisses+x.warmMisses||x.setsUsed>slots)))throw Error("model invariant");
 return {scope:"PC-only deterministic synthetic LRU; no guest trace; not speed measurement",actual:a,derived:{missPct:100*a.misses/a.lookups,pcMissPct:100*a.miss_pc/a.misses,overflowPerEmitPct:100*a.overflow_retries/a.emit_attempts,guestInstructionsPerSecond:a.retired/(a.elapsed_ns/1e9),emitterCallsPerSecond:a.emitter_calls/(a.elapsed_ns/1e9)},rounds:8,slots,results};
}
console.log(JSON.stringify(runModel(), null, 2));
```

## Executed output

```json
{
  "scope": "PC-only deterministic synthetic LRU; no guest trace; not speed measurement",
  "actual": {
    "lookups": 1262507383,
    "hit_prefix": 597782128,
    "hit_full": 271132284,
    "misses": 393592971,
    "miss_empty": 2733184,
    "miss_pc": 390778913,
    "miss_span": 1,
    "miss_budget": 79586,
    "miss_system": 0,
    "miss_bytes": 1287,
    "lift_attempts": 393592971,
    "lift_failures": 1,
    "emit_attempts": 393586258,
    "emit_success": 393586258,
    "emit_failures": 0,
    "emitter_calls": 396317903,
    "overflow_retries": 2731645,
    "overflow_executions": 2731645,
    "elapsed_ns": 4356236820943,
    "retired": 2841849721
  },
  "derived": {
    "missPct": 31.1754985594409,
    "pcMissPct": 99.28503347179948,
    "overflowPerEmitPct": 0.6940397294053899,
    "guestInstructionsPerSecond": 652363.4590611677,
    "emitterCallsPerSecond": 90977.12527809924
  },
  "rounds": 8,
  "slots": 1536,
  "results": {
    "aligned16": {
      "original2way": {
        "setsUsed": 384,
        "distinct": 1024,
        "lookups": 8192,
        "misses": 6400,
        "coldMisses": 1024,
        "warmMisses": 5376,
        "warmMissRate": 75
      },
      "mixed2way": {
        "setsUsed": 570,
        "distinct": 1024,
        "lookups": 8192,
        "misses": 3782,
        "coldMisses": 1024,
        "warmMisses": 2758,
        "warmMissRate": 38.4766
      },
      "original4way": {
        "setsUsed": 384,
        "distinct": 1024,
        "lookups": 8192,
        "misses": 1024,
        "coldMisses": 1024,
        "warmMisses": 0,
        "warmMissRate": 0
      },
      "mixed4way": {
        "setsUsed": 355,
        "distinct": 1024,
        "lookups": 8192,
        "misses": 2907,
        "coldMisses": 1024,
        "warmMisses": 1883,
        "warmMissRate": 26.2695
      },
      "fullyAssociative": {
        "setsUsed": 1,
        "distinct": 1024,
        "lookups": 8192,
        "misses": 1024,
        "coldMisses": 1024,
        "warmMisses": 0,
        "warmMissRate": 0
      }
    },
    "page4K_same_offset": {
      "original2way": {
        "setsUsed": 24,
        "distinct": 1024,
        "lookups": 8192,
        "misses": 8192,
        "coldMisses": 1024,
        "warmMisses": 7168,
        "warmMissRate": 100
      },
      "mixed2way": {
        "setsUsed": 570,
        "distinct": 1024,
        "lookups": 8192,
        "misses": 3845,
        "coldMisses": 1024,
        "warmMisses": 2821,
        "warmMissRate": 39.3555
      },
      "original4way": {
        "setsUsed": 12,
        "distinct": 1024,
        "lookups": 8192,
        "misses": 8192,
        "coldMisses": 1024,
        "warmMisses": 7168,
        "warmMissRate": 100
      },
      "mixed4way": {
        "setsUsed": 356,
        "distinct": 1024,
        "lookups": 8192,
        "misses": 2991,
        "coldMisses": 1024,
        "warmMisses": 1967,
        "warmMissRate": 27.4414
      },
      "fullyAssociative": {
        "setsUsed": 1,
        "distinct": 1024,
        "lookups": 8192,
        "misses": 1024,
        "coldMisses": 1024,
        "warmMisses": 0,
        "warmMissRate": 0
      }
    },
    "page4K_varied_offset": {
      "original2way": {
        "setsUsed": 422,
        "distinct": 1024,
        "lookups": 8192,
        "misses": 4286,
        "coldMisses": 1024,
        "warmMisses": 3262,
        "warmMissRate": 45.5078
      },
      "mixed2way": {
        "setsUsed": 577,
        "distinct": 1024,
        "lookups": 8192,
        "misses": 3474,
        "coldMisses": 1024,
        "warmMisses": 2450,
        "warmMissRate": 34.1797
      },
      "original4way": {
        "setsUsed": 347,
        "distinct": 1024,
        "lookups": 8192,
        "misses": 3138,
        "coldMisses": 1024,
        "warmMisses": 2114,
        "warmMissRate": 29.4922
      },
      "mixed4way": {
        "setsUsed": 361,
        "distinct": 1024,
        "lookups": 8192,
        "misses": 2858,
        "coldMisses": 1024,
        "warmMisses": 1834,
        "warmMissRate": 25.5859
      },
      "fullyAssociative": {
        "setsUsed": 1,
        "distinct": 1024,
        "lookups": 8192,
        "misses": 1024,
        "coldMisses": 1024,
        "warmMisses": 0,
        "warmMissRate": 0
      }
    },
    "region4G_alias": {
      "original2way": {
        "setsUsed": 192,
        "distinct": 1024,
        "lookups": 8192,
        "misses": 8192,
        "coldMisses": 1024,
        "warmMisses": 7168,
        "warmMissRate": 100
      },
      "mixed2way": {
        "setsUsed": 561,
        "distinct": 1024,
        "lookups": 8192,
        "misses": 3670,
        "coldMisses": 1024,
        "warmMisses": 2646,
        "warmMissRate": 36.9141
      },
      "original4way": {
        "setsUsed": 192,
        "distinct": 1024,
        "lookups": 8192,
        "misses": 8192,
        "coldMisses": 1024,
        "warmMisses": 7168,
        "warmMissRate": 100
      },
      "mixed4way": {
        "setsUsed": 357,
        "distinct": 1024,
        "lookups": 8192,
        "misses": 2893,
        "coldMisses": 1024,
        "warmMisses": 1869,
        "warmMissRate": 26.0742
      },
      "fullyAssociative": {
        "setsUsed": 1,
        "distinct": 1024,
        "lookups": 8192,
        "misses": 1024,
        "coldMisses": 1024,
        "warmMisses": 0,
        "warmMissRate": 0
      }
    },
    "stride2M": {
      "original2way": {
        "setsUsed": 3,
        "distinct": 1024,
        "lookups": 8192,
        "misses": 8192,
        "coldMisses": 1024,
        "warmMisses": 7168,
        "warmMissRate": 100
      },
      "mixed2way": {
        "setsUsed": 573,
        "distinct": 1024,
        "lookups": 8192,
        "misses": 3649,
        "coldMisses": 1024,
        "warmMisses": 2625,
        "warmMissRate": 36.6211
      },
      "original4way": {
        "setsUsed": 3,
        "distinct": 1024,
        "lookups": 8192,
        "misses": 8192,
        "coldMisses": 1024,
        "warmMisses": 7168,
        "warmMissRate": 100
      },
      "mixed4way": {
        "setsUsed": 354,
        "distinct": 1024,
        "lookups": 8192,
        "misses": 3166,
        "coldMisses": 1024,
        "warmMisses": 2142,
        "warmMissRate": 29.8828
      },
      "fullyAssociative": {
        "setsUsed": 1,
        "distinct": 1024,
        "lookups": 8192,
        "misses": 1024,
        "coldMisses": 1024,
        "warmMisses": 0,
        "warmMissRate": 0
      }
    },
    "capacity3072": {
      "original2way": {
        "setsUsed": 768,
        "distinct": 3072,
        "lookups": 24576,
        "misses": 22784,
        "coldMisses": 3072,
        "warmMisses": 19712,
        "warmMissRate": 91.6667
      },
      "mixed2way": {
        "setsUsed": 755,
        "distinct": 3072,
        "lookups": 24576,
        "misses": 22490,
        "coldMisses": 3072,
        "warmMisses": 19418,
        "warmMissRate": 90.2995
      },
      "original4way": {
        "setsUsed": 384,
        "distinct": 3072,
        "lookups": 24576,
        "misses": 24576,
        "coldMisses": 3072,
        "warmMisses": 21504,
        "warmMissRate": 100
      },
      "mixed4way": {
        "setsUsed": 384,
        "distinct": 3072,
        "lookups": 24576,
        "misses": 23526,
        "coldMisses": 3072,
        "warmMisses": 20454,
        "warmMissRate": 95.1172
      },
      "fullyAssociative": {
        "setsUsed": 1,
        "distinct": 3072,
        "lookups": 24576,
        "misses": 24576,
        "coldMisses": 3072,
        "warmMisses": 21504,
        "warmMissRate": 100
      }
    }
  }
}
```
