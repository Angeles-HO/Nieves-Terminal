import importlib.util
import argparse
import array
import contextlib
import fcntl
import io
import json
import os
import pty
import queue
import select
import shutil
from pathlib import Path
import subprocess
import socket
import struct
import tempfile
import termios
import threading
import time
import unittest
from unittest.mock import patch


ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location('iav_discover', ROOT / 'modules/iav/discover.py')
discover = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(discover)
OPTIONS_SPEC = importlib.util.spec_from_file_location('iav_options', ROOT / 'modules/iav/options.py')
options = importlib.util.module_from_spec(OPTIONS_SPEC)
OPTIONS_SPEC.loader.exec_module(options)
sys_path = str(ROOT / 'modules/iav')
import sys
sys.path.insert(0, sys_path)
PLAYER_SPEC = importlib.util.spec_from_file_location('iav_player', ROOT / 'modules/iav/player.py')
player_module = importlib.util.module_from_spec(PLAYER_SPEC)
PLAYER_SPEC.loader.exec_module(player_module)
sys.path.remove(sys_path)
RING_SPEC = importlib.util.spec_from_file_location('iav_ring', ROOT / 'modules/iav/ring.py')
ring_module = importlib.util.module_from_spec(RING_SPEC)
RING_SPEC.loader.exec_module(ring_module)
CONTROLS_SPEC = importlib.util.spec_from_file_location('iav_controls', ROOT / 'modules/iav/controls.py')
controls_module = importlib.util.module_from_spec(CONTROLS_SPEC)
CONTROLS_SPEC.loader.exec_module(controls_module)


class OptionsTests(unittest.TestCase):
    def test_expands_home_directory_for_media_path(self):
        with patch.dict(os.environ, {'HOME': '/tmp/nieves-iav-home'}):
            self.assertEqual(options.parse_args(['~/sample.wav']).file,
                             '/tmp/nieves-iav-home/sample.wav')

    def test_timestamps(self):
        self.assertEqual(options.timestamp('90'), 90)
        self.assertEqual(options.timestamp('1:30'), 90)
        self.assertEqual(options.timestamp('1:02:03'), 3723)
        for value in ('-1', '1:60', '1:02:60', '1:2:3:4', 'nan'):
            with self.subTest(value=value), self.assertRaises(argparse.ArgumentTypeError):
                options.timestamp(value)

    def test_playback_options(self):
        parsed = options.parse_args(['-w', '320', '-H', '180', '--start', '1:30',
                                     '--volume', '80', '--mute', '--loop', '--no-video', 'media'])
        self.assertEqual((parsed.width, parsed.height, parsed.start, parsed.volume), (320, 180, 90, 80))
        self.assertTrue(parsed.mute and parsed.loop and parsed.no_video)

    def test_info_options(self):
        parsed = options.parse_args(['-i', 'media', '--json'])
        self.assertTrue(parsed.info and parsed.json)

    def test_rejects_reserved_and_invalid_options(self):
        for arguments in (['-l', 'media'], ['-v', 'media'], ['--json', 'media'],
                          ['--volume', '101', 'media'], ['--volume', 'nan', 'media'],
                          ['-H', '0', 'media'], ['-i', '--loop', 'media'],
                          ['-i', '--start', '0', 'media'], ['-i', '--volume', '100', 'media']):
            with self.subTest(arguments=arguments), contextlib.redirect_stderr(io.StringIO()), self.assertRaises(SystemExit) as error:
                options.parse_args(arguments)
            self.assertEqual(error.exception.code, 2)


