import array
import codecs
import curses
import json
import os
import re
import shlex
import shutil
import socket
import stat
import struct
import subprocess
import tempfile
import time
from pathlib import Path
from urllib.parse import unquote_to_bytes, urlsplit

import gi
gi.require_version('GdkPixbuf', '2.0')
from gi.repository import GdkPixbuf, Gio, GLib
from model import CONFIG, ROOT, cell_width, details, lib_width, read_preview, safe


EDITOR_MAX_BYTES = 2 * 1024 * 1024
EDITOR_MAX_LINE = 5000


class EditorNotConfigured(ValueError):
    pass


def editor_limits(config):
    value = str(config.get('editor_max_size', '2MB')).strip().lower()
    match = re.fullmatch(r'(\d+)\s*(b|kb|mb)?', value)
    maximum = EDITOR_MAX_BYTES
    if match:
        maximum = min(maximum, int(match.group(1)) * {'b':1, 'kb':1024, 'mb':1024*1024, None:1}[match.group(2)])
    try:
        value = str(config.get('editor_max_line', EDITOR_MAX_LINE)).strip()
        line = min(EDITOR_MAX_LINE, int(value)) if value.isascii() and value.isdigit() else EDITOR_MAX_LINE
    except (TypeError, ValueError): line = EDITOR_MAX_LINE
    return max(1, maximum), max(1, line)


def analyze_editor_file(path, config):
    maximum, max_line = editor_limits(config)
    decoder = codecs.getincrementaldecoder('utf-8')('strict')
    size = lines = longest = current = 0
    last_byte = None
    binary = invalid = False
    with open(path, 'rb') as stream:
        while True:
            data = stream.read(65536)
            if not data: break
            binary |= b'\0' in data
            size += len(data)
            last_byte = data[-1]
            lines += data.count(b'\n')
            if not invalid:
                try: text = decoder.decode(data)
                except UnicodeDecodeError: invalid = True; continue
                parts = text.split('\n')
                if len(parts) == 1: current += len(parts[0])
                else:
                    longest = max(longest, current + len(parts[0]), *(len(part) for part in parts[1:-1]))
                    current = len(parts[-1])
        if not invalid:
            try: decoder.decode(b'', final=True)
            except UnicodeDecodeError: invalid = True
    longest = max(longest, current)
    lines += bool(size and last_byte != 10)
    return {'size':size, 'lines':lines, 'longest':longest, 'binary':binary or invalid,
            'safe':size <= maximum and longest <= max_line and not binary and not invalid}


def clip(text, width):
    if cell_width(text) <= width:
        return text
    result, used = [], 0
    for char in text:
        span = max(0, lib_width(char))
        if used + span > width - 1:
            break
        result.append(char); used += span
    return ''.join(result) + ('…' if width else '')


class PreviewNavigation:
    def __init__(self, release_ms):
        self.release = release_ms / 1000
        self.x = 0
        self.maximum = 0
        self.wrap = False
        self.direction = None
        self.last = None
        self.repetitions = 0
        self.left_started_scrolled = False

    def horizontal(self, direction, now):
        if self.wrap:
            return direction < 0
        same = self.direction == direction and self.last is not None and now - self.last <= self.release
        if not same:
            self.repetitions = 0
            self.left_started_scrolled = direction < 0 and self.x > 0
        else:
            self.repetitions += 1
        self.direction, self.last = direction, now
        if direction < 0 and self.x == 0:
            return not self.left_started_scrolled
        step = 8 if self.repetitions >= 10 else 4
        self.x = max(0, min(self.maximum, self.x + direction * step))
        return False


def double_click_ms():
    source = Gio.SettingsSchemaSource.get_default()
    if source:
        names = ('org.cinnamon.desktop.peripherals.mouse', 'org.gnome.desktop.peripherals.mouse')
        if 'gnome' in os.environ.get('XDG_CURRENT_DESKTOP', '').lower(): names = names[::-1]
        for name in names:
            schema = source.lookup(name, True)
            if schema and schema.has_key('double-click'):
                try:
                    value = Gio.Settings.new_full(schema, None, None).get_value('double-click').unpack()
                    if value > 0: return value
                except (GLib.Error, TypeError, ValueError): pass
    return 400


def key_release_ms(config):
    try:
        value = int(config.get('nex_key_release_ms', '0'))
        if value > 0: return value
    except (TypeError, ValueError):
        pass
    source = Gio.SettingsSchemaSource.get_default()
    if source:
        for name in ('org.cinnamon.desktop.peripherals.keyboard', 'org.gnome.desktop.peripherals.keyboard'):
            schema = source.lookup(name, True)
            if schema and schema.has_key('delay'):
                try:
                    return Gio.Settings.new_full(schema, None, None).get_value('delay').unpack() + 150
                except (GLib.Error, TypeError, ValueError):
                    pass
    return 650


