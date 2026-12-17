# Copyright 2026, UNSW
# SPDX-License-Identifier: BSD-2-Clause
"""Snapshot source and statically linked binaries for copying to a Debian ramfs."""
import hashlib
import io
import subprocess
import tarfile
import tempfile
from pathlib import Path

root = Path(__file__).resolve().parent.parent
output = root / 'plot/2026-12-13-linux-delivery'
output.mkdir(parents=True, exist_ok=True)
with tempfile.TemporaryDirectory() as temporary:
    texts = []
    for backend in ['signal', 'kvm']:
        binary = Path(temporary) / backend
        subprocess.run(['objcopy', '--only-section=.text', '-O', 'binary',
                        str(root / f'linux-{backend}-bench/work.o'), str(binary)], check=True)
        texts.append(binary.read_bytes())
    assert texts[0] == texts[1], 'workload machine code differs'
    (output / 'common-text.sha256').write_text(hashlib.sha256(texts[0]).hexdigest() + '\n')
files = []
for directory in ['linux-bench-common', 'linux-signal-bench', 'linux-kvm-bench']:
    for path in sorted((root / directory).iterdir()):
        if path.is_file() and (path.suffix in {'.c', '.h', '.S', '.ld', '.md', '.py', '.sh'}
                               or path.name in {'Makefile', 'signal-bench', 'kvm-bench'}):
            files.append(path)
checksums = ''.join(f'{hashlib.sha256(path.read_bytes()).hexdigest()}  {path.relative_to(root)}\n'
                    for path in files)
(output / 'SHA256SUMS').write_text(checksums)
archive = output / 'linux-delivery-vb105.tar.gz'
with tarfile.open(archive, 'w:gz') as package:
    for path in files:
        package.add(path, arcname=str(path.relative_to(root)))
    data = checksums.encode()
    info = tarfile.TarInfo('SHA256SUMS')
    info.size = len(data)
    info.mode = 0o644
    package.addfile(info, io.BytesIO(data))
print(archive)
print(f'archive SHA256: {hashlib.sha256(archive.read_bytes()).hexdigest()}')
print(f'common .text SHA256: {hashlib.sha256(texts[0]).hexdigest()}')