class RingTests(unittest.TestCase):
    def test_three_frames_and_descriptor_transfer(self):
        ring = ring_module.FrameRing(4, 3)
        self.addCleanup(ring.close)
        for slot in range(3):
            ring.write(slot, bytes([slot + 1]) * ring.frame_size)
        left, right = socket.socketpair(socket.AF_UNIX, socket.SOCK_SEQPACKET)
        self.addCleanup(left.close)
        self.addCleanup(right.close)
        left.sendmsg([b'begin'], [(socket.SOL_SOCKET, socket.SCM_RIGHTS, array.array('i', [ring.fd]))])
        message, ancillary, _, _ = right.recvmsg(16, socket.CMSG_SPACE(array.array('i').itemsize))
        self.assertEqual(message, b'begin')
        received = array.array('i')
        received.frombytes(ancillary[0][2][:received.itemsize])
        self.addCleanup(os.close, received[0])
        for slot in range(3):
            self.assertEqual(os.pread(received[0], ring.frame_size, slot * ring.frame_size),
                             bytes([slot + 1]) * ring.frame_size)
        seals = fcntl.fcntl(received[0], fcntl.F_GET_SEALS)
        self.assertTrue(seals & fcntl.F_SEAL_SHRINK)
        self.assertTrue(seals & fcntl.F_SEAL_GROW)
        with self.assertRaises(OSError):
            os.ftruncate(received[0], 0)

    def test_rejects_bad_dimensions_and_frames(self):
        for width, height in ((0, 1), (2049, 1), (1, -1)):
            with self.assertRaises(ValueError):
                ring_module.FrameRing(width, height)
        ring = ring_module.FrameRing(2, 2)
        self.addCleanup(ring.close)
        with self.assertRaises(ValueError):
            ring.write(3, bytes(16))
        with self.assertRaises(ValueError):
            ring.write(0, bytes(15))


