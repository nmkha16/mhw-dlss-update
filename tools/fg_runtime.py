"""Assemble the shared Streamline + NGX runtime folder for frame-generation builds.

  python -B tools/fg_runtime.py --streamline <SL bin/x64> --ngx <NGX rel dir> --out <new folder>

With DLSS-G loaded, Streamline initializes NGX before the game does, and NGX
keeps the feature search path of that first initialization. The game's DLSS
provider must therefore sit in the same folder as the Streamline plugins.
Every file is copied from a pinned source and verified by SHA-256.
"""
import argparse
import hashlib
import json
import shutil
from pathlib import Path

STREAMLINE = {
    'sl.interposer.dll': 'b1d7395aebd7b9722841d64dcf7433680020b6a8e421f851c16d5ba0c2182edf',
    'sl.common.dll': '38eea3b4209afc455636ea372b5933d65fcc13becec6c84d101dcfc4d8648f75',
    'sl.pcl.dll': '5698c38e722318681f215c9fe68e45b9bedd51378acc699d8eee26e961e57770',
    'sl.reflex.dll': '443577e869352436ff7ec8f4d9c90418d3e95368436ce219261e0f4f07a38122',
    'sl.dlss_g.dll': '3ed9538df724993bea8a050195a6a78b9c8c8a566d5b05ade477aab3c390e90f',
}
# DLSS SDK 310.9.16 (0.32.0): DLSS Super Resolution and Frame Generation, both
# from the SDK's lib/Windows_x86_64/rel (Streamline 2.12.0 bundles 310.7's DLSS-G).
NGX = {
    'nvngx_dlss.dll': 'd00b5b0ab29c3ca101b70c3a5ecb3a01b7ef33766a3383a28a18623083e6123e',
    'nvngx_dlssg.dll': '8d59d49b36410dd6b62fef2503a5871d347415bd85d943fa0848563a95dd50c7',
}


def sha(path):
    return hashlib.sha256(Path(path).read_bytes()).hexdigest()


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument('--streamline', type=Path, required=True)
    p.add_argument('--ngx', type=Path, required=True)
    p.add_argument('--out', type=Path, required=True)
    a = p.parse_args()
    a.out.mkdir(parents=True, exist_ok=False)
    manifest = []
    for source, pins in ((a.streamline, STREAMLINE), (a.ngx, NGX)):
        for name, digest in pins.items():
            if sha(source / name) != digest:
                raise SystemExit(f'pinned hash mismatch: {source / name}')
            shutil.copyfile(source / name, a.out / name)
            if sha(a.out / name) != digest:
                raise SystemExit(f'copy mismatch: {name}')
            manifest.append(dict(path=name, source=str(source.resolve()), sha256=digest))
    with (a.out / 'runtime-manifest.json').open('x', encoding='utf-8') as f:
        json.dump(manifest, f, indent=2)
    print(json.dumps(dict(out=str(a.out.resolve()), files=len(manifest)), indent=1))


if __name__ == '__main__':
    main()
