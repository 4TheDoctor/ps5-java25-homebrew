#!/usr/bin/env python3
"""Put together the folder that gives Kodi its Java: assets/java17 of the title.

bundle.py --runtime PPSA99876/assets/java17 --module libkodi-java.sprx --output PPSA99420/assets/java17
"""
import argparse
from pathlib import Path
import shutil

HERE = Path(__file__).resolve().parent
NEEDED = ['lib/modules', 'lib/server/libjvm.so', 'lib/security/cacerts', 'lib/security/default.policy', 'conf/security/java.security']


def main():
    p = argparse.ArgumentParser(description=__doc__)
    p.add_argument('--runtime', required=True, type=Path)
    p.add_argument('--module', required=True, type=Path)
    p.add_argument('--output', required=True, type=Path)
    a = p.parse_args()
    # classes and port-source/consumer-probe belong to the test app.
    shutil.copytree(a.runtime, a.output, ignore=lambda folder, names: [
        n for n in names if n in ('.DS_Store', 'consumer-probe') or (n == 'classes' and Path(folder) == a.runtime)])
    shutil.copytree(HERE, a.output / 'port-source/kodi_java', ignore=shutil.ignore_patterns('__pycache__'))
    shutil.copy2(a.module, a.output / 'libkodi-java.sprx')
    shutil.copy2(HERE / 'kodi-options.txt', a.output)
    for name in NEEDED + ['libkodi-java.sprx', 'kodi-options.txt']:
        if not (a.output / name).is_file():
            raise FileNotFoundError(name)
    jars = sorted(j.name for j in (a.output / 'extra').glob('*.jar'))
    if len(jars) != 2:
        raise ValueError('Expected the two libbluray jars, found ' + str(jars))
    files = [f for f in a.output.rglob('*') if f.is_file()]
    print(f'{len(files)} files, {sum(f.stat().st_size for f in files) / 1e6:.0f} MB, jars {jars}')


if __name__ == '__main__':
    main()
