import os
from pathlib import Path

import gi

gi.require_version('Gst', '1.0')
gi.require_version('GstPbutils', '1.0')
gi.require_version('GstBase', '1.0')
from gi.repository import Gio, GLib, Gst, GstBase, GstPbutils


Gst.init(None)


class MediaError(Exception):
    pass


def media_type(path, timeout=1):
    try:
        with Path(path).open('rb') as source:
            data = source.read(4096)
        content_type, uncertain = Gio.content_type_guess(None, data)
        mime = Gio.content_type_get_mime_type(content_type) or ''
        if uncertain or mime == 'application/octet-stream':
            caps, probability = GstBase.type_find_helper_for_data(None, data)
            if caps and not caps.is_any() and caps.get_size() and probability >= Gst.TypeFindProbability.POSSIBLE:
                mime = caps.get_structure(0).get_name()
        if not (mime.startswith(('audio/', 'video/')) or mime in ('application/ogg', 'application/x-matroska')):
            return None
        info = discover(path, timeout=timeout)
        return 'video' if info['video'] else 'audio' if info['audio'] else None
    except (OSError, ValueError, MediaError, GLib.Error):
        return None


def _tags(tag_lists):
    result = {}
    for tags in tag_lists:
        if not tags:
            continue
        for name in ('title', 'artist', 'album', 'date', 'datetime'):
            key = 'year' if name in ('date', 'datetime') else name
            if key in result:
                continue
            value = tags.get_value_index(name, 0) if tags.get_tag_size(name) else None
            if value is not None:
                result[key] = value.get_year() if key == 'year' else str(value)
    return result


def discover(path, timeout=10):
    path = Path(path).resolve(strict=True)
    if not Gst.ElementFactory.find('uridecodebin'):
        raise MediaError('faltan plugins de GStreamer; instala gstreamer1.0-plugins-base')
    try:
        info = GstPbutils.Discoverer.new(timeout * Gst.SECOND).discover_uri(path.as_uri())
    except GLib.Error as error:
        try:
            with path.open('rb') as source:
                content_type, _ = Gio.content_type_guess(None, source.read(4096))
            mime = Gio.content_type_get_mime_type(content_type)
            if mime and mime.startswith('text/'):
                raise MediaError('no es un archivo de audio o video (tipo: ' + mime + ')') from error
        except OSError:
            pass
        raise MediaError(error.message) from error
    result = info.get_result()
    if result == GstPbutils.DiscovererResult.MISSING_PLUGINS:
        details = ' '.join(info.get_missing_elements_installer_details() or [])
        if 'video/x-h264' in details:
            raise MediaError('falta un decodificador de H.264; instala gstreamer1.0-libav')
        raise MediaError('faltan plugins de GStreamer: ' + details)
    if result != GstPbutils.DiscovererResult.OK:
        raise MediaError('no se pudo inspeccionar el archivo: ' + result.value_nick)
    audio = info.get_audio_streams()
    video = [stream for stream in info.get_video_streams() if not stream.is_image()]
    if not audio and not video:
        raise MediaError('no es un archivo de audio o video')
    root = info.get_stream_info()
    caps = root.get_caps() if root else None
    duration = info.get_duration()
    return {
        'version': 1,
        'path': os.fspath(path),
        'duration': None if duration == Gst.CLOCK_TIME_NONE else duration / Gst.SECOND,
        'container': GstPbutils.pb_utils_get_codec_description(caps) if caps else None,
        'audio': [
            {'codec': GstPbutils.pb_utils_get_codec_description(stream.get_caps()),
             'bitrate': stream.get_bitrate(), 'channels': stream.get_channels(),
             'sample_rate': stream.get_sample_rate()}
            for stream in audio
        ],
        'video': [
            {'codec': GstPbutils.pb_utils_get_codec_description(stream.get_caps()),
             'bitrate': stream.get_bitrate(), 'width': stream.get_width(),
             'height': stream.get_height(),
             'fps': {'numerator': stream.get_framerate_num(), 'denominator': stream.get_framerate_denom()}}
            for stream in video
        ],
        'tags': _tags([root.get_tags() if root else None, *(stream.get_tags() for stream in audio + video)]),
    }