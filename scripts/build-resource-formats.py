"""Compile the storage-format kernels that the GPU test of the formats runs.

yiric writes the SPIR-V itself and calls dxc for the DXIL. This script looks for dxc, prints which one it found and hands it to yiric in YIRI_DXC.
"""
from pathlib import Path
import argparse
import os
import shutil
import subprocess

ROOT = Path(__file__).resolve().parents[1]


def find_dxc():
    env = os.environ.get('YIRI_DXC')
    if env:
        return Path(env)
    on_path = shutil.which('dxc')
    if on_path:
        return Path(on_path)
    sdk = os.environ.get('VULKAN_SDK')
    if sdk:
        for sub in ('Bin/dxc.exe', 'Bin/dxc', 'bin/dxc'):
            if (Path(sdk) / sub).exists():
                return Path(sdk) / sub
    return None


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--yiric', type=Path, default=None,
                        help='yiric compiler (default: YIRI_YIRIC, build/yiric.exe, build/yiric, PATH)')
    parser.add_argument('--dxc', type=Path, default=None,
                        help='dxc for the DXIL fixtures (default: YIRI_DXC, PATH, VULKAN_SDK)')
    parser.add_argument('--output', type=Path, default=ROOT / 'build/resource-formats')
    args = parser.parse_args()
    dxc = args.dxc or find_dxc()
    if dxc is None:
        raise SystemExit('dxc not found: pass --dxc, set YIRI_DXC, put dxc on PATH, or set VULKAN_SDK')
    if args.yiric is not None:
        yiric = args.yiric
    else:
        env = os.environ.get('YIRI_YIRIC')
        if env:
            yiric = Path(env)
        elif (ROOT / 'build/yiric.exe').exists():
            yiric = ROOT / 'build/yiric.exe'
        elif (ROOT / 'build/yiric').exists():
            yiric = ROOT / 'build/yiric'
        else:
            on_path = shutil.which('yiric')
            if on_path is None:
                raise SystemExit('yiric not found: pass --yiric, set YIRI_YIRIC, build build/yiric.exe or build/yiric, or put yiric on PATH')
            yiric = Path(on_path)
    yiric, dxc, output = yiric.resolve(), dxc.resolve(), args.output.resolve()
    output.mkdir(parents=True, exist_ok=True)
    version = subprocess.run([str(dxc), '--version'], capture_output=True, text=True, check=True)
    print('dxc:', (version.stdout + version.stderr).strip(), flush=True)
    env = dict(os.environ, YIRI_DXC=str(dxc))
    for name in ('formats_write', 'formats_read'):
        prefix = output / name
        for target in ('spirv', 'dxil'):
            subprocess.run([str(yiric), str(ROOT / 'tests/runtime' / (name + '.yiri')),
                            '--target', target,
                            '--schedule', 'megakernel', '-o', str(prefix)],
                           cwd=ROOT, env=env, check=True)


if __name__ == '__main__':
    main()
