#!/usr/bin/env python3
"""One bounded hosted reference diagnostic; never physical Switch acceptance."""
import hashlib
import json
import os
from pathlib import Path
import resource
import subprocess
import time

BASE = Path('/srv/mirbi/memory/projects/exoboot-skrillex-b130-20261217-cab492')
OUT = BASE / 'p1-net-sigpipe-a6a743'
RUN = Path('/srv/mirbi/memory/projects/p1-a6a743/alpine-rootfs-06-network/reference-76261bf-network-07')
SOURCE = OUT / 'source'
KERNEL = Path('/srv/mirbi/memory/projects/p1-a6a743/kernel-01/build/arch/x86/boot/bzImage')
INITRD = Path('/srv/mirbi/memory/projects/p1-a6a743/alpine-rootfs-06-network/initramfs-p1-alpine-3.25.1-x86_64.cpio.gz')
EXECUTABLE = SOURCE / 'build/ld16-reference-net-user'
CMDLINE = ('console=ttyS0,115200 earlyprintk=serial,ttyS0,115200 nokaslr '
           'maxcpus=1 rdinit=/init nolapic noapic acpi=off hpet=disable')


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def limits():
    resource.setrlimit(resource.RLIMIT_AS, (4 * 1024**3, 4 * 1024**3))
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    os.nice(10)


