import array
import os
import socket
import struct
import sys
import time

from ring import FrameRing


def request(command, descriptor=None):
    address = os.environ.get('NIEVES_APP_SOCKET')
    tab = os.environ.get('NIEVES_TAB_ID', '')
    if not address or len(tab) != 36:
        raise ValueError('no hay una ventana de Nieves disponible')
    with socket.socket(socket.AF_UNIX, socket.SOCK_SEQPACKET) as client:
        client.settimeout(3)
        client.connect(address)
        rights = [(socket.SOL_SOCKET, socket.SCM_RIGHTS, array.array('i', [descriptor]))] if descriptor is not None else []
        client.sendmsg([tab.encode(), b'\n', command.encode()], rights)
        response = client.recv(128)
        if len(response) != struct.calcsize('i'):
            raise ValueError('la ventana rechazó la solicitud multimedia')
        return struct.unpack('i', response)[0]


class NativeVideo:
    def __init__(self, width, height):
        self.ring = FrameRing(width, height)
        self.slot = 0
        try:
            sequence = time.monotonic_ns()
            sys.stdout.write(f'\033]2;NIEVES_IAV_{os.getpid()}_{sequence}\007')
            sys.stdout.flush()
            if request(f'IAV_MARK {sequence}') != 1:
                raise ValueError('no se pudo anclar el video')
            rows = request(f'IAV_BEGIN {width} {height} {sequence}', self.ring.fd)
            if rows <= 0:
                raise ValueError('no se pudo crear el video')
            self.rows = rows
            sys.stdout.write('\n' * rows)
            sys.stdout.flush()
        except Exception:
            self.ring.close()
            raise

    def visible(self):
        response = request('IAV_VISIBLE')
        if response not in (1, 2):
            raise ValueError('la ventana perdió el video')
        return response == 1

    def frame(self, pixels):
        if not self.visible():
            return False
        self.ring.write(self.slot, pixels)
        response = request(f'IAV_FRAME {self.slot}')
        if response not in (1, 2):
            raise ValueError('la ventana rechazó el fotograma')
        self.slot = (self.slot + 1) % 3
        return response == 1

    def close(self):
        try:
            request('IAV_END')
        except (OSError, ValueError):
            pass
        self.ring.close()


class PreviewVideo(NativeVideo):
    def __init__(self, width, height, column, row, columns, rows):
        self.ring = FrameRing(width, height)
        self.slot = 0
        try:
            if request(f'IAV_PREVIEW_BEGIN {width} {height} {column} {row} {columns} {rows}', self.ring.fd) != 1:
                raise ValueError('no se pudo crear el video en Nex')
        except Exception:
            self.ring.close()
            raise