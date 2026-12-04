import base64
import json
import os
import resource
import select
import sys
import time

soft_limit, hard_limit = resource.getrlimit(resource.RLIMIT_AS)
limit = min(value for value in (2 * 1024**3, soft_limit, hard_limit) if value != resource.RLIM_INFINITY)
resource.setrlimit(resource.RLIMIT_AS, (limit, hard_limit))

from discover import discover
from player import Player
from transport import PreviewVideo


def send(kind, **values):
    print(json.dumps({'type': kind, **values}), flush=True)


def main(path, width, height, geometry=None):
    deadline = time.monotonic() + 10
    info = discover(path)
    audio_sink = None
    if os.environ.get('NIEVES_IAV_TEST_SINK') == 'fakesink':
        from gi.repository import Gst
        audio_sink = Gst.ElementFactory.make('fakesink')
        audio_sink.set_property('sync', True)
    player = Player(info, width, height, audio_sink=audio_sink)
    pending = b''
    last_frame = last_status = 0
    transport = None
    try:
        remaining = deadline - time.monotonic()
        if remaining <= 0:
            raise TimeoutError('tiempo de espera agotado al abrir el archivo')
        player.start(timeout=remaining)
        if geometry and info['video']:
            transport = PreviewVideo(player.width, player.height, *geometry)
        send('ready', width=getattr(player, 'width', 0), height=getattr(player, 'height', 0),
             duration=info['duration'])
        while True:
            if player.poll() == 'finished':
                send('end')
                return 0
            now = time.monotonic()
            if now - last_frame >= 1 / (30 if transport else 12):
                pixels = player.frame()
                if pixels:
                    if transport: transport.frame(pixels)
                    else: send('frame', data=base64.b64encode(pixels).decode('ascii'))
                    last_frame = now
            if now - last_status >= .2:
                send('status', position=player.position() or 0, paused=player.paused,
                     volume=round(player.pipeline.get_property('volume') * 100),
                     muted=player.pipeline.get_property('mute'), loop=player.loop)
                last_status = now
            if select.select([0], [], [], .025)[0]:
                data = os.read(0, 4096)
                if not data:
                    return 0
                pending += data
                while b'\n' in pending:
                    command, pending = pending.split(b'\n', 1)
                    if command == b'stop': return 0
                    if command == b'pause': player.toggle_pause()
                    elif command in (b'left', b'right', b'back10', b'forward10'):
                        position = player.position() or 0
                        target = max(0, position + {b'left':-5, b'right':5, b'back10':-10, b'forward10':10}[command])
                        if info['duration']: target = min(info['duration'], target)
                        player.seek(target)
                    elif command in (b'up', b'down'):
                        player.set_volume(player.pipeline.get_property('volume') * 100 + (5 if command == b'up' else -5))
                    elif command.startswith(b'seek ') and info['duration']:
                        fraction = float(command[5:])
                        if 0 <= fraction <= 1: player.seek(info['duration'] * fraction)
                    elif command == b'mute': player.toggle_mute()
                    elif command == b'loop': player.loop = not player.loop
                    last_status = 0
    finally:
        if transport: transport.close()
        player.close()


if __name__ == '__main__':
    try:
        geometry = tuple(map(int, sys.argv[4:])) if len(sys.argv) > 4 else None
        if geometry is not None and len(geometry) != 4:
            raise ValueError('geometría de vista previa inválida')
        sys.exit(main(sys.argv[1], int(sys.argv[2]), int(sys.argv[3]), geometry))
    except Exception as error:
        send('error', message=str(error))
        sys.exit(1)