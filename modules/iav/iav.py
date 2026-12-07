import os
import queue
import re
import resource
import select
import signal
import sys
import termios
import threading
import time
import tty
from pathlib import Path

soft_limit, hard_limit = resource.getrlimit(resource.RLIMIT_AS)
limit = min(value for value in (2 * 1024**3, soft_limit, hard_limit) if value != resource.RLIM_INFINITY)
resource.setrlimit(resource.RLIMIT_AS, (limit, hard_limit))

from controls import InputDecoder, classic_bar, clock, matching_neighbors
from discover import MediaError, discover, media_type
from options import parse_args
from player import Player
from transport import NativeVideo, request


def clean(value):
    return ''.join(char if char.isprintable() else ' ' for char in str(value))


def ansi_color(name):
    value = os.environ.get(name, '0')
    return f'\033[{value}m' if re.fullmatch(r'[0-9;]{1,31}', value) else '\033[0m'


def settings():
    path = Path(os.environ.get('XDG_CONFIG_HOME') or Path.home() / '.config') / 'nieves-terminal/nieves.conf'
    values = {}
    try:
        for line in path.read_text(errors='replace').splitlines():
            key, separator, value = line.partition('=')
            if separator: values[key.strip()] = value.strip()
    except OSError: pass
    return values


def natural_name(path):
    return tuple(int(part) if index % 2 else part for index, part in
                 enumerate(re.split(r'([0-9]+)', path.name.casefold())))


def block_frame(pixels, width, height):
    lines = []
    for row in range(0, height, 2):
        cells = []
        for column in range(width):
            top = (row * width + column) * 4
            bottom = (min(row + 1, height - 1) * width + column) * 4
            red, green, blue = pixels[top:top + 3]
            lower_red, lower_green, lower_blue = pixels[bottom:bottom + 3]
            cells.append(f'\033[38;2;{red};{green};{blue}m\033[48;2;{lower_red};{lower_green};{lower_blue}m▀')
        lines.append(''.join(cells) + '\033[0m\033[K')
    return lines


