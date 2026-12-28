#!/usr/bin/env python3
"""Copy every file the menu test was linked from into one folder, so that Java can be linked again elsewhere.

collect_link_kit.py --response build/bdmenu/package/link.rsp --sdk SDK --jni HEADERS --output DIR

DIR/link.rsp is the same argument list with paths relative to DIR. DIR/sdk has the headers and the
import libraries of the console, and DIR/jni the headers of this Java.
"""
import argparse
import json
from pathlib import Path
import shutil


def collect(response, output):
    output.mkdir(parents=True)
    files, arguments = {}, []
    for line in response.read_text().splitlines():
        argument = json.loads(line)
        path = Path(argument)
        if argument.startswith('-'):
            if not argument.startswith('-L'):
                arguments.append(argument)
            continue
        if not path.is_file():
            raise FileNotFoundError(argument)
        name = f'{len(files):03d}-{path.name}'
        files[name] = str(path)
        shutil.copy2(path, output / name)
        arguments.append(name)
    (output / 'link.rsp').write_text('\n'.join(json.dumps(a) for a in arguments) + '\n')
    (output / 'origin.json').write_text(json.dumps(files, indent=2) + '\n')
    return files


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--response', required=True, type=Path)
    p.add_argument('--sdk', required=True, type=Path)
    p.add_argument('--jni', required=True, type=Path)
    p.add_argument('--output', required=True, type=Path)
    a = p.parse_args()
    files = collect(a.response, a.output)
    shutil.copytree(a.sdk / 'target/include', a.output / 'sdk/include')
    (a.output / 'sdk/lib').mkdir()
    for library in sorted((a.sdk / 'target/lib').glob('*.so')):
        shutil.copy2(library, a.output / 'sdk/lib')
    shutil.copytree(a.jni, a.output / 'jni')
    size = sum((a.output / name).stat().st_size for name in files)
    print(f'{len(files)} files, {size / 1e6:.0f} MB in {a.output}')


if __name__ == '__main__':
    main()
