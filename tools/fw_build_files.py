"""Publish generated firmware inputs without invalidating unchanged outputs."""
import subprocess
import sys
from pathlib import Path
from tempfile import TemporaryDirectory


def write_if_changed(path, data, invalidated=None):
    if path.is_file() and path.read_bytes() == data:
        return
    temporary = path.with_suffix(path.suffix + '.tmp')
    temporary.write_bytes(data)
    if invalidated is not None:
        invalidated.unlink(missing_ok=True)
    temporary.replace(path)


def publish_sysconfig(staged, output):
    output.mkdir(exist_ok=True)
    files = {path.relative_to(staged) for path in staged.rglob('*') if path.is_file()}
    if not files:
        raise ValueError(f'No SysConfig outputs in {staged}')
    for name in sorted(files):
        destination = output / name
        destination.parent.mkdir(parents=True, exist_ok=True)
        write_if_changed(destination, (staged / name).read_bytes())
    for path in output.rglob('*'):
        if path.is_file() and path.relative_to(output) not in files:
            path.unlink()


def run_sysconfig(output, tool, sdk, toolbox, source):
    output = Path(output)
    with TemporaryDirectory(prefix='syscfg-', dir=output.parent.resolve()) as staging:
        subprocess.run([tool, '--compiler', 'ticlang', '--product', sdk, '--product', toolbox,
                        '--output', staging, source], check=True)
        publish_sysconfig(Path(staging), output)


def prepare_compile(build, sdk, compiler):
    # Each row contains the command used by the corresponding recipe, including
    # its source path. A changed source with the same object name must rebuild.
    commands = (build / 'commands.tmp').read_text(encoding='utf-8').splitlines()
    for row in commands:
        stamp, command = row.strip().split('|', 1)
        stamp_path = build / stamp
        # A previous dependency file can name a source that no longer exists.
        depfile = stamp_path.with_suffix('.d') if stamp.endswith('.obj.flags') else None
        write_if_changed(stamp_path, (command + '\n').encode('utf-8'), invalidated=depfile)

    # SysConfig emits the relative library names as -l"..." in its command file.
    genlibs = build / 'syscfg/ti_utils_build_linker.cmd.genlibs'
    libraries = []
    for line in genlibs.read_text(encoding='utf-8').splitlines():
        line = line.strip()
        if line.startswith('-l'):
            if not line.startswith('-l"') or not line.endswith('"'):
                raise ValueError(f'Unexpected library option in {genlibs}: {line}')
            libraries.append(sdk / 'source' / line[3:-1])

    # The Clang driver adds the runtime group. TI's index archives select the
    # Cortex-M33 hard-float archives in the architecture subdirectory.
    runtime = compiler / 'lib'
    libraries += sorted(runtime.glob('*.a'))
    libraries += sorted((runtime / 'armv8m.main-ti-none-eabihf').glob('*.a'))
    libraries.append(compiler / 'bin/tiarmlnk.exe')
    escaped = [path.as_posix().replace(' ', r'\ ') for path in libraries]
    write_if_changed(build / 'link-inputs.mk',
                     ('LINK_INPUTS := ' + ' '.join(escaped) + '\n').encode('utf-8'))


if __name__ == '__main__':
    action, *paths = sys.argv[1:]
    if action == 'sysconfig':
        run_sysconfig(*paths)
    elif action == 'compile':
        prepare_compile(*map(Path, paths))
    else:
        raise SystemExit(f'Unknown firmware build action: {action}')
