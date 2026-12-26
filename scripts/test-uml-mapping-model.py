#!/usr/bin/env python3
"""Check mapping, prefetch and adaptive spin using the patched UML sources."""
import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile


def function(name):
    types = r'(?:static|inline|__always_inline|unsigned|long|int|bool|void|pte_t)'
    return rf'^(?:{types}[ \t\n]+)+{name}\([^)]*\)\n\{{.*?^\}}'


def define(name):
    return rf'^#define[ \t]+{name}(?:\([^\n]*?\))?[ \t]+[^\n]*$'


def prepare(kernel, directory):
    parts = []

    def extract(name, patterns):
        contents = (kernel / name).read_text(encoding='utf-8')
        for pattern in patterns:
            found = re.findall(pattern, contents, flags=re.MULTILINE | re.DOTALL)
            if len(found) != 1:
                raise SystemExit(f'Expected one {pattern} in {name}, found {len(found)}. Check the kernel revision and patches.')
            parts.append(found[0])

    extract('arch/um/include/shared/skas/mm_id.h', [
        define('STUB_MAX_RANGES'), r'^struct stub_range \{.*?^\};', r'^struct stub_ranges \{.*?^\};',
    ])
    extract('arch/um/include/shared/skas/mm_id.h', [r'^struct stub_spin_state \{.*?^\};'])
    extract('arch/um/kernel/skas/mmu.c', [r'^struct um_grant \{.*?^\} ____cacheline_aligned_in_smp;'])
    (directory / 'extracted-types.h').write_text('\n\n'.join(parts) + '\n', encoding='utf-8')
    parts.clear()
    extract('arch/um/include/asm/page.h', [define('pte_copy'), define('pte_set_bits')])
    extract('arch/um/kernel/skas/mmu.c', [function('record_dirty_range'), function('um_tlb_mark_range')])
    extract('arch/um/kernel/tlb.c', [function('take_worker_ranges')])
    extract('arch/um/include/asm/pgtable.h', [
        define('_PAGE_NEEDSYNC'), define('PFN_PTE_SHIFT'), function('pte_mkneedsync'), function('set_pte'), function('set_ptes'),
    ])
    (directory / 'extracted.h').write_text('\n\n'.join(parts) + '\n', encoding='utf-8')
    parts.clear()
    extract('arch/um/kernel/trap.c', [
        define('UM_PREFAULT_MAX_PAGES'), r'^static const unsigned int um_prefault_ramp\[\] = \{.*?^\};',
        define('UM_PREFAULT_LEVEL_MAX'), define('UM_WRITE_INITIAL'), define('UM_WRITE_WINDOW'),
        r'^static unsigned long um_prefault_bytes __read_mostly =\n[^;]*;',
        r'^static unsigned long um_write_prefault_bytes __read_mostly =\n[^;]*;',
        r'^static bool um_adaptive_write __ro_after_init = [^;]*;',
        function('um_write_prefault'), function('um_prefault_around'),
    ])
    parts.append('static void grant_spin(struct stub_data *data, struct um_grant *grant, struct mm_context *ctx)\n{')
    extract('arch/um/kernel/skas/mmu.c', [r'^\t\tif \(data->burst_ticks && grant->stop != .*?^\t\t\}(?=\n\t\tif \(unlikely)'])
    parts.append('}')
    extract('arch/um/include/shared/skas/stub-futex.h', [
        define('STUB_SPIN_STREAK_MAX'), define('STUB_SPIN_BACKOFF'),
        function('stub_futex_spin_budget'), function('stub_futex_spin_result'),
    ])
    extract('arch/um/kernel/process.c', [
        define('UM_IDLE_POLL_NS'), define('UM_IDLE_MISSES'), define('UM_IDLE_BACKOFF'), r'^struct worker_idle_state \{.*?^\};',
        function('worker_idle_probe'), function('worker_idle_result'),
    ])
    (directory / 'extracted-adaptive.h').write_text('\n\n'.join(parts) + '\n', encoding='utf-8')
    parts.clear()
    extract('arch/um/kernel/process.c', [function('arch_cpu_idle_enter')])
    (directory / 'extracted-idle.h').write_text(parts[0] + '\n', encoding='utf-8')


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('kernel', type=Path, help='Path to the patched UML kernel source tree')
    parser.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    source = Path(__file__).with_suffix('.c')
    with tempfile.TemporaryDirectory() as temp:
        directory = Path(temp)
        prepare(args.kernel, directory)
        flags = ['-std=gnu11', '-O2', '-Wall', '-Wextra', '-Werror']
        if args.sanitize:
            flags += ['-fsanitize=address,undefined', '-fno-sanitize-recover=all']
        for shift in (12, 14):
            binary = directory / f'model-{shift}'
            subprocess.run([os.environ.get('HOSTCC', 'cc'), *flags, f'-DPAGE_SHIFT={shift}',
                            '-I', directory, source, '-o', binary], check=True)
            subprocess.run([binary], check=True, timeout=90)


if __name__ == '__main__':
    main()
