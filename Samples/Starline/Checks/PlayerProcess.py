"""Time the Windows x64 player and record the process high-water marks."""
import ctypes
import json
from pathlib import Path
import subprocess
import sys
import time


class MemoryCounters(ctypes.Structure):
    _fields_ = [('size', ctypes.c_uint32), ('faults', ctypes.c_uint32)] + [
        (name, ctypes.c_size_t) for name in ('peakWorkingSet', 'workingSet', 'peakPaged', 'paged',
                                            'peakNonpaged', 'nonpaged', 'commit', 'peakCommit')]


def run_player(command, *, output, cwd, env=None, usage=None):
    """Wait for our own child. Keep its process handle open until collection."""
    if usage is not None and usage.exists():
        raise FileExistsError(usage)
    start = time.monotonic()
    with subprocess.Popen(command, stdout=output, stderr=subprocess.STDOUT, cwd=cwd,
                          env=env, creationflags=subprocess.CREATE_NO_WINDOW) as child:
        try:
            code = child.wait(timeout=2400)
        except subprocess.TimeoutExpired:
            child.kill()
            raise
        elapsed = time.monotonic() - start
        if code or usage is None:
            return code

        # The handle held by CPython remains valid after wait(). Polling by
        # executable name would miss short-lived peaks and unrelated launches.
        counters = MemoryCounters()
        counters.size = ctypes.sizeof(counters)
        kernel = ctypes.WinDLL('kernel32', use_last_error=True)
        if not kernel.K32GetProcessMemoryInfo(ctypes.c_void_p(int(child._handle)),
                                               ctypes.byref(counters), counters.size):
            raise ctypes.WinError(ctypes.get_last_error())
        if not counters.peakWorkingSet or not counters.peakCommit:
            raise ValueError('Missing peak memory counters')
        with usage.open('x', encoding='utf-8') as report:
            json.dump(dict(seconds=elapsed, peakWorkingSetBytes=counters.peakWorkingSet,
                           peakCommitBytes=counters.peakCommit), report, indent=2)
        return code


if __name__ == '__main__':
    if len(sys.argv) < 3:
        sys.exit('Usage: PlayerProcess.py NEW_REPORT.json Play.exe [player options]')
    report = Path(sys.argv[1]).resolve()
    sys.exit(run_player(sys.argv[2:], output=sys.stdout.buffer, cwd=report.parent, usage=report))