def main():
    assert sha(KERNEL) == 'de3590204d4c20df8b56aed4d4d01b9aa2d83bc467e250d3e59d770a383d0e59'
    assert sha(INITRD) == '0ca2d2b3cacf835c2667a42e10982c7c47c0c91abd962294648e4513df60c169'
    assert sha(EXECUTABLE) == 'c8e1e0de39f51971fc5008e026beeabe92bfc188eb99b43955e7db1139ad5476'
    assert subprocess.check_output(['git', '-C', str(SOURCE), 'rev-parse', 'HEAD'], text=True).strip() == '76261bf5fa9e77d06c2331fbcda164aa18af7ae2'
    assert subprocess.check_output(['git', '-C', str(SOURCE), 'rev-parse', 'HEAD^{tree}'], text=True).strip() == 'e8de0205b56cb9be68d3258fd3bbeba0bd8134d9'
    assert not subprocess.check_output(['git', '-C', str(SOURCE), 'status', '--porcelain'], text=True).strip()
    mem = dict(line.split(':', 1) for line in Path('/proc/meminfo').read_text().splitlines())
    available = int(mem['MemAvailable'].split()[0]) * 1024
    assert available >= 8 * 1024**3, available
    cgroup = {}
    for group in ('system.slice/mirbi-infra.service', 'system.slice'):
        root = Path('/sys/fs/cgroup') / group
        maximum = (root / 'memory.max').read_text().strip()
        current = int((root / 'memory.current').read_text())
        assert maximum == 'max' or int(maximum) - current >= 6 * 1024**3
        cgroup[group] = {'memory_max': maximum, 'memory_current': current}
    RUN.mkdir()
    os.mkfifo(RUN / 'input', 0o600)
    keeper = os.open(RUN / 'input', os.O_RDWR | os.O_NONBLOCK)
    read_fd = os.open(RUN / 'input', os.O_RDONLY)
    command = ['/usr/bin/timeout', '-s', 'TERM', '-k', '5', '900',
               str(EXECUTABLE), str(KERNEL), str(INITRD), '1536', '3200000000',
               'reference', '--profile16', '--max-calls=440000',
               '--progress=4000000', '--serial-stdin', '--net-user', '--rtc-host', '--cmdline=' + CMDLINE]
    record = {'purpose': 'Unmodified Alpine DHCP, DNS, verified APK HTTPS/package fetch over VirtIO-net and native libslirp; diagnostic kernel only',
              'physical_execution': False, 'stock_kernel_acceptance': False, 'stock_os_acceptance': False, 'network_nonce': '052a81192a30cbed09a439a9ffb2c2a1', 'kernel_sha256': sha(KERNEL), 'initrd_sha256': sha(INITRD), 'guest_input_commands_sent': [],
              'source_commit': '76261bf5fa9e77d06c2331fbcda164aa18af7ae2',
              'source_tree': 'e8de0205b56cb9be68d3258fd3bbeba0bd8134d9',
              'binary_sha256': sha(EXECUTABLE), 'command': command,
              'mem_available_bytes_before': available, 'cgroup_before': cgroup,
              'rlimit_as_bytes': 4 * 1024**3, 'nice_increment': 10,
              'start_utc': time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime()),
              'start_host_uptime': Path('/proc/uptime').read_text().strip()}
    env = dict(os.environ, LD_LIBRARY_PATH='/home/mirbi/projects/noosphere-novm-r02/runtime/usr/lib/x86_64-linux-gnu:/home/mirbi/projects/noosphere-novm-r02/compat:/srv/mirbi/memory/projects/exoboot-visual-20261217-3eb8805d/exodus-build/host-deps/usr/lib/x86_64-linux-gnu:/srv/mirbi/memory/projects/exoboot-visual-20261217-3eb8805d/exodus-build/host-deps/lib/x86_64-linux-gnu')
    record['ld_library_path'] = env['LD_LIBRARY_PATH']
    start = time.monotonic()
    with (RUN / 'serial.log').open('xb') as serial, (RUN / 'runner.log').open('xb') as diagnostics:
        child = subprocess.Popen(command, stdin=read_fd, stdout=serial,
                                 stderr=diagnostics, close_fds=True,
                                 preexec_fn=limits, env=env)
        os.close(read_fd)
        record['timeout_pid'] = child.pid
        record['timeout_proc_starttime'] = Path(f'/proc/{child.pid}/stat').read_text().split()[21]
        with (RUN / 'started.json').open('x') as out:
            json.dump(record, out, indent=2)
            out.write('\n')
        completion_markers = ['P1:ALPINE local-userspace PASS', 'P1NET-BEGIN:052a81192a30cbed09a439a9ffb2c2a1', 'P1NET-DHCP:052a81192a30cbed09a439a9ffb2c2a1', 'P1NET-DNS:052a81192a30cbed09a439a9ffb2c2a1', 'P1NET-HTTPS-INDEX:052a81192a30cbed09a439a9ffb2c2a1', 'P1NET-PACKAGE:052a81192a30cbed09a439a9ffb2c2a1', 'P1NET-END:052a81192a30cbed09a439a9ffb2c2a1', 'P1:ALPINE network-exit=0', 'skrillex-alpine#']
        record['completion_markers'] = completion_markers
        record['completion_triggered_stop'] = False
        while child.poll() is None:
            serial_bytes = (RUN / 'serial.log').read_bytes().replace(b'\r\n', b'\n')
            positions = [serial_bytes.find(x.encode()) for x in completion_markers]
            if all(x >= 0 for x in positions) and positions == sorted(positions):
                record['completion_triggered_stop'] = True
                record['completion_observed_utc'] = time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime())
                record['completion_observed_serial_sha256'] = sha(RUN / 'serial.log')
                child.terminate()
                break
            if b'P1:ALPINE network-exit=' in serial_bytes and b'skrillex-alpine#' in serial_bytes:
                record['guest_probe_failed_stop'] = True
                child.terminate()
                break
            time.sleep(1)
        status = child.wait()
    os.close(keeper)
    usage = resource.getrusage(resource.RUSAGE_CHILDREN)
    record.update({'exit_code': status, 'elapsed_seconds': round(time.monotonic() - start, 6),
                   'end_host_uptime': Path('/proc/uptime').read_text().strip(),
                   'child_user_seconds': usage.ru_utime,
                   'child_system_seconds': usage.ru_stime,
                   'child_max_rss_kib': usage.ru_maxrss,
                   'guest_init_acceptance_claim': False,
                   'qualification': 'Existing reference engine on hosted x86_64, not Switch native execution. GNU timeout may report 124 at its wall limit; that is not physical raw 143. No guest commands are supplied.'})
    record['artifacts'] = {name: {'bytes': (RUN / name).stat().st_size,
                                 'sha256': sha(RUN / name)}
                           for name in ('serial.log', 'runner.log')}
    with (RUN / 'result.json').open('x') as out:
        json.dump(record, out, indent=2)
        out.write('\n')
    print(json.dumps(record, indent=2), flush=True)


if __name__ == '__main__':
    main()
