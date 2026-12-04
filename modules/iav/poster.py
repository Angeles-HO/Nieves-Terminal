import math
import resource
import signal
import sys

soft_limit, hard_limit = resource.getrlimit(resource.RLIMIT_AS)
limit = min(value for value in (2 * 1024**3, soft_limit, hard_limit) if value != resource.RLIM_INFINITY)
resource.setrlimit(resource.RLIMIT_AS, (limit, hard_limit))
signal.signal(signal.SIGALRM, signal.SIG_DFL)
signal.alarm(3)

import gi

gi.require_version('Gst', '1.0')
gi.require_version('GstApp', '1.0')
gi.require_version('GdkPixbuf', '2.0')
from gi.repository import GdkPixbuf, GLib, Gst

from discover import discover


def poster(path, maximum_width, maximum_height):
    info = discover(path, timeout=3)
    if not info['video']:
        raise ValueError('el archivo no contiene video')
    source = info['video'][0]
    if not source['width'] or not source['height']:
        raise ValueError('el video no tiene dimensiones conocidas')
    scale = min(1, maximum_width / source['width'], maximum_height / source['height'])
    width = max(1, math.floor(source['width'] * scale))
    height = max(1, math.floor(source['height'] * scale))
    playbin = Gst.ElementFactory.make('playbin3')
    sink = Gst.parse_bin_from_description(
        f'videoconvert ! videoscale ! video/x-raw,format=RGBA,width={width},height={height} '
        '! appsink name=poster_sink sync=false max-buffers=1 drop=true', True)
    audio_sink = Gst.ElementFactory.make('fakesink')
    if not playbin or not sink or not audio_sink:
        raise ValueError('faltan elementos de GStreamer para generar la vista previa')
    playbin.set_property('uri', GLib.filename_to_uri(info['path'], None))
    playbin.set_property('video-sink', sink)
    playbin.set_property('audio-sink', audio_sink)
    appsink = sink.get_by_name('poster_sink')
    try:
        playbin.set_state(Gst.State.PAUSED)
        status, _, _ = playbin.get_state(3 * Gst.SECOND)
        if status != Gst.StateChangeReturn.SUCCESS:
            raise ValueError('no se pudo abrir el video')
        if info['duration'] and not playbin.seek_simple(
                Gst.Format.TIME, Gst.SeekFlags.FLUSH | Gst.SeekFlags.ACCURATE,
                int(info['duration'] * Gst.SECOND * .1)):
            raise ValueError('no se pudo buscar el fotograma')
        sample = appsink.emit('try-pull-preroll', 3 * Gst.SECOND)
        if not sample:
            raise ValueError('no se pudo obtener el fotograma')
        buffer = sample.get_buffer()
        pixels = buffer.extract_dup(0, buffer.get_size())
        if len(pixels) != width * height * 4:
            raise ValueError('formato de fotograma inesperado')
        image = GdkPixbuf.Pixbuf.new_from_bytes(GLib.Bytes.new(pixels), GdkPixbuf.Colorspace.RGB,
                                                True, 8, width, height, width * 4)
        success, encoded = image.save_to_bufferv('png', [], [])
        if not success:
            raise ValueError('no se pudo codificar el fotograma')
        return encoded
    finally:
        playbin.set_state(Gst.State.NULL)


def main():
    try:
        if len(sys.argv) != 4:
            raise ValueError('uso: poster ARCHIVO ANCHO ALTO')
        width, height = int(sys.argv[2]), int(sys.argv[3])
        if not 1 <= width <= 2048 or not 1 <= height <= 2048:
            raise ValueError('dimensiones fuera de rango')
        sys.stdout.buffer.write(poster(sys.argv[1], width, height))
    except Exception as error:
        print('iav: ' + str(error), file=sys.stderr)
        return 1
    return 0


if __name__ == '__main__':
    sys.exit(main())