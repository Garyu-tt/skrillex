"""Standalone Linux host regression; no signed image or firmware execution needed."""
from contextlib import contextmanager
import errno
import fcntl
import os
import unittest
from unittest.mock import Mock, patch

from debian_grub_preflight import sealed_file


class SealedStreamFaults(unittest.TestCase):
    def test_write_flush_and_seek_fail_closed(self):
        payload = b"fixture bytes"
        required = (fcntl.F_SEAL_WRITE | fcntl.F_SEAL_GROW |
                    fcntl.F_SEAL_SHRINK | fcntl.F_SEAL_SEAL)
        original_fdopen = os.fdopen
        for operation in ("write", "flush", "seek"):
            with self.subTest(operation=operation):
                denied = OSError(errno.EIO, operation)
                opened = []
                reached = []

                @contextmanager
                def wrap(fd, mode, *, closefd):
                    self.assertFalse(closefd)
                    with original_fdopen(fd, mode, closefd=closefd) as stream:
                        opened.append((fd, stream))
                        proxy = Mock(wraps=stream)

                        def fail(*args, **kwargs):
                            reached.append(operation)
                            seals = fcntl.fcntl(fd, fcntl.F_GET_SEALS)
                            self.assertEqual(seals & required,
                                             required if operation == "seek" else 0)
                            raise denied

                        getattr(proxy, operation).side_effect = fail
                        yield proxy

                with patch("debian_grub_preflight.os.fdopen", side_effect=wrap):
                    with self.assertRaises(OSError) as caught:
                        with sealed_file("fault-fixture", payload):
                            self.fail("failed initialization yielded a stream")
                self.assertIs(caught.exception, denied)
                self.assertEqual(reached, [operation])
                self.assertEqual(len(opened), 1)
                fd, stream = opened[0]
                self.assertTrue(stream.closed)
                with self.assertRaises(OSError) as closed:
                    os.fstat(fd)
                self.assertEqual(closed.exception.errno, errno.EBADF)
                with sealed_file("recovery-fixture", payload) as recovered:
                    self.assertEqual(recovered.read(), payload)
                    self.assertEqual(fcntl.fcntl(recovered.fileno(), fcntl.F_GET_SEALS)
                                     & required, required)


if __name__ == "__main__":
    unittest.main()
