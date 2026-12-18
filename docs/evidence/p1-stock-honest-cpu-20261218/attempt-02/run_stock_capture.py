#!/usr/bin/env python3
"""Bounded stock-OS run with one software scanout; continue beyond shell to graphical progress."""
from pathlib import Path
import argparse
import fcntl
import hashlib
import json
import os
import resource
import signal
import stat
import subprocess
import time
import traceback

D = Path('/srv/mirbi/memory/projects/p1-proshka-20261218/stock-baseline-honest-02')
interrupted = False

def digest(path):
    h = hashlib.sha256()
    with Path(path).open('rb') as f:
        for b in iter(lambda: f.read(4 * 1024 * 1024), b''):
            h.update(b)
    return h.hexdigest()

def identity(path):
    s = os.stat(path, follow_symlinks=False)
    return {n: getattr(s, n) for n in ('st_dev', 'st_ino', 'st_mode', 'st_nlink',
                                      'st_size', 'st_mtime_ns', 'st_ctime_ns')}

def write_exclusive(path, value):
    with Path(path).open('x') as f:
        json.dump(value, f, indent=2)
        f.write('\n')

def proc_start(pid):
    # Field 2 (comm) may contain spaces; starttime is field 22.
    text = Path('/proc', str(pid), 'stat').read_text()
    return text.rsplit(')', 1)[1].split()[19]

def interrupted_handler(signum, frame):
    global interrupted
    interrupted = True

def child_limits():
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    resource.setrlimit(resource.RLIMIT_AS, (6 * 1024**3, 6 * 1024**3))
    os.nice(10)

