# SPDX-License-Identifier: GPL-3.0-or-later
# Synthetic shell regression; no kernel or cross compiler required.
import os, subprocess, tempfile, pathlib
base=pathlib.Path(__file__).resolve().parent
for version in ['check_linux_direct_native_replay']:
    for scenario in ['valid','kernel-error','initramfs-error','report-error','wrong-digest','directory-race','file-race','existing','dangling-symlink','symlink-race','escaped-path','option-path']:
        with tempfile.TemporaryDirectory() as td:
            d=pathlib.Path(td)
            if scenario=='escaped-path': d=d/r'with\slash'; d.mkdir()
            bin=d/'bin'; bin.mkdir(); out=d/'result'
            kernel=d/('-kernel' if scenario=='option-path' else 'kernel')
            init=d/('-initramfs' if scenario=='option-path' else 'initramfs')
            kernel.write_bytes(b'k'); init.write_bytes(b'ii')
            if scenario=='existing': out.write_text('existing')
            if scenario=='dangling-symlink': out.symlink_to(d/'target'/'result'); (d/'target').mkdir()
            def stub(name,script):
                p=bin/name;p.write_text('#!/bin/sh\nset -eu\n'+script);p.chmod(0o755)
            stub('sha256sum', '''if [ "$#" -eq 0 ]; then
    case $(wc -c) in 1) name=kernel;; 2) name=initramfs;; 348) name=report.bin;; *) exit 9;; esac
    file=-
else
    file=$1; name=${file##*/}; [ -f "$file" ] || exit 9
fi
case "$name" in
kernel|-kernel) digest=d540850bfbf1beba3ded6b2965b9d0249b23fbcb3e90e7dc0845ac7ad86bc861; kind=kernel;;
initramfs|-initramfs) digest=1d4f46893301bd15c214524dab0e44c33d79cf549bc0bb14711ab2224b548d40; kind=initramfs;;
report.bin|result) digest=464171e68d8448b8ce83a977a40541b572dae334b0a43f05610e67cfa05815b2; kind=report;;
*) exit 9;; esac
if [ "$SCENARIO" = wrong-digest ] && [ "$kind" = report ]; then digest=bad; fi
# Match GNU filename escaping when a file argument contains a backslash.
if [ "$SCENARIO" = escaped-path ] && [ "$file" != - ]; then printf '\\\\'; fi
printf '%s  %s\\n' "$digest" "$file"
if [ "$SCENARIO" = "$kind-error" ]; then exit 9; fi
''')
            stub('cc-stub', 'exit 0\n')
            stub('qemu-stub', '''head -c 348 /dev/zero > "$4"
case "$SCENARIO" in directory-race) mkdir "$RESULT";; file-race) printf 'raced' > "$RESULT";; symlink-race) ln -s "${RESULT}.missing" "$RESULT";; esac
''')
            # qemu arguments: executable, kernel, initramfs, report
            env=dict(os.environ,PATH=str(bin)+':'+os.environ['PATH'],CROSS_CC='cc-stub',QEMU_AARCH64='qemu-stub',SCENARIO=scenario,RESULT=str(out))
            p=subprocess.run(['sh',str(base/f'{version}.sh'),kernel.name if scenario=='option-path' else str(kernel),init.name if scenario=='option-path' else str(init),str(out)],cwd=d,env=env,capture_output=True,text=True)
            if scenario in ['valid','escaped-path','option-path']: ok=p.returncode==0 and out.is_file() and out.stat().st_size==348
            elif scenario=='directory-race': ok=p.returncode!=0 and out.is_dir() and not list(out.iterdir())
            elif scenario in ['file-race','existing']: ok=p.returncode!=0 and out.read_text()==('raced' if scenario=='file-race' else 'existing')
            elif scenario in ['dangling-symlink','symlink-race']: ok=p.returncode!=0 and out.is_symlink() and not out.exists()
            else: ok=p.returncode!=0 and not out.exists()
            print(version,scenario,'PASS' if ok else 'FAIL',p.returncode)
            if not ok: raise AssertionError((scenario,p.stdout,p.stderr))
