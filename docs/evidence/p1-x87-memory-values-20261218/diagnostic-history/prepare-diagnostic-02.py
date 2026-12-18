from pathlib import Path
import hashlib,json
D=Path('C:\\Users\\mIrbI\\Documents\\Exoboot-Skrillex-Continuation\\cab492c50379\\p0\\p1-x87-memory-proshka-20261218-v1')
p=D/'native-diagnostic-02';p.mkdir()
s=(D/'source/tests/x64_x87_memory_native_oracle.c').read_text()
s=s.replace('int main(void) {','int main(void) { setvbuf(stdout, NULL, _IONBF, 0);',1)
s=s.replace('    assert(caught && trap == (pending ? 16 : 14));', '''    if (!caught || trap != (pending ? 16 : 14)) fprintf(stderr, "MEMORY width=%u store=%u full=%u unmasked=%u pending=%u signal=%d trap=%d error=%lu CW=%02x%02x SW=%02x%02x outputSW=%02x%02x%c", width, store, full, unmasked, pending, caught, trap, fault_error, input.bytes[1],input.bytes[0],input.bytes[3],input.bytes[2], caught?0:output.bytes[3],caught?0:output.bytes[2], 10);
    assert(caught && trap == (pending ? 16 : 14));''')
(p/'probe.c').write_text(s)
print(hashlib.sha256(s.encode()).hexdigest())
