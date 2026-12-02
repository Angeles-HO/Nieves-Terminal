import errno
import fcntl
import curses
import os
import pty
import runpy
import select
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
    def setUp(self):
        self.temp = tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.home = Path(self.temp.name)
        self.folder = self.home/'project'
        self.folder.mkdir()
        (self.folder/'file10.txt').write_text('ten')
        (self.folder/'file2.txt').write_text('two')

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

    def start(self, args, size=(24, 128), shell=False):
        self.master, self.slave = pty.openpty()
        self.addCleanup(os.close,self.master); self.addCleanup(os.close,self.slave)
        fcntl.ioctl(self.slave,termios.TIOCSWINSZ,struct.pack('HHHH',*size,0,0))
        self.initial = termios.tcgetattr(self.slave)
        env = dict(os.environ, HOME=str(self.home), TERM='xterm-256color', LC_ALL='C.UTF-8',
                   XDG_CONFIG_HOME=str(self.home/'.config'), XDG_STATE_HOME=str(self.home/'.state'))
        self.proc = subprocess.Popen(args,stdin=self.slave,stderr=self.slave,
                                     stdout=self.slave if shell else subprocess.PIPE, env=env,cwd=self.home)
        def finish():
            if self.proc.poll() is None: self.proc.kill()
            self.proc.wait(timeout=3)
            if self.proc.stdout: self.proc.stdout.close()
        self.addCleanup(finish)

    def wait_text(self, needle):
        data = bytearray()
        end = time.monotonic()+5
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

    @unittest.skipUnless(os.environ.get('NEX_TEST_SCALE'), 'activar con NEX_TEST_SCALE=1')
    def test_large_directory(self):
        for index in range(100000): (self.folder/f'item-{index:06}.txt').touch()
        self.start([FM,'--no-preview',self.folder]); self.wait_text(b'item-')
        started = time.monotonic(); os.write(self.master,b'j?'); self.wait_text(b'Teclas')
        self.assertLess(time.monotonic()-started,1.5)
        os.write(self.master,b'?Q'); self.proc.wait(timeout=3)