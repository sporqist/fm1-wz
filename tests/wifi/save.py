"""Cross-version project-save regression using complete independent panel cores."""
import sys
import tempfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from session_replica_test import compile_pair, shared_save_routes

with tempfile.TemporaryDirectory() as temp:
    root = Path(temp)
    libs = []
    for wifi in (False, True):
        folder = root / str(wifi)
        folder.mkdir()
        libs.append(compile_pair(folder, wifi)[0])
    reference = None
    for host, guest in ((0, 0), (1, 0), (0, 1), (1, 1)):
        folder = root / f"save-{host}-{guest}"
        folder.mkdir()
        results = []
        shared_save_routes(folder, [libs[host], libs[guest]], results)
        snapshots = [r[3] for r in results]
        if reference is None:
            reference = snapshots
            legacy_count = sum(r[1] for r in results)
        assert reference == snapshots
        largest = max(r[2] for r in results)
        count = sum(r[1] for r in results)
        assert largest == (200 if host and guest else 20)
        if host and guest:
            assert count < legacy_count
        print(f"Host {host} / Join {guest}: {count} file replies, largest {largest} bytes", flush=True)
