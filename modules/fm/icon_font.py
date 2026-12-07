import hashlib
import os
import tempfile
from pathlib import Path
from urllib.request import urlopen


FONT_URL = 'https://raw.githubusercontent.com/FortAwesome/Font-Awesome/6.5.1/webfonts/fa-solid-900.ttf'
FONT_SHA256 = 'f1ce0da12a01f7ec15ae69c4ed54999ea875bd236e62fef58ac4ddbcb39b367a'
LICENSE_URL = 'https://raw.githubusercontent.com/FortAwesome/Font-Awesome/6.5.1/LICENSE.txt'
LICENSE_SHA256 = '0aa8f86525273b2efa4f40f4272a188e187704252170e979dc06879adf68d43c'
MAX_DOWNLOAD = 4 * 1024 * 1024
FONT_NAME = 'FontAwesome-Free-Solid-6.5.1.ttf'
LICENSE_NAME = 'FontAwesome-Free-6.5.1-LICENSE.txt'


def data_dir():
    base = os.environ.get('XDG_DATA_HOME') or str(Path.home() / '.local/share')
    if not os.path.isabs(base):
        base = str(Path.home() / '.local/share')
    return Path(base) / 'nieves-terminal/fonts'


def state_file():
    base = os.environ.get('XDG_STATE_HOME') or str(Path.home() / '.local/state')
    if not os.path.isabs(base):
        base = str(Path.home() / '.local/state')
    return Path(base) / 'nieves-terminal/nex-font-prompt'


def matches(path, expected_hash):
    if path.is_symlink(): return False
    try:
        with path.open('rb') as stream:
            data = stream.read(MAX_DOWNLOAD + 1)
    except OSError:
        return False
    return len(data) <= MAX_DOWNLOAD and hashlib.sha256(data).hexdigest() == expected_hash


def installed():
    directory = data_dir()
    return matches(directory / FONT_NAME, FONT_SHA256) and matches(directory / LICENSE_NAME, LICENSE_SHA256)


def download_verified(url, expected_hash):
    with urlopen(url, timeout=15) as response:
        data = response.read(MAX_DOWNLOAD + 1)
    if len(data) > MAX_DOWNLOAD or hashlib.sha256(data).hexdigest() != expected_hash:
        raise ValueError('falló la verificación SHA-256')
    return data


def write_new(path, data, expected_hash):
    if path.exists() or path.is_symlink():
        if matches(path, expected_hash): return
        raise FileExistsError(f'no se reemplazará {path}')
    with tempfile.NamedTemporaryFile(dir=path.parent, prefix='.nex-font-', delete=False) as temporary:
        temporary_path = Path(temporary.name)
        try:
            temporary.write(data)
            temporary.flush()
            os.fchmod(temporary.fileno(), 0o644)
            os.link(temporary_path, path)
        finally:
            temporary_path.unlink(missing_ok=True)


def install():
    if installed(): return
    directory = data_dir()
    for name, digest in ((LICENSE_NAME, LICENSE_SHA256), (FONT_NAME, FONT_SHA256)):
        path = directory / name
        if (path.exists() or path.is_symlink()) and not matches(path, digest):
            raise FileExistsError(f'no se reemplazará {path}')
    license_data = download_verified(LICENSE_URL, LICENSE_SHA256)
    font_data = download_verified(FONT_URL, FONT_SHA256)
    directory.mkdir(mode=0o700, parents=True, exist_ok=True)
    write_new(directory / LICENSE_NAME, license_data, LICENSE_SHA256)
    write_new(directory / FONT_NAME, font_data, FONT_SHA256)


def remove():
    directory = data_dir()
    paths = []
    for name, digest in ((FONT_NAME, FONT_SHA256), (LICENSE_NAME, LICENSE_SHA256)):
        path = directory / name
        if path.exists() or path.is_symlink():
            if not matches(path, digest):
                raise ValueError(f'no se eliminará un archivo modificado: {path}')
            paths.append(path)
    for path in paths:
        path.unlink()


def record_decision():
    path = state_file()
    path.parent.mkdir(mode=0o700, parents=True, exist_ok=True)
    try:
        descriptor = os.open(path, os.O_CREAT | os.O_EXCL | os.O_WRONLY, 0o600)
    except FileExistsError:
        return False
    with os.fdopen(descriptor, 'w', encoding='utf-8') as stream:
        stream.write('asked\n')
    return True


def save_decision(accepted):
    descriptor = os.open(state_file(), os.O_WRONLY | os.O_TRUNC | os.O_NOFOLLOW)
    with os.fdopen(descriptor, 'w', encoding='utf-8') as stream:
        stream.write('accepted\n' if accepted else 'declined\n')