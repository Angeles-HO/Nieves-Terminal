import fcntl
import os


class FrameRing:
    def __init__(self, width, height):
        if not 1 <= width <= 2048 or not 1 <= height <= 2048:
            raise ValueError('dimensiones de fotograma fuera de rango')
        self.width = width
        self.height = height
        self.frame_size = width * height * 4
        self.fd = os.memfd_create('nieves-iav', os.MFD_CLOEXEC | os.MFD_ALLOW_SEALING)
        try:
            os.ftruncate(self.fd, self.frame_size * 3)
            fcntl.fcntl(self.fd, fcntl.F_ADD_SEALS,
                        fcntl.F_SEAL_GROW | fcntl.F_SEAL_SHRINK | fcntl.F_SEAL_SEAL)
        except Exception:
            os.close(self.fd)
            raise

    def write(self, slot, pixels):
        if slot not in range(3) or len(pixels) != self.frame_size:
            raise ValueError('fotograma no válido')
        offset = slot * self.frame_size
        view = memoryview(pixels)
        while view:
            written = os.pwrite(self.fd, view, offset)
            if written <= 0:
                raise OSError('no se pudo escribir el fotograma')
            view = view[written:]
            offset += written

    def close(self):
        if self.fd >= 0:
            os.close(self.fd)
            self.fd = -1