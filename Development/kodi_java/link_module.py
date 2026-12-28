#!/usr/bin/env python3
"""Link Java as libkodi-java.sprx, a module Kodi can load on the PS5.

link_module.py --kit build/link-kit --kodi XBMC_SOURCE --native-tool ps5-native-tool --llvm BIN --lld ld.lld --output DIR

The kit is what collect_link_kit.py saved. The module needs only the console's own libraries, so the same
file works with any Kodi whose loader knows kodi_java_configure and kodi_java_symbol.
"""
import argparse
import hashlib
import json
from pathlib import Path
import subprocess
import sys

HERE = Path(__file__).resolve().parent
MODULE = 'libkodi-java'
SYSTEM = {'libkernel': 0x101, 'libSceLibcInternal': 0x101, 'libSceNet': 0x101}
PATH_CALLS = 'open _open stat lstat access statvfs fopen opendir realpath'.split()
CONSOLE_CALLS = ['mmap']
HEAP_CALLS = 'malloc calloc realloc free posix_memalign malloc_usable_size aligned_alloc memalign reallocf'.split()
HEAP_MIB = 128
EXPORTS = ('kodi_java_configure', 'kodi_java_symbol')


def run(*command):
    subprocess.run([str(c) for c in command], check=True)


def once(text, old, new):
    if text.count(old) != 1:
        raise ValueError('The linker script changed; expected one ' + repr(old))
    return text.replace(old, new)


def linker_script(text):
    """Kodi's module layout, with Java's code kept together and its start-up functions listed apart."""
    text = once(text, '        *(.text .text.* .plt .plt.*)', '''        PROVIDE_HIDDEN(__lts_jvm_text_start = .);
        *(.text.lts_jvm*)
        PROVIDE_HIDDEN(__lts_jvm_text_end = .);
        *(.text .text.* .plt .plt.*)''')
    return once(text, '    .data.rel.ro : { *(.data.rel.ro .data.rel.ro.*) } :relro', '''    .data.rel.ro : {
        . = ALIGN(8);
        PROVIDE_HIDDEN(__jvm_init_array_start = .);
        KEEP(*(SORT_BY_INIT_PRIORITY(.data.rel.ro.jvm_init_array.*)))
        KEEP(*(.data.rel.ro.jvm_init_array))
        PROVIDE_HIDDEN(__jvm_init_array_end = .);
        *(.data.rel.ro .data.rel.ro.*)
    } :relro''')


