#!/usr/bin/env python3
"""Compile libbluray's C code and its two Java archives, for this computer or for the PS5."""
import argparse
import concurrent.futures
import os
from pathlib import Path
import shutil
import subprocess
import sys

VERSION = '1.5.2'
COMMON = '''libbluray/bluray.c libbluray/register.c libbluray/bdj/bdj.c libbluray/bdj/bdjo_parse.c
libbluray/bdj/native/bdjo.c libbluray/bdj/native/java_awt_BDFontMetrics.c libbluray/bdj/native/java_awt_BDGraphics.c
libbluray/bdj/native/org_videolan_Libbluray.c libbluray/bdj/native/org_videolan_Logger.c
libbluray/bdj/native/register_native.c libbluray/bdj/native/util.c libbluray/bdnav/navigation.c
libbluray/bdnav/mpls_parse.c libbluray/bdnav/meta_parse.c libbluray/bdnav/extdata_parse.c libbluray/bdnav/bdmv_parse.c
libbluray/bdnav/sound_parse.c libbluray/bdnav/uo_mask.c libbluray/bdnav/bdid_parse.c libbluray/bdnav/clpi_parse.c
libbluray/bdnav/index_parse.c libbluray/decoders/textst_decode.c libbluray/decoders/textst_render.c
libbluray/decoders/pg_decode.c libbluray/decoders/ig_decode.c libbluray/decoders/pes_buffer.c
libbluray/decoders/graphics_processor.c libbluray/decoders/m2ts_demux.c libbluray/decoders/rle.c
libbluray/decoders/m2ts_filter.c libbluray/decoders/graphics_controller.c libbluray/disc/aacs.c libbluray/disc/bdplus.c
libbluray/disc/dec.c libbluray/disc/disc.c libbluray/disc/properties.c libbluray/hdmv/mobj_print.c
libbluray/hdmv/mobj_parse.c libbluray/hdmv/hdmv_vm.c file/file.c file/filesystem.c util/bits.c util/logging.c
util/refcnt.c util/time.c util/array.c util/mutex.c util/event_queue.c util/strutl.c
file/dir_posix.c file/dl_posix.c file/file_posix.c'''.split()
# The parts of FreeType that libbluray's text drawing needs.
FREETYPE = '''base/ftsystem.c base/ftinit.c base/ftdebug.c base/ftbase.c base/ftbbox.c base/ftbitmap.c base/ftglyph.c
base/ftmm.c base/ftsynth.c autofit/autofit.c truetype/truetype.c type1/type1.c cff/cff.c cid/type1cid.c pfr/pfr.c
type42/type42.c winfonts/winfnt.c pcf/pcf.c bdf/bdf.c sfnt/sfnt.c psaux/psaux.c pshinter/pshinter.c psnames/psnames.c
raster/raster.c smooth/smooth.c sdf/sdf.c svg/svg.c gzip/ftgzip.c lzw/ftlzw.c'''.split()


def compile_all(cc, flags, sources, out):
    out.mkdir(parents=True, exist_ok=True)

    def one(source):
        obj = out / (source.parent.name + '-' + source.stem + '.o')
        subprocess.run([*cc, *flags, '-c', str(source), '-o', str(obj)], check=True)
        return obj
    with concurrent.futures.ThreadPoolExecutor(max_workers=min(4, os.cpu_count() or 1)) as pool:
        return list(pool.map(one, sources))


def config(target):
    lines = ['#define VERSION "' + VERSION + '"', '#define JDK_HOME ""', '#define JAVA_ARCH "amd64"',
             '#define HAVE_DIRENT_H 1', '#define HAVE_DLFCN_H 1', '#define HAVE_STRINGS_H 1',
             '#define HAVE_SYS_TIME_H 1', '#define HAVE_PTHREAD_H 1', '#define HAVE_FT2 1']
    if target == 'mac':
        lines.append('#define HAVE_DLADDR 1')
    return '\n'.join(lines) + '\n'


