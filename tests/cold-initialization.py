#!/usr/bin/env python3
"""Exercise actual Libinfo cold-publication and cache-initialization source."""
import argparse
import os
from pathlib import Path
import resource
import subprocess
import tempfile

ROOT = Path(__file__).resolve().parents[1]


def body_end(source, opening):
    depth = 0
    for index in range(opening, len(source)):
        if source[index] == '{':
            depth += 1
        elif source[index] == '}':
            depth -= 1
            if depth == 0:
                return index + 1
    raise ValueError('Unterminated selected source body')


def function(source, name):
    marker = '\n' + name + '('
    start = source.index(marker) + 1
    start = source.rfind('\n', 0, start - 1) + 1
    opening = source.index('\n{', start) + 1
    return source[start:body_end(source, opening)] + '\n'


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--source-dir', type=Path, default=ROOT / 'lookup.subproj')
    mode = parser.add_mutually_exclusive_group()
    mode.add_argument('--thread-sanitize', action='store_true')
    mode.add_argument('--sanitize', action='store_true')
    args = parser.parse_args()
    compiler = os.environ.get('CC_FOR_BUILD', 'cc')
    version = subprocess.run([compiler, '--version'], check=True, text=True,
                             stdout=subprocess.PIPE).stdout.splitlines()[0]
    print(f'Native compiler: {compiler}: {version}', flush=True)
    sources = {name: (args.source_dir / name).read_text()
               for name in ('libinfo.c', 'si_module.c', 'cache_module.c')}
    resource.setrlimit(resource.RLIMIT_CORE, (0, 0))
    with tempfile.TemporaryDirectory(prefix='libinfo-cold-initialization-') as temporary:
        work = Path(temporary)
        (work / 'publication.inc').write_text(
            function(sources['si_module.c'], 'si_module_with_name') +
            function(sources['libinfo.c'], 'si_search_file') +
            function(sources['libinfo.c'], 'si_search'))
        (work / 'accounts.inc').write_text(''.join(function(sources['libinfo.c'], name)
            for name in ('copy_user_r', 'copy_group_r', 'getpwnam_r', 'getpwuid_r',
                         'getgrnam_r', 'getgrgid_r')))
        cache = sources['cache_module.c']
        start = cache.index('typedef struct\n{\n\tpthread_mutex_t mutex;')
        end = cache.index('\nstatic void *\ncache_validate_item', start)
        (work / 'cache-types.inc').write_text(cache[start:end])
        factory = function(cache, 'si_module_static_cache')
        wrappers = '''#if __BLOCKS__
\tdispatch_once(&once, ^{
\t\tcache_initialize(&si);
\t});
#else
\tif (libinfo_once_enter(&once)) {
\t\tcache_initialize(&si);
\t\tlibinfo_once_leave(&once);
\t}
#endif'''
        if wrappers not in factory or factory.count('cache_initialize(&si);') != 2:
            raise ValueError('Cache factory wrapper changed; review the host once adapter')
        (work / 'cache-body.inc').write_text(function(cache, 'cache_initialize'))
        (work / 'cache-access.inc').write_text(''.join(function(cache, name) for name in
            ('cache_fetch_item', 'cache_fetch_list', 'si_cache_add_item', 'si_cache_add_list')))
        common = [compiler, '-std=gnu11', '-g', '-O1',
                  '-Wall', '-Wextra', '-Werror', '-Wno-unused-function',
                  '-Wno-missing-field-initializers', '-pthread',
                  '-I' + str(work), '-iquote', str(ROOT / 'lookup.subproj')]
        if args.thread_sanitize:
            common += ['-fsanitize=thread', '-fno-omit-frame-pointer', '-no-pie']
        if args.sanitize:
            common += ['-fsanitize=address,undefined', '-fno-omit-frame-pointer']
        failed = 0
        total = 0
        for topic, cases in (
                ('cold-publication', ('accounts', 'search-failure', 'path-allocation', 'path-error')),
                ('cache-initialization', ('success', 'calloc', 'name', 'mutex-0', 'mutex-8', 'mutex-17'))):
            executable = work / topic
            subprocess.run([*common, str(ROOT / 'tests' / (topic + '.c')),
                            '-o', str(executable)], check=True)
            for case in cases:
                result = subprocess.run([str(executable), case], timeout=15)
                print(f'{topic}/{case}: exit={result.returncode}', flush=True)
                failed += result.returncode != 0
                total += 1
        print(f'{total} cold-start cases, {failed} failed', flush=True)
        return 1 if failed else 0


if __name__ == '__main__':
    raise SystemExit(main())
