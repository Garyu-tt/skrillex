#!/usr/bin/env python3
"""Look up PCs in the exact original 6.8.0-151 System.map (nokaslr)."""
from pathlib import Path
import bisect,hashlib,json,re,sys
p=Path(sys.argv[1]);raw=p.read_bytes()
expected='7b739b3017a687a719ae89ad5d43974d97e5d99fedaf0ed85015faa66eb54b50'
assert len(raw)==9161619 and hashlib.sha256(raw).hexdigest()==expected
symbols=[]
for line in raw.decode().splitlines():
    m=re.fullmatch(r'([0-9a-fA-F]+)\s+(\S)\s+(\S+)',line)
    assert m,line
    symbols.append((int(m[1],16),m[2],m[3]))
symbols.sort();addresses=[x[0] for x in symbols];results=[]
for token in sys.argv[2:]:
    pc=int(token,0);i=bisect.bisect_right(addresses,pc)-1;assert i>=0
    addr,kind,name=symbols[i];j=bisect.bisect_left(addresses,addr)
    results.append({'rip':hex(pc),'symbol_address':hex(addr),'offset':hex(pc-addr),
                    'symbols_at_address':[{'type':t,'name':n} for _,t,n in symbols[j:i+1]],
                    'next_symbol_address':hex(symbols[i+1][0]) if i+1<len(symbols) else None})
print(json.dumps({'System.map_sha256':expected,'load_bias':0,'assumption':'nokaslr; addresses from this original kernel','matches':results},indent=2))
