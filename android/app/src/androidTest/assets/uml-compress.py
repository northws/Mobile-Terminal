import os
import random
from statistics import median
import threading
from time import monotonic_ns
import zlib


def measure(width):
    gate = threading.Barrier(width, timeout=30)
    results = [None] * len(blocks)
    identities = [None] * width

    def run(index):
        identities[index] = os.getpid(), threading.get_native_id()
        gate.wait()
        for unit in range(index, len(blocks), width):
            results[unit] = zlib.compress(blocks[unit], 6)

    threads = [threading.Thread(target=run, args=(index,)) for index in range(width)]
    start = monotonic_ns()
    for thread in threads:
        thread.start()
    for thread in threads:
        thread.join()
    elapsed = (monotonic_ns() - start) // 1000
    assert {pid for pid, tid in identities} == {os.getpid()}
    assert len(set(identities)) == width
    assert all(zlib.decompress(result) == block for result, block in zip(results, blocks))
    return elapsed


blocks = [random.Random(index).randbytes(512 * 1024) for index in range(32)]
width = min(8, len(os.sched_getaffinity(0)))
assert width > 1
serial, parallel = [], []
for trial in range(6):
    order = [(1, serial), (width, parallel)]
    for workers, times in order if trial % 2 else reversed(order):
        elapsed = measure(workers)
        if trial:
            times.append(elapsed)
print(f'UML-COMPRESS bytes={sum(map(len, blocks))} threads={width} serial_us={serial} '
      f'parallel_us={parallel} speedup={median(serial) / median(parallel):.2f}')
