#!/usr/bin/env python3
"""Build the Blu-ray Java menu test for the PS5 from the prepared Java 17 tree."""
import argparse
import concurrent.futures
import json
from pathlib import Path
import shutil
import subprocess
import sys

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent
SDK = ROOT / '.tools/native-sdk/ps5-payload-sdk'
CONSOLE_CALLS = ['mmap']
PATH_CALLS = 'open _open stat lstat access statvfs fopen opendir realpath'.split()
HEAP_CALLS = 'malloc calloc realloc free posix_memalign malloc_usable_size aligned_alloc memalign reallocf'.split()
JAVA = ROOT / '.tools/java17/openjdk'
# Classes whose initIDs only exist in the desktop libraries, which a console has no use for.
IDS = '''java_awt: AWTEvent Button Checkbox CheckboxMenuItem Choice Color Component Container Cursor Dialog Dimension Event
FileDialog Font FontMetrics Frame Insets KeyboardFocusManager Label Menu MenuBar MenuComponent MenuItem Rectangle ScrollPane
ScrollPaneAdjustable Scrollbar TextArea TextField Toolkit TrayIcon Window
java_awt_event: InputEvent KeyEvent MouseEvent
sun_awt: PlatformFont FontDescriptor'''


def run(*command, **options):
    subprocess.run(list(map(str, command)), check=True, **options)


def desktop_natives(llvm, lld, out):
    """The image decoders of java.desktop, and empty initIDs where nothing reads the IDs."""
    out.mkdir(parents=True, exist_ok=True)
    desktop = JAVA / 'src/java.desktop/share/native'
    build = JAVA / 'build/ps5-bootstrap/support'
    stubs = out / 'desktop_ids.c'
    names, package = [], ''
    for word in IDS.split():
        if word.endswith(':'):
            package = word[:-1]
        else:
            names.append('Java_' + package + '_' + word + '_initIDs')
    stubs.write_text('/* Generated. The real definition wins where there is one. */\n' + ''.join(
        '__attribute__((weak)) void ' + n + '(void *e, void *c) { (void)e; (void)c; }\n'
        for n in [*names, 'Java_sun_awt_SunToolkit_closeSplashScreen']))
    image = desktop / 'libawt/awt/image'
    groups = {
        'awt': [desktop / 'libawt/java2d/Disposer.c', desktop / 'libawt/java2d/Trace.c', image / 'imageInitIDs.c',
                image / 'awt_ImageRep.c', image / 'gif/gifdecoder.c',
                JAVA / 'src/java.desktop/unix/native/libawt/awt/initIDs.c', stubs],
        'javajpeg': sorted((desktop / 'libjavajpeg').glob('*.c'))}
    base = JAVA / 'src/java.base'
    includes = [build / 'modules_include/java.base', build / 'modules_include/java.base/freebsd',
                build / 'headers/java.desktop', base / 'share/native/libjava', base / 'unix/native/libjava',
                desktop / 'common/awt/debug', desktop / 'libawt/java2d', desktop / 'libawt/java2d/loops', image,
                desktop / 'libjavajpeg', JAVA / 'src/hotspot/share/include', JAVA / 'src/hotspot/os/posix/include']
    flags = ['-std=gnu11', '-O2', '-fPIC', '-fno-strict-aliasing', '-DNDEBUG', '-D_LITTLE_ENDIAN', '-DHEADLESS', '-w',
             '-mno-avx', '-mno-avx2', '-mno-fma', *target_flags(), *['-I' + str(i) for i in includes]]
    libraries = {}
    for name, sources in groups.items():
        def one(source):
            obj = out / (name + '-' + source.stem + '.o')
            run(llvm / 'bin/clang', *flags, '-c', source, '-o', obj)
            return obj
        with concurrent.futures.ThreadPoolExecutor(max_workers=4) as pool:
            objects = list(pool.map(one, sources))
        libraries[name] = out / ('lib' + name + '.o')
        run(lld, '-r', *objects, '-o', libraries[name])
        print('Built', libraries[name].name, 'from', len(objects), 'files')
    return libraries


def target_flags():
    return ['-target', 'x86_64-sie-ps5', '-isysroot', str(SDK), '-isystem', str(SDK / 'target/include'),
            '-fvisibility-nodllstorageclass=default', '-fno-stack-protector', '-femulated-tls', '-fno-plt']


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--llvm-home', required=True, type=Path)
    p.add_argument('--lld', required=True, type=Path)
    p.add_argument('--boot-jdk', required=True, type=Path)
    p.add_argument('--bluray', required=True, type=Path, help='libbluray source with the host-options patch')
    p.add_argument('--freetype', required=True, type=Path)
    p.add_argument('--image-dir', required=True, type=Path, help='class image with java.desktop and java.rmi')
    p.add_argument('--work-dir', type=Path, default=ROOT / 'build/bdmenu')
    a = p.parse_args()
    llvm, work = a.llvm_home.resolve(), a.work_dir.resolve()
    bluray = work / 'bluray'
    run(sys.executable, HERE / 'build_bluray.py', '--source', a.bluray.resolve(), '--freetype', a.freetype.resolve(),
        '--output', bluray, '--javac', a.boot_jdk.resolve() / 'bin/javac', '--target', 'ps5',
        '--jni', JAVA / 'build/ps5-bootstrap/support/modules_include/java.base',
        '--cc', llvm / 'bin/clang', *['--flag=' + f for f in [*target_flags(), '-DBDJ_HOST_OPTIONS']])
    joined = work / 'libbluray.o'
    run(a.lld, '-r', *(bluray / 'objects.txt').read_text().split(), '-o', joined)
    heap = work / 'heap.o'
    run(llvm / 'bin/clang', *target_flags(), '-O2', '-fPIC', '-DPS5_SHARED_HEAP_MIB=512',
        '-c', ROOT / 'kodi_java/shared_heap.c', '-o', heap)
    console = work / 'console.o'
    run(llvm / 'bin/clang', *target_flags(), '-O2', '-fPIC', '-c', ROOT / 'kodi_java/console.c', '-o', console)
    paths = work / 'paths.o'
    run(llvm / 'bin/clang', *target_flags(), '-O2', '-fPIC', '-c', ROOT / 'kodi_java/paths.c', '-o', paths)
    threads = work / 'threads.o'
    run(llvm / 'bin/clang', *target_flags(), '-O2', '-fPIC', '-c', ROOT / 'kodi_java/threads.c', '-o', threads)
    jars = work / 'jars'
    jars.mkdir(exist_ok=True)
    for jar in bluray.glob('*.jar'):
        shutil.copy2(jar, jars)
    natives = desktop_natives(llvm, a.lld, work / 'desktop')
    run(sys.executable, ROOT / 'tools/package_java_lts_probe.py', '--major', '17', '--llvm-home', llvm, '--lld', a.lld,
        '--boot-jdk', a.boot_jdk, '--work-dir', work / 'package', '--image-dir', a.image_dir, '--probe-dir', HERE / 'ps5',
        '--extra-assets', jars, '--compiler-tls', '--nio-root', '/download0/bdmenu', '--nio-root', '/data/homebrew/kodi-psmc', '--link-object', joined, '--link-object', heap, '--link-object', console, '--link-object', paths, '--link-object', threads,
        *['--wrap=' + name for name in [*HEAP_CALLS, *CONSOLE_CALLS, *PATH_CALLS]],
        *[v for name, obj in natives.items() for v in ('--library', name + '=' + str(obj))], cwd=ROOT)
    print(json.dumps({'package': 'dist/PPSA99876.zip'}))


if __name__ == '__main__':
    main()
