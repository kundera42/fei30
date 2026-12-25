#!/usr/bin/env python3
"""Build the simulator: the web app and the firmware's drawing code in one HTML file, without a box.

    python3 tools/simulator/build.py simulator.html

Needs clang with wasm-ld, and wasm2js from binaryen (npm install binaryen).
"""
import re
import subprocess
import sys
import tempfile
from pathlib import Path

HERE = Path(__file__).resolve().parent
ROOT = HERE.parent.parent
INTRO = ('<p id="simulated">Simulator. The planes and measurements are invented. The picture comes from the firmware\'s '
         'own code, but the shapes of the characters are an approximation of the real tube.</p>')


def firmware():
    with tempfile.TemporaryDirectory() as tmp:
        wasm, js = Path(tmp, 'sim.wasm'), Path(tmp, 'sim.js')
        subprocess.run(['clang', '--target=wasm32', '-Oz', '-nostdlib', '-ffreestanding', '-ffunction-sections', '-Wall',
                        '-mno-bulk-memory', '-mno-sign-ext', '-mno-nontrapping-fptoint', '-fno-builtin',
                        '-I', HERE / 'libc', '-I', ROOT / 'shared', '-Wl,--no-entry', '-Wl,--gc-sections',
                        HERE / 'sim.c', ROOT / 'shared/scenes.c', ROOT / 'shared/link.c', '-o', wasm], check=True)
        subprocess.run(['wasm2js', '-Oz', wasm, '-o', js], check=True)
        code = js.read_text()
    # wasm2js makes a module. Inside a page we want one object.
    exports = re.findall(r'^export var (\w+) = retasmFunc\.(\w+);$', code, re.M)
    code = re.sub(r'^export var .*$\n?', '', code, flags=re.M)
    assert exports and 'import ' not in code and 'export ' not in code
    names = ', '.join(name for name, _ in exports)
    code += ''.join(f'var {name} = retasmFunc.{field};\n' for name, field in exports)
    return f'const firmware = (() => {{\n{code}return {{{names}}};\n}})();\n'


def main():
    page = (ROOT / 'web/index.html').read_text()
    script = f'<script>\n{firmware()}{(HERE / "sim.js").read_text()}</script>'
    for old, new in (('<!--SIM-->', script), ('<main>', INTRO + '\n<main>'),
                     ('<title>FE130 display</title>', '<title>FE130 display simulator</title>\n<meta name="claude:search" '
                      'content="Simulator of the FE130 radar display web app: clock, radar and plane scenes">'),
                     ('</style>', '#simulated{max-width:1080px;margin:auto;padding:14px 16px 0;font-size:14px}\n</style>')):
        assert page.count(old) == 1, old
        page = page.replace(old, new)
    Path(sys.argv[1]).write_text(page)


main()
