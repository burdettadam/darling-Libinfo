#!/usr/bin/env python3
"""Compile the selected Libinfo source body with a native compiler."""
import argparse
import os
from pathlib import Path
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]

def function(source, name):
    start = source.index('\n' + name + '(') + 1
    start = source.rfind('\n', 0, start - 1) + 1
    opening = source.index('\n{', start) + 1
    depth = 0
    for index in range(opening, len(source)):
        if source[index] == '{':
            depth += 1
        elif source[index] == '}':
            depth -= 1
            if depth == 0:
                return source[start:index + 1] + '\n'
    raise ValueError('Unterminated function: ' + name)

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('--cc', default='')
parser.add_argument('--source-dir', type=Path, default=ROOT / 'lookup.subproj')
parser.add_argument('--thread-sanitize', action='store_true')
args = parser.parse_args()
with tempfile.TemporaryDirectory(prefix='libinfo-regression-') as temporary:
    work = Path(temporary)
    source = args.source_dir
    cache = (source / 'cache_module.c').read_text()
    start = cache.index('typedef struct\n{\n\tpthread_mutex_t mutex;')
    end = cache.index('\nstatic void *\ncache_validate_item', start)
    (work / 'cache-types.inc').write_text(cache[start:end])
    (work / 'cache-body.inc').write_text(function(cache, 'cache_initialize'))
    (work / 'cache-access.inc').write_text(''.join(function(cache, name) for name in
        ('cache_fetch_item', 'cache_fetch_list', 'si_cache_add_item', 'si_cache_add_list')))
    assert function(cache, 'si_module_static_cache').count('cache_initialize(&si);') == 2
    command = [args.cc or os.environ.get('CC_FOR_BUILD', 'cc'),
               '-std=gnu11', '-g', '-O1', '-Wall', '-Wextra', '-Werror',
               '-Wno-unused-function', '-Wno-missing-field-initializers',
               '-pthread', '-I' + str(work)]
    if args.thread_sanitize:
        command += ['-fsanitize=thread', '-fno-omit-frame-pointer', '-no-pie']
    subprocess.run([*command, str(ROOT / 'tests' / 'cache-initialization.c'),
                    '-o', str(work / 'test')], check=True)
    for case in ('success', 'calloc', 'name', 'mutex-0', 'mutex-8', 'mutex-17'):
        subprocess.run([str(work / 'test'), case], timeout=15, check=True)
