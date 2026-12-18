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
OUT = BASE / 'p1-alpine-cpu-a6a743'
RUN = Path('/srv/mirbi/memory/projects/p1-a6a743/alpine-rootfs-03/reference-8eb31b3-p1')
SOURCE = OUT / 'source'
KERNEL = Path('/srv/mirbi/memory/projects/p1-a6a743/kernel-01/build/arch/x86/boot/bzImage')
INITRD = Path('/srv/mirbi/memory/projects/p1-a6a743/alpine-rootfs-03/initramfs-p1-alpine-3.25.1-x86_64.cpio.gz')
EXECUTABLE = SOURCE / 'build/ld16-reference'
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
    assert sha(INITRD) == 'fed56e62acb742b060c80f5347e5c50e6cde0516bc6b104e7f9932787d0032b2'
    assert sha(EXECUTABLE) == 'bd2a1d7a80b3b6ee431cf6f1c5157764da490ad07be946e6b20a5c299882745f'
    assert subprocess.check_output(['git', '-C', str(SOURCE), 'rev-parse', 'HEAD'], text=True).strip() == '8eb31b3225ed82584c4122ce172e235292c6742a'
    assert subprocess.check_output(['git', '-C', str(SOURCE), 'rev-parse', 'HEAD^{tree}'], text=True).strip() == '98c1403896f2e8619b2e928aff144ec75ef5d135'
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
    command = ['/usr/bin/timeout', '-s', 'TERM', '-k', '5', '600',
               str(EXECUTABLE), str(KERNEL), str(INITRD), '1536', '3200000000',
               'reference', '--profile16', '--max-calls=440000',
               '--progress=4000000', '--serial-stdin', '--cmdline=' + CMDLINE]
    record = {'purpose': 'P1 official Alpine userspace and extended kernel on hosted reference',
              'physical_execution': False, 'guest_input_commands_sent': [],
              'source_commit': '8eb31b3225ed82584c4122ce172e235292c6742a',
              'source_tree': '98c1403896f2e8619b2e928aff144ec75ef5d135',
              'binary_sha256': sha(EXECUTABLE), 'command': command,
              'mem_available_bytes_before': available, 'cgroup_before': cgroup,
              'rlimit_as_bytes': 4 * 1024**3, 'nice_increment': 10,
              'start_utc': time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime()),
              'start_host_uptime': Path('/proc/uptime').read_text().strip()}
    start = time.monotonic()
    with (RUN / 'serial.log').open('xb') as serial, (RUN / 'runner.log').open('xb') as diagnostics:
        child = subprocess.Popen(command, stdin=read_fd, stdout=serial,
                                 stderr=diagnostics, close_fds=True,
                                 preexec_fn=limits)
        os.close(read_fd)
        record['timeout_pid'] = child.pid
        record['timeout_proc_starttime'] = Path(f'/proc/{child.pid}/stat').read_text().split()[21]
        with (RUN / 'started.json').open('x') as out:
            json.dump(record, out, indent=2)
            out.write('\n')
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
