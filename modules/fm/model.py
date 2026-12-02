import configparser
import ctypes
import datetime
import functools
import grp
import json
import mimetypes
import os
import pwd
import re
import stat
import unicodedata
from dataclasses import dataclass
from pathlib import Path


LIMIT = 256 * 1024
CONFIG = Path(os.environ.get('XDG_CONFIG_HOME') or Path.home() / '.config')
ROOT = Path(__file__).resolve().parents[2]


def safe(value):
    result = []
    for char in str(value):
        code = ord(char)
        if 0xdc80 <= code <= 0xdcff:
            result.append(f'\\x{code - 0xdc00:02x}')
        elif unicodedata.category(char) in ('Cc', 'Cf', 'Cs'):
            result.append(f'\\x{code:02x}')
        else:
            result.append(char)
    return ''.join(result)


def natural(name):
    return tuple(int(part) if index % 2 else part for index, part in
                 enumerate(re.split(r'([0-9]+)', name.casefold())))


def load_rules():
    rules = configparser.ConfigParser(interpolation=None, delimiters=('=',))
    packaged = ROOT / 'share/nieves-terminal/fm/icons.ini'
    if not packaged.exists(): packaged = ROOT.parent.parent / 'share/nieves-terminal/fm/icons.ini'
    rules.read([packaged,
                CONFIG / 'nieves-terminal/fm/icons.ini'], encoding='utf-8')
    return rules


@dataclass
class Entry:
    path: Path
    name: str
    info: os.stat_result
    directory: bool
    kind: str
    target: str = ''


def entry(path, rules, parent=False):
    info = path.lstat()
    directory = stat.S_ISDIR(info.st_mode)
    target = ''
    if parent:
        kind = 'parent'
    elif stat.S_ISLNK(info.st_mode):
        target = os.readlink(path)
        try:
            info = path.stat()
            directory = stat.S_ISDIR(info.st_mode)
            kind = 'link'
        except OSError:
            kind = 'broken'
    elif directory:
        kind = 'directory'
    elif not stat.S_ISREG(info.st_mode):
        kind = 'binary'
    elif info.st_mode & 0o111:
        kind = 'executable'
    else:
        kind = rules.get('names', path.name, fallback=None) or rules.get(
            'extensions', path.suffix.lower().lstrip('.'), fallback=None)
        if not kind:
            mime = mimetypes.guess_type(str(path), strict=False)[0] or ''
            kind = next((value for value in ('image', 'video', 'audio', 'text')
                         if mime.startswith(value + '/')), 'binary')
            if path.name.endswith('~'):
                kind = 'old'
            elif kind == 'binary' and info.st_size:
                from gi.repository import Gio
                try:
                    with os.fdopen(os.open(path, os.O_RDONLY | os.O_NONBLOCK | os.O_NOFOLLOW), 'rb') as stream:
                        if stat.S_ISREG(os.fstat(stream.fileno()).st_mode):
                            mime = Gio.content_type_guess(None,stream.read(4096))[0]
                            kind = 'pdf' if mime == 'application/pdf' else next((value for value in ('image','video','audio','text')
                                if mime.startswith(value + '/')), 'binary')
                except OSError: pass
    return Entry(path, '..' if parent else path.name, info, directory, kind, target)


def extension(name):
    lower = name.lower()
    for suffix in ('tar.gz', 'tar.xz', 'tar.bz2', 'tar.zst'):
        if lower.endswith('.' + suffix): return suffix
    stem, dot, suffix = lower.rpartition('.')
    return suffix if dot and stem and suffix else ''


def sort_entries(entries, sort, reverse=False, counts=None):
    counts = counts or {}
    groups = [[] for _ in range(5)]
    for item in entries:
        group = 0 if item.kind == 'parent' else (1 if item.directory else 3) + item.name.startswith('.')
        groups[group].append(item)
    for group in groups:
        group.sort(key=lambda item: (natural(item.name), item.name))
        if sort == 'name':
            group.sort(key=lambda item: natural(item.name), reverse=reverse)
        elif sort in ('size', 'date'):
            def value(item):
                if sort == 'size' and item.directory:
                    count = counts.get(item.path)
                    return int(count) if str(count).isdigit() else None
                return item.info.st_size if sort == 'size' else item.info.st_mtime
            group.sort(key=lambda item: (value(item) is None,
                                         (-1 if reverse else 1) * (value(item) or 0)))
        elif sort == 'extension':
            group.sort(key=lambda item: (not bool(extension(item.name)), extension(item.name)) if not item.directory else (False, ''))
    return [item for group in groups for item in group]


