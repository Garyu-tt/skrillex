import hashlib,json,os,pathlib,subprocess,time,traceback
root=pathlib.Path("/mnt/c/Users/mIrbI/Documents/Exoboot-Skrillex-Continuation/cab492c50379")
repo=root/"skrillex"; out=root/"skrillex-build-evidence";out.mkdir(exist_ok=True)
report={"schema":1,"source_commit":"bd4a2ba92ef358ca22da9ab3ef870e7dd706552d","started_utc":time.strftime("%Y-%m-%dT%H:%M:%SZ",time.gmtime()),"scope":"host_and_aarch64_build_only","physical_device_access":False,"steps":[]}
def save(): (out/"result.json").write_text(json.dumps(report,indent=2)+"\n")
def run(name,argv,timeout=240):
    start=time.monotonic()
    with (out/(name+".log")).open("w") as log:
        r=subprocess.run(argv,cwd=repo,stdout=log,stderr=subprocess.STDOUT,timeout=timeout)
    report["steps"].append({"name":name,"argv":argv,"exit_code":r.returncode,"seconds":round(time.monotonic()-start,3)})
    save()
    if r.returncode: raise RuntimeError(name+" failed")
try:
    head=subprocess.check_output(["git","rev-parse","HEAD"],cwd=repo,text=True).strip()
    if head!=report["source_commit"]:raise RuntimeError("source changed")
    report["tools"]={n:subprocess.check_output([n,"--version"],text=True).splitlines()[0] for n in ["make","aarch64-linux-gnu-gcc","aarch64-linux-gnu-nm","aarch64-linux-gnu-objcopy","aarch64-linux-gnu-readelf","qemu-aarch64","python3"]}
    save()
    common=["make","-j1","CROSS_CC=/usr/bin/aarch64-linux-gnu-gcc","CROSS_NM=/usr/bin/aarch64-linux-gnu-nm","CROSS_OBJCOPY=/usr/bin/aarch64-linux-gnu-objcopy","CROSS_READELF=/usr/bin/aarch64-linux-gnu-readelf"]
    run("aarch64-abi",common+["BUILD_DIR=build/takeover-aarch64","check-linux-direct16-aarch64"])
    for n in (1,2):
        run("build-"+str(n),common+["BUILD_DIR=build/takeover-repro-"+str(n),"linux-direct16-runtime","linux-direct16-receiver","check-linux-direct16-startup"])
    paths=["profile16-virt/linux-direct16-a57-virt.bin","profile16-virt/linux-direct16-a57-virt.elf","profile16-receiver/linux-direct16-a57-receiver.o"]
    report["artifacts"]={}
    for rel in paths:
        a=repo/"build/takeover-repro-1"/rel;b=repo/"build/takeover-repro-2"/rel
        da=a.read_bytes();db=b.read_bytes()
        report["artifacts"][rel]={"bytes":len(da),"sha256":hashlib.sha256(da).hexdigest(),"second_sha256":hashlib.sha256(db).hexdigest(),"identical":da==db}
    if not all(x["identical"] for x in report["artifacts"].values()):raise RuntimeError("artifacts differ")
    report["status"]="PASS_BUILD_ONLY"
except Exception as e:
    report["status"]="FAIL";report["error"]=str(e);(out/"supervisor-error.txt").write_text(traceback.format_exc())
finally:
    report["finished_utc"]=time.strftime("%Y-%m-%dT%H:%M:%SZ",time.gmtime());save()
