#!/usr/bin/env python3
"""Check dirty-range tracking and contiguous PFNs using the patched UML sources."""
import argparse
import os
from pathlib import Path
import re
import subprocess
import tempfile


def function(name):
    return rf'^(?:(?:static|inline|bool|void|pte_t) )+{name}\([^)]*\)\n\{{.*?^\}}'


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
    (directory / 'extracted-types.h').write_text('\n\n'.join(parts) + '\n', encoding='utf-8')
    parts.clear()
    extract('arch/um/include/asm/page.h', [define('pte_copy'), define('pte_set_bits')])
    extract('arch/um/kernel/skas/mmu.c', [function('record_dirty_range'), function('um_tlb_mark_range')])
    extract('arch/um/kernel/tlb.c', [function('take_worker_ranges')])
    extract('arch/um/include/asm/pgtable.h', [
        define('_PAGE_NEEDSYNC'), define('PFN_PTE_SHIFT'), function('pte_mkneedsync'), function('set_pte'), function('set_ptes'),
    ])
    (directory / 'extracted.h').write_text('\n\n'.join(parts) + '\n', encoding='utf-8')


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
