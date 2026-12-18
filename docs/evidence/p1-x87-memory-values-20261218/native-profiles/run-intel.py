from pathlib import Path
import subprocess,json
D=Path('C:\\Users\\mIrbI\\Documents\\Exoboot-Skrillex-Continuation\\cab492c50379\\p0\\p1-x87-memory-proshka-20261218-v1\\native-profiles-05')
W='/mnt/c/Users/mIrbI/Documents/Exoboot-Skrillex-Continuation/cab492c50379/p0/p1-x87-memory-proshka-20261218-v1/native-profiles-05'
commands=[['cc','-O3','-fstrict-aliasing','-Wall','-Wextra','-Werror','-Wpedantic','-UNDEBUG',W+'/probe.c','-o',W+'/probe'],['python3','-c',"import resource,os;resource.setrlimit(resource.RLIMIT_CORE,(0,0));os.execv("+repr(W+'/probe')+",["+repr(W+'/probe')+"])"]]
commands.append(['python3','-c',"import resource,os;resource.setrlimit(resource.RLIMIT_CORE,(0,0));os.execv("+repr(W+'/probe')+",["+repr(W+'/probe')+",'--guest-contract'])"])
records=[]
for i,c in enumerate(commands):
 p=subprocess.run(['wsl.exe','-d','Ubuntu','--']+c,capture_output=True,timeout=30)
 for k,b in [('stdout',p.stdout),('stderr',p.stderr)]: (D/(str(i)+'.'+k)).write_bytes(b)
 records.append({'argv':c,'code':p.returncode,'stdout':p.stdout.decode(errors='replace'),'stderr':p.stderr.decode(errors='replace')})
 if p.returncode:break
(D/'result.json').write_text(json.dumps(records,indent=2))
print(json.dumps(records))
