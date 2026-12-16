"""One private Unix datagram reply address per call, including after a timeout."""
import json
import os
from pathlib import Path
import secrets
import socket
import stat
import time


def request(op, **fields):
    root = Path(os.environ["DT_TEST_DIR"])
    st = root.lstat()
    if not root.is_absolute() or not stat.S_ISDIR(st.st_mode) or st.st_uid != os.getuid() or st.st_mode & 0o077:
        raise ValueError("DT_TEST_DIR must be an absolute private directory (mode 0700)")
    if len(os.fsencode(root)) + 11 >= 104:
        raise ValueError("Use a shorter DT_TEST_DIR, e.g. mktemp -d /tmp/dt.XXXXXX")
    with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as sock:
        sock.settimeout(2)
        sock.setsockopt(socket.SOL_SOCKET, socket.SO_RCVBUF, 65536)
        reply = root / secrets.token_hex(5)
        sock.bind(str(reply))
        try:
            sock.connect(str(root / "game"))
            data = json.dumps(dict(op=op, deadline=time.monotonic() + 1.5, **fields), allow_nan=False)
            sock.send(data.encode())
            result = json.loads(sock.recv(65536))
        finally:
            reply.unlink(missing_ok=True)
    if "error" in result:
        raise RuntimeError(result["error"])
    return result