def declare(stub, module, version, output, lld):
    """Describe one of the console's libraries for the converter, functions and data alike."""
    from native_c_link import Elf, nid
    from native_runtime_sdk import eligible_symbols, import_object
    symbols = eligible_symbols(Elf(stub.read_bytes()).symbols('.dynsym'), str(stub))
    (output / 'lib').mkdir(parents=True, exist_ok=True)
    obj, library = output / 'import.o', output / 'lib' / (module + '.so')
    obj.write_bytes(import_object(symbols))
    run(lld, '-shared', '--hash-style=sysv', '--soname=' + module + '.sprx', '-o', library, obj)
    manifest = output / 'manifest.json'
    manifest.write_text(json.dumps({
        'schema': 1, 'format': 'ps5-native-runtime-sdk', 'module': module, 'library': module,
        'module_version': version, 'library_version': 1, 'soname': module + '.sprx',
        'linker_only': True, 'runtime_loadable': False,
        'import_library': {'path': 'lib/' + module + '.so', 'sha256': hashlib.sha256(library.read_bytes()).hexdigest()},
        'symbols': [dict(name=n, nid=nid(n), info=r[1], other=r[2], value=r[4], size=r[5])
                    for n, r in sorted(symbols.items())]}, indent=1) + '\n')
    return manifest


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--kit', required=True, type=Path)
    p.add_argument('--kodi', required=True, type=Path)
    p.add_argument('--native-tool', required=True, type=Path)
    p.add_argument('--llvm', required=True, type=Path)
    p.add_argument('--lld', required=True, type=Path)
    p.add_argument('--output', required=True, type=Path)
    a = p.parse_args()
    kit, out = a.kit.resolve(), a.output.resolve()
    tools = a.kodi.resolve() / 'tools/ps5/scripts'
    out.mkdir(parents=True, exist_ok=True)
    sys.path.insert(0, str(tools))
    import native_shared_link as native

    target = ['-target', 'x86_64-sie-ps5', '-O2', '-fPIC', '-femulated-tls', '-fno-stack-protector', '-Wall', '-Wextra',
              '-Werror', '-fvisibility=hidden', '-fvisibility-nodllstorageclass=default', '-isysroot', kit / 'sdk']
    cxx = ['-std=c++20', '-nostdinc++', '-isystem', kit / 'sdk/include/c++/v1']
    system = ['-isystem', kit / 'sdk/include']
    jni = ['-I', kit / 'jni', '-I', kit / 'jni/freebsd']
    run(a.llvm / 'clang', *target, *system, '-c', HERE / 'paths.c', '-o', out / 'paths.o')
    run(a.llvm / 'clang', *target, *system, f'-DPS5_SHARED_HEAP_MIB={HEAP_MIB}', '-c', HERE / 'shared_heap.c', '-o', out / 'heap.o')
    run(a.llvm / 'clang', *target, *system, '-c', HERE / 'console.c', '-o', out / 'console.o')
    run(a.llvm / 'clang', *target, *system, '-c', HERE / 'threads.c', '-o', out / 'threads.o')
    run(a.llvm / 'clang++', *target, *cxx, *system, *jni, '-fno-exceptions', '-fno-rtti',
        '-c', HERE / 'kodi_java.cpp', '-o', out / 'kodi_java.o')
    # Kodi's own launcher gives this file the constructor tables its start-up code reads.
    run(sys.executable, tools / 'native-clang.py', a.llvm / 'clang++', *target[:4], '-fno-stack-protector', '-fexceptions', '-fcxx-exceptions',
        '-fvisibility-nodllstorageclass=default', *cxx, *system, '-c', tools / 'native_module_crt.cpp', '-o', out / 'crt.o')

    (out / 'module.ld').write_text(linker_script((tools / 'native-shared.ld').read_text()))
    (out / 'exports.map').write_text('{ global: ' + ' '.join(e + ';' for e in EXPORTS) + ' local: *; };\n')
    kept = []
    for line in (kit / 'link.rsp').read_text().splitlines():
        argument = json.loads(line)
        if argument.endswith(('-libbluray.o', '-heap.o', '-console.o', '-paths.o', '-threads.o')):
            continue  # Kodi has its own libbluray, and the module a smaller heap
        kept.append(argument if argument.startswith('-') else str(kit / argument))
    linked = out / (MODULE + '.linked.so')
    run(a.lld, '-shared', '-soname', MODULE + '.sprx', '-T', out / 'module.ld', '--version-script', out / 'exports.map',
        '-Bsymbolic', '--no-undefined', '--no-dependent-libraries', '--hash-style=sysv', '--eh-frame-hdr', '-z', 'now', '-z', 'max-page-size=0x4000',
        '-init', 'module_start', '-fini', 'module_stop', '-Map', out / 'module.map', '-o', linked,
        out / 'crt.o', out / 'kodi_java.o', out / 'paths.o', out / 'heap.o', out / 'console.o', out / 'threads.o',
        *['--wrap=' + c for c in PATH_CALLS + CONSOLE_CALLS + HEAP_CALLS], *kept,
        '--as-needed', *[kit / 'sdk/lib' / (name + '.so') for name in SYSTEM])

    source = linked.read_bytes()
    providers = [native.load_provider(declare(kit / 'sdk/lib' / (name + '.so'), name, version, out / 'providers' / name, a.lld))
                 for name, version in SYSTEM.items()]
    converted = native.convert(source, MODULE, native.select_providers(source, providers))
    elf, signed, back = out / (MODULE + '.elf'), out / (MODULE + '.sprx'), out / 'roundtrip.elf'
    elf.write_bytes(converted)
    run(a.native_tool, 'self', '--sign', '--file', elf, '--out', signed)
    run(a.native_tool, 'self', '--extract', '--file', signed, '--out', back)
    if back.read_bytes() != converted:
        raise ValueError('The signed module does not unpack to what was signed')
    back.unlink()
    print(json.dumps({'module': str(signed), 'bytes': signed.stat().st_size, 'sha256': hashlib.sha256(signed.read_bytes()).hexdigest()}, indent=2))


if __name__ == '__main__':
    main()
