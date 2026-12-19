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
