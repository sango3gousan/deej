"""Build the USB-test firmware with a private copy of Seeeduino's variant."""
from pathlib import Path
import argparse
import shutil
import subprocess
import tempfile

FQBN = 'Seeeduino:nrf52:xiaonRF52840'
SKETCH = Path(__file__).resolve().parent / 'deej_live4'


def prepare(source, dest):
    if source.name != 'Seeed_XIAO_nRF52840' or source.parents[1].name != '1.1.13':
        raise ValueError('Expected Seeeduino nRF52 1.1.13 standard XIAO')
    shutil.copytree(source, dest)
    cpp = dest / 'variant.cpp'
    code = cpp.read_text(encoding='utf-8')
    old = 'pinMode(VBAT_ENABLE, OUTPUT);\n    digitalWrite(VBAT_ENABLE, HIGH);'
    if code.count(old) != 1 or code.count('VBAT_ENABLE') != 2:
        raise ValueError('Unexpected VBAT_ENABLE initialization')
    code = code.replace(old, 'digitalWrite(VBAT_ENABLE, LOW);\n    pinMode(VBAT_ENABLE, OUTPUT);')
    code = code.replace('Disable reading of the BAT voltage.', 'Keep battery divider enabled.')
    cpp.write_text(code + '\nextern "C" void deejVerifyVariant() {}\n', encoding='utf-8')


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--cli', default='arduino-cli')
    parser.add_argument('--config')
    parser.add_argument('--output', default='live4')
    args = parser.parse_args()
    cmd = [args.cli, 'compile', '--fqbn', FQBN]
    if args.config:
        cmd += ['--config-file', args.config]
    props = subprocess.check_output(cmd + ['--show-properties', str(SKETCH)], text=True)
    path = next(s.split('=', 1)[1] for s in props.splitlines() if s.startswith('build.variant.path='))
    with tempfile.TemporaryDirectory() as tmp:
        dest = Path(tmp) / 'variant'
        prepare(Path(path), dest)
        subprocess.run(cmd + ['--build-path', str(Path(tmp) / 'build'),
                              '--build-property', 'build.variant.path=' + str(dest),
                              '--build-property', 'compiler.cpp.extra_flags=-DDEEJ_LOCAL_VARIANT',
                              '--output-dir', str(Path(args.output).resolve()), str(SKETCH)], check=True)


if __name__ == '__main__':
    main()
