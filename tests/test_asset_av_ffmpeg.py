"""Offline A/V converter and pacing regression; never opens an audio device."""
import argparse
from pathlib import Path
import shutil
import struct
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]


def run(*args):
    return subprocess.check_output([str(x) for x in args], stderr=subprocess.STDOUT, text=True)


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument('--exe', required=True)
    parser.add_argument('--sim', required=True)
    parser.add_argument('--lz4', required=True)
    parser.add_argument('--output', required=True)
    args = parser.parse_args()
    if not shutil.which('ffmpeg'):
        print('SKIP: local ffmpeg absent')
        return
    output = Path(args.output)
    output.mkdir(parents=True, exist_ok=True)
    pack = output / 'av.bin'
    print(run(sys.executable, '-B', ROOT / 'tools/assetpack.py', 'testpack', pack,
              '--exe', args.exe, '--short', '--av'))
    data = pack.read_bytes()
    assert struct.unpack_from('<I', data, 8)[0] == 2
    assert struct.unpack_from('<I', data, 16)[0] == 8
    for name in ('av_sync', 'av_motion', 'av_sync_cheap', 'av_motion_cheap'):
        text = run(args.sim, '--pack', pack, '--bench-play', name)
        assert 'AV simulated audio_decode_us_avg=' in text and 'presented=6' in text, text
        assert 'late=0 dropped=0' in text, text
        print(text)
    # Verify source-track extraction, exact trim/pad after resampling, and opt-out.
    source = output / 'source.mkv'
    run('ffmpeg', '-v', 'error', '-f', 'lavfi', '-i', 'testsrc2=s=240x240:r=30:d=0.2',
        '-f', 'lavfi', '-i', 'sine=f=1000:r=44100:d=0.1', '-c:v', 'ffv1', '-c:a', 'pcm_s16le', '-y', source)
    for disabled in (False, True):
        converted = output / ('muted.bin' if disabled else 'source.bin')
        opts = ['--no-audio'] if disabled else ['--audio-rate', '22050', '--audio-channels', '1', '--audio-codec', 'adpcm']
        run(sys.executable, '-B', ROOT / 'tools/assetpack.py', 'build', converted, '--exe', args.exe,
            '--video', 'source', source, '--seconds', '0.2', *opts)
        binary = converted.read_bytes()
        assert struct.unpack_from('<I', binary, 16)[0] == (1 if disabled else 2)
    seek_source = output / 'seek-source.mkv'
    run('ffmpeg', '-v', 'error', '-f', 'lavfi', '-i', 'testsrc2=s=240x240:r=30:d=0.8',
        '-f', 'lavfi', '-i', 'sine=f=1000:r=44100:d=0.8', '-c:v', 'ffv1', '-c:a', 'pcm_s16le',
        '-y', seek_source)
    selections = []
    for offset in ('0', '0.4'):
        converted = output / f'seek-{offset}.bin'
        run(sys.executable, '-B', ROOT / 'tools/assetpack.py', 'build', converted, '--exe', args.exe,
            '--video', 'seek', seek_source, '--start', offset, '--seconds', '0.2')
        binary = converted.read_bytes()
        assert struct.unpack_from('<I', binary, 16)[0] == 2
        assert struct.unpack_from('<I', binary, 32 + 44)[0] == 6
        selections.append(binary)
    assert selections[0] != selections[1]
    run(args.lz4, *(output / name for name in ('av.bin', 'muted.bin', 'source.bin', 'seek-0.bin', 'seek-0.4.bin')))
    print('A/V lavfi, extraction, resampling, padding, opt-out PASS')


if __name__ == '__main__':
    main()
