import pathlib,hashlib,subprocess,json,datetime
D=pathlib.Path(r'C:\Users\mIrbI\Documents\Exoboot-Skrillex-Continuation\cab492c50379\p0\p1-x87-memory-proshka-20261218-v2')
h=hashlib.sha256((D/'driver.py').read_bytes()).hexdigest()
assert h=='23915377d0b14cba3505514248ad8a00073d10091758613ce445cfe09a08db64'
c='wsl.exe -d Ubuntu -- python3 /mnt/c/Users/mIrbI/Documents/Exoboot-Skrillex-Continuation/cab492c50379/p0/p1-x87-memory-proshka-20261218-v2/driver.py'
with (D/'launch-intent.json').open('x') as f:json.dump({'command':c,'driver_sha256':h,'created_utc':datetime.datetime.now(datetime.timezone.utc).isoformat()},f)
ps="([wmiclass]'Win32_Process').Create('"+c+"') | Select-Object ProcessId,ReturnValue | ConvertTo-Json -Compress"
r=subprocess.run(['powershell.exe','-NoProfile','-NonInteractive','-Command',ps],capture_output=True,text=True)
assert r.returncode==0,(r.stdout,r.stderr)
v=json.loads(r.stdout);v.update(command=c,utc=datetime.datetime.now(datetime.timezone.utc).isoformat())
with (D/'launch.json').open('x') as f:json.dump(v,f)
print(json.dumps(v));assert v['ReturnValue']==0