def play(options, info, timeout=10, config=None):
    if not os.isatty(0) or not os.isatty(1):
        raise MediaError('la reproducción necesita una terminal interactiva')
    size = os.get_terminal_size(1)
    columns, rows = max(2, size.columns), max(3, size.lines)
    native = bool(os.environ.get('NIEVES_APP_SOCKET') and os.environ.get('NIEVES_TAB_ID'))
    video = bool(info['video'] and not options.no_video)
    width = min(options.width or 2048, (columns - 1) * (9 if native else 1), 2048)
    height = min(options.height or 2048, (rows - 4) * (18 if native else 2), 2048)
    audio_sink = None
    if os.environ.get('NIEVES_IAV_TEST_SINK') == 'fakesink':
        from gi.repository import Gst
        audio_sink = Gst.ElementFactory.make('fakesink')
        audio_sink.set_property('sync', True)
    player = Player(info, max(1, width), max(1, height), start=options.start, volume=options.volume,
                    mute=options.mute, loop=options.loop, no_video=options.no_video, audio_sink=audio_sink)
    output = sys.stdout
    original = termios.tcgetattr(0)
    transport = None
    mouse_enabled = False
    dragging = False
    video_rows = 0
    decoder = InputDecoder()
    config = config or {}
    canceled = threading.Event()
    found = queue.SimpleQueue()
    current = Path(info['path'])
    paths = sorted((path for path in current.parent.iterdir() if path.is_file()), key=lambda path: (natural_name(path), path.name))
    index = paths.index(current)
    neighbors = None
    pending_direction = None
    next_path = None
    ended = False
    def find_neighbors():
        found.put(matching_neighbors(paths, index, 'video' if info['video'] else 'audio', media_type, canceled.is_set))
    threading.Thread(target=find_neighbors, daemon=True).start()
    last_frame = last_status = 0
    message = ''
    message_until = 0
    status_row = None
    spans = {}
    state = 'playing'
    def navigate(direction):
        nonlocal state, pending_direction, next_path
        if neighbors is None:
            pending_direction = direction
            return
        target = neighbors[0 if direction < 0 else 1]
        if target is not None:
            next_path = paths[target]
            state = 'switch'
        elif ended:
            state = 'finished'
    previous_term = signal.getsignal(signal.SIGTERM)
    def terminate(_signal, _frame):
        raise KeyboardInterrupt
    signal.signal(signal.SIGTERM, terminate)
    try:
        if timeout <= 0:
            raise MediaError('tiempo de espera agotado al abrir el archivo')
        player.start(timeout=timeout)
        tty.setcbreak(0)
        output.write('\033[?25l\033[?1002h\033[?1006h')
        if native:
            try: mouse_enabled = request('FM_MOUSE_ON') == 1
            except (OSError, ValueError): pass
        if video and native:
            transport = NativeVideo(player.width, player.height)
            video_rows = transport.rows
        elif video:
            video_rows = (player.height + 1) // 2
            output.write('\n' * video_rows)
        else:
            tags = info['tags']
            output.write('♪ ' + clean(tags.get('title') or Path(info['path']).name) + '\n')
            description = ' · '.join(clean(tags[name]) for name in ('artist', 'album', 'year') if name in tags)
            if description: output.write('  ' + description + '\n')
        output.write('\n')
        output.flush()
        while state == 'playing':
            try:
                neighbors = found.get_nowait()
                last_status = 0
                if pending_direction is not None:
                    direction, pending_direction = pending_direction, None
                    navigate(direction)
            except queue.Empty: pass
            if state != 'playing': break
            if not ended and player.poll() == 'finished':
                ended = True
                if config.get('iav_autoplay_next', 'false').lower() == 'true': navigate(1)
                else: state = 'finished'
                if state != 'playing': break
            now = time.monotonic()
            if video and now - last_frame >= (1 / 30 if native else 1 / 12):
                pixels = player.frame()
                if pixels:
                    if transport:
                        transport.frame(pixels)
                    else:
                        output.write(f'\033[{video_rows + 1}A\r' + '\n'.join(block_frame(pixels, player.width, player.height)) + '\n\033[1B')
                    last_frame = now
            if now - last_status >= .2:
                position = player.position() or 0
                duration = info['duration'] or 0
                volume = round(player.pipeline.get_property('volume') * 100)
                text, spans, disabled = classic_bar(columns - 1, position, duration, volume, player.paused,
                                                    player.pipeline.get_property('mute'),
                                                    os.environ.get('NIEVES_NERD_ICONS') == '1',
                                                    config.get('iav_show_previous', 'false').lower() == 'true',
                                                    neighbors is not None and neighbors[0] is not None,
                                                    neighbors is not None and neighbors[1] is not None)
                if now < message_until: text, spans = message + '\n', {}
                timeline, clipped = (line[:columns - 1] for line in text.split('\n', 1))
                text_color = ansi_color('NIEVES_IAV_TEXT_COLOR')
                for name in sorted(spans.keys() - {'seek'}, key=lambda key: spans[key][0], reverse=True):
                    start, end = spans[name]
                    style = '\033[2m' if name in disabled else '\033[1m'
                    clipped = clipped[:start] + style + clipped[start:end] + '\033[22m' + clipped[end:]
                output.write('\033[1A\r\033[K' + text_color + timeline + '\n\r\033[K' + clipped + '\033[6n')
                output.flush()
                last_status = now
            ready, _, _ = select.select([0], [], [], .025)
            events = decoder.feed(os.read(0, 256) if ready else b'', flush_escape=not ready)
            for event in events:
                position = player.position() or 0
                duration = info['duration'] or 0
                if event in ('q', 'escape'):
                    state = 'finished'
                    break
                if isinstance(event, tuple):
                    if event[0] == 'cursor': status_row = event[2]
                    elif event[0] == 'click':
                        column = event[1] - 1
                        action = next((name for name, (start, end) in spans.items()
                                       if start <= column < end and status_row is not None and
                                       event[2] == status_row - (name == 'seek')), None)
                        dragging = action == 'seek'
                        if action == 'pause': player.toggle_pause()
                        elif action in ('previous', 'next'): navigate(-1 if action == 'previous' else 1)
                        elif action in ('back5', 'forward5', 'back10', 'forward10'):
                            delta = {'back5':-5, 'forward5':5, 'back10':-10, 'forward10':10}[action]
                            player.seek(min(duration, max(0, position + delta)) if duration else max(0, position + delta))
                        elif action == 'mute': player.toggle_mute()
                        elif action == 'seek' and duration:
                            start, end = spans['seek']
                            player.seek(duration * (column - start) / max(1, end - start - 1))
                        elif video_rows and status_row is not None and max(1, status_row - video_rows - 1) <= event[2] < status_row - 1:
                            player.toggle_pause()
                        last_status = 0
                    elif event[0] == 'release':
                        dragging = False
                    elif event[0] == 'drag' and dragging and duration:
                        if 'seek' in spans:
                            start, end = spans['seek']
                            fraction = min(1, max(0, (event[1] - 1 - start) / max(1, end - start - 1)))
                            player.seek(duration * fraction)
                            last_status = 0
                    elif event[0] in ('wheel-up', 'wheel-down') and status_row is not None and (
                            event[2] in (status_row, status_row - 1) or video_rows and max(1, status_row - video_rows - 1) <= event[2] < status_row - 1):
                        player.set_volume(player.pipeline.get_property('volume') * 100 + (5 if event[0] == 'wheel-up' else -5))
                        last_status = 0
                    continue
                if event in (' ', 'k'): player.toggle_pause()
                elif event in ('left', 'right', 'shift-left', 'shift-right', 'j', 'l'):
                    delta = {'left':-5, 'right':5, 'shift-left':-30, 'shift-right':30, 'j':-10, 'l':10}[event]
                    player.seek(min(duration, max(0, position + delta)) if duration else max(0, position + delta))
                elif event in ('up', 'down'):
                    player.set_volume(player.pipeline.get_property('volume') * 100 + (5 if event == 'up' else -5))
                elif event == 'm': player.toggle_mute()
                elif event in ('n', 'N'): navigate(1 if event == 'n' else -1)
                elif event == 'f' and not native:
                    message = 'pantalla completa no disponible'
                    message_until = time.monotonic() + 3
                elif isinstance(event, str) and event in '0123456789' and duration:
                    player.seek(duration * int(event) / 10)
                last_status = 0
        if next_path:
            options.start = 0
            options.volume = player.pipeline.get_property('volume') * 100
            options.mute = player.pipeline.get_property('mute')
        output.write('\r\033[K▶ ' + clean(Path(info['path']).name) + ' · ' + clock(info['duration']) + ' · terminado\n')
        output.flush()
        return next_path or 0
    finally:
        canceled.set()
        signal.signal(signal.SIGTERM, previous_term)
        if transport: transport.close()
        if mouse_enabled:
            try: request('FM_MOUSE_OFF')
            except (OSError, ValueError): pass
        output.write('\033[?1002l\033[?1006l\033[?25h\033[0m')
        output.flush()
        termios.tcsetattr(0, termios.TCSADRAIN, original)
        player.close()


def main():
    if sys.argv[1:2] in (['--poster'], ['--embedded']):
        script = str(Path(__file__).with_name('poster.py' if sys.argv[1] == '--poster' else 'embed.py'))
        os.execv('/usr/bin/python3', ['/usr/bin/python3', '-B', script, *sys.argv[2:]])
    options = parse_args(sys.argv[1:])
    if options.info:
        script = str(Path(__file__).with_name('info.py'))
        arguments = ['/usr/bin/python3', '-B', script, options.file]
        if options.json: arguments.append('--json')
        os.execv(arguments[0], arguments)
    try:
        deadline = time.monotonic() + 10
        info = discover(options.file, timeout=10)
        config = settings()
        result = play(options, info, timeout=deadline - time.monotonic(), config=config)
        while isinstance(result, Path):
            info = discover(result, timeout=10)
            result = play(options, info, config=config)
        return result
    except KeyboardInterrupt:
        return 130
    except (MediaError, OSError, ValueError, TimeoutError) as error:
        print('iav: ' + str(error), file=sys.stderr)
        return 1


if __name__ == '__main__':
    sys.exit(main())