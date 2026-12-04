import array
import math
import sys
import time

import cairo
import gi

gi.require_version('Gst', '1.0')
gi.require_version('GstApp', '1.0')
gi.require_version('Gdk', '4.0')
from gi.repository import Gdk, GLib, Gst

from discover import MediaError


class Player:
    def __init__(self, info, width, height, *, start=0, volume=100, mute=False, loop=False,
                 no_video=False, audio_sink=None, audio_visual=False, audio_style='wave',
                 foreground='#83f28f', background='#101010'):
        self.pipeline = Gst.ElementFactory.make('playbin3')
        if not self.pipeline:
            raise MediaError('falta playbin3; instala los plugins base de GStreamer')
        self.loop = loop
        self.start_position = start
        self.paused = False
        self.appsink = None
        self.audio_frames = None
        self.samples = array.array('f')
        self.spectrum = []
        self.audio_style = audio_style if audio_style in ('wave', 'bars') else 'wave'
        self.foreground = self.parse_color(foreground, '#83f28f')
        self.background = self.parse_color(background, '#101010')
        self.pipeline.set_property('uri', GLib.filename_to_uri(info['path'], None))
        self.pipeline.set_property('volume', volume / 100)
        self.pipeline.set_property('mute', mute)
        if audio_visual and info['audio'] and not info['video']:
            self.width, self.height = max(1, min(width, 1024)), max(1, min(height, 600))
            spectrum = 'spectrum bands=48 interval=33333333 threshold=-80 post-messages=true ! ' if self.audio_style == 'bars' else ''
            sink = Gst.parse_bin_from_description(
                'audioconvert ! audioresample ! tee name=split '
                'split. ! queue max-size-buffers=0 max-size-bytes=0 max-size-time=1000000000 ! audioconvert ! audioresample ! '
                'audio/x-raw,format=F32LE,channels=1,rate=8000 ! ' + spectrum +
                'appsink name=audioframes sync=true max-buffers=1 drop=true', True)
            branch = Gst.ElementFactory.make('queue')
            output = audio_sink or Gst.ElementFactory.make('autoaudiosink')
            if not sink or not branch or not output:
                raise MediaError('faltan elementos de GStreamer para visualizar audio')
            sink.add(branch); sink.add(output)
            if not sink.get_by_name('split').link(branch) or not branch.link(output):
                raise MediaError('no se pudo conectar la salida de audio')
            self.audio_frames = sink.get_by_name('audioframes')
            self.pipeline.set_property('audio-sink', sink)
        elif audio_sink is not None:
            self.pipeline.set_property('audio-sink', audio_sink)
        if info['video'] and not no_video:
            source = info['video'][0]
            if not source['width'] or not source['height']:
                raise MediaError('el video no tiene dimensiones conocidas')
            scale = min(1, width / source['width'], height / source['height'])
            self.width = max(1, math.floor(source['width'] * scale))
            self.height = max(1, math.floor(source['height'] * scale))
            sink = Gst.parse_bin_from_description(
                f'videoconvert ! videoscale ! videorate drop-only=true max-rate=30 ! '
                f'video/x-raw,format=RGBA,width={self.width},height={self.height} ! '
                'appsink name=frames sync=true max-buffers=1 drop=true', True)
            self.appsink = sink.get_by_name('frames')
            self.pipeline.set_property('video-sink', sink)
        else:
            self.pipeline.set_property('flags', int(self.pipeline.get_property('flags')) & ~1)

    @staticmethod
    def parse_color(value, fallback):
        color = Gdk.RGBA()
        if not color.parse(value): color.parse(fallback)
        return color.red, color.green, color.blue

    @staticmethod
    def set_source(context, color):
        red, green, blue = color
        context.set_source_rgb(blue, green, red) if sys.byteorder == 'little' else context.set_source_rgb(red, green, blue)

    def audio_frame(self):
        sample = self.audio_frames.emit('try-pull-sample', 0)
        if sample:
            buffer = sample.get_buffer()
            self.samples = array.array('f')
            self.samples.frombytes(buffer.extract_dup(0, buffer.get_size()))
            if sys.byteorder != 'little': self.samples.byteswap()
        if not self.samples and not self.spectrum: return None
        pixels = bytearray(self.width * self.height * 4)
        surface = cairo.ImageSurface.create_for_data(pixels, cairo.FORMAT_ARGB32, self.width, self.height)
        context = cairo.Context(surface)
        self.set_source(context, self.background)
        context.paint()
        self.set_source(context, self.foreground)
        if self.audio_style == 'bars' and self.spectrum:
            count = len(self.spectrum)
            for index, value in enumerate(self.spectrum):
                level = max(0, min(1, (value + 80) / 80))
                context.rectangle(index * self.width / count, self.height * (1 - level),
                                  max(1, self.width / count - 2), self.height * level)
            context.fill()
        elif self.samples:
            context.set_line_width(max(1, self.height / 200))
            for column in range(self.width):
                index = min(len(self.samples) - 1, column * len(self.samples) // self.width)
                value = max(-1, min(1, self.samples[index]))
                point = self.height * (.5 - .45 * value)
                if column == 0: context.move_to(column, point)
                else: context.line_to(column, point)
            context.stroke()
        surface.flush()
        return bytes(pixels)

    def start(self, timeout=10):
        deadline = time.monotonic() + timeout
        if self.pipeline.set_state(Gst.State.PAUSED) == Gst.StateChangeReturn.FAILURE:
            raise MediaError('no se pudo abrir el archivo')
        status, _, _ = self.pipeline.get_state(max(0, int((deadline - time.monotonic()) * Gst.SECOND)))
        if status not in (Gst.StateChangeReturn.SUCCESS, Gst.StateChangeReturn.NO_PREROLL):
            message = self.pipeline.get_bus().pop_filtered(Gst.MessageType.ERROR)
            if message:
                error, _ = message.parse_error()
                raise MediaError(error.message)
            raise MediaError('no se pudo iniciar la reproducción')
        if self.start_position and not self.seek(self.start_position):
            raise MediaError('no se pudo buscar la posición inicial')
        if self.start_position:
            status, _, _ = self.pipeline.get_state(max(0, int((deadline - time.monotonic()) * Gst.SECOND)))
            if status != Gst.StateChangeReturn.SUCCESS:
                raise MediaError('no se pudo completar la búsqueda inicial')
        if self.pipeline.set_state(Gst.State.PLAYING) == Gst.StateChangeReturn.FAILURE:
            raise MediaError('no se pudo iniciar la reproducción')

    def seek(self, seconds):
        return self.pipeline.seek_simple(Gst.Format.TIME, Gst.SeekFlags.FLUSH | Gst.SeekFlags.ACCURATE,
                                         int(max(0, seconds) * Gst.SECOND))

    def position(self):
        success, position = self.pipeline.query_position(Gst.Format.TIME)
        return position / Gst.SECOND if success else None

    def toggle_pause(self):
        self.paused = not self.paused
        state = Gst.State.PAUSED if self.paused else Gst.State.PLAYING
        if self.pipeline.set_state(state) == Gst.StateChangeReturn.FAILURE:
            raise MediaError('no se pudo cambiar el estado de reproducción')

    def set_volume(self, value):
        self.pipeline.set_property('volume', max(0, min(100, value)) / 100)

    def toggle_mute(self):
        self.pipeline.set_property('mute', not self.pipeline.get_property('mute'))

    def frame(self):
        if self.audio_frames is not None:
            return self.audio_frame()
        if self.appsink is None:
            return None
        sample = self.appsink.emit('try-pull-sample', 0)
        if not sample:
            return None
        buffer = sample.get_buffer()
        pixels = buffer.extract_dup(0, buffer.get_size())
        if len(pixels) != self.width * self.height * 4:
            raise MediaError('formato de fotograma inesperado')
        return pixels

    def poll(self):
        bus = self.pipeline.get_bus()
        message = bus.pop_filtered(Gst.MessageType.ERROR | Gst.MessageType.EOS | Gst.MessageType.ELEMENT)
        while message and message.type == Gst.MessageType.ELEMENT:
            structure = message.get_structure()
            if structure and structure.get_name() == 'spectrum' and structure.has_field('magnitude'):
                success, values = structure.get_list('magnitude')
                if success: self.spectrum = [values.get_nth(index) for index in range(values.n_values)]
            message = bus.pop_filtered(Gst.MessageType.ERROR | Gst.MessageType.EOS | Gst.MessageType.ELEMENT)
        if not message: return 'playing'
        if message.type == Gst.MessageType.ERROR:
            error, _ = message.parse_error()
            raise MediaError(error.message)
        if self.loop:
            if not self.seek(0):
                raise MediaError('no se pudo reiniciar la reproducción')
            return 'playing'
        return 'finished'

    def close(self):
        self.pipeline.set_state(Gst.State.NULL)