def cell_slice(text, start, width):
    if width <= 0: return ''
    if text.isascii(): return text[start:start + width]
    result, position = [], 0
    for char in text:
        span = max(0, lib_width(char))
        if span == 0:
            if result and start <= position <= start + width: result.append(char)
            continue
        end = position + span
        if end > start and position < start + width:
            if position < start or end > start + width:
                result.append(' ' * (min(end, start + width) - max(position, start)))
            else:
                result.append(char)
        position = end
        if position > start + width: break
    return ''.join(result)


def wrapped_lines(lines, width):
    result = []
    for index, line in enumerate(lines):
        if line.isascii():
            result.extend((index, line[start:start+width]) for start in range(0, max(1, len(line)), width))
            continue
        row, used = [], 0
        for char in line:
            span = max(0, lib_width(char))
            if span and used + span > width and row:
                result.append((index, ''.join(row)))
                row, used = [], 0
            if span > width:
                row.append(' ' * width); used = width
            else:
                row.append(char); used += span
        result.append((index, ''.join(row)))
    return result


def scrollbar(track, visible, total, position):
    if track <= 0 or total <= visible: return (0, 0)
    size = max(1, min(track, track * visible // total))
    offset = min(track - size, max(0, position) * (track - size) // (total - visible))
    return offset, size


def settings():
    base = CONFIG / 'nieves-terminal'
    profile = os.environ.get('NIEVES_PROFILE')
    if not profile:
        try: profile = (base/'selected-profile').read_text().strip()
        except OSError: pass
    paths = [ROOT / 'theme.conf']
    if profile == 'config': paths.append(base/'theme.conf')
    elif profile and profile != 'default' and re.fullmatch(r'[\w-]+', profile):
        paths.append(base/'profiles'/f'{profile}.conf')
    paths.append(base/'nieves.conf')
    values = {}
    for path in paths:
        try:
            layer = {}
            for line in path.read_text(errors='replace').splitlines():
                key, separator, value = line.partition('=')
                if separator: layer[key.strip()] = value.strip()
            if 'fm_icons' in layer: layer.setdefault('nex_icons', layer.pop('fm_icons'))
            values.update(layer)
        except OSError: pass
    if values.get('fm_sort') not in ('size','date','name'): values['fm_sort'] = 'name'
    return values


def icon_set(config):
    mode = config.get('nex_icons', config.get('fm_icons', 'auto'))
    if mode == 'auto':
        if os.environ.get('NIEVES_NERD_ICONS') == '1': return 'nerd'
        if os.environ.get('NIEVES_AWESOME_ICONS') == '1': return 'awesome'
        return 'unicode'
    return mode if mode in ('nerd','none') else 'unicode'


def ansi_color(value):
    names = ['black','red','green','yellow','blue','magenta','cyan','white']
    if value in names: return names.index(value)
    if not re.fullmatch(r'#[\da-fA-F]{6}', value): return -1
    rgb = [int(value[index:index+2],16) / 255 for index in (1,3,5)]
    if curses.COLORS >= 256:
        red, green, blue = (round(level*5) for level in rgb)
        return 16 + 36*red + 6*green + blue
    return sum((1 << index) for index, value in enumerate(rgb) if value > .5)


def colors(config):
    if not curses.has_colors(): return {}
    curses.start_color(); curses.use_default_colors()
    keys = {'directory':'ls_directory_color','parent':'ls_directory_color','link':'ls_symlink_color',
            'broken':'ls_broken_symlink_color','archive':'ls_archive_color','old':'ls_old_color',
            'executable':'ls_executable_color','source':'normal_text_color','config':'normal_text_color',
            'text':'normal_text_color','pdf':'normal_text_color','image':'normal_text_color',
            'audio':'normal_text_color','video':'normal_text_color','binary':'normal_text_color'}
    keys.update({kind:'req_json_'+kind+'_color' for kind in ('key','string','number','literal')})
    result = {}
    for index, (kind, key) in enumerate(keys.items(),1):
        if index >= curses.COLOR_PAIRS: break
        curses.init_pair(index, ansi_color(config.get(key,'')), -1)
        result[kind] = curses.color_pair(index)
    index = len(keys) + 1
    if index + 2 < curses.COLOR_PAIRS:
        normal = config.get('normal_text_color', '#ffffff')
        named = {'black':'#000000', 'red':'#ff0000', 'green':'#00ff00', 'yellow':'#ffff00',
             'blue':'#0000ff', 'magenta':'#ff00ff', 'cyan':'#00ffff', 'white':'#ffffff'}
        rgb = normal if re.fullmatch(r'#[\da-fA-F]{6}', normal) else named.get(normal, '#ffffff')
        dim = '#' + ''.join(f'{round(int(rgb[pos:pos+2],16)*.3):02x}' for pos in (1,3,5))
        for kind, value in (('track', dim), ('thumb', config.get('prompt_color', normal)), ('thumb_unfocused', normal)):
            curses.init_pair(index, ansi_color(value), -1)
            result[kind] = curses.color_pair(index)
            index += 1
    return result


JSON_TOKEN = re.compile(r'"(?:\\.|[^"\\])*"(?P<key>\s*:)?|-?\d+(?:\.\d+)?(?:[eE][+-]?\d+)?|\b(?:null|true|false)\b')


def bookmarks():
    places = [('⌂ Home', Path.home(), 'Accesos')]
    for name in ('DESKTOP','DOWNLOAD','DOCUMENTS','PICTURES','MUSIC','VIDEOS'):
        directory = GLib.get_user_special_dir(getattr(GLib.UserDirectory, 'DIRECTORY_' + name))
        if directory and Path(directory).is_dir() and Path(directory) not in [path for _,path,_ in places]:
            places.append(('▸ '+Path(directory).name,Path(directory),'Accesos'))
    try:
        for line in (CONFIG/'gtk-3.0/bookmarks').read_text(errors='replace').splitlines():
            uri, _, label = line.partition(' ')
            parsed = urlsplit(uri)
            if parsed.scheme != 'file' or parsed.netloc not in ('','localhost'): continue
            path = Path(os.fsdecode(unquote_to_bytes(parsed.path)))
            if path.is_dir(): places.append(('▸ '+(label or path.name),path,'Fijados'))
    except (OSError,ValueError): pass
    try:
        for line in Path('/proc/self/mounts').read_text(errors='replace').splitlines():
            path = Path(re.sub(r'\\([0-7]{3})',lambda match:chr(int(match[1],8)),line.split()[1]))
            if any(path.is_relative_to(base) for base in ('/mnt','/media','/run/media')):
                places.append(('◫ '+path.name,path,'Discos'))
    except OSError: pass
    return places


def watch(path, changed):
    try:
        monitor = Gio.File.new_for_path(str(path)).monitor_directory(Gio.FileMonitorFlags.NONE, None)
        monitor.connect('changed', changed)
        return monitor
    except GLib.Error: return None


def media_process(arguments, token, timeout):
    deadline = time.monotonic() + timeout
    with subprocess.Popen(['/usr/bin/python3', '-B', *arguments], stdin=subprocess.DEVNULL,
                          stdout=subprocess.PIPE, stderr=subprocess.PIPE) as process:
        try:
            while not token.is_set():
                remaining = deadline - time.monotonic()
                if remaining <= 0:
                    raise TimeoutError('tiempo de espera agotado')
                try:
                    output, error = process.communicate(timeout=min(.05, remaining))
                    if process.returncode:
                        raise ValueError(error.decode('utf-8', 'replace').strip() or 'no se pudo inspeccionar el medio')
                    return output
                except subprocess.TimeoutExpired:
                    pass
            raise ValueError('vista previa cancelada')
        finally:
            if process.poll() is None:
                process.kill()
                process.communicate()


def media_preview(path, token, width, height):
    module = ROOT / 'modules/iav'
    data = json.loads(media_process([str(module / 'info.py'), str(path), '--json'], token, 3))
    tags = data['tags']
    lines = [safe(tags.get('title') or path.name)]
    lines.extend(safe(tags[name]) for name in ('artist', 'album', 'year') if name in tags)
    if data['duration'] is not None:
        seconds = int(data['duration'])
        lines.append(f'{seconds // 60}:{seconds % 60:02d}')
    lines.extend(safe(stream['codec']) for stream in data['audio'] + data['video'])
    media_lines = lines[:]
    picture = None
    if data['video'] and height > len(lines):
        native = bool(os.environ.get('NIEVES_APP_SOCKET') and os.environ.get('NIEVES_TAB_ID'))
        image_width = width * 9 if native else width
        image_height = (height - len(lines)) * (18 if native else 2)
        png = media_process([str(module / 'iav.py'), '--poster', str(path), str(min(2048, max(1, image_width))),
                             str(min(2048, max(1, image_height)))], token, 3)
        loader = GdkPixbuf.PixbufLoader.new_with_type('png')
        loader.write(png)
        loader.close()
        picture = loader.get_pixbuf()
        if picture and not picture.get_has_alpha():
            picture = picture.add_alpha(False, 0, 0, 0)
        if picture and not native:
            lines.extend(picture_blocks(picture))
            picture = None
    return {'lines': lines, 'picture': picture, 'media': data, 'media_lines': media_lines}


def picture_blocks(pix):
    data, stride, channels = pix.get_pixels(), pix.get_rowstride(), pix.get_n_channels()
    shades = ' ░▒▓█'
    rows = []
    for row in range(0, pix.get_height(), 2):
        line = []
        for col in range(pix.get_width()):
            pixel = row * stride + col * channels
            red, green, blue = data[pixel:pixel + 3]
            line.append(shades[round((.2126 * red + .7152 * green + .0722 * blue) * 4 / 255)])
        rows.append(''.join(line))
    return rows


def content_mime(data):
    content_type, uncertain = Gio.content_type_guess(None, data)
    mime = Gio.content_type_get_mime_type(content_type) or ''
    if uncertain or mime == 'application/octet-stream':
        try:
            gi.require_version('Gst', '1.0')
            gi.require_version('GstBase', '1.0')
            from gi.repository import Gst, GstBase
            Gst.init(None)
            caps, probability = GstBase.type_find_helper_for_data(None, data)
            if caps and not caps.is_any() and caps.get_size() and probability >= Gst.TypeFindProbability.POSSIBLE:
                mime = caps.get_structure(0).get_name()
        except (ImportError, ValueError, GLib.Error):
            pass
    return mime


def preview(item, rules, token, width, height, icons='unicode'):
    path = item.path
    if item.kind == 'link':
        from model import entry
        try:
            content = preview(entry(path.resolve(strict=True), rules),rules,token,width,height,icons)
            return ['→ ' + safe(item.target), *content] if isinstance(content,list) else content
        except (RuntimeError,OSError) as error: return [safe(error)]
    image = item.kind == 'image'
    if not item.directory and stat.S_ISREG(item.info.st_mode):
        try:
            with path.open('rb') as source:
                mime = content_mime(source.read(4096))
            image = image or mime.startswith('image/')
            if mime.startswith(('audio/', 'video/')) or mime in ('application/ogg', 'application/x-matroska'):
                return media_preview(path, token, width, height)
        except (OSError, ValueError, TimeoutError, GLib.Error) as error:
            return [safe(error)]
    if not image and item.kind != 'pdf': return read_preview(item,rules,token,icons)
    try:
        with tempfile.TemporaryDirectory() as temporary:
            if item.kind == 'pdf':
                if not shutil.which('pdftoppm'): return details(item)
                prefix = str(Path(temporary)/'page')
                with subprocess.Popen(['pdftoppm','-f','1','-l','1','-singlefile','-scale-to','512','-png',str(path),prefix],
                                      stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL) as process:
                    for _ in range(100):
                        if process.poll() is not None: break
                        if token.wait(.05): break
                    if process.poll() is None: process.kill()
                    if process.wait() or token.is_set(): return details(item)
                path = Path(prefix+'.png')
            native = bool(os.environ.get('NIEVES_APP_SOCKET') and os.environ.get('NIEVES_TAB_ID'))
            pix = GdkPixbuf.Pixbuf.new_from_file_at_scale(str(path),min(2048,max(1,width*9 if native else width)),
                                                         min(2048,max(1,height*18 if native else height*2)),True)
            if native:
                if not pix.get_has_alpha(): pix = pix.add_alpha(False,0,0,0)
                return pix
            return picture_blocks(pix)
    except (GLib.Error,OSError,ValueError) as error: return [safe(error),*details(item)]


def request(command, descriptor=None):
    tab = os.environ.get('NIEVES_TAB_ID','')
    address = os.environ.get('NIEVES_APP_SOCKET')
    if not address or len(tab) != 36: raise ValueError('Solo disponible en la ventana de Nieves')
    with socket.socket(socket.AF_UNIX,socket.SOCK_SEQPACKET) as client:
        client.settimeout(2); client.connect(address)
        rights = [(socket.SOL_SOCKET,socket.SCM_RIGHTS,array.array('i',[descriptor]))] if descriptor is not None else []
        client.sendmsg([tab.encode(),b'\n',os.fsencode(command)],rights)
        if client.recv(128) != struct.pack('i',1): raise ValueError('Nieves no pudo completar la acción')


def native_mouse_reporting(active):
    if os.environ.get('NIEVES_APP_SOCKET') and os.environ.get('NIEVES_TAB_ID'):
        try: request('FM_MOUSE_ON' if active else 'FM_MOUSE_OFF')
        except (OSError, ValueError): pass


def launch(argv):
    subprocess.Popen(argv,stdin=subprocess.DEVNULL,stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL,start_new_session=True)


def show_picture(pix, col, row, cols, rows):
    with tempfile.TemporaryFile() as image:
        image.write(pix.get_pixels()); image.flush()
        request(f'FM_PICTURE {col} {row} {cols} {rows} {pix.get_width()} {pix.get_height()}', image.fileno())


def applications(path):
    try:
        resource = Gio.File.new_for_path(str(path))
        mime = resource.query_info('standard::content-type', Gio.FileQueryInfoFlags.NONE, None).get_content_type()
        return (Gio.AppInfo.get_all_for_type(mime), Gio.AppInfo.get_default_for_type(mime, False)) if mime else ([], None)
    except GLib.Error as error:
        raise ValueError(error.message) from error


def launch_application(app, path):
    try:
        if not app.launch([Gio.File.new_for_path(str(path))], None):
            raise ValueError('No se pudo abrir la aplicación')
    except GLib.Error as error:
        raise ValueError(error.message) from error


def actions(browser, key):
    item = browser.item
    path = item.path if item else browser.path
    graphical = bool(os.environ.get('DISPLAY') or os.environ.get('WAYLAND_DISPLAY'))
    native = bool(os.environ.get('NIEVES_APP_SOCKET') and os.environ.get('NIEVES_TAB_ID'))
    if key == 't': request('OPEN_TAB:' + str(browser.path)); return
    if key == 'y':
        if native:
            with tempfile.TemporaryFile() as text:
                text.write(os.fsencode(path)); text.flush(); text.seek(0)
                request('CLIPBOARD', text.fileno())
        else:
            choices = [['wl-copy']] if os.environ.get('WAYLAND_DISPLAY') else []
            choices.extend([['xclip','-selection','clipboard'],['xsel','--clipboard','--input']])
            argv = next((choice for choice in choices if shutil.which(choice[0])),None)
            if not argv: raise ValueError('No hay un portapapeles disponible')
            subprocess.run(argv,input=os.fsencode(path),stdout=subprocess.DEVNULL,stderr=subprocess.DEVNULL,check=True,timeout=3)
        browser.notify('Ruta copiada'); return
    if key in ('e','E'):
        if item and item.directory: raise ValueError('es una carpeta')
        if not item or not stat.S_ISREG(path.stat().st_mode): raise ValueError('Selecciona un archivo regular')
        command = browser.config.get('editor_command')
        editor = command or os.environ.get('VISUAL') or os.environ.get('EDITOR')
        if not editor: raise EditorNotConfigured('Configura editor_command, VISUAL o EDITOR')
        argv = [part.replace('{line}','1').replace('{file}',str(path)) for part in shlex.split(editor)]
        if '{file}' not in editor: argv.append(str(path))
        if not argv or not argv[0]: raise ValueError('Editor no válido')
        if command: launch(argv)
        else:
            if getattr(browser, 'mouse_enabled', False): native_mouse_reporting(False)
            curses.def_prog_mode(); curses.endwin()
            try: subprocess.run(argv,check=False)
            finally:
                curses.reset_prog_mode()
                if getattr(browser, 'mouse_enabled', False): native_mouse_reporting(True)
                browser.screen.clear(); browser.schedule()
        return
    if not graphical: raise ValueError('No hay entorno gráfico')
    if key == 'o' and not path.is_dir():
        try:
            bus = Gio.bus_get_sync(Gio.BusType.SESSION,None)
            bus.call_sync('org.freedesktop.FileManager1','/org/freedesktop/FileManager1','org.freedesktop.FileManager1',
                          'ShowItems',GLib.Variant('(ass)',([path.as_uri()],'')),None,Gio.DBusCallFlags.NONE,800,None)
            return
        except GLib.Error: path = path.parent
    if key == 'x' and not path.is_dir():
        if not stat.S_ISREG(path.stat().st_mode): raise ValueError('No es un archivo regular')
        try:
            resource = Gio.File.new_for_path(str(path))
            mime = resource.query_info('standard::content-type',Gio.FileQueryInfoFlags.NONE,None).get_content_type()
            app = Gio.AppInfo.get_default_for_type(mime,False) if mime else None
            if not app: raise ValueError('Sin aplicación asociada')
            app.launch([resource],None)
        except GLib.Error as error: raise ValueError(error.message) from error
    else: launch(['gio','open',str(path)])