def size_text(size):
    for unit in ('B', 'KB', 'MB', 'GB', 'TB'):
        if size < 1000 or unit == 'TB':
            return f'{size} B' if unit == 'B' else f'{size:.1f} {unit}'
        size /= 1000


def timestamp(seconds):
    return datetime.datetime.fromtimestamp(seconds).strftime('%Y-%m-%d %H:%M')


def date_text(seconds, absolute=False):
    point = datetime.datetime.fromtimestamp(seconds)
    now = datetime.datetime.now()
    if absolute: return point.strftime('%Y-%m-%d')
    delta = (now - point).total_seconds()
    if 0 <= delta < 3600: return f'hace {int(delta//60)} min'
    if point.date() == now.date() and delta >= 0: return f'hace {int(delta//3600)} h'
    if (now.date()-point.date()).days == 1: return 'ayer'
    return point.strftime('%d %b')


@functools.lru_cache(maxsize=256)
def owner(uid):
    try:
        return pwd.getpwuid(uid).pw_name
    except KeyError:
        return str(uid)


def details(item):
    info = item.info
    try:
        group = grp.getgrgid(info.st_gid).gr_name
    except KeyError:
        group = str(info.st_gid)
    return [safe(item.path), f'{info.st_size} bytes',
            'inode/directory' if item.directory else mimetypes.guess_type(str(item.path))[0] or 'application/octet-stream',
            f'{stat.filemode(info.st_mode)} ({stat.S_IMODE(info.st_mode):04o})',
            f'{owner(info.st_uid)}:{group}', f'Inodo: {info.st_ino}',
            f'Modificado: {timestamp(info.st_mtime)}', f'Acceso: {timestamp(info.st_atime)}',
            f'Cambio: {timestamp(info.st_ctime)}'] + ([safe(item.target)] if item.target else [])


lib_width = ctypes.CDLL(None).wcwidth
lib_width.argtypes = [ctypes.c_wchar]


def cell_width(text):
    return len(text) if text.isascii() else sum(max(0, lib_width(char)) for char in text)


def icon_prefix(item, rules, mode, opened=False):
    if mode == 'none': return ''
    category = item.kind
    if category == 'directory' and opened:
        category = 'open_directory'
    elif category not in ('parent','directory','broken','link'):
        category = rules.get('icon_names', item.name, fallback=None) or rules.get(
            'icon_extensions', item.path.suffix.lstrip('.'), fallback=category)
    glyph = rules.get(mode, category, fallback=rules.get(mode, item.kind, fallback='·'))
    return (glyph if len(glyph) == 1 and lib_width(glyph) == 1 else '·') + ' '


def read_preview(item, rules, cancelled, icons='unicode'):
    if item.directory:
        rows = []
        count = 0
        with os.scandir(item.path) as entries:
            for child in entries:
                if cancelled.is_set():
                    return []
                count += 1
                if count <= 100:
                    try:
                        child_item = entry(Path(child.path), rules)
                        rows.append(icon_prefix(child_item, rules, icons) + safe(child.name))
                    except OSError:
                        pass
        return [f'{count} elementos', *rows]
    if item.kind == 'broken':
        return ['Enlace roto: ' + safe(item.target)]
    if item.kind in ('video', 'audio', 'archive') or not stat.S_ISREG(item.path.stat().st_mode):
        return details(item)
    descriptor = os.open(item.path, os.O_RDONLY | os.O_NONBLOCK)
    with os.fdopen(descriptor, 'rb') as stream:
        if not stat.S_ISREG(os.fstat(stream.fileno()).st_mode):
            return details(item)
        data = stream.read(LIMIT + 1)
    sample = data[:8192]
    unreadable = sum(len(char.encode('utf-8','surrogateescape')) for char in sample.decode('utf-8','surrogateescape')
                     if not char.isprintable() and char not in '\t\r\n')
    if b'\0' in sample or unreadable > len(sample) * .3:
        return details(item)
    text = data[:LIMIT].decode('utf-8', 'replace')
    if item.path.suffix.lower() == '.json' and len(data) <= LIMIT:
        try:
            parsed = json.loads(text)
            chunks, length = [], 0
            for chunk in json.JSONEncoder(ensure_ascii=False,indent=2).iterencode(parsed):
                length += len(chunk)
                if length > LIMIT: break
                chunks.append(chunk)
            else: text = ''.join(chunks)
        except (ValueError, RecursionError):
            pass
    lines = [safe(line.replace(chr(9), '    ')) for line in text.split('\n')]
    if len(data) > LIMIT:
        lines.append('[Vista limitada a 256 KB]')
    return lines