def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--plan-sha256', required=True)
    parser.add_argument('--validate-only', action='store_true')
    args = parser.parse_args()
    plan_file = D / 'run-plan.json'
    assert digest(plan_file) == args.plan_sha256, 'Plan changed'
    plan = json.loads(plan_file.read_text())
    assert plan['source_commit'] == '0d04fe6fe3e4d69ab48af848053f99de344b12d1'
    assert plan['partial_x87_advertisement'] is False
    assert plan['cpuid_leaf1_edx'] == '0000a170'
    assert plan['whole_guest_started'] is False
    assert '--code-fingerprint' in plan['argv'] and plan['code_fingerprint_enabled']
    assert plan['initrd_container_transformed'] and not plan['original_initrd_container_used']
    assert plan['initrd_preparation']['all_cpio_archive_bytes_and_order_preserved']
    assert plan['argv'][2] == str(D/'inputs/initrd.expanded.cpio')
    assert plan['wall_bound_seconds'] == 7200
    assert plan['source_disk']['sha256'] == '32cf6249beec88a14072c836c8da97bfd145e6f7ecbd71a21310e3988010b202'
    assert digest(__file__) == plan['supervisor_sha256']
    for entry in plan['pinned_files']:
        path = Path(entry['path'])
        assert path.stat().st_size == entry['bytes'] and digest(path) == entry['sha256'], str(path)
    source = Path(plan['source_disk']['path'])
    source_fd = os.open(source, os.O_RDONLY | os.O_NOFOLLOW | os.O_CLOEXEC)
    fcntl.flock(source_fd, fcntl.LOCK_SH | fcntl.LOCK_NB)
    source_identity = identity(source)
    assert stat.S_ISREG(source_identity['st_mode'])
    assert source_identity == plan['source_disk']['identity']
    assert digest(source) == plan['source_disk']['sha256']
    disk = Path(plan['mutable_disk'])
    assert disk.resolve() != source.resolve()
    assert (disk.stat().st_dev, disk.stat().st_ino) != (source_identity['st_dev'], source_identity['st_ino'])
    disk_fd = os.open(disk, os.O_RDONLY | os.O_NOFOLLOW | os.O_CLOEXEC)
    fcntl.flock(disk_fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
    disk_before = identity(disk)
    disk_fd_stat = os.fstat(disk_fd)
    assert all(getattr(disk_fd_stat, key) == value for key, value in disk_before.items())
    assert stat.S_ISREG(disk_before['st_mode']) and disk_before['st_nlink'] == 1
    assert disk_before == plan['mutable_disk_identity']
    initial_disk = plan['mutable_disk_initial']
    assert initial_disk['path'] == str(disk) and initial_disk['resolved'] == str(disk.resolve())
    assert disk_before['st_size'] == initial_disk['bytes'] == plan['source_disk']['bytes']
    assert digest(disk) == initial_disk['sha256'] == plan['source_disk']['sha256']
    available = int(next(line.split()[1] for line in Path('/proc/meminfo').read_text().splitlines()
                         if line.startswith('MemAvailable:'))) * 1024
    assert available >= 4 * 1024**3
    if args.validate_only:
        os.close(disk_fd)
        os.close(source_fd)
        print(json.dumps({'status': 'PLAN_AND_ALL_INPUT_HASHES_VALID',
                          'whole_guest_started': False, 'plan_sha256': args.plan_sha256,
                          'binary_sha256': plan['binary_sha256'],
                          'mem_available_bytes': available, 'argv': plan['argv']}))
        return
    preceding = Path(plan['previous_run']['directory'])
    previous_result = json.loads((preceding / 'result.json').read_text())
    assert previous_result['status'] == 'FINISHED_NOT_P1_ACCEPTANCE'
    assert previous_result['source_commit'] == plan['previous_run']['source_commit']
    assert previous_result['plan_sha256'] == plan['previous_run']['plan_sha256']
    previous_identity = json.loads((preceding / 'runner-identity.json').read_text())
    try:
        assert proc_start(previous_identity['pid']) != previous_identity['starttime'], 'Preceding runner is still alive'
    except (FileNotFoundError, ProcessLookupError):
        pass
    preceding_result_sha256 = digest(preceding / 'result.json')
    run = D / 'run-01'
    run.mkdir(mode=0o700)
    fifo = run / 'stdin.fifo'
    os.mkfifo(fifo, 0o600)
    input_fd = os.open(fifo, os.O_RDWR | os.O_NONBLOCK | os.O_CLOEXEC)
    env = dict(os.environ)
    for key in ('LD_PRELOAD', 'LD_AUDIT', 'DISPLAY', 'WAYLAND_DISPLAY'):
        env.pop(key, None)
    env.update(plan['environment'])
    outer = ['/usr/bin/timeout', '-s', 'TERM', '-k', '5',
             str(plan['wall_bound_seconds'])] + plan['argv']
    record = {'schema': 'p1-stock-ubuntu-full-os-software-capture-v1',
              'plan_sha256': args.plan_sha256,
              'preceding_result_sha256': preceding_result_sha256,
              'source_commit': plan['source_commit'], 'source_tree': plan['source_tree'],
              'binary_sha256': plan['binary_sha256'], 'command': outer,
              'environment': plan['environment'], 'physical_execution': False,
              'host_software_renderer': True, 'requested_scanouts': 1, 'connected_scanouts': None,
              'full_kde_acceptance': False, 'guest_input_commands_sent': [],
              'original_guest_kernel_and_userspace': True,
              'partial_x87_advertisement': False, 'cpuid_leaf1_edx': plan['cpuid_leaf1_edx'],
              'original_initrd_container_used': False, 'initrd_container_transformed': True,
              'initrd_preparation': plan['initrd_preparation'],
              'preceding_original_gzip_control': plan['preceding_original_gzip_control'],
              'source_disk_before': source_identity, 'mem_available_bytes_before': available,
              'mutable_disk_before': disk_before,
              'mutable_disk_initial_sha256': initial_disk['sha256'],
              'mutable_disk_initial_verified': True,
              'rlimit_as_bytes': 6 * 1024**3, 'rlimit_core_bytes': 0, 'nice_increment': 10,
              'start_utc': time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime()),
              'start_uptime': Path('/proc/uptime').read_text().strip(),
              'seed_value_logged': False, 'code_fingerprint_enabled': True, 'code_fingerprint_window': 15, 'sensitive_fault_registers_suppressed': True,
              'completion_policy': plan['completion_policy']}
    started = time.monotonic()
    process = None
    stopped = None
    last_progress_at = 0
    captured_runner = False
    markers = {}
    for sig in (signal.SIGTERM, signal.SIGINT):
        signal.signal(sig, interrupted_handler)

    def stop_owned(reason):
        nonlocal stopped
        if process is None or process.poll() is not None:
            return
        assert proc_start(process.pid) == record['timeout_starttime'], 'PID identity changed'
        stopped = reason
        os.killpg(process.pid, signal.SIGTERM)
        try:
            process.wait(timeout=10)
        except subprocess.TimeoutExpired:
            if process.poll() is None:
                assert proc_start(process.pid) == record['timeout_starttime']
                os.killpg(process.pid, signal.SIGKILL)
                process.wait(timeout=5)

    try:
        with (run / 'serial.log').open('xb') as serial, (run / 'runner.log').open('xb') as runner:
            assert identity(disk) == disk_before, 'Mutable disk changed after preflight'
            # The production backend takes its own exclusive lock. Holding
            # this separate open-file-description lock would prevent attach.
            os.close(disk_fd)
            disk_fd = None
            record['mutable_disk_lock_handoff'] = 'preflight closed; runtime owns subsequent exclusive lock'
            process = subprocess.Popen(outer, stdin=input_fd, stdout=serial, stderr=runner,
                                       env=env, start_new_session=True, preexec_fn=child_limits)
            record['timeout_pid'] = process.pid
            record['timeout_starttime'] = proc_start(process.pid)
            record['whole_guest_started'] = True
            record['start_evidence_boundary'] = 'Runtime process launched; guest execution requires separate instruction/log evidence'
            write_exclusive(run / 'started.json', record)
            while process.poll() is None:
                if not captured_runner:
                    children_file = Path('/proc', str(process.pid), 'task', str(process.pid), 'children')
                    children = children_file.read_text().split() if children_file.exists() else []
                    for child in children:
                        child_root = Path('/proc', child)
                        try:
                            exe = str((child_root / 'exe').resolve(strict=True))
                            if exe != str(Path(plan['argv'][0]).resolve()):
                                continue
                            (run / 'runner.argv.nul').write_bytes((child_root / 'cmdline').read_bytes())
                            (run / 'runner.maps.initial').write_bytes((child_root / 'maps').read_bytes())
                            write_exclusive(run / 'runner-identity.json',
                                            {'pid': int(child), 'starttime': proc_start(int(child)), 'exe': exe})
                            captured_runner = True
                            break
                        except (FileNotFoundError, ProcessLookupError):
                            pass
                size = (run / 'serial.log').stat().st_size
                if size > 256 * 1024**2 or (run / 'runner.log').stat().st_size > 256 * 1024**2:
                    stop_owned('log-size-bound')
                    break
                with (run / 'serial.log').open('rb') as f:
                    f.seek(max(0, size - 1024 * 1024))
                    text = f.read()
                for key, token in {
                    'kernel_init': b'Run /init as init process',
                    'root_disk': b'EXT4-fs (vda)',
                    'systemd_pid1': b'systemd[1]:',
                    'virtio_gpu_drm': b'Initialized virtio_gpu',
                    'serial_root_prompt': b'root@skrillex-ubuntu:',
                    'display_manager': b'Started sddm.service',
                    'graphical_target': b'Reached target graphical.target',
                    'plasma_session': b'plasma_session',
                }.items():
                    if token in text and key not in markers:
                        markers[key] = {'utc': time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime()),
                                        'elapsed_seconds': time.monotonic() - started,
                                        'observed_serial_bytes': size}
                        write_exclusive(run / ('observed-' + key + '.json'), markers[key])
                fatal = next((token for token in (
                    b'Kernel panic - not syncing:',
                    b'Unable to boot - please use a kernel appropriate for your CPU.'
                ) if token in text), None)
                if fatal is not None:
                    write_exclusive(run / 'observed-terminal-guest-fault.json', {
                        'utc': time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime()),
                        'marker': fatal.decode('ascii'), 'serial_bytes': size,
                        'classification': 'guest terminal marker; external supervisor stop follows'})
                    stop_owned('observed-terminal-guest-fault')
                    break
                if time.monotonic() - last_progress_at >= 10:
                    runner_text = (run / 'runner.log').read_text(errors='replace')
                    if 'connected-scanouts=1' in runner_text:
                        record['connected_scanouts'] = 1
                    latest = D / 'capture' / 'scanout-latest.json'
                    if latest.is_file() and 'software_scanout_frame' not in markers:
                        markers['software_scanout_frame'] = {
                            'utc': time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime()),
                            'elapsed_seconds': time.monotonic() - started,
                            'metadata_path': str(latest)}
                        write_exclusive(run / 'observed-software_scanout_frame.json',
                                        markers['software_scanout_frame'])
                    progress = {'elapsed_seconds': time.monotonic() - started,
                                'connected_scanouts': record['connected_scanouts'],
                                'markers': markers, 'serial_bytes': size,
                                'runner_bytes': (run / 'runner.log').stat().st_size}
                    (run / 'progress.json.partial').write_text(json.dumps(progress, indent=2) + '\n')
                    os.replace(run / 'progress.json.partial', run / 'progress.json')
                    last_progress_at = time.monotonic()
                if interrupted:
                    stop_owned('supervisor-signal')
                    break
                if time.monotonic() - started >= plan['wall_bound_seconds'] + 10:
                    stop_owned('supervisor-wall-bound')
                    break
                time.sleep(2)
            process.wait(timeout=10)
            serial.flush(); runner.flush()
            os.fsync(serial.fileno()); os.fsync(runner.fileno())
    except BaseException:
        (run / 'supervisor-traceback.txt').write_text(traceback.format_exc())
        stop_owned('supervisor-exception')
        raise
    finally:
        os.close(input_fd)
        record['exit_code'] = process.returncode if process is not None else None
        record['status'] = 'FINISHED_NOT_P1_ACCEPTANCE'
        record['stop_reason'] = stopped
        record['elapsed_seconds'] = time.monotonic() - started
        record['end_utc'] = time.strftime('%Y-%m-%dT%H:%M:%SZ', time.gmtime())
        record['end_uptime'] = Path('/proc/uptime').read_text().strip()
        record['observed_markers'] = markers
        record['source_disk_after'] = identity(source)
        record['source_disk_final_sha256'] = digest(source)
        record['source_disk_unchanged'] = (record['source_disk_after'] == source_identity and
            record['source_disk_final_sha256'] == plan['source_disk']['sha256'])
        record['mutable_disk_final'] = {'bytes': disk.stat().st_size, 'sha256': digest(disk)}
        record['artifacts'] = {p.name: {'bytes': p.stat().st_size, 'sha256': digest(p)}
                               for p in sorted(run.iterdir()) if p.is_file()}
        capture = D / 'capture'
        record['capture_artifacts'] = {p.name: {'bytes': p.stat().st_size, 'sha256': digest(p)}
                                       for p in sorted(capture.iterdir()) if p.is_file()} if capture.is_dir() else {}
        record['child_cpu_usage'] = {k: getattr(resource.getrusage(resource.RUSAGE_CHILDREN), k)
                                     for k in ('ru_utime', 'ru_stime', 'ru_maxrss')}
        write_exclusive(run / 'result.json', record)
        if disk_fd is not None:
            os.close(disk_fd)
        os.close(source_fd)
        print(json.dumps({'directory': str(run), 'exit_code': record['exit_code'],
                          'stop_reason': stopped, 'observed_markers': list(markers),
                          'source_disk_unchanged': record['source_disk_unchanged']}))

if __name__ == '__main__':
    main()