class ControlsTests(unittest.TestCase):
    def test_matching_neighbors_respects_order_and_type(self):
        kinds = {'a':'audio', 'b':'video', 'c':'audio', 'd':'video', 'e':'audio'}
        paths = ['a', 'b', 'c', 'd', 'e']
        self.assertEqual(controls_module.matching_neighbors(paths, 2, 'audio', kinds.get), (0, 4))
        self.assertEqual(controls_module.matching_neighbors(paths, 1, 'video', kinds.get), (None, 3))
        self.assertEqual(controls_module.matching_neighbors(paths, 2, 'audio', kinds.get, lambda: True), (None, None))

    def test_classic_bar_layout_and_hit_ranges(self):
        for width in (100, 54, 43, 31):
            text, spans, disabled = controls_module.classic_bar(width, 42, 151, 80, False)
            timeline, buttons = text.split('\n')
            with self.subTest(width=width):
                self.assertEqual(len(timeline), width)
                self.assertLessEqual(len(buttons), width)
                self.assertEqual(buttons[slice(*spans['pause'])], '❚❚')
                padding = min(5, max(0, (width - 31) // 2))
                self.assertTrue(timeline.startswith(' ' * padding + '⁰⁰:⁴² '))
                self.assertTrue(timeline.endswith(' ⁰²:³¹' + ' ' * padding))
                self.assertIn('●', timeline[slice(*spans['seek'])])
                self.assertIn('next', disabled)
                if width == 100:
                    self.assertEqual([name for name in spans if name != 'seek'][:6],
                                     ['back10', 'back5', 'pause', 'forward5', 'forward10', 'next'])
                    self.assertIn('«¹⁰  ‹⁵  ❚❚  ⁵›  ¹⁰»  ▶|', buttons)
                    self.assertEqual(spans['mute'][1], width - padding)
                if width == 31: self.assertNotIn('back10', spans)
        text, spans, disabled = controls_module.classic_bar(100, 0, 100, 80, True, nerd=True,
                                                           show_previous=True, has_previous=True, has_next=True)
        buttons = text.split('\n')[1]
        self.assertEqual(buttons[slice(*spans['pause'])], '\uf04b')
        self.assertEqual(buttons[slice(*spans['previous'])], '\uf048')
        self.assertLess(spans['back10'][0], spans['back5'][0])
        self.assertLess(spans['back5'][0], spans['pause'][0])
        self.assertLess(spans['pause'][0], spans['forward5'][0])
        self.assertLess(spans['forward5'][0], spans['forward10'][0])
        self.assertFalse(disabled)

    def test_fragmented_keys_and_mouse(self):
        decoder = controls_module.InputDecoder()
        self.assertEqual(decoder.feed(b'\x1b[1;'), [])
        self.assertEqual(decoder.feed(b'2D \x1b[C9'), ['shift-left', ' ', 'right', '9'])
        self.assertEqual(decoder.feed(b'\x1b[<0;10;'), [])
        self.assertEqual(decoder.feed(b'7M'), [('click', 10, 7)])
        self.assertEqual(decoder.feed(b'\x1b[<32;11;7M\x1b[<64;11;7M\x1b[<65;11;7M'),
                 [('drag', 11, 7), ('wheel-up', 11, 7), ('wheel-down', 11, 7)])
        self.assertEqual(decoder.feed(b'\x1b[<0;11;7m'), [('release', 11, 7)])
        self.assertEqual(decoder.feed(b'\x1b[22;'), [])
        self.assertEqual(decoder.feed(b'10R'), [('cursor', 10, 22)])
        self.assertEqual(decoder.feed(b'\x1b'), [])
        self.assertEqual(decoder.feed(b'', flush_escape=True), ['escape'])


class DiscoverTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temporary = tempfile.TemporaryDirectory(prefix='nieves-iav-test-')
        cls.root = Path(cls.temporary.name)
        cls.audio = cls.root / 'audio.data'
        cls.video = cls.root / 'video.data'
        for path, pipeline in (
            (cls.audio, ['audiotestsrc', 'num-buffers=20', '!',
                         'taginject', 'tags=title=(string)TestSong,artist=(string)TestArtist,album=(string)TestAlbum',
                         '!', 'vorbisenc', '!', 'oggmux']),
            (cls.video, ['videotestsrc', 'num-buffers=20', '!', 'video/x-raw,width=160,height=120,framerate=10/1',
                         '!', 'vp8enc', '!', 'webmmux']),
        ):
            subprocess.run(['gst-launch-1.0', '-q', *pipeline, '!', 'filesink', 'location=' + str(path)],
                           check=True, timeout=30)

    @classmethod
    def tearDownClass(cls):
        cls.temporary.cleanup()

    def test_audio_by_content(self):
        info = discover.discover(self.audio)
        self.assertEqual(info['version'], 1)
        self.assertGreater(info['duration'], 0)
        self.assertTrue(info['audio'])
        self.assertFalse(info['video'])
        self.assertGreater(info['audio'][0]['sample_rate'], 0)
        self.assertEqual(info['tags'].get('title'), 'TestSong')
        self.assertEqual(info['tags'].get('artist'), 'TestArtist')
        self.assertEqual(info['tags'].get('album'), 'TestAlbum')
        json.dumps(info)

    def test_video_by_content(self):
        info = discover.discover(self.video)
        self.assertFalse(info['audio'])
        self.assertEqual((info['video'][0]['width'], info['video'][0]['height']), (160, 120))
        self.assertEqual(info['video'][0]['fps'], {'numerator': 10, 'denominator': 1})

    def test_media_type_by_content(self):
        self.assertEqual(discover.media_type(self.audio), 'audio')
        self.assertEqual(discover.media_type(self.video), 'video')
        text = self.root / 'not-media.mp3'
        text.write_text('not audio')
        self.assertIsNone(discover.media_type(text))

    def test_embedded_player_frames_and_controls(self):
        environment = os.environ.copy()
        environment['NIEVES_IAV_TEST_SINK'] = 'fakesink'
        process = subprocess.Popen(['/usr/bin/python3', '-B', str(ROOT / 'modules/iav/iav.py'), '--embedded',
                        str(self.video), '80', '80'], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                   stderr=subprocess.PIPE, env=environment)
        self.addCleanup(lambda: process.kill() if process.poll() is None else None)
        events = queue.Queue()
        def read_events():
            for line in process.stdout:
                events.put(json.loads(line))
        threading.Thread(target=read_events, daemon=True).start()
        def receive(kind, condition=lambda event: True):
            deadline = time.monotonic() + 8
            while time.monotonic() < deadline:
                event = events.get(timeout=max(.01, deadline - time.monotonic()))
                if event['type'] == 'error': self.fail(event['message'])
                if event['type'] == kind and condition(event): return event
            self.fail('missing event: ' + kind)
        ready = receive('ready')
        self.assertEqual((ready['width'], ready['height']), (80, 60))
        self.assertTrue(receive('frame')['data'])
        process.stdin.write(b'pause\n'); process.stdin.flush()
        receive('status', lambda event: event['paused'])
        process.stdin.write(b'stop\n'); process.stdin.flush()
        self.assertEqual(process.wait(timeout=5), 0)
        process.stdin.close(); process.stdout.close(); process.stderr.close()

    def test_embedded_player_finishes_naturally(self):
        process = subprocess.Popen(['/usr/bin/python3', '-B', str(ROOT / 'modules/iav/iav.py'), '--embedded',
                                    str(self.video), '32', '32'], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                   stderr=subprocess.PIPE)
        self.addCleanup(lambda: process.kill() if process.poll() is None else None)
        events = queue.Queue()
        def read_events():
            for line in process.stdout: events.put(json.loads(line))
        thread = threading.Thread(target=read_events, daemon=True)
        thread.start()
        kinds = []
        deadline = time.monotonic() + 8
        while 'end' not in kinds and time.monotonic() < deadline:
            event = events.get(timeout=max(.01, deadline - time.monotonic()))
            if event['type'] == 'error': self.fail(event['message'])
            kinds.append(event['type'])
        self.assertIn('frame', kinds)
        self.assertIn('end', kinds)
        self.assertEqual(process.wait(timeout=5), 0)
        thread.join(timeout=1)
        process.stdin.close(); process.stdout.close(); process.stderr.close()

    def test_info_json_in_separate_process(self):
        result = subprocess.run(['/usr/bin/python3', '-B', str(ROOT / 'modules/iav/info.py'),
                                 str(self.audio), '--json'], capture_output=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr.decode(errors='replace'))
        info = json.loads(result.stdout)
        self.assertEqual(info['version'], 1)
        self.assertEqual(info['tags'].get('title'), 'TestSong')
        self.assertTrue(info['audio'])

    def test_info_file_error(self):
        result = subprocess.run(['/usr/bin/python3', '-B', str(ROOT / 'modules/iav/info.py'),
                                 str(self.root / 'missing')], capture_output=True, timeout=10)
        self.assertEqual(result.returncode, 1)
        self.assertTrue(result.stderr.startswith(b'iav: '))

    def test_info_with_no_plugins(self):
        environment = os.environ.copy()
        environment.update(GST_PLUGIN_SYSTEM_PATH_1_0='', GST_PLUGIN_PATH_1_0='',
                           GST_REGISTRY=str(self.root / 'empty-registry.bin'))
        result = subprocess.run(['/usr/bin/python3', '-B', str(ROOT / 'modules/iav/info.py'),
                                 str(self.audio)], capture_output=True, timeout=10, env=environment)
        self.assertEqual(result.returncode, 1)
        self.assertIn(b'plugin', result.stderr.lower())

    def test_damaged_media_fails_in_separate_process(self):
        path = self.root / 'damaged.webm'
        path.write_bytes(b'\x1a\x45\xdf\xa3' + os.urandom(128))
        result = subprocess.run(['/usr/bin/python3', '-B', str(ROOT / 'modules/iav/info.py'),
                                 str(path), '--json'], capture_output=True, timeout=10)
        self.assertEqual(result.returncode, 1)
        self.assertFalse(result.stdout)

    def test_video_poster_in_separate_process(self):
        result = subprocess.run(['/usr/bin/python3', '-B', str(ROOT / 'modules/iav/poster.py'),
                                 str(self.video), '80', '80'], capture_output=True, timeout=3)
        self.assertEqual(result.returncode, 0, result.stderr.decode(errors='replace'))
        self.assertTrue(result.stdout.startswith(b'\x89PNG\r\n\x1a\n'))
        self.assertEqual(int.from_bytes(result.stdout[16:20], 'big'), 80)
        self.assertEqual(int.from_bytes(result.stdout[20:24], 'big'), 60)

    def test_video_poster_never_upscales(self):
        result = subprocess.run(['/usr/bin/python3', '-B', str(ROOT / 'modules/iav/poster.py'),
                                 str(self.video), '640', '480'], capture_output=True, timeout=3)
        self.assertEqual(result.returncode, 0, result.stderr.decode(errors='replace'))
        self.assertEqual(int.from_bytes(result.stdout[16:20], 'big'), 160)
        self.assertEqual(int.from_bytes(result.stdout[20:24], 'big'), 120)

    def test_video_player_with_silent_sink(self):
        info = discover.discover(self.video)
        player = player_module.Player(info, 80, 80)
        try:
            player.start()
            deadline = time.monotonic() + 3
            pixels = None
            while time.monotonic() < deadline and pixels is None:
                pixels = player.frame()
                time.sleep(.01)
            self.assertIsNotNone(pixels)
            self.assertEqual(len(pixels), 80 * 60 * 4)
            player.toggle_pause()
            self.assertTrue(player.paused)
            self.assertTrue(player.seek(.5))
            player.set_volume(70)
            self.assertAlmostEqual(player.pipeline.get_property('volume'), .7)
            player.toggle_mute()
            self.assertTrue(player.pipeline.get_property('mute'))
            player.toggle_pause()
            self.assertFalse(player.paused)
        finally:
            player.close()

    def test_audio_visual_wave_and_bars(self):
        info = discover.discover(self.audio)
        for style in ('wave', 'bars'):
            with self.subTest(style=style):
                sink = player_module.Gst.ElementFactory.make('fakesink')
                sink.set_property('sync', True)
                player = player_module.Player(info, 120, 60, audio_sink=sink, audio_visual=True,
                                              audio_style=style, foreground='#ff0000', background='#000000')
                try:
                    player.start()
                    pixels = None
                    deadline = time.monotonic() + 3
                    while time.monotonic() < deadline:
                        player.poll()
                        pixels = player.frame()
                        if pixels and (style != 'bars' or player.spectrum): break
                        time.sleep(.01)
                    self.assertIsNotNone(pixels)
                    self.assertEqual(len(pixels), 120 * 60 * 4)
                    self.assertTrue(any(pixels[index] > 40 and pixels[index + 1:index + 3] == b'\x00\x00'
                                        for index in range(0, len(pixels), 4)))
                    if style == 'bars': self.assertTrue(player.spectrum)
                finally:
                    player.close()

    def test_audio_completion_and_loop(self):
        info = discover.discover(self.audio)
        for loop in (False, True):
            with self.subTest(loop=loop):
                sink = discover.Gst.ElementFactory.make('fakesink')
                sink.set_property('sync', True)
                player = player_module.Player(info, 80, 80, start=.1, loop=loop, audio_sink=sink)
                try:
                    player.start()
                    self.assertGreaterEqual(player.position(), .09)
                    deadline = time.monotonic() + 1.5
                    state = 'playing'
                    with patch.object(player, 'seek', wraps=player.seek) as seek:
                        while time.monotonic() < deadline and state == 'playing':
                            state = player.poll()
                            time.sleep(.01)
                        if loop:
                            seek.assert_called_with(0)
                    self.assertEqual(state, 'playing' if loop else 'finished')
                finally:
                    player.close()

    def test_no_video_disables_frames(self):
        info = discover.discover(self.video)
        player = player_module.Player(info, 80, 80, no_video=True)
        try:
            self.assertIsNone(player.frame())
            self.assertFalse(int(player.pipeline.get_property('flags')) & 1)
        finally:
            player.close()

    def test_interactive_audio_and_terminal_restoration(self):
        master, slave = pty.openpty()
        self.addCleanup(os.close, master)
        self.addCleanup(os.close, slave)
        fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack('HHHH', 24, 80, 0, 0))
        original = termios.tcgetattr(slave)
        environment = os.environ.copy()
        environment['NIEVES_IAV_TEST_SINK'] = 'fakesink'
        environment.pop('NIEVES_APP_SOCKET', None)
        environment.pop('NIEVES_TAB_ID', None)
        process = subprocess.Popen(['/usr/bin/python3', '-B', str(ROOT / 'modules/iav/iav.py'),
                                    '--loop', '--volume', '80', str(self.audio)],
                                   stdin=slave, stdout=slave, stderr=slave, env=environment)
        self.addCleanup(lambda: process.kill() if process.poll() is None else None)
        output = b''
        deadline = time.monotonic() + 8
        while 'vol ⁸⁰'.encode() not in output and time.monotonic() < deadline:
            if select.select([master], [], [], .1)[0]:
                output += os.read(master, 8192)
        self.assertIn('vol ⁸⁰'.encode(), output)
        self.assertIn(b'\x1b[?1002h', output)
        _, spans, _ = controls_module.classic_bar(79, 0, 1, 80, False)
        mute_column = spans['mute'][0] + 1
        os.write(master, f'\x1b[22;10R\x1b[<0;{mute_column};22M'.encode())
        deadline = time.monotonic() + 5
        while 'mudo ⁸⁰'.encode() not in output and time.monotonic() < deadline:
            if select.select([master], [], [], .1)[0]:
                output += os.read(master, 8192)
        self.assertIn('mudo ⁸⁰'.encode(), output)
        os.write(master, b'm')
        os.write(master, b'\x1b[22;10R\x1b[<65;10;22M')
        deadline = time.monotonic() + 5
        while 'vol ⁷⁵'.encode() not in output and time.monotonic() < deadline:
            if select.select([master], [], [], .1)[0]:
                output += os.read(master, 8192)
        self.assertIn('vol ⁷⁵'.encode(), output)
        os.write(master, b'f')
        deadline = time.monotonic() + 5
        while b'pantalla completa no disponible' not in output and time.monotonic() < deadline:
            if select.select([master], [], [], .1)[0]:
                output += os.read(master, 8192)
        self.assertIn(b'pantalla completa no disponible', output)
        os.write(master, b' m\x1b[Cq')
        self.assertEqual(process.wait(timeout=5), 0)
        self.assertEqual(termios.tcgetattr(slave), original)

    def test_interactive_next_previous_uses_natural_order_and_type(self):
        folder = self.root / 'playlist'
        folder.mkdir()
        for name in ('song1.data', 'song2.data', 'song10.data'):
            shutil.copyfile(self.audio, folder / name)
        shutil.copyfile(self.video, folder / 'song3.data')
        master, slave = pty.openpty()
        self.addCleanup(os.close, master)
        self.addCleanup(os.close, slave)
        fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack('HHHH', 24, 80, 0, 0))
        environment = os.environ.copy()
        environment.update(NIEVES_IAV_TEST_SINK='fakesink', XDG_CONFIG_HOME=str(self.root / 'config'))
        environment.pop('NIEVES_APP_SOCKET', None)
        environment.pop('NIEVES_TAB_ID', None)
        process = subprocess.Popen(['/usr/bin/python3', '-B', str(ROOT / 'modules/iav/iav.py'),
                                    '--loop', str(folder / 'song1.data')], stdin=slave, stdout=slave,
                                   stderr=slave, env=environment)
        self.addCleanup(lambda: process.kill() if process.poll() is None else None)
        def wait_for(needle):
            output = b''
            deadline = time.monotonic() + 10
            while needle not in output and time.monotonic() < deadline:
                if select.select([master], [], [], .1)[0]: output += os.read(master, 16384)
            self.assertIn(needle, output)
        wait_for('vol ¹⁰⁰'.encode())
        os.write(master, b'n')
        wait_for(b'song1.data')
        wait_for('vol ¹⁰⁰'.encode())
        os.write(master, b'n')
        wait_for(b'song2.data')
        wait_for('vol ¹⁰⁰'.encode())
        os.write(master, b'N')
        wait_for(b'song10.data')
        wait_for('vol ¹⁰⁰'.encode())
        os.write(master, b'q')
        self.assertEqual(process.wait(timeout=5), 0)

    def test_interactive_autoplay_setting(self):
        folder = self.root / 'autoplay'
        folder.mkdir()
        for name in ('song1.data', 'song2.data'):
            shutil.copyfile(self.audio, folder / name)
        config = self.root / 'autoplay-config/nieves-terminal'
        config.mkdir(parents=True)
        for enabled in (False, True):
            with self.subTest(enabled=enabled):
                (config / 'nieves.conf').write_text(f'iav_autoplay_next={str(enabled).lower()}\n')
                master, slave = pty.openpty()
                try:
                    fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack('HHHH', 24, 80, 0, 0))
                    environment = os.environ.copy()
                    environment.update(NIEVES_IAV_TEST_SINK='fakesink', XDG_CONFIG_HOME=str(config.parent))
                    environment.pop('NIEVES_APP_SOCKET', None)
                    environment.pop('NIEVES_TAB_ID', None)
                    process = subprocess.Popen(['/usr/bin/python3', '-B', str(ROOT / 'modules/iav/iav.py'),
                                                str(folder / 'song1.data')], stdin=slave, stdout=slave,
                                               stderr=slave, env=environment)
                    try:
                        output = b''
                        deadline = time.monotonic() + 10
                        while process.poll() is None and time.monotonic() < deadline:
                            if select.select([master], [], [], .1)[0]: output += os.read(master, 16384)
                        self.assertEqual(process.wait(timeout=2), 0)
                        while select.select([master], [], [], 0)[0]: output += os.read(master, 16384)
                        self.assertIn(b'song1.data', output)
                        self.assertEqual(b'song2.data' in output, enabled)
                    finally:
                        if process.poll() is None: process.kill(); process.wait()
                finally:
                    os.close(master); os.close(slave)

    def test_interactive_video_outside_nieves(self):
        master, slave = pty.openpty()
        self.addCleanup(os.close, master)
        self.addCleanup(os.close, slave)
        fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack('HHHH', 24, 80, 0, 0))
        environment = os.environ.copy()
        environment.pop('NIEVES_APP_SOCKET', None)
        environment.pop('NIEVES_TAB_ID', None)
        process = subprocess.Popen(['/usr/bin/python3', '-B', str(ROOT / 'modules/iav/iav.py'),
                                    '--loop', str(self.video)], stdin=slave, stdout=slave, stderr=slave, env=environment)
        self.addCleanup(lambda: process.kill() if process.poll() is None else None)
        output = b''
        deadline = time.monotonic() + 8
        while '▀'.encode() not in output and time.monotonic() < deadline:
            if select.select([master], [], [], .1)[0]:
                output += os.read(master, 16384)
        self.assertIn('▀'.encode(), output)
        os.write(master, b'\x1b[22;10R\x1b[<0;2;21M')
        deadline = time.monotonic() + 5
        while '▶'.encode() not in output and time.monotonic() < deadline:
            if select.select([master], [], [], .1)[0]:
                output += os.read(master, 16384)
        self.assertIn('▶'.encode(), output)
        os.write(master, b'q')
        deadline = time.monotonic() + 5
        while process.poll() is None and time.monotonic() < deadline:
            if select.select([master], [], [], .1)[0]:
                os.read(master, 16384)
        self.assertEqual(process.wait(timeout=5), 0)

    def test_sigterm_restores_terminal(self):
        master, slave = pty.openpty()
        self.addCleanup(os.close, master)
        self.addCleanup(os.close, slave)
        fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack('HHHH', 24, 80, 0, 0))
        original = termios.tcgetattr(slave)
        environment = os.environ.copy()
        environment['NIEVES_IAV_TEST_SINK'] = 'fakesink'
        environment.pop('NIEVES_APP_SOCKET', None)
        environment.pop('NIEVES_TAB_ID', None)
        process = subprocess.Popen(['/usr/bin/python3', '-B', str(ROOT / 'modules/iav/iav.py'),
                                    '--loop', str(self.audio)], stdin=slave, stdout=slave, stderr=slave, env=environment)
        self.addCleanup(lambda: process.kill() if process.poll() is None else None)
        output = b''
        deadline = time.monotonic() + 8
        while 'vol ¹⁰⁰'.encode() not in output and time.monotonic() < deadline:
            if select.select([master], [], [], .1)[0]:
                output += os.read(master, 8192)
        self.assertIn('vol ¹⁰⁰'.encode(), output)
        process.terminate()
        self.assertEqual(process.wait(timeout=5), 130)
        self.assertEqual(termios.tcgetattr(slave), original)

    def test_iav_info_json(self):
        result = subprocess.run(['/usr/bin/python3', '-B', str(ROOT / 'modules/iav/iav.py'),
                                 '-i', str(self.video), '--json'], capture_output=True, timeout=10)
        self.assertEqual(result.returncode, 0, result.stderr.decode(errors='replace'))
        self.assertEqual(json.loads(result.stdout)['video'][0]['width'], 160)

    def test_internal_poster_option(self):
        result = subprocess.run(['/usr/bin/python3', '-B', str(ROOT / 'modules/iav/iav.py'),
                                 '--poster', str(self.video), '80', '80'], capture_output=True, timeout=5)
        self.assertEqual(result.returncode, 0, result.stderr.decode(errors='replace'))
        self.assertTrue(result.stdout.startswith(b'\x89PNG\r\n\x1a\n'))

    def test_internal_shell_info_json(self):
        command = f'iav -i "{self.video}" --json\n'
        result = subprocess.run([str(ROOT / 'build/nieves-shell')], input=command,
                                text=True, capture_output=True, timeout=10, cwd=self.root)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(json.loads(result.stdout)['video'][0]['width'], 160)

    def test_audio_does_not_produce_video_poster(self):
        result = subprocess.run(['/usr/bin/python3', '-B', str(ROOT / 'modules/iav/poster.py'),
                                 str(self.audio), '80', '80'], capture_output=True, timeout=3)
        self.assertEqual(result.returncode, 1)
        self.assertFalse(result.stdout)

    def test_not_media(self):
        path = self.root / 'not-media.webm'
        path.write_text('not a media file')
        with self.assertRaisesRegex(discover.MediaError, r'no es un archivo de audio o video \(tipo: text/plain\)'):
            discover.discover(path)
