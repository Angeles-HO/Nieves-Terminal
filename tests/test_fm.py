import errno
import base64
import fcntl
import curses
import configparser
import os
import pty
import runpy
import select
import shlex
import shutil
import signal
import struct
import subprocess
import tempfile
import termios
import threading
import time
import unittest
import sys
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
FM = ROOT / 'modules/fm/fm'
sys.path.insert(0,str(FM.parent))
from model import LIMIT, entry, extension, load_rules, natural, read_preview, safe, sort_entries


class NexTests(unittest.TestCase):
    def test_icon_font_download_verification(self):
        import hashlib
        import io
        from unittest.mock import patch
        from icon_font import download_verified
        data = b'verified font'
        with patch('icon_font.urlopen', return_value=io.BytesIO(data)):
            self.assertEqual(download_verified('https://example.test/font', hashlib.sha256(data).hexdigest()), data)
        with patch('icon_font.urlopen', return_value=io.BytesIO(data)):
            with self.assertRaises(ValueError):
                download_verified('https://example.test/font', '0' * 64)
        with patch('icon_font.urlopen', side_effect=OSError('network error')):
            with self.assertRaises(OSError):
                download_verified('https://example.test/font', '0' * 64)

    def test_icon_font_install_and_remove(self):
        import hashlib
        from unittest.mock import patch
        import icon_font
        font_data, license_data = b'font data', b'license data'
        with patch.dict(os.environ, {'XDG_DATA_HOME':str(self.home / 'data')}), \
             patch.object(icon_font, 'FONT_SHA256', hashlib.sha256(font_data).hexdigest()), \
             patch.object(icon_font, 'LICENSE_SHA256', hashlib.sha256(license_data).hexdigest()), \
             patch.object(icon_font, 'download_verified', side_effect=[license_data, font_data]):
            icon_font.install()
            self.assertTrue(icon_font.installed())
            icon_font.remove()
            self.assertFalse(icon_font.installed())

    def test_icon_font_install_failure_does_not_write(self):
        from unittest.mock import patch
        import icon_font
        with patch.dict(os.environ, {'XDG_DATA_HOME':str(self.home / 'data')}), \
             patch.object(icon_font, 'download_verified', side_effect=[b'license', ValueError('hash')]):
            with self.assertRaises(ValueError):
                icon_font.install()
            self.assertFalse(icon_font.data_dir().exists())

    def test_icon_font_modified_files_are_not_replaced_or_partially_removed(self):
        import hashlib
        from unittest.mock import patch
        import icon_font
        font_data = b'font data'
        with patch.dict(os.environ, {'XDG_DATA_HOME':str(self.home / 'data')}), \
             patch.object(icon_font, 'FONT_SHA256', hashlib.sha256(font_data).hexdigest()), \
             patch.object(icon_font, 'download_verified') as download:
            directory = icon_font.data_dir()
            directory.mkdir(parents=True)
            font, license_file = directory / icon_font.FONT_NAME, directory / icon_font.LICENSE_NAME
            font.write_bytes(b'modified')
            with self.assertRaises(FileExistsError): icon_font.install()
            download.assert_not_called()
            self.assertFalse(license_file.exists())
            font.write_bytes(font_data)
            license_file.write_bytes(b'modified')
            with self.assertRaises(ValueError): icon_font.remove()
            self.assertEqual(font.read_bytes(), font_data)
            self.assertEqual(license_file.read_bytes(), b'modified')

    def test_icon_font_existing_nerd_takes_priority(self):
        from unittest.mock import patch
        import icon_font
        prepare = runpy.run_path(str(FM))['prepare_optional_font']
        with patch.dict(os.environ, {'NIEVES_NERD_ICONS':'1', 'NIEVES_AWESOME_ICONS':'1'}), \
             patch.object(icon_font, 'installed') as installed, \
             patch.dict(prepare.__globals__, {'request':lambda command: self.fail('unexpected load')}):
            prepare(True)
            installed.assert_not_called()
            self.assertNotIn('NIEVES_AWESOME_ICONS', os.environ)

    def test_icon_font_prompt_decline_once(self):
        from unittest.mock import patch
        import icon_font
        prepare = runpy.run_path(str(FM))['prepare_optional_font']
        with patch.dict(os.environ, {'XDG_STATE_HOME':str(self.home / 'state'),
                                     'NIEVES_NERD_ICONS':'', 'NIEVES_AWESOME_ICONS':''}), \
             patch.object(icon_font, 'installed', return_value=False), \
             patch.object(icon_font, 'install') as install, \
             patch('builtins.input', return_value='n') as answer:
            prepare(True)
            prepare(True)
            self.assertEqual(answer.call_count, 1)
            install.assert_not_called()
            self.assertTrue(icon_font.state_file().is_file())
            self.assertEqual(icon_font.state_file().read_text(), 'declined\n')
            self.assertNotIn('NIEVES_AWESOME_ICONS', os.environ)

    def test_icon_font_prompt_accept_and_failure(self):
        import io
        from unittest.mock import patch
        import icon_font
        prepare = runpy.run_path(str(FM))['prepare_optional_font']
        with patch.dict(os.environ, {'XDG_STATE_HOME':str(self.home / 'state'),
                                     'NIEVES_NERD_ICONS':'', 'NIEVES_AWESOME_ICONS':''}), \
             patch.object(icon_font, 'installed', return_value=False), \
             patch.object(icon_font, 'install', side_effect=OSError('network')) as install, \
             patch('builtins.input', return_value='s'), patch('sys.stderr', new_callable=io.StringIO):
            prepare(True)
            prepare(True)
            install.assert_called_once()
            self.assertEqual(icon_font.state_file().read_text(), 'accepted\n')
            self.assertNotIn('NIEVES_AWESOME_ICONS', os.environ)

    def test_icon_font_prompt_accept_and_activate(self):
        from unittest.mock import patch
        import icon_font
        prepare = runpy.run_path(str(FM))['prepare_optional_font']
        with patch.dict(os.environ, {'XDG_STATE_HOME':str(self.home / 'state'),
                                     'NIEVES_NERD_ICONS':'', 'NIEVES_AWESOME_ICONS':''}), \
             patch.object(icon_font, 'installed', side_effect=[False, True]), \
             patch.object(icon_font, 'install') as install, \
             patch.dict(prepare.__globals__, {'request':lambda command: None}), \
             patch('builtins.input', return_value='s'):
            prepare(True)
            install.assert_called_once()
            self.assertEqual(icon_font.state_file().read_text(), 'accepted\n')
            self.assertEqual(os.environ.get('NIEVES_AWESOME_ICONS'), '1')

    def test_icon_font_noninteractive_no_prompt(self):
        from unittest.mock import patch
        import icon_font
        prepare = runpy.run_path(str(FM))['prepare_optional_font']
        with patch.dict(os.environ, {'XDG_STATE_HOME':str(self.home / 'state'),
                                     'NIEVES_NERD_ICONS':'', 'NIEVES_AWESOME_ICONS':''}), \
             patch.object(icon_font, 'installed', return_value=False), \
             patch('builtins.input') as answer:
            prepare(False)
            answer.assert_not_called()
            self.assertFalse(icon_font.state_file().exists())

    def test_icon_font_load_failure_keeps_fallback(self):
        from unittest.mock import patch
        import icon_font
        prepare = runpy.run_path(str(FM))['prepare_optional_font']
        with patch.dict(os.environ, {'NIEVES_NERD_ICONS':'', 'NIEVES_AWESOME_ICONS':'1'}), \
             patch.object(icon_font, 'installed', return_value=True), \
             patch.dict(prepare.__globals__, {'request':lambda command: (_ for _ in ()).throw(OSError('socket'))}):
            prepare(True)
            self.assertNotIn('NIEVES_AWESOME_ICONS', os.environ)

    def test_quick_console_panel_navigation_and_reopen(self):
        from types import SimpleNamespace
        browser_type = runpy.run_path(str(FM))['Browser']
        browser = browser_type(self.folder, SimpleNamespace(hidden=False, no_preview=False, pick=False), {}, False)
        browser.loading = False
        browser.wanted = None
        browser.palette = {}
        browser.large = False
        browser.height = 20
        browser.preview_width = 40

        class Screen:
            def __init__(self): self.writes = []; self.cursor = None
            def getmaxyx(self): return (24, 128)
            def erase(self): self.writes.clear()
            def addstr(self, row, col, text, attr): self.writes.append((row, col, text, attr))
            def move(self, row, col): self.cursor = (row, col)
            def refresh(self): pass

        browser.screen = Screen()
        browser.handle('\x18')
        self.addCleanup(lambda: browser.console.close() if browser.console else None)
        self.assertEqual(browser.console.path, self.folder)
        self.assertEqual(browser.focus, 'console')
        browser.draw()
        self.assertTrue(any('Consola' in text for _, _, text, _ in browser.screen.writes))
        self.assertTrue(any(hit[3] == 'console' for hit in browser.hits))
        self.assertLess(browser.list_height, browser.height)
        self.assertIsNotNone(browser.screen.cursor)
        browser.console.append('line-one\nline-two\nline-three\nline-four\nline-five\nline-six\n')
        browser.draw()
        self.assertTrue(any('line-six' in text for _, _, text, _ in browser.screen.writes))
        browser.handle(curses.KEY_PPAGE)
        browser.draw()
        self.assertTrue(any('line-one' in text for _, _, text, _ in browser.screen.writes))
        browser.handle(curses.KEY_NPAGE)
        browser.handle('\t')
        self.assertEqual(browser.focus, 'list')
        new_path = self.folder / 'nested'
        new_path.mkdir()
        browser.load(new_path)
        deadline = time.monotonic() + 5
        while (browser.path != new_path or browser.loading) and time.monotonic() < deadline:
            browser.tick()
            threading.Event().wait(.01)
        self.assertEqual(browser.path, new_path)
        self.assertEqual(browser.console.path, self.folder)
        browser.handle('\t')
        for key in 'pwd': browser.handle(key)
        browser.handle('\n')
        deadline = time.monotonic() + 5
        while browser.console.process is not None and time.monotonic() < deadline:
            threading.Event().wait(.01)
        self.assertIn(str(self.folder), browser.console.snapshot())
        browser.handle('\x18')
        self.assertIsNone(browser.console)
        browser.handle('\x18')
        self.assertEqual(browser.console.path, new_path)
        browser.handle('\x18')
        if browser.monitor: browser.monitor.cancel()
        browser.reading.set(); browser.scanning.set()

    def test_quick_console_command_and_fixed_directory(self):
        console_type = runpy.run_path(str(FM))['QuickConsole']
        console = console_type(self.folder)
        self.addCleanup(console.close)
        console.command = 'pwd; printf "hello\\n"; printf "problem\\n" >&2; exit 7'
        self.assertTrue(console.execute())
        deadline = time.monotonic() + 5
        while console.process is not None and time.monotonic() < deadline:
            threading.Event().wait(.01)
        self.assertIsNone(console.process)
        self.assertIn(str(self.folder), console.snapshot())
        self.assertIn('hello\nproblem\n', console.snapshot())
        self.assertIn('[exit 7]', console.snapshot())

    def test_quick_console_closes_running_command(self):
        console_type = runpy.run_path(str(FM))['QuickConsole']
        console = console_type(self.folder)
        self.addCleanup(console.close)
        console.command = 'sleep 30'
        self.assertTrue(console.execute())
        process = console.process
        console.close()
        self.assertIsNotNone(process.poll())

    def test_packaged_icon_font_coverage(self):
        if not shutil.which('fc-query') or not shutil.which('fc-match'):
            self.skipTest('fontconfig no está instalado')
        rules = configparser.ConfigParser(interpolation=None)
        rules.read(ROOT / 'share/nieves-terminal/fm/icons.ini', encoding='utf-8')
        dejavu = subprocess.check_output(['fc-match', '-f', '%{family}\n%{file}', 'DejaVu Sans Mono'], text=True).splitlines()
        self.assertIn('DejaVu Sans Mono', dejavu[0])
        fonts = {'nerd': ROOT / 'share/nieves-terminal/fonts/SymbolsNerdFontMono-Regular.ttf',
                 'unicode': Path(dejavu[1])}
        for section, font in fonts.items():
            if not font.is_file():
                with self.subTest(section=section):
                    self.skipTest('la fuente opcional no está incluida en el árbol')
                continue
            ranges = subprocess.check_output(['fc-query', '--format=%{charset}', str(font)], text=True).split()
            spans = [tuple(int(point, 16) for point in (item.split('-') if '-' in item else (item, item)))
                     for item in ranges]
            for name, value in rules.items(section):
                for char in value:
                    with self.subTest(section=section, name=name, character=char):
                        code = ord(char)
                        self.assertTrue(any(start <= code <= end for start, end in spans), f'U+{code:04X}')
                        if section == 'nerd': self.assertFalse(0xF500 <= code <= 0xFD46, f'U+{code:04X}')

    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.home = Path(self.temp.name)
        self.folder = self.home/'project'
        self.folder.mkdir()
        (self.folder/'file10.txt').write_text('ten')
        (self.folder/'file2.txt').write_text('two')

    def test_media_preview_uses_content_without_playback(self):
        from desktop import preview
        from unittest.mock import patch
        path = self.folder/'video.txt'
        subprocess.run(['gst-launch-1.0', '-q', 'videotestsrc', 'num-buffers=20', '!',
                        'video/x-raw,width=160,height=120,framerate=10/1', '!', 'vp8enc',
                        '!', 'webmmux', '!', 'filesink', 'location=' + str(path)], check=True, timeout=30)
        with patch.dict(os.environ, {'NIEVES_APP_SOCKET':'/fake', 'NIEVES_TAB_ID':'a'*36}):
            result = preview(entry(path, load_rules()), load_rules(), threading.Event(), 30, 10)
        self.assertIsInstance(result, dict)
        self.assertTrue(result['media']['video'])
        self.assertIsNotNone(result['picture'])
        self.assertTrue(any('VP8' in line for line in result['lines']))
        with patch.dict(os.environ, {'NIEVES_APP_SOCKET':'', 'NIEVES_TAB_ID':''}):
            result = preview(entry(path, load_rules()), load_rules(), threading.Event(), 30, 10)
        self.assertIsNone(result['picture'])
        self.assertTrue(any(set('░▒▓█').intersection(line) for line in result['lines']))

    def test_media_preview_process_cancels(self):
        from desktop import media_process
        token = threading.Event()
        timer = threading.Timer(.1, token.set)
        timer.start()
        self.addCleanup(timer.cancel)
        started = time.monotonic()
        with self.assertRaisesRegex(ValueError, 'cancelada'):
            media_process(['-c', 'import time; time.sleep(20)'], token, 3)
        self.assertLess(time.monotonic() - started, 2)

    def test_mp4_iso4_preview_detected_by_content(self):
        from desktop import preview
        from unittest.mock import patch
        for element in ('x264enc', 'h264parse', 'mp4mux', 'avdec_h264'):
            result = subprocess.run(['gst-inspect-1.0', element], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
            if result.returncode:
                self.skipTest('el fixture MP4 requiere ' + element)
        path = self.folder/'video.txt'
        subprocess.run(['gst-launch-1.0', '-q', 'videotestsrc', 'num-buffers=20', '!',
                        'video/x-raw,width=160,height=120,framerate=10/1', '!', 'x264enc',
                        'tune=zerolatency', '!', 'h264parse', '!', 'mp4mux', '!', 'filesink',
                        'location=' + str(path)], check=True, timeout=30)
        with path.open('r+b') as stream:
            original = stream.read(32)
            self.assertEqual(original[4:8], b'ftyp')
            stream.seek(0)
            stream.write(original[:8] + b'iso4' + original[12:16] + b'iso4isomobs1iso2')
        with patch.dict(os.environ, {'NIEVES_APP_SOCKET':'/fake', 'NIEVES_TAB_ID':'a'*36}):
            result = preview(entry(path, load_rules()), load_rules(), threading.Event(), 30, 10)
        self.assertIsInstance(result, dict, result)
        self.assertTrue(result['media']['video'])
        self.assertIsNotNone(result['picture'])

    def test_video_preview_playback_controls_and_selection(self):
        from desktop import preview
        from types import SimpleNamespace
        from unittest.mock import patch
        video = self.folder/'video.data'
        subprocess.run(['gst-launch-1.0', '-q', 'videotestsrc', 'num-buffers=120', '!',
                        'video/x-raw,width=160,height=120,framerate=10/1', '!', 'vp8enc',
                        '!', 'webmmux', '!', 'filesink', 'location=' + str(video)], check=True, timeout=30)
        browser_type = runpy.run_path(str(FM))['Browser']
        browser = browser_type(self.folder, SimpleNamespace(hidden=False, no_preview=False, pick=False),
                               {'nex_sort':'name', 'nex_key_release_ms':'650'}, False)
        self.addCleanup(browser.stop_media)
        browser.loading = False
        browser.wanted = None
        browser.entries = [entry(video, browser.rules), entry(self.folder/'file2.txt', browser.rules)]
        browser.refresh('video.data')
        browser.palette = {}
        class Screen:
            def getmaxyx(self): return (24, 128)
            def erase(self): pass
            def addstr(self, *args): pass
            def refresh(self): pass
        browser.screen = Screen()
        browser.draw()
        with patch.dict(os.environ, {'NIEVES_APP_SOCKET':'', 'NIEVES_TAB_ID':'', 'NIEVES_IAV_TEST_SINK':'fakesink'}):
            result = preview(browser.item, browser.rules, threading.Event(), browser.preview_width, browser.height)
            browser.pending_preview = None
            browser.events.put((browser.reading, 'preview', result))
            browser.tick()
            self.assertIsNone(browser.media_process)
            browser.focus = 'preview'
            browser.handle(' ')
            process = browser.media_process
            self.assertIsNotNone(process)
            deadline = time.monotonic() + 8
            while not browser.media_frame and time.monotonic() < deadline:
                browser.tick()
                threading.Event().wait(.02)
            self.assertTrue(browser.media_frame)
            browser.handle(' ')
            deadline = time.monotonic() + 5
            while not getattr(browser, 'media_paused', False) and time.monotonic() < deadline:
                browser.tick()
                threading.Event().wait(.02)
            self.assertTrue(browser.media_paused)
            browser.handle(curses.KEY_HOME)
            browser.handle('l')
            deadline = time.monotonic() + 5
            while browser.media_position < 9 and time.monotonic() < deadline:
                browser.tick()
                threading.Event().wait(.02)
            self.assertGreaterEqual(browser.media_position, 9)
            browser.handle('j')
            deadline = time.monotonic() + 5
            while browser.media_position > 2 and time.monotonic() < deadline:
                browser.tick()
                threading.Event().wait(.02)
            self.assertLess(browser.media_position, 2)
            browser.handle('k')
            deadline = time.monotonic() + 5
            while browser.media_paused and time.monotonic() < deadline:
                browser.tick()
                threading.Event().wait(.02)
            self.assertFalse(browser.media_paused)
            browser.handle('k')
            status_row = 1 + browser.height
            bar_start = browser.preview_start + 1 + browser.media_spans['seek'][0]
            with patch('curses.getmouse', return_value=(0, bar_start + browser.media_bar_size * 3 // 4,
                                                       status_row - 1, 0, curses.BUTTON1_PRESSED)):
                browser.handle(curses.KEY_MOUSE)
            deadline = time.monotonic() + 5
            while browser.media_position < 7 and time.monotonic() < deadline:
                browser.tick()
                threading.Event().wait(.02)
            self.assertGreaterEqual(browser.media_position, 7)
            with patch('curses.getmouse', return_value=(0, browser.preview_start + 2, status_row - 2,
                                                       0, curses.BUTTON1_PRESSED)):
                browser.handle(curses.KEY_MOUSE)
            deadline = time.monotonic() + 5
            while browser.media_paused and time.monotonic() < deadline:
                browser.tick()
                threading.Event().wait(.02)
            self.assertFalse(browser.media_paused)
            browser.handle('q')
            self.assertEqual(browser.focus, 'list')
            self.assertFalse(browser.done)
            self.assertIsNone(browser.media_process)
            self.assertIsNotNone(process.poll())
            browser.pending_preview = None
            browser.events.put((browser.reading, 'preview', result))
            browser.tick()
            browser.focus = 'preview'
            browser.handle(' ')
            process = browser.media_process
            browser.focus = 'list'
            browser.move(-1)
            self.assertNotEqual(browser.item.path, video)
            self.assertIsNone(browser.media_process)
            self.assertIsNotNone(process.poll())

    def test_media_neighbors_follow_visible_order_and_autoplay(self):
        from desktop import preview
        from types import SimpleNamespace
        from unittest.mock import patch
        first = self.folder/'clip1.webm'
        subprocess.run(['gst-launch-1.0', '-q', 'videotestsrc', 'num-buffers=120', '!',
                        'video/x-raw,width=80,height=60,framerate=10/1', '!', 'vp8enc',
                        '!', 'webmmux', '!', 'filesink', 'location=' + str(first)], check=True, timeout=30)
        for name in ('clip3.webm', 'clip10.webm', '.clip0.webm', 'other.webm'):
            shutil.copyfile(first, self.folder/name)
        audio = self.folder/'clip2.ogg'
        subprocess.run(['gst-launch-1.0', '-q', 'audiotestsrc', 'num-buffers=20', '!', 'vorbisenc',
                        '!', 'oggmux', '!', 'filesink', 'location=' + str(audio)], check=True, timeout=30)
        browser_type = runpy.run_path(str(FM))['Browser']
        browser = browser_type(self.folder, SimpleNamespace(hidden=False, no_preview=False, pick=False),
                               {'nex_sort':'name', 'iav_autoplay_next':'true', 'iav_show_previous':'true'}, False)
        self.addCleanup(browser.stop_media)
        browser.loading = False
        browser.entries = [entry(path, browser.rules) for path in self.folder.iterdir()]
        browser.query = 'clip'
        browser.refresh(first.name)
        browser.palette = {}
        class Screen:
            def getmaxyx(self): return (24, 128)
            def erase(self): pass
            def addstr(self, *args): pass
            def refresh(self): pass
        browser.screen = Screen()
        browser.draw()
        def wait_until(predicate):
            deadline = time.monotonic() + 12
            while not predicate() and time.monotonic() < deadline:
                browser.tick()
                threading.Event().wait(.02)
            self.assertTrue(predicate())
        with patch.dict(os.environ, {'NIEVES_APP_SOCKET':'', 'NIEVES_TAB_ID':'', 'NIEVES_IAV_TEST_SINK':'fakesink'}):
            result = preview(browser.item, browser.rules, threading.Event(), browser.preview_width, browser.height)
            browser.pending_preview = None
            browser.events.put((browser.reading, 'preview', result))
            browser.tick()
            browser.focus = 'preview'
            browser.start_media()
            wait_until(lambda: browser.media_neighbors is not None)
            self.assertEqual(browser.visible[browser.media_neighbors[1]].name, 'clip3.webm')
            self.assertIsNone(browser.media_neighbors[0])
            browser.handle('n')
            wait_until(lambda: browser.item.name == 'clip3.webm' and browser.media_process is not None)
            wait_until(lambda: browser.media_neighbors is not None)
            self.assertEqual(browser.visible[browser.media_neighbors[0]].name, 'clip1.webm')
            browser.media_event({'type':'end'})
            wait_until(lambda: browser.item.name == 'clip10.webm' and browser.media_process is not None)
            wait_until(lambda: browser.media_neighbors is not None)
            self.assertIsNone(browser.media_neighbors[1])
            browser.handle('n')
            self.assertEqual(browser.item.name, 'clip10.webm')
            browser.handle('N')
            wait_until(lambda: browser.item.name == 'clip3.webm' and browser.media_process is not None)

    def test_classic_media_buttons_and_drag(self):
        from types import SimpleNamespace
        from unittest.mock import Mock, patch
        browser_type = runpy.run_path(str(FM))['Browser']
        browser = browser_type(self.folder, SimpleNamespace(hidden=False, no_preview=False, pick=False),
                               {'iav_show_previous':'true'}, False)
        browser.media = {'duration':120, 'video':[{}]}
        browser.media_process = Mock()
        browser.media_process.poll.return_value = None
        browser.media_neighbors = (0, 1)
        browser.media_lines = []
        browser.preview_width = 100
        browser.preview_start = 10
        browser.height = 20
        browser.focus = 'preview'
        browser.screen = Mock()
        browser.screen.getmaxyx.return_value = (23, 120)
        browser.media_event({'type':'status', 'position':10, 'paused':False, 'volume':80, 'muted':False, 'loop':False})
        row = 1 + browser.height
        self.assertEqual(len(browser.lines), browser.height)
        self.assertTrue(browser.lines[-2].startswith('     ⁰⁰:¹⁰ '))
        self.assertTrue(browser.lines[-2].endswith(' ⁰²:⁰⁰     '))
        self.assertIn('❚❚', browser.lines[-1])
        with patch.object(browser, 'media_command', return_value=True) as command, \
             patch.object(browser, 'navigate_media') as navigate:
            for name, expected in (('pause', 'pause'), ('back5', 'left'), ('forward5', 'right'),
                                   ('back10', 'back10'), ('forward10', 'forward10'), ('mute', 'mute')):
                col = browser.preview_start + 1 + browser.media_spans[name][0]
                with patch('curses.getmouse', return_value=(0, col, row, 0, curses.BUTTON1_CLICKED)):
                    browser.handle(curses.KEY_MOUSE)
                command.assert_called_with(expected)
            for name, direction in (('previous', -1), ('next', 1)):
                col = browser.preview_start + 1 + browser.media_spans[name][0]
                with patch('curses.getmouse', return_value=(0, col, row, 0, curses.BUTTON1_CLICKED)):
                    browser.handle(curses.KEY_MOUSE)
                navigate.assert_called_with(direction)
            low, high = browser.media_spans['seek']
            col = browser.preview_start + 1 + low
            command.reset_mock()
            with patch('curses.getmouse', return_value=(0, col, row, 0, curses.BUTTON1_CLICKED)):
                browser.handle(curses.KEY_MOUSE)
            command.assert_not_called()
            with patch('curses.getmouse', return_value=(0, col, row - 1, 0, curses.BUTTON1_PRESSED)):
                browser.handle(curses.KEY_MOUSE)
            command.assert_called_with('seek 0.0')
            with patch('curses.getmouse', return_value=(0, col + high - low + 10, row, 0, curses.REPORT_MOUSE_POSITION)):
                browser.handle(curses.KEY_MOUSE)
            command.assert_called_with('seek 1')
            with patch('curses.getmouse', return_value=(0, col, row, 0, curses.BUTTON1_RELEASED)):
                browser.handle(curses.KEY_MOUSE)
            self.assertFalse(browser.media_dragging)
            with patch('curses.getmouse', return_value=(0, col, row, 0, curses.BUTTON4_PRESSED)):
                browser.handle(curses.KEY_MOUSE)
            command.assert_called_with('up')

    def test_audio_preview_playback_volume_and_mute(self):
        from desktop import preview
        from types import SimpleNamespace
        from unittest.mock import patch
        audio = self.folder/'audio.data'
        subprocess.run(['gst-launch-1.0', '-q', 'audiotestsrc', 'num-buffers=400', '!', 'vorbisenc',
                        '!', 'oggmux', '!', 'filesink', 'location=' + str(audio)], check=True, timeout=30)
        browser_type = runpy.run_path(str(FM))['Browser']
        browser = browser_type(self.folder, SimpleNamespace(hidden=False, no_preview=False, pick=False),
                               {'nex_sort':'name', 'nex_key_release_ms':'650'}, False)
        self.addCleanup(browser.stop_media)
        browser.loading = False
        browser.wanted = None
        browser.entries = [entry(audio, browser.rules)]
        browser.refresh('audio.data')
        browser.palette = {}
        class Screen:
            def getmaxyx(self): return (24, 128)
            def erase(self): pass
            def addstr(self, *args): pass
            def refresh(self): pass
        browser.screen = Screen()
        browser.draw()
        with patch.dict(os.environ, {'NIEVES_APP_SOCKET':'', 'NIEVES_TAB_ID':'', 'NIEVES_IAV_TEST_SINK':'fakesink'}):
            result = preview(browser.item, browser.rules, threading.Event(), browser.preview_width, browser.height)
            self.assertTrue(result['media']['audio'])
            self.assertFalse(result['media']['video'])
            browser.pending_preview = None
            browser.events.put((browser.reading, 'preview', result))
            browser.tick()
            self.assertIsNone(browser.media_process)
            browser.focus = 'preview'
            browser.handle(' ')
            process = browser.media_process
            deadline = time.monotonic() + 8
            while not hasattr(browser, 'media_paused') and time.monotonic() < deadline:
                browser.tick()
                threading.Event().wait(.02)
            self.assertTrue(hasattr(browser, 'media_paused'))
            browser.handle(curses.KEY_DOWN)
            browser.handle('m')
            deadline = time.monotonic() + 5
            while 'mudo ⁹⁵ %' not in browser.media_status and time.monotonic() < deadline:
                browser.tick()
                threading.Event().wait(.02)
            self.assertIn('mudo ⁹⁵ %', browser.media_status)
            browser.handle('\x1b')
            self.assertIsNotNone(process.poll())
            browser.pending_preview = None
            browser.events.put((browser.reading, 'preview', result))
            browser.tick()
            browser.focus = 'preview'
            browser.handle(' ')
            process = browser.media_process
            browser.load(self.folder)
            self.assertIsNone(browser.media_process)
            self.assertIsNotNone(process.poll())

    def test_sort_groups_extensions_and_links(self):
        rules = load_rules()
        for name in ('dir', '.hidden-dir'):
            (self.folder/name).mkdir()
        for name in ('File2.C', '.gitignore', 'bundle.tar.gz', 'Makefile'):
            (self.folder/name).write_text('abcd')
        (self.folder/'linkdir').symlink_to('dir')
        (self.folder/'link.c').symlink_to('File2.C')
        (self.folder/'broken').symlink_to('missing')
        items = [entry(path, rules) for path in self.folder.iterdir()]
        items.append(entry(self.folder.parent, rules, True))
        ordered = sort_entries(items, 'name')
        self.assertEqual([item.name for item in ordered],
                         ['..', 'dir', 'linkdir', '.hidden-dir', 'broken', 'bundle.tar.gz', 'File2.C', 'file2.txt', 'file10.txt', 'link.c', 'Makefile', '.gitignore'])
        link = next(item for item in items if item.name == 'link.c')
        self.assertEqual(link.info.st_size, 4)
        self.assertEqual(extension('bundle.TAR.GZ'), 'tar.gz')
        self.assertEqual(extension('.gitignore'), '')
        files = [item.name for item in sort_entries(items, 'extension') if not item.directory and not item.name.startswith('.')]
        self.assertEqual(files, ['File2.C', 'link.c', 'bundle.tar.gz', 'file2.txt', 'file10.txt', 'broken', 'Makefile'])
        counts = {self.folder/'dir': 7, self.folder/'linkdir': 1}
        self.assertEqual([item.name for item in sort_entries(items, 'size', True, counts) if item.directory and item.kind != 'parent'],
                         ['dir', 'linkdir', '.hidden-dir'])
        (self.folder/'file2.C').write_text('abcd')
        tie = [entry(self.folder/name, rules) for name in ('File2.C', 'file2.C')]
        self.assertEqual([item.name for item in sort_entries(tie, 'name', True)], ['File2.C', 'file2.C'])
        self.assertEqual([item.name for item in sort_entries(tie, 'size', True)], ['File2.C', 'file2.C'])

    def test_sort_filter_shortcuts_and_applications(self):
        from types import SimpleNamespace
        from unittest.mock import Mock, patch
        browser_type = runpy.run_path(str(FM))['Browser']
        browser = browser_type(self.folder, SimpleNamespace(hidden=False, no_preview=False, pick=False),
                               {'nex_sort':'name', 'nex_key_release_ms':'650'}, False)
        browser.loading = False
        browser.wanted = None
        browser.entries = [entry(self.folder.parent, browser.rules, True)] + [entry(path, browser.rules) for path in self.folder.iterdir()]
        browser.refresh()
        browser.palette = {}

        class Screen:
            def __init__(self): self.width = 128; self.writes = []
            def getmaxyx(self): return (24, self.width)
            def erase(self): self.writes.clear()
            def addstr(self, row, col, text, attr): self.writes.append((row, col, text, attr))
            def refresh(self): pass

        browser.screen = Screen()
        browser.draw()
        footer = [hit[4] for hit in browser.hits if hit[3] == 'shortcut']
        self.assertEqual(footer, ['o', 'e', 'a', '/', 's', '.', 'i', '?'])
        browser.screen.width = 40
        browser.draw()
        self.assertEqual([hit[4] for hit in browser.hits if hit[3] == 'shortcut'], ['o', 'e', '?'])
        browser.screen.width = 128
        browser.handle('/')
        for char in 'FiLE2': browser.handle(char)
        self.assertEqual([item.name for item in browser.visible], ['file2.txt'])
        browser.handle('\n')
        browser.draw()
        self.assertEqual(browser.query, 'FiLE2')
        self.assertTrue(any('filtro: FiLE2' in text for _, _, text, _ in browser.screen.writes))
        browser.handle('/')
        self.assertEqual(browser.query, 'FiLE2')
        browser.handle('\x1b')
        self.assertEqual(browser.query, '')
        browser.handle('/')
        for char in 'nomatch': browser.handle(char)
        browser.draw()
        self.assertTrue(any('sin coincidencias para "nomatch"' in text for _, _, text, _ in browser.screen.writes))
        browser.handle('\x1b')
        browser.handle('s'); browser.handle('e')
        self.assertEqual(browser.sort, 'extension')
        self.assertTrue(any(index is None and '.txt (2)' in label for index, label in browser.list_rows))
        self.assertEqual(len(browser.row_indexes), len(browser.visible))
        browser.handle('s')
        browser.screen.width = 40; browser.draw()
        self.assertTrue(any(text == 'e extensión' and attr & curses.A_REVERSE for _, _, text, attr in browser.screen.writes))
        browser.handle(curses.KEY_LEFT)
        self.assertEqual(browser.sort_start, 5)
        browser.handle('\x1b')
        browser.screen.width = 128
        browser.config['nex_sort_headers'] = 'false'; browser.build_list_rows()
        self.assertFalse(any(index is None for index, _ in browser.list_rows))
        browser.draw()
        hit = next(hit for hit in browser.hits if hit[3] == 'shortcut' and hit[4] == '.')
        with patch('curses.getmouse', return_value=(0, hit[1], hit[0], 0, curses.BUTTON1_CLICKED)):
            browser.handle(curses.KEY_MOUSE)
        self.assertTrue(browser.hidden)
        browser.index = next(index for index, item in enumerate(browser.visible) if item.name == 'file2.txt')
        first, second = Mock(), Mock()
        first.get_display_name.return_value = 'Editor'
        first.equal.return_value = True
        second.get_display_name.return_value = 'Otro'
        second.equal.return_value = False
        globals_ = browser_type.open_with.__globals__
        with patch.dict(globals_, {'applications':Mock(return_value=([first, second], first)), 'launch_application':Mock() } ):
            browser.handle('a'); browser.draw()
            self.assertTrue(any('Editor (predeterminada)' in text for _, _, text, _ in browser.screen.writes))
            browser.handle('2')
            globals_['launch_application'].assert_called_once_with(second, self.folder/'file2.txt')
            browser.handle('a'); browser.draw()
            hit = next(hit for hit in browser.hits if hit[3] == 'application' and hit[4] == 0)
            with patch('curses.getmouse', return_value=(0, hit[1], hit[0], 0, curses.BUTTON1_CLICKED)):
                browser.handle(curses.KEY_MOUSE)
            self.assertEqual(globals_['launch_application'].call_count, 2)
        with patch.dict(globals_, {'applications':Mock(return_value=([], None))}):
            browser.handle('a')
            self.assertIn('Sin aplicaciones', browser.message)
        many = [Mock() for _ in range(10)]
        with patch.dict(globals_, {'applications':Mock(return_value=(many, None)), 'launch_application':Mock()}):
            browser.handle('a')
            browser.handle('1'); browser.handle('0')
            globals_['launch_application'].assert_called_once_with(many[9], self.folder/'file2.txt')
        browser.draw()
        hit = next(hit for hit in browser.hits if hit[3] == 'entry' and hit[4][0] == browser.index)
        with patch.dict(globals_, {'actions':Mock()}), patch('curses.getmouse', return_value=(0, hit[1], hit[0], 0, curses.BUTTON1_CLICKED | curses.BUTTON_CTRL)):
            browser.handle(curses.KEY_MOUSE)
            globals_['actions'].assert_called_once_with(browser, 'o')
        browser.index = next(index for index, item in enumerate(browser.visible) if item.kind == 'parent')
        browser.handle('a')
        self.assertEqual(browser.message, 'es una carpeta')

    def test_entry_mouse_identity_and_double_click(self):
        from types import SimpleNamespace
        from unittest.mock import Mock, patch
        browser_type = runpy.run_path(str(FM))['Browser']
        names = ['long-' + 'x'*100 + '.txt', 'name with spaces.txt', 'semi;quote".txt', os.fsdecode(b'invalid-\xff.txt')]
        for name in names: (self.folder/name).write_text('test')
        for index in range(25): (self.folder/f'extra-{index:02}.txt').write_text('test')
        browser = browser_type(self.folder, SimpleNamespace(hidden=False, no_preview=True, pick=False), {}, False)
        browser.loading = False
        browser.entries = [entry(self.folder.parent, browser.rules, True)] + [entry(path, browser.rules) for path in self.folder.iterdir()]
        browser.refresh()
        browser.palette = {}
        browser.screen = Mock()
        browser.screen.getmaxyx.return_value = (18, 80)
        globals_ = browser_type.handle.__globals__
        opened = []

        def click(hit, flags=curses.BUTTON1_CLICKED):
            with patch('curses.getmouse', return_value=(0, hit[1] + 1, hit[0], 0, flags)):
                browser.handle(curses.KEY_MOUSE)

        with patch.dict(globals_, {'actions':lambda target, action: opened.append((target.item.path, action))}):
            for name in names:
                browser.index = next(index for index, item in enumerate(browser.visible) if item.name == name)
                browser.draw()
                hit = next(hit for hit in browser.hits if hit[3] == 'entry' and hit[4][1].name == name)
                click(hit, curses.BUTTON1_CLICKED | curses.BUTTON_CTRL)
                self.assertEqual(opened[-1], (self.folder/name, 'o'))
            self.assertGreater(browser.offset, 0)
            browser.draw()
            hit = next(hit for hit in browser.hits if hit[3] == 'entry' and hit[4][1].name == names[-1])
            with patch.object(browser, 'activate') as activate:
                click(hit)
                activate.assert_not_called()
                click(hit)
                activate.assert_called_once()
                click(hit)
                activate.assert_called_once()
                click(hit)
                self.assertEqual(activate.call_count, 2)
                click(hit)
                browser.build_list_rows()
                browser.draw()
                hit = next(hit for hit in browser.hits if hit[3] == 'entry' and hit[4][1].name == names[-1])
                click(hit)
                self.assertEqual(activate.call_count, 2)
                browser.offset += 1
                click(hit)
                self.assertEqual(activate.call_count, 2)
                click(hit, curses.BUTTON1_RELEASED)
                self.assertEqual(activate.call_count, 2)
                browser.last_click = None
                with patch.object(globals_['time'], 'monotonic', side_effect=[10.0, 10.0, 11.0, 11.0, 11.0, 11.0]):
                    click(hit)
                    click(hit)
                self.assertEqual(activate.call_count, 2)

        folder = self.folder/'click-folder'
        folder.mkdir()
        browser.entries.append(entry(folder, browser.rules))
        browser.refresh()
        for name in ('click-folder', '..'):
            browser.index = next(index for index, item in enumerate(browser.visible) if item.name == name)
            browser.draw()
            hit = next(hit for hit in browser.hits if hit[3] == 'entry' and hit[4][1].name == name)
            with patch.object(browser, 'load') as load:
                click(hit)
                load.assert_not_called()
                click(hit)
                self.assertEqual(load.call_count, 1)
                self.assertEqual(load.call_args.args[0], folder if name == 'click-folder' else self.folder.parent)
            browser.last_click = None

        browser.sort = 'extension'
        browser.build_list_rows()
        browser.index = 0
        browser.offset = 0
        browser.draw()
        separator = next(row for row, (index, _) in enumerate(browser.list_rows[:browser.height], 2) if index is None)
        selected = browser.index
        with patch('curses.getmouse', return_value=(0, 22, separator, 0, curses.BUTTON1_CLICKED)):
            browser.handle(curses.KEY_MOUSE)
        self.assertEqual(browser.index, selected)

        browser.links = [('destino', self.folder, 'Accesos')]
        browser.draw()
        link = next(hit for hit in browser.hits if hit[3] == 'link')
        with patch.object(browser, 'load') as load:
            click(link)
            load.assert_called_once_with(self.folder)

    def test_folder_link_navigation_and_counts(self):
        from types import SimpleNamespace
        browser_type = runpy.run_path(str(FM))['Browser']
        folder = self.folder/'target'
        folder.mkdir()
        (folder/'child').touch()
        link = self.folder/'alias'
        link.symlink_to(folder, target_is_directory=True)
        browser = browser_type(self.folder, SimpleNamespace(hidden=False, no_preview=False, pick=False),
                               {'nex_sort':'size', 'nex_key_release_ms':'650'}, False)
        browser.load(self.folder)
        deadline = time.monotonic() + 5
        while time.monotonic() < deadline:
            browser.tick()
            if not browser.loading and browser.counts.get(link) == '1': break
            threading.Event().wait(.01)
        self.assertEqual(browser.counts.get(link), '1')
        browser.index = next(index for index, item in enumerate(browser.visible) if item.name == 'alias')
        browser.query = 'alias'
        browser.activate()
        while time.monotonic() < deadline:
            browser.tick()
            if browser.path == link and not browser.loading: break
            threading.Event().wait(.01)
        self.assertEqual(browser.path, link)
        self.assertEqual(browser.query, '')
        self.assertEqual(browser.sort, 'size')
        browser.handle(curses.KEY_LEFT)
        while time.monotonic() < deadline:
            browser.tick()
            if browser.path == self.folder and not browser.loading: break
            threading.Event().wait(.01)
        self.assertEqual(browser.path, self.folder)

    def test_preview_horizontal_bursts(self):
        from desktop import PreviewNavigation
        state = PreviewNavigation(650)
        state.maximum, state.x = 100, 4
        self.assertFalse(state.horizontal(-1, 0))
        self.assertEqual(state.x, 0)
        self.assertFalse(state.horizontal(-1, .5))
        self.assertFalse(state.horizontal(-1, .6))
        self.assertTrue(state.horizontal(-1, 1.3))
        state = PreviewNavigation(650)
        self.assertTrue(state.horizontal(-1, 0))
        state.maximum = 100
        for index in range(11):
            self.assertFalse(state.horizontal(1, index * .02))
        self.assertEqual(state.x, 48)
        state.x = state.maximum
        self.assertFalse(state.horizontal(1, .3))
        self.assertEqual(state.x, state.maximum)
        state.wrap = True
        self.assertFalse(state.horizontal(1, .4))
        self.assertTrue(state.horizontal(-1, .5))

    def test_preview_cells_and_scrollbars(self):
        from desktop import cell_slice, scrollbar, wrapped_lines
        self.assertEqual(cell_slice('a界e\u0301z', 1, 3), '界e\u0301')
        self.assertEqual(cell_slice('a界z', 2, 2), ' z')
        self.assertEqual(wrapped_lines(['a界e\u0301z', ''], 3), [(0, 'a界'), (0, 'e\u0301z'), (1, '')])
        self.assertEqual(scrollbar(20, 20, 100, 0), (0, 4))
        self.assertEqual(scrollbar(20, 20, 100, 80), (16, 4))
        self.assertEqual(scrollbar(20, 20, 10000, 0), (0, 1))
        self.assertEqual(scrollbar(20, 20, 20, 0), (0, 0))

    def test_keyboard_release_settings(self):
        from types import SimpleNamespace
        from unittest.mock import Mock, patch
        from desktop import key_release_ms
        schema = Mock()
        source = Mock()
        source.lookup.side_effect = lambda name, recursive: schema if name.startswith('org.gnome') else None
        settings = Mock()
        settings.get_value.return_value.unpack.return_value = 500
        gio = SimpleNamespace(SettingsSchemaSource=SimpleNamespace(get_default=lambda: source),
                              Settings=SimpleNamespace(new_full=lambda *args: settings))
        with patch('desktop.Gio', gio):
            self.assertEqual(key_release_ms({}), 650)
            self.assertEqual(key_release_ms({'nex_key_release_ms':'900'}), 900)
        gio.SettingsSchemaSource.get_default = lambda: None
        with patch('desktop.Gio', gio):
            self.assertEqual(key_release_ms({'nex_key_release_ms':'invalid'}), 650)

    def test_preview_focus_render_and_mouse(self):
        from types import SimpleNamespace
        from unittest.mock import patch
        browser_type = runpy.run_path(str(FM))['Browser']
        browser = browser_type(self.folder, SimpleNamespace(hidden=False, no_preview=False, pick=False),
                               {'nex_key_release_ms':'650'}, False)
        browser.visible = [entry(self.folder/'file2.txt', browser.rules)]
        browser.loading = False
        browser.large, browser.height = True, 20
        browser.palette = {'track': 1, 'thumb': 2, 'thumb_unfocused': 3}

        class Screen:
            def __init__(self): self.writes = []
            def getmaxyx(self): return (24, 128)
            def erase(self): self.writes.clear()
            def addstr(self, row, col, text, attr): self.writes.append((row, col, text, attr))
            def refresh(self): pass

        browser.screen = Screen()
        browser.handle(curses.KEY_RIGHT)
        self.assertEqual(browser.focus, 'preview')
        browser.lines = ['x' * 100] * 100
        browser.draw()
        self.assertEqual(browser.navigation.maximum, 45)
        vertical = list({item[0]:item for item in browser.screen.writes if item[1] == 127 and item[2] in ('│', '┃')}.values())
        horizontal = list({item[1]:item for item in browser.screen.writes if item[0] == 22 and 72 <= item[1] < 127 and item[2] in ('─', '━')}.values())
        self.assertEqual((len(vertical), sum(item[2] == '┃' for item in vertical)), (20, 4))
        self.assertEqual((len(horizontal), sum(item[2] == '━' for item in horizontal)), (55, 30))
        self.assertTrue(any('línea 1/100' in item[2] and 'col 1–55/100' in item[2] for item in browser.screen.writes))
        with patch('curses.getmouse', return_value=(0, 80, 3, 0, curses.BUTTON5_PRESSED)):
            browser.handle(curses.KEY_MOUSE)
        self.assertEqual(browser.scroll, 3)
        with patch('curses.getmouse', return_value=(0, 80, 3, 0, curses.BUTTON5_PRESSED | curses.BUTTON_SHIFT)):
            browser.handle(curses.KEY_MOUSE)
        self.assertEqual(browser.navigation.x, 4)
        browser.handle(curses.KEY_END)
        self.assertEqual(browser.navigation.x, 45)
        browser.handle(curses.KEY_RIGHT)
        self.assertEqual(browser.navigation.x, 45)
        browser.handle(curses.KEY_HOME)
        self.assertEqual(browser.navigation.x, 0)
        browser.handle('G'); browser.draw()
        self.assertEqual(browser.scroll, 80)
        browser.handle('g')
        self.assertEqual(browser.scroll, 0)
        browser.navigation.x = 4
        with patch('time.monotonic', side_effect=[1.0, 1.5, 2.2]):
            browser.handle(curses.KEY_LEFT); browser.handle(curses.KEY_LEFT)
            self.assertEqual((browser.focus, browser.navigation.x), ('preview', 0))
            browser.handle(curses.KEY_LEFT)
        self.assertEqual(browser.focus, 'list')
        browser.focus_preview(); browser.navigation.x = 20
        browser.handle('\x1b')
        self.assertEqual(browser.focus, 'list')
        browser.focus_preview(); browser.handle('w'); browser.draw()
        self.assertEqual(browser.navigation.maximum, 0)
        self.assertFalse(any(item[2] == '━' for item in browser.screen.writes))
        browser.handle(curses.KEY_RIGHT)
        self.assertEqual(browser.navigation.x, 0)
        browser.handle(curses.KEY_LEFT)
        self.assertEqual(browser.focus, 'list')
        browser.handle('\t')
        self.assertEqual(browser.focus, 'preview')
        browser.handle('\t')
        self.assertEqual(browser.focus, 'list')
        browser.navigation.wrap = False
        browser.lines = ['short']
        browser.draw()
        self.assertFalse(any(item[2] in ('┃', '━') for item in browser.screen.writes))
        with patch('curses.getmouse', return_value=(0, 80, 3, 0, curses.BUTTON1_CLICKED)):
            browser.handle(curses.KEY_MOUSE)
        self.assertEqual(browser.focus, 'preview')
        with patch('curses.getmouse', return_value=(0, 25, 2, 0, curses.BUTTON1_CLICKED)):
            browser.handle(curses.KEY_MOUSE)
        self.assertEqual(browser.focus, 'list')

    def test_preview_navigation_pty(self):
        (self.folder/'file2.txt').write_text('abcdefghijklmnopqrstuvwxyz' * 8 + '\nsecond line')
        self.start([FM,self.folder])
        self.wait_text(b'file2.txt')
        os.write(self.master, b'j')
        self.wait_text(b'abcdefghijklmnopqrstuvwxyz')
        os.write(self.master, b'\r')
        self.wait_text('1–55/208'.encode())
        os.write(self.master, b'\x1bOC')
        self.wait_text(b'efghijklmnopqrstuvwxyz')
        os.write(self.master, b'\x1b')
        self.wait_text(b'220 B')
        os.write(self.master, b'Q')
        self.proc.wait(timeout=4)

    def test_quick_console_pty(self):
        self.start([FM, self.folder])
        self.wait_text(b'file2.txt')
        os.write(self.master, b'\x18')
        self.wait_text(b'Consola')
        os.write(self.master, b"printf 'nex_%s' result\r")
        self.wait_text(b'nex_result')
        os.write(self.master, b'\x18Q')
        self.proc.wait(timeout=4)
        self.assertEqual(self.proc.returncode, 0)
        self.assertEqual(termios.tcgetattr(self.slave), self.initial)

    def test_sort_and_filter_pty(self):
        self.start([FM,self.folder])
        self.wait_text(b'file2.txt')
        os.write(self.master, b'se')
        self.wait_text(b'.txt (2)')
        os.write(self.master, b'/file2\r')
        self.wait_text(b'filtro: file2')
        os.write(self.master, b'Q')
        self.proc.wait(timeout=4)
        self.assertEqual(self.proc.returncode, 0)

    def start(self, args, size=(24, 128), shell=False, controlling_tty=False, suppress_font_prompt=True):
        self.master, self.slave = pty.openpty()
        self.addCleanup(os.close,self.master); self.addCleanup(os.close,self.slave)
        fcntl.ioctl(self.slave,termios.TIOCSWINSZ,struct.pack('HHHH',*size,0,0))
        self.initial = termios.tcgetattr(self.slave)
        env = dict(os.environ, HOME=str(self.home), TERM='xterm-256color', LC_ALL='C.UTF-8',
                   XDG_CONFIG_HOME=str(self.home/'.config'), XDG_STATE_HOME=str(self.home/'.state'),
                   XDG_DATA_HOME=str(self.home/'.data'))
        env.pop('NIEVES_NERD_ICONS', None)
        env.pop('NIEVES_AWESOME_ICONS', None)
        env.pop('NIEVES_APP_SOCKET', None)
        env.pop('NIEVES_TAB_ID', None)
        if suppress_font_prompt:
            prompt = self.home/'.state/nieves-terminal/nex-font-prompt'
            prompt.parent.mkdir(parents=True, exist_ok=True)
            prompt.touch()
        def claim_tty():
            fcntl.ioctl(0, termios.TIOCSCTTY, 0)
        self.proc = subprocess.Popen(args,stdin=self.slave,stderr=self.slave,
                                     stdout=self.slave if shell else subprocess.PIPE, env=env,cwd=self.home,
                                     start_new_session=controlling_tty,
                                     preexec_fn=claim_tty if controlling_tty else None)
        def finish():
            if self.proc.poll() is None: self.proc.kill()
            self.proc.wait(timeout=3)
            if self.proc.stdout: self.proc.stdout.close()
        self.addCleanup(finish)

    def wait_text(self, needle, timeout=5):
        data = bytearray()
        end = time.monotonic()+timeout
        while needle not in data and time.monotonic()<end:
            if select.select([self.master],[],[],.1)[0]:
                try: data.extend(os.read(self.master,65536))
                except OSError as error:
                    if error.errno != errno.EIO: raise
                    break
            elif self.proc.poll() is not None: break
        self.assertIn(needle,data[-65536:])

    def test_pick(self):
        self.start([FM,'--pick',self.folder])
        self.wait_text(b'file2.txt'); os.write(self.master,b'j\r')
        out,_ = self.proc.communicate(timeout=4)
        self.assertEqual(self.proc.returncode,0)
        self.assertEqual(out,os.fsencode(self.folder/'file2.txt')+b'\n')
        self.assertEqual(termios.tcgetattr(self.slave),self.initial)

    def test_font_prompt_decline_with_pick(self):
        self.start([FM, '--pick', self.folder], suppress_font_prompt=False)
        self.wait_text(b'Font Awesome Free')
        os.write(self.master, b'n\r')
        self.wait_text(b'file2.txt')
        os.write(self.master, b'j\r')
        out, _ = self.proc.communicate(timeout=4)
        self.assertEqual((self.proc.returncode, out), (0, os.fsencode(self.folder/'file2.txt') + b'\n'))
        self.assertEqual((self.home/'.state/nieves-terminal/nex-font-prompt').read_text(), 'declined\n')
        self.start([FM, '--pick', self.folder], suppress_font_prompt=False)
        self.wait_text(b'file2.txt')
        os.write(self.master, b'Q')
        out, _ = self.proc.communicate(timeout=4)
        self.assertEqual((self.proc.returncode, out), (130, b''))

    @unittest.skipUnless(os.environ.get('NEX_TEST_REAL_FONT') == '1', 'requiere descarga de la fuente oficial')
    def test_font_clean_install_interactive(self):
        import hashlib
        import icon_font
        prefix = self.home/'prefix'
        subprocess.run(['make', 'install-fm', f'PREFIX={prefix}'], cwd=ROOT, check=True,
                       stdout=subprocess.DEVNULL)
        self.assertEqual((prefix/'share/doc/nieves-terminal/FONT-LICENSES.md').read_bytes(),
                 (ROOT/'FONT-LICENSES.md').read_bytes())
        self.assertFalse((prefix/'share/nieves-terminal/fonts/SymbolsNerdFontMono-Regular.ttf').exists())
        nex = prefix/'bin/nex'
        self.start([nex, '--pick', self.folder], suppress_font_prompt=False)
        self.wait_text(b'Font Awesome Free')
        os.write(self.master, b'n\r')
        self.wait_text('≡'.encode())
        os.write(self.master, b'Q')
        self.proc.communicate(timeout=4)
        self.assertEqual(self.proc.returncode, 130)
        self.assertFalse((self.home/'.data/nieves-terminal/fonts').exists())
        self.start([nex, '--pick', self.folder], suppress_font_prompt=False)
        self.wait_text(b'file2.txt')
        os.write(self.master, b'Q')
        self.proc.communicate(timeout=4)
        env = dict(os.environ, HOME=str(self.home), XDG_DATA_HOME=str(self.home/'.data'),
                   XDG_STATE_HOME=str(self.home/'.state'))
        env.pop('NIEVES_NERD_ICONS', None)
        env.pop('NIEVES_APP_SOCKET', None)
        result = subprocess.run([nex, '--install-font'], env=env, capture_output=True, check=True)
        self.assertIn(b'Fuente instalada', result.stdout)
        directory = self.home/'.data/nieves-terminal/fonts'
        self.assertEqual(hashlib.sha256((directory/icon_font.FONT_NAME).read_bytes()).hexdigest(), icon_font.FONT_SHA256)
        self.assertEqual(hashlib.sha256((directory/icon_font.LICENSE_NAME).read_bytes()).hexdigest(), icon_font.LICENSE_SHA256)

    @unittest.skipUnless(os.environ.get('NEX_TEST_REAL_FONT') == '1', 'requiere descarga de la fuente oficial')
    def test_font_clean_accept_real_download(self):
        import hashlib
        import icon_font
        prefix = self.home/'prefix'
        subprocess.run(['make', 'install-fm', f'PREFIX={prefix}'], cwd=ROOT, check=True,
                       stdout=subprocess.DEVNULL)
        self.start([prefix/'bin/nex', '--pick', self.folder], suppress_font_prompt=False)
        self.wait_text(b'Font Awesome Free')
        os.write(self.master, b's\r')
        self.wait_text('≡'.encode(), timeout=40)
        os.write(self.master, b'Q')
        self.proc.communicate(timeout=4)
        directory = self.home/'.data/nieves-terminal/fonts'
        self.assertEqual(hashlib.sha256((directory/icon_font.FONT_NAME).read_bytes()).hexdigest(), icon_font.FONT_SHA256)
        self.assertEqual(hashlib.sha256((directory/icon_font.LICENSE_NAME).read_bytes()).hexdigest(), icon_font.LICENSE_SHA256)
        self.assertEqual((self.home/'.state/nieves-terminal/nex-font-prompt').read_text(), 'accepted\n')

    def test_cancel_small(self):
        self.start([FM,'--pick',self.folder],(12,48))
        self.wait_text(b'file2.txt'); os.write(self.master,b'Q')
        out,_ = self.proc.communicate(timeout=4)
        self.assertEqual((self.proc.returncode,out),(130,b''))

    def test_shell_navigation(self):
        self.start([ROOT/'build/nieves-shell'],(22,90),shell=True)
        self.wait_text(b'\x1b]133;A'); os.write(self.master,b'nex project\r')
        self.wait_text(b'file2.txt'); os.write(self.master,b'q')
        self.wait_text(b'\x1b]133;D;0')
        self.assertEqual(Path(f'/proc/{self.proc.pid}/cwd').resolve(),self.folder)
        os.write(self.master,b'nex ..\r'); self.wait_text(b'Accesos'); os.write(self.master,b'Q')
        self.wait_text(b'\x1b]133;D;0')
        self.assertEqual(Path(f'/proc/{self.proc.pid}/cwd').resolve(),self.folder)

    def test_shell_font_status(self):
        self.start([ROOT/'build/nieves-shell'], (22, 90), shell=True)
        self.wait_text(b'\x1b]133;A')
        os.write(self.master, b'nex --font-status\r')
        self.wait_text(b'Font Awesome Free 6.5.1: no instalada o no verificada')

    def test_ctrl_c_exits_nex_without_exiting_shell(self):
        self.start([ROOT/'build/nieves-shell'], (22, 90), shell=True, controlling_tty=True)
        self.wait_text(b'\x1b]133;A')
        os.write(self.master, b'nex project\r')
        self.wait_text(b'file2.txt')
        os.write(self.master, b'\x03')
        self.wait_text(b'\x1b]133;D;130')
        self.assertIsNone(self.proc.poll())
        os.write(self.master, b"printf 'still-%s\\n' running\r")
        self.wait_text(b'still-running')
        self.assertIsNone(self.proc.poll())

    def test_ctrl_c_stops_nex_console_process_and_keeps_shell(self):
        self.start([ROOT/'build/nieves-shell'], (22, 90), shell=True, controlling_tty=True)
        self.wait_text(b'\x1b]133;A')
        os.write(self.master, b'nex project\r')
        self.wait_text(b'file2.txt')
        os.write(self.master, b'\x18')
        self.wait_text(b'Consola')
        pid_file = self.home/'console.pid'
        command = f'printf "%s" $$ > {shlex.quote(str(pid_file))}; exec sleep 30\r'
        os.write(self.master, command.encode())
        deadline = time.monotonic() + 5
        while (not pid_file.exists() or not pid_file.read_text()) and time.monotonic() < deadline:
            threading.Event().wait(.01)
        self.assertTrue(pid_file.exists())
        pid = int(pid_file.read_text())
        os.write(self.master, b'\x03')
        self.wait_text(b'\x1b]133;D;130')
        self.assertIsNone(self.proc.poll())
        with self.assertRaises(ProcessLookupError):
            os.kill(pid, 0)

    def test_signal_restores_tty(self):
        self.start([FM,self.folder])
        self.wait_text(b'file2.txt'); self.proc.send_signal(signal.SIGTERM)
        self.proc.wait(timeout=4)
        self.assertEqual(termios.tcgetattr(self.slave),self.initial)

    def test_pick_unsafe_name(self):
        name = b'a\xff\x1b.txt'
        path = self.folder/os.fsdecode(name); path.touch()
        self.start([FM,'--pick',self.folder],(16,60))
        self.wait_text(br'a\xff\x1b.txt'); os.write(self.master,b'j\r')
        out,_ = self.proc.communicate(timeout=4)
        self.assertEqual(out,os.fsencode(path)+b'\n')

    def test_desktop_actions(self):
        from types import SimpleNamespace
        from unittest.mock import Mock, patch
        from desktop import actions
        path = self.folder/'space ; file.c'; path.touch()
        browser = SimpleNamespace(item=entry(path,load_rules()),path=self.folder,
                                  config={'editor_command':'code -g {file}:{line}'})
        with patch('desktop.launch') as launch:
            actions(browser,'E'); launch.assert_called_once_with(['code','-g',str(path)+':1'])
        with patch.dict(os.environ, {'NIEVES_APP_SOCKET':'/fake','NIEVES_TAB_ID':'a'*36}), \
             patch('desktop.launch') as launch, patch('desktop.request') as request:
            actions(browser,'e'); launch.assert_called_once_with(['code','-g',str(path)+':1'])
            request.assert_not_called()
        browser.config = {}
        browser.mouse_enabled = True
        browser.screen, browser.schedule = Mock(), Mock()
        with patch.dict(os.environ, {'VISUAL':'vi', 'EDITOR':'', 'NIEVES_APP_SOCKET':'/fake','NIEVES_TAB_ID':'a'*36}), \
             patch('desktop.request') as request, patch('desktop.subprocess.run') as run, \
             patch('desktop.curses.def_prog_mode'), patch('desktop.curses.endwin'), patch('desktop.curses.reset_prog_mode'):
            actions(browser, 'E')
            self.assertEqual([call.args[0] for call in request.call_args_list], ['FM_MOUSE_OFF', 'FM_MOUSE_ON'])
            run.assert_called_once_with(['vi', str(path)], check=False)
        with patch.dict(os.environ, {'DISPLAY':'','WAYLAND_DISPLAY':''}):
            with self.assertRaisesRegex(ValueError,'entorno gráfico'): actions(browser,'o')
        with patch.dict(os.environ, {'DISPLAY':':test'}), patch('desktop.Gio.bus_get_sync') as connect:
            actions(browser,'o')
            args = connect.return_value.call_sync.call_args.args
            self.assertEqual(args[3],'ShowItems')
            self.assertEqual(args[4].unpack(),([path.as_uri()],''))
        browser.item = entry(self.folder, load_rules())
        with self.assertRaisesRegex(ValueError, 'es una carpeta'): actions(browser, 'e')

    def test_double_click_system_setting(self):
        from unittest.mock import Mock, patch
        from desktop import double_click_ms
        source = Mock()
        schema = Mock()
        schema.has_key.return_value = True
        source.lookup.return_value = schema
        gio = Mock()
        gio.SettingsSchemaSource.get_default.return_value = source
        gio.Settings.new_full.return_value.get_value.return_value.unpack.return_value = 275
        with patch('desktop.Gio', gio), patch.dict(os.environ, {'XDG_CURRENT_DESKTOP':'X-Cinnamon'}):
            self.assertEqual(double_click_ms(), 275)
            self.assertEqual(source.lookup.call_args.args[0], 'org.cinnamon.desktop.peripherals.mouse')
        with patch('desktop.Gio', gio), patch.dict(os.environ, {'XDG_CURRENT_DESKTOP':'GNOME'}):
            self.assertEqual(double_click_ms(), 275)
            self.assertEqual(source.lookup.call_args.args[0], 'org.gnome.desktop.peripherals.mouse')
        gio.SettingsSchemaSource.get_default.return_value = None
        with patch('desktop.Gio', gio): self.assertEqual(double_click_ms(), 400)

    def test_editor_file_analysis(self):
        from desktop import analyze_editor_file, editor_limits
        path = self.folder/'sample.txt'
        path.write_text('é' * 5000 + '\nshort', encoding='utf-8')
        result = analyze_editor_file(path, {})
        self.assertEqual((result['longest'], result['lines'], result['safe']), (5000, 2, True))
        path.write_text('x' * 200000, encoding='utf-8')
        self.assertFalse(analyze_editor_file(path, {})['safe'])
        path.write_bytes(b'abc\0binary')
        self.assertTrue(analyze_editor_file(path, {})['binary'])
        path.write_bytes(b'\xff\nsecond\nthird')
        self.assertEqual(analyze_editor_file(path, {})['lines'], 3)
        path.write_bytes(b'x' * (2 * 1024 * 1024 + 1))
        self.assertFalse(analyze_editor_file(path, {})['safe'])
        self.assertEqual(editor_limits({'editor_max_size':'50MB','editor_max_line':'200000'}), (2*1024*1024, 5000))
        self.assertEqual(editor_limits({'editor_max_size':'512KB','editor_max_line':'1000'}), (512*1024, 1000))

    def test_editor_analysis_large_files(self):
        from desktop import analyze_editor_file
        path = self.folder/'sample.json'
        path.write_text('{"value":"' + 'x'*200000 + '"}', encoding='utf-8')
        result = analyze_editor_file(path, {})
        self.assertFalse(result['safe'])
        self.assertEqual(result['longest'], 200012)
        path = self.folder/'code.c'
        unit = b'int value = 42;\n'
        path.write_bytes(unit * ((3*1024*1024)//len(unit)))
        result = analyze_editor_file(path, {})
        self.assertFalse(result['safe'])
        self.assertEqual(result['longest'], 15)
        path = self.folder/'service.log'
        block = b'log line\n' * (1024*1024//9)
        with path.open('wb') as stream:
            for _ in range(50): stream.write(block)
        result = analyze_editor_file(path, {})
        self.assertFalse(result['safe'])
        self.assertGreater(result['size'], 49*1024*1024)
        self.assertEqual(result['longest'], 8)
        path.write_bytes(b'a' * 8193 + b'\0')
        self.assertTrue(analyze_editor_file(path, {})['binary'])
        unit = b'x'*79 + b'\n'
        total = 2*1024*1024
        path.write_bytes(unit*(total//len(unit)) + unit[:total%len(unit)])
        self.assertTrue(analyze_editor_file(path, {})['safe'])

    def test_editor_external_fallback(self):
        from types import SimpleNamespace
        from unittest.mock import Mock, patch
        browser_type = runpy.run_path(str(FM))['Browser']
        browser = browser_type(self.folder, SimpleNamespace(hidden=False, no_preview=False, pick=False),
                               {'nex_key_release_ms':'650', 'nex_edit':'auto'}, False)
        path = self.folder/'file2.txt'
        path.write_text('x'*200000)
        browser.visible = [entry(path, browser.rules)]
        browser.large, browser.height, browser.screen = True, 20, Mock()
        browser.preview = False
        globals_ = browser_type.edit_file.__globals__
        from desktop import EditorNotConfigured
        with patch.dict(globals_, {'actions':Mock(side_effect=EditorNotConfigured('no editor'))}):
            browser.handle('e')
            self.assertEqual(browser.focus, 'preview')
            self.assertTrue(browser.preview)
            self.assertIsNotNone(browser.pending_preview)
            self.assertIn('editor_command', browser.message)
            self.assertIn('elegir aplicación', browser.message)

        for contents in ('x'*200000, 'archivo pequeño\n'):
            path.write_text(contents)
            for mode in ('auto', 'internal', 'external'):
                for key in ('e', 'E'):
                    browser.config['nex_edit'] = mode
                    external = Mock()
                    native_request = Mock()
                    with patch.dict(globals_, {'actions':external, 'request':native_request}), \
                         patch.dict(os.environ, {'NIEVES_APP_SOCKET':'/fake','NIEVES_TAB_ID':'a'*36}):
                        browser.handle(key)
                        external.assert_called_once_with(browser, 'E')
                        native_request.assert_not_called()

    def test_registered_applications(self):
        from unittest.mock import Mock, patch
        from desktop import applications, launch_application
        resource, app = Mock(), Mock()
        resource.query_info.return_value.get_content_type.return_value = 'text/plain'
        app.launch.return_value = True
        with patch('desktop.Gio.File.new_for_path', return_value=resource), \
             patch('desktop.Gio.AppInfo.get_all_for_type', return_value=[app]) as all_apps, \
             patch('desktop.Gio.AppInfo.get_default_for_type', return_value=app) as default:
            self.assertEqual(applications(self.folder/'file2.txt'), ([app], app))
            all_apps.assert_called_once_with('text/plain')
            default.assert_called_once_with('text/plain', False)
            launch_application(app, self.folder/'file2.txt')
            app.launch.assert_called_once_with([resource], None)

    def test_preview_types(self):
        rules = load_rules()
        token = threading.Event()
        path = self.folder/'sample.json'
        path.write_text('{"file2":true}')
        def lines(): return read_preview(entry(path,rules),rules,token)
        self.assertIn('"file2": true', '\n'.join(lines()))
        path.write_text('{invalid')
        self.assertIn('{invalid',lines()[0])
        path.write_bytes(b'\x00binary')
        self.assertTrue(any('bytes' in line for line in lines()))
        path.write_bytes(b'x'*(LIMIT+1))
        self.assertIn('256 KB',lines()[-1])
        path.unlink(); path.symlink_to('missing')
        self.assertIn('Enlace roto',lines()[0])
        self.assertEqual(sorted(['File10','file2'],key=natural),['file2','File10'])
        self.assertEqual(safe(os.fsdecode(b'bad\xff\x1b')),r'bad\xff\x1b')

    def test_model_icons_and_media(self):
        import shutil
        from unittest.mock import patch
        from desktop import cell_width, preview
        rules = load_rules()
        for mode in ('unicode','nerd'):
            for icon in rules[mode].values(): self.assertEqual(cell_width(icon),1,icon)
        token = threading.Event()
        with patch.dict(os.environ, {'NIEVES_APP_SOCKET':''}):
            image = entry(ROOT/'include/imgs/nt.png',rules)
            blocks = preview(image,rules,token,32,12)
            self.assertTrue(any(set('░▒▓█').intersection(line) for line in blocks))
            pdf = self.folder/'test.pdf'
            import cairo
            surface = cairo.PDFSurface(str(pdf),80,80)
            context = cairo.Context(surface); context.rectangle(8,8,56,56); context.fill(); surface.finish()
            item = entry(pdf,rules)
            if shutil.which('pdftoppm'):
                self.assertTrue(any(set('░▒▓█').intersection(line) for line in preview(item,rules,token,24,8)))
            with patch('desktop.shutil.which',return_value=None):
                self.assertTrue(any('bytes' in line for line in preview(item,rules,token,24,8)))

    def image_fixtures(self):
        import gi
        gi.require_version('GdkPixbuf', '2.0')
        from gi.repository import GdkPixbuf
        image = GdkPixbuf.Pixbuf.new(GdkPixbuf.Colorspace.RGB, False, 8, 32, 32)
        image.fill(0xd02020ff)
        formats = {item.get_name() for item in GdkPixbuf.Pixbuf.get_formats() if item.is_writable()}
        names = ('WhatsApp Image 2026-10-18 at 10.09.19 (1)', 'espacios y _ guiones - 10. x',
                 'image_01-02.10', 'sin-extension', '-guion_inicial', "comillas ' y $ signo")
        cases = []
        for image_format, extension in (('jpeg', 'jpeg'), ('jpeg', 'jpg'), ('jpeg', 'JPEG'),
                                         ('jpeg', 'txt'), ('jpeg', ''), ('png', 'png'), ('bmp', 'bmp'),
                                         ('tiff', 'tiff'), ('tiff', 'tif'), ('webp', 'webp'), ('ico', 'ico')):
            if image_format not in formats: continue
            source = self.folder / ('source.' + image_format)
            image.savev(str(source), image_format, [], [])
            for name in names:
                path = self.folder / (name + ('.' + extension if extension else ''))
                path.write_bytes(source.read_bytes())
                cases.append((image_format, path))
        fixtures = {
            'progresivo 10. x.jpeg': '/9j/4AAQSkZJRgABAQAAAQABAAD/2wBDAAgGBgcGBQgHBwcJCQgKDBQNDAsLDBkSEw8UHRofHh0aHBwgJC4nICIsIxwcKDcpLDAxNDQ0Hyc5PTgyPC4zNDL/2wBDAQkJCQwLDBgNDRgyIRwhMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjIyMjL/wgARCAAQAAgDASIAAhEBAxEB/8QAFQABAQAAAAAAAAAAAAAAAAAAAAX/xAAVAQEBAAAAAAAAAAAAAAAAAAAEBv/aAAwDAQACEAMQAAABlgNV/8QAFBABAAAAAAAAAAAAAAAAAAAAEP/aAAgBAQABBQI//8QAFBEBAAAAAAAAAAAAAAAAAAAAAP/aAAgBAwEBPwF//8QAFBEBAAAAAAAAAAAAAAAAAAAAAP/aAAgBAgEBPwF//8QAFBABAAAAAAAAAAAAAAAAAAAAEP/aAAgBAQAGPwI//8QAFBABAAAAAAAAAAAAAAAAAAAAEP/aAAgBAQABPyE//9oADAMBAAIAAwAAABAD/8QAFBEBAAAAAAAAAAAAAAAAAAAAAP/aAAgBAwEBPxB//8QAFBEBAAAAAAAAAAAAAAAAAAAAAP/aAAgBAgEBPxB//8QAFBABAAAAAAAAAAAAAAAAAAAAEP/aAAgBAQABPxA//9k=',
            'animacion - 10. x.gif': 'R0lGODdhCAAQAIEAANwgIAAAAAAAAAAAACwAAAAACAAQAAAIFQABCBxIsKDBgwgTKlzIsKHDhwgDAgA7',
        }
        for name, encoded in fixtures.items():
            path = self.folder / name
            path.write_bytes(base64.b64decode(encoded))
            cases.append((path.suffix, path))
        return cases

    def test_image_preview_formats_and_names(self):
        from unittest.mock import patch
        from desktop import preview
        from gi.repository import GdkPixbuf
        rules = load_rules()
        tested = set()
        for image_format, path in self.image_fixtures():
            with self.subTest(format=image_format, name=path.name):
                with patch.dict(os.environ, {'NIEVES_APP_SOCKET':'/fake', 'NIEVES_TAB_ID':'a'*36}):
                    pixbuf = preview(entry(path, rules), rules, threading.Event(), 30, 12)
                self.assertIsInstance(pixbuf, GdkPixbuf.Pixbuf)
                self.assertGreater(pixbuf.get_width(), 0)
                with patch.dict(os.environ, {'NIEVES_APP_SOCKET':'', 'NIEVES_TAB_ID':''}):
                    blocks = preview(entry(path, rules), rules, threading.Event(), 30, 12)
                self.assertTrue(any(set('░▒▓█').intersection(line) for line in blocks))
            tested.add(image_format)
        self.assertTrue({'jpeg', 'png'}.issubset(tested))

    def test_icat_and_preview_formats_and_names(self):
        environment = os.environ.copy()
        for name in ('NIEVES_APP_SOCKET', 'NIEVES_TAB_ID', 'NIEVES_IMAGE_SOCKET'):
            environment.pop(name, None)
        for image_format, path in self.image_fixtures():
            for command in ('icat', 'preview'):
                with self.subTest(format=image_format, name=path.name, command=command):
                    master, slave = pty.openpty()
                    fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack('HHHH', 24, 80, 0, 0))
                    process = subprocess.Popen([str(ROOT/'build/nieves-shell')], stdin=subprocess.PIPE,
                                               stdout=slave, stderr=slave, cwd=self.folder, env=environment)
                    os.close(slave)
                    output = bytearray()
                    try:
                        process.stdin.write((command + ' -- ' + shlex.quote(str(path)) + '\n').encode())
                        process.stdin.close()
                        deadline = time.monotonic() + 5
                        while time.monotonic() < deadline:
                            if select.select([master], [], [], .05)[0]:
                                try: output.extend(os.read(master, 65536))
                                except OSError as error:
                                    if error.errno == errno.EIO: break
                                    raise
                            elif process.poll() is not None: break
                        self.assertEqual(process.wait(timeout=1), 0, output.decode('utf-8', 'replace'))
                        self.assertIn('▀'.encode(), output)
                    finally:
                        if process.poll() is None: process.kill(); process.wait()
                        os.close(master)

    def test_icon_modes_and_folder_preview(self):
        from unittest.mock import patch
        from desktop import icon_set, preview
        from model import icon_prefix
        rules = load_rules()
        path = self.folder/'script.sh'; path.touch(); path.chmod(0o755)
        item = entry(path,rules)
        self.assertEqual(item.kind,'executable')
        with patch.dict(os.environ, {'NIEVES_NERD_ICONS':'1'}):
            self.assertEqual(icon_set({}),'nerd')
            self.assertEqual(icon_set({'nex_icons':'none','fm_icons':'nerd'}),'none')
        with patch.dict(os.environ, {'NIEVES_NERD_ICONS':''}):
            self.assertEqual(icon_set({'nex_icons':'auto'}),'unicode')
            self.assertEqual(icon_set({'fm_icons':'nerd'}),'nerd')
        with patch.dict(os.environ, {'NIEVES_NERD_ICONS':'', 'NIEVES_AWESOME_ICONS':'1'}):
            self.assertEqual(icon_set({'nex_icons':'auto'}),'awesome')
        for mode, prefix in [('none',''),('nerd',rules['nerd']['shell']+' '),('unicode',rules['unicode']['executable']+' ')]:
            self.assertEqual(icon_prefix(item,rules,mode),prefix)
            rows = preview(entry(self.folder,rules),rules,threading.Event(),30,10,mode)
            self.assertIn(prefix+path.name,rows)

    def test_monitor_and_filter(self):
        self.start([FM,'--pick',self.folder])
        self.wait_text(b'file2.txt')
        added = self.folder/'live-created.txt'; added.touch()
        self.wait_text(b'live-created.txt')
        os.write(self.master,b'/LIVE-CREATED\r\r')
        out,_ = self.proc.communicate(timeout=5)
        self.assertEqual(out,os.fsencode(added)+b'\n')

    @unittest.skipUnless(os.environ.get('NEX_TEST_SCALE'), 'prueba de escala con 100000 archivos; activar con NEX_TEST_SCALE=1')
    def test_large_directory(self):
        for index in range(100000): (self.folder/f'item-{index:06}.txt').touch()
        self.start([FM,'--no-preview',self.folder]); self.wait_text(b'item-')
        started = time.monotonic(); os.write(self.master,b'j?'); self.wait_text(b'Teclas')
        self.assertLess(time.monotonic()-started,1.5)
        os.write(self.master,b'?Q'); self.proc.wait(timeout=3)