#!/usr/bin/env python3
"""Verify preserved honest-CPU experiments without trusting derived counts."""
import argparse
import hashlib
import json
import pathlib
import re
import tarfile


def need(condition, message):
    if not condition:
        raise ValueError(message)


def record(data):
    return {'bytes': len(data), 'sha256': hashlib.sha256(data).hexdigest()}


def load(path):
    return json.loads(path.read_bytes())


def verify_seals(root, manifest):
    for name, expected in manifest['files'].items():
        rel = pathlib.PurePosixPath(name)
        need(not rel.is_absolute() and '..' not in rel.parts, 'unsafe path: '+name)
        path = root / name
        need(path.is_file() and not path.is_symlink(), 'missing regular file: '+name)
        need(record(path.read_bytes()) == expected, 'seal mismatch: '+name)


def verify(root):
    top = load(root/'manifest.json')
    verify_seals(root, top)
    first, second = root/'attempt-01', root/'attempt-02'
    verify_seals(first, load(first/'export-manifest.json'))
    verify_seals(second, load(second/'export-manifest.json'))
    corrected_export = load(second/'export-manifest-v2.json')
    verify_seals(second, corrected_export)
    old = load(second/'final-observation.json')
    observation = load(second/'final-observation-v2.json')
    need(corrected_export['authoritative_observation'] == 'final-observation-v2.json', 'wrong authoritative summary')
    need(corrected_export['boundary'] == observation, 'corrected export boundary')
    need(observation['correction']['superseded_sha256'] == record((second/'final-observation.json').read_bytes())['sha256'], 'correction provenance')
    need(old['guest_frame_count'] == 1, 'initial erroneous count must remain preserved')
    events = [json.loads(line) for line in (second/'capture/events.jsonl').read_bytes().splitlines()]
    need(len(events) == 1 and events[0]['event'] == 'open', 'capture is not a single open event')
    need(events[0]['software_control'] is True and events[0]['physical_output'] is False, 'capture scope')
    need(sorted(p.name for p in (second/'capture').iterdir()) == ['events.jsonl'], 'unexpected capture artifact')
    need(observation['guest_frame_count'] == 0 and observation['frame_event_count'] == 0 and observation['guest_frames_observed'] is False, 'artifact falsely counted as guest frame')
    need(observation['capture_artifact_count'] == 1 and observation['capture_open_events'] == 1, 'capture accounting')
    results = [load(p/'run-01/result.json') for p in [first, second]]
    disk = '32cf6249beec88a14072c836c8da97bfd145e6f7ecbd71a21310e3988010b202'
    binary = '9d4d932d05628f80223b6d899ec57b930cfa451221db3deca654d7d479a9ba4d'
    for directory, result in zip([first, second], results):
        need(result['source_commit'] == '0d04fe6fe3e4d69ab48af848053f99de344b12d1', 'source freeze')
        need(result['source_tree'] == 'fd962c8df55d96fb0e8c19f2b8a4a079c260b5f7', 'source tree')
        need(result['binary_sha256'] == binary, 'runtime identity')
        need(result['physical_execution'] is False and result['full_kde_acceptance'] is False, 'acceptance overclaim')
        need(result['cpuid_leaf1_edx'] == '0000a170' and result['partial_x87_advertisement'] is False, 'dishonest CPU mask')
        need(result['original_guest_kernel_and_userspace'] is True and result['guest_input_commands_sent'] == [], 'guest modifications/input')
        need(result['initrd_container_transformed'] is True and result['original_initrd_container_used'] is False, 'initrd boundary')
        initrd = result['initrd_preparation']
        need(initrd['all_cpio_archive_bytes_and_order_preserved'] is True and initrd['guest_files_extracted_or_repacked'] is False, 'initrd contents')
        need(initrd['output_sha256'] == 'fa8616079b7f71ac7bbe011c8a169395a29a215497d177f749bb4de404a05874', 'initrd hash')
        need(result['source_disk_unchanged'] is True and result['source_disk_final_sha256'] == disk, 'source disk changed')
        need(result['mutable_disk_initial_verified'] is True and result['mutable_disk_initial_sha256'] == disk, 'initial writable copy')
        need(result['mutable_disk_final'] == {'bytes':3221225472,'sha256':disk}, 'final writable copy')
        need(result['source_disk_before']['st_ino'] != result['mutable_disk_before']['st_ino'], 'source reused as writable disk')
        need(result['plan_sha256'] == record((directory/('run-plan-v2.json' if directory == first else 'run-plan.json')).read_bytes())['sha256'], 'run plan identity')
    need(results[0]['mutable_disk_before']['st_ino'] != results[1]['mutable_disk_before']['st_ino'], 'retry reused first disk')
    need(results[0]['exit_code'] == 2, 'first attach result')
    need((first/'run-01/serial.log').read_bytes() == b'', 'first attempt executed guest serial')
    first_runner = (first/'run-01/runner.log').read_bytes()
    need(b'Cannot attach dedicated block image: Resource temporarily unavailable' in first_runner, 'missing initial lock failure')
    need(b'progress retired=' not in first_runner, 'first attempt unexpectedly retired')
    need(results[1]['exit_code'] == -15 and results[1]['stop_reason'] == 'supervisor-signal', 'external stop misclassified')
    need(observation['raw_exit_code'] == -15 and observation['supervisor_stop_reason'] == 'supervisor-signal', 'summary stop attribution')
    need(all(p['original_process_absent'] is True for p in observation['original_processes']), 'owned process still present')
    request = load(second/'run-01/operator-stop-request.json')
    sent = load(second/'run-01/operator-stop-sent.json')
    runner_identity = load(second/'run-01/runner-identity.json')
    started = load(second/'run-01/started.json')
    launch = load(second/'launch.json')
    supervisor = (request['supervisor_pid'], request['supervisor_starttime'])
    need((sent['pid'], sent['starttime']) == supervisor == (launch['pid'], launch['starttime']), 'stop target identity mismatch')
    need(sent['signal'] == 'SIGTERM' and request['natural_runner_stop'] is False and request['signal_target'] == 'owned supervisor', 'stop request attribution')
    need(request['physical_execution'] is False and request['original_guest_modified'] is False, 'stop request scope')
    need(request['runner_identity'] == runner_identity and runner_identity['exe'] == results[1]['command'][6], 'stop runner identity mismatch')
    timeout_identity = (started['timeout_pid'], started['timeout_starttime'])
    need(timeout_identity == (results[1]['timeout_pid'], results[1]['timeout_starttime']), 'timeout identity mismatch')
    expected_processes = {supervisor, (runner_identity['pid'], runner_identity['starttime']), timeout_identity}
    need(len(expected_processes) == 3 and len(observation['original_processes']) == 3 and
         {(p['pid'], p['starttime']) for p in observation['original_processes']} == expected_processes, 'stopped process identity set')
    need(results[1]['start_utc'] <= request['utc'] == sent['utc'] <= results[1]['end_utc'], 'stop time ordering')
    for stream, key in [('serial', 'serial'), ('runner', 'runner_prefix')]:
        prefix = (second/f'run-01/operator-stop-{stream}-prefix.log').read_bytes()
        final = (second/f'run-01/{stream}.log').read_bytes()
        need(final.startswith(prefix), 'preserved stop prefix mismatch: '+stream)
        need(record(prefix) == {'bytes':request[key+'_bytes'],'sha256':request[key+'_sha256']}, 'stop prefix receipt mismatch: '+stream)
    need(results[1]['mutable_disk_lock_handoff'] == 'preflight closed; runtime owns subsequent exclusive lock', 'lock handoff')
    serial = (second/'run-01/serial.log').read_bytes()
    need(b'x86/fpu: Giving up, no FPU found and no math emulation present' in serial, 'missing kernel CPU refusal')
    need(b'Run /init as init process' not in serial and b'Kernel panic' not in serial, 'incorrect kernel boundary')
    need(record(serial)['sha256'] == observation['serial_sha256'], 'serial summary hash')
    runner = (second/'run-01/runner.log').read_bytes()
    progress = re.findall(rb'^progress retired=(\d+) calls=(\d+) rip=([0-9a-f]+)$', runner, re.M)
    need(len(progress) == 43, 'periodic observation count')
    need(progress[-1] == (b'172225876',b'22982',b'ffffffff83aceae5'), 'latest periodic observation')
    need(observation['latest_periodic_retired'] == 172225876 and observation['latest_periodic_calls'] == 22982, 'summary periodic count')
    need(b'runtime-stats final=1' not in runner and observation['exact_final_retired_available'] is False, 'invented exact final count')
    for name, packet, manifest_name in [
        ('attempt-01-original.tgz', first, 'export-manifest.json'),
        ('attempt-02-initial-derived.tgz', second, 'export-manifest.json'),
        ('attempt-02-corrected.tgz', second, 'export-manifest-v2.json')]:
        with tarfile.open(root/'transport'/name, 'r:gz') as archive:
            members = archive.getmembers()
            expected_names = set(load(packet/manifest_name)['files']) | {manifest_name}
            need(len(members) == len(expected_names) and {m.name for m in members} == expected_names, 'archive inventory '+name)
            for member in members:
                need(member.isfile() and archive.extractfile(member).read() == (packet/member.name).read_bytes(), 'archive content '+member.name)
    return {'status':'PASS','sealed_files':len(top['files']),'attempts':2,'guest_frames':0,'physical_execution':False}


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('directory', nargs='?', type=pathlib.Path, default=pathlib.Path(__file__).resolve().parent)
    print(json.dumps(verify(parser.parse_args().directory), sort_keys=True))