def jars(source, javac, out):
    build = out / 'classes'
    if build.exists():
        shutil.rmtree(build)
    build.mkdir(parents=True)
    bdj = source / 'src/libbluray/bdj'
    env = {k: v for k, v in os.environ.items() if k != 'JAVA_TOOL_OPTIONS'}
    for roots in ([source / 'contrib/asm/src'], [bdj / 'java', bdj / 'java-j2se', bdj / 'java-build-support']):
        files = out / 'sources.txt'
        files.write_text('\n'.join('"' + str(f) + '"' for root in roots for f in sorted(root.rglob('*.java'))) + '\n')
        subprocess.run([str(javac), '-nowarn', '-encoding', 'UTF-8', '-g', '-source', '7', '-target', '7', '-cp', str(build),
                        '-XDignore.symbol.file', '-Xlint:-options', '-Xlint:-deprecation', '-d', str(build), '@' + str(files)],
                       check=True, env=env)
    awt = out / 'awt'
    if awt.exists():
        shutil.rmtree(awt)
    (awt / 'java').mkdir(parents=True)
    shutil.move(build / 'java/awt', awt / 'java/awt')
    shutil.move(build / 'sun', awt / 'sun')
    # Used only while compiling.
    for f in [*(awt / 'sun/awt').glob('CausedFocusEvent*'), *(awt / 'java/awt/event').glob('FocusEvent*')]:
        f.unlink()
    for name, folder in (('libbluray-j2se-' + VERSION, build), ('libbluray-awt-j2se-' + VERSION, awt)):
        target = out / (name + '.jar')
        subprocess.run([str(javac.parent / 'jar'), '--create', '--file', str(target), '-C', str(folder), '.'], check=True, env=env)
        print('Built', target, target.stat().st_size)


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--source', required=True, type=Path, help='libbluray ' + VERSION)
    p.add_argument('--freetype', type=Path, help='FreeType source; without it, the system library is used')
    p.add_argument('--output', required=True, type=Path)
    p.add_argument('--javac', type=Path)
    p.add_argument('--jni', required=True, type=Path, help='folder with jni.h')
    p.add_argument('--cc', nargs='+', default=['cc'])
    p.add_argument('--flag', action='append', default=[])
    p.add_argument('--target', choices=('mac', 'ps5'), required=True)
    a = p.parse_args()
    a.output.mkdir(parents=True, exist_ok=True)
    if a.javac:
        jars(a.source, a.javac, a.output)
    (a.output / 'config.h').write_text(config(a.target))
    header = (a.source / 'src/libbluray/bluray-version.h.in').read_text()
    for name, value in zip(('MAJOR', 'MINOR', 'MICRO'), VERSION.split('.')):
        header = header.replace('@BLURAY_VERSION_' + name + '@', value)
    (a.output / 'bluray-version.h').write_text(header)
    src = a.source / 'src'
    platform = ['file/dirs_darwin.c', 'file/mount_darwin.c'] if a.target == 'mac' else ['file/dirs_xdg.c', 'file/mount.c']
    # Its own API is called from the same program, so nothing is exported.
    flags = ['-std=gnu11', '-O2', '-DHAVE_CONFIG_H=1', '-DBLURAY_API_EXPORT', '-I' + str(a.output), '-I' + str(a.source), '-I' + str(src),
             '-I' + str(src / 'libbluray'), '-I' + str(src / 'libbluray/disc'), '-I' + str(a.jni),
             '-I' + str(a.jni / ('darwin' if a.target == 'mac' else 'freebsd')), '-w', *a.flag]
    objects = []
    if a.freetype:
        objects += compile_all(a.cc, ['-O2', '-DFT2_BUILD_LIBRARY', '-I' + str(a.freetype / 'include'), '-w', *a.flag],
                               [a.freetype / 'src' / f for f in FREETYPE], a.output / 'freetype')
        flags.append('-I' + str(a.freetype / 'include'))
    objects += compile_all(a.cc, flags, [src / f for f in COMMON + platform], a.output / 'bluray')
    objects += compile_all(a.cc, flags, [Path(__file__).with_name('bdmenu.c')], a.output / 'menu')
    (a.output / 'objects.txt').write_text('\n'.join(map(str, objects)) + '\n')
    print('Compiled', len(objects), 'objects')


if __name__ == '__main__':
    sys.exit(main())
