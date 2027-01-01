import hashlib
import io
import shutil
import sys
import tarfile
import subprocess
import zipfile
from pathlib import Path

out = Path(sys.argv[1])
out.mkdir(parents=True, exist_ok=True)
for name in ('index.html', 'renderer.js'):
    shutil.copyfile(Path(__file__).with_name('live2d') / name, out / name)


def fetch(url):
    return subprocess.check_output(['curl', '-fsSL', '--max-time', '180', url])


def verify(data, digest):
    if hashlib.sha256(data).hexdigest() != digest:
        raise ValueError('Live2D dependency checksum mismatch')
    return data


sdk = 'CubismSdkForWeb-5-r.4'
archive = fetch(f'https://cubism.live2d.com/sdk-web/bin/{sdk}.zip')
verify(archive, 'd78904d908bd232b800219e01732e4ea2f0562b5e9f35a2670742a1c16d22942')
with zipfile.ZipFile(io.BytesIO(archive)) as z:
    for name in ('Core/live2dcubismcore.min.js', 'Core/LICENSE.md', 'LICENSE.md', 'NOTICE.md'):
        target = out / name
        target.parent.mkdir(exist_ok=True)
        target.write_bytes(z.read(f'{sdk}/{name}'))
    prefix = f'{sdk}/Samples/Resources/Haru/'
    for name in z.namelist():
        if name.startswith(prefix) and not name.endswith('/'):
            target = out / 'model' / name[len(prefix):].replace('Haru.model3.json', 'model.model3.json')
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(z.read(name))

for package, version, path, digest in [
    ('pixi.js', '6.5.10', 'dist/browser/pixi.min.js', '403f2f2ee8145fa17f60c5c89403056efe2680e5096ec2762036486914ed19c5'),
    ('pixi-live2d-display', '0.4.0', 'dist/cubism4.min.js', 'af1267e6d52759b245766c578d905bfa025b532d5c3cc727c370957c4409e21b')
]:
    data = fetch(f'https://registry.npmjs.org/{package}/-/{package}-{version}.tgz')
    with tarfile.open(fileobj=io.BytesIO(data), mode='r:gz') as tar:
        script = verify(tar.extractfile('package/' + path).read(), digest)
        (out / Path(path).name).write_bytes(script)
        (out / (package + '-LICENSE.txt')).write_bytes(tar.extractfile('package/LICENSE').read())
