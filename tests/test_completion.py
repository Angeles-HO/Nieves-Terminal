import fcntl
import base64
import os
import pty
import re
import select
import shutil
import socket
import struct
import subprocess
import sys
import tempfile
import termios
import time
import unittest
from pathlib import Path


ROOT = Path(__file__).resolve().parents[1]
ANSI = re.compile(rb"\x1b(?:\[[0-9;]*[A-Za-z]|\]133;[ACD](?:;[0-9]+)?\x07)")
PDFTOPPM = shutil.which("pdftoppm", path=os.defpath) or shutil.which("pdftoppm")


class CompletionTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.directory = Path(self.temporary.name)
        self.bin_directory = self.directory / "bin"
        self.bin_directory.mkdir()
        for name in ("demo-alpha", "demo-beta", "alone"):
            binary = self.bin_directory / name
            binary.symlink_to("/usr/bin/true")
        for name in ("photo-a.png", "photo-b.png"):
            (self.directory / name).touch()
        for name in ("caf\u00e9", "caf\u00ea"):
            (self.directory / name).touch()
        (self.directory / "photos").mkdir()
        applications = self.directory / ".local/share/applications"
        applications.mkdir(parents=True)
        manager = self.bin_directory / "file-manager"
        manager.write_text('#!/bin/sh\nprintf "%s\\n" "$1" >> "$HOME/opened-directories"\n'
                   'printf "file-manager stdout\\n"\nprintf "file-manager stderr\\n" >&2\n', encoding="utf-8")
        manager.chmod(0o755)
        (applications / "test-file-manager.desktop").write_text(
            f"[Desktop Entry]\nType=Application\nName=Test File Manager\nExec={manager} %u\n"
            "MimeType=inode/directory;\n", encoding="utf-8"
        )
        (applications / "mimeapps.list").write_text(
            "[Default Applications]\ninode/directory=test-file-manager.desktop;\n", encoding="utf-8"
        )
        (self.directory / ".nieves_history").write_text(
            "icat photo-secret.png\ndemo historical command\n", encoding="utf-8"
        )
        (self.directory / "theme.conf").write_text(
            (ROOT / "theme.conf").read_text(encoding="utf-8").replace("git_show_dirty=true", "git_show_dirty=false"),
            encoding="utf-8",
        )
        master, slave = pty.openpty()
        fcntl.ioctl(slave, termios.TIOCSWINSZ, struct.pack("HHHH", 30, 200, 1600, 480))
        environment = os.environ.copy()
        environment.pop("XDG_CONFIG_HOME", None)
        environment.pop("XDG_DATA_HOME", None)
        environment.pop("XDG_STATE_HOME", None)
        environment.pop("NIEVES_PROFILE", None)
        environment.update(HOME=str(self.directory), PATH=str(self.bin_directory), EDITOR="/bin/true")
        self.process = subprocess.Popen(
            [str(ROOT / "build/nieves-shell")],
            cwd=self.directory,
            env=environment,
            stdin=slave,
            stdout=slave,
            stderr=slave,
            close_fds=True,
        )
        os.close(slave)
        self.master = master
        self.read_output()

    def tearDown(self):
        self.process.terminate()
        self.process.wait(timeout=3)
        os.close(self.master)
        self.temporary.cleanup()

    def read_output(self):
        output = bytearray()
        while select.select([self.master], [], [], 0.3)[0]:
            output.extend(os.read(self.master, 65536))
        return bytes(output)

    def send(self, value):
        os.write(self.master, value)
        return self.read_output()

    def test_command_emits_osc_133(self):
        output = self.send(b"/bin/true\r")
        self.assertRegex(output, rb"\x1b\]133;C\x07.*\x1b\]133;D;0\x07.*\x1b\]133;A\x07")
        output = self.send(b"/bin/false\r")
        self.assertRegex(output, rb"\x1b\]133;C\x07.*\x1b\]133;D;1\x07.*\x1b\]133;A\x07")
        output = self.send(b" \r")
        self.assertNotIn(b"\x1b]133;C\x07", output)
        self.assertNotIn(b"\x1b]133;D;", output)
        self.assertIn(b"\x1b]133;A\x07", output)

    def test_noninteractive_shell_does_not_emit_osc_133(self):
        environment = os.environ.copy()
        environment.pop("NIEVES_PROFILE", None)
        environment.update(HOME=str(self.directory), PATH=str(self.bin_directory))
        result = subprocess.run([str(ROOT / "build/nieves-shell")], cwd=self.directory,
                                env=environment, input=b"/bin/true\n", capture_output=True, check=True)
        self.assertNotIn(b"\x1b]133;", result.stdout)

    def test_z_counts_successful_visits_and_jumps(self):
        spaced = self.directory / "photo folder"
        spaced.mkdir()
        self.send(b"cd 'photo folder'\r")
        self.send(b"cd ..\r")
        self.send(b"cd 'photo folder'\r")
        self.send(b"cd missing\r")
        visits = self.directory / ".local/state/nieves-terminal/directories"
        with visits.open("a", encoding="ascii") as history:
            history.write(f"{int(time.time()) - 7200} {base64.b64encode(b'/old/only').decode()}\n")
        output = ANSI.sub(b"", self.send(b"z 1h\r"))
        self.assertIn(b"1  (2 visitas)  " + os.fsencode(spaced), output)
        self.assertNotIn(b"missing", output)
        self.assertNotIn(b"/old/only", output)
        self.assertEqual(visits.stat().st_mode & 0o777, 0o600)
        self.assertIn(b"\x1b]133;D;1\x07", self.send(b"z 9\r"))
        self.send(b"cd /\r")
        output = ANSI.sub(b"", self.send(b"z phtfldr\r"))
        self.assertIn(os.fsencode(spaced), output)
        output = ANSI.sub(b"", self.send(b"/bin/pwd\r"))
        self.assertIn(os.fsencode(spaced), output)

    def test_z_interactive_arrows_enter_and_escape(self):
        self.send(b"cd photos\r")
        self.send(b"cd ..\r")
        output = self.send(b"z\r")
        self.assertIn(b"1/2", output)
        self.assertIn(b"\x1b[7m> 1  " + os.fsencode(self.directory), output)
        self.assertIn(b"  2  " + os.fsencode(self.directory / "photos"), output)
        output = self.send(b"\x1b[B")
        self.assertIn(b"2/2", output)
        self.assertIn(b"\x1b[7m> 2  " + os.fsencode(self.directory / "photos"), output)
        self.assertIn(b"1/2", self.send(b"\x1b[A"))
        self.send(b"\x1b")
        self.assertEqual(os.readlink(f"/proc/{self.process.pid}/cwd"), str(self.directory))
        visits = self.directory / ".local/state/nieves-terminal/directories"
        history_before = visits.read_bytes()
        self.send(b"z --interactive\r")
        output = self.send(b"\x1b[B\r")
        self.assertNotIn(b"file-manager stdout", output)
        self.assertNotIn(b"file-manager stderr", output)
        self.assertNotIn(b"\x1b[?1049l", output)
        self.assertIn(b"2/2", output)
        self.assertEqual(os.readlink(f"/proc/{self.process.pid}/cwd"), str(self.directory))
        self.assertEqual(visits.read_bytes(), history_before)
        opened = self.directory / "opened-directories"
        self.assertEqual(opened.read_text(encoding="utf-8").splitlines(), [str(self.directory / "photos")])
        self.assertIn(b"1/2", self.send(b"\x1b[A"))
        output = self.send(b"\r")
        self.assertNotIn(b"\x1b[?1049l", output)
        self.assertEqual(opened.read_text(encoding="utf-8").splitlines(),
                 [str(self.directory / "photos"), str(self.directory)])
        self.assertIn(b"\x1b[?1049l", self.send(b"1q"))
        output = self.send(b"z 2\r")
        self.assertNotIn(b"file-manager stdout", output)
        self.assertNotIn(b"file-manager stderr", output)
        self.assertEqual(os.readlink(f"/proc/{self.process.pid}/cwd"), str(self.directory / "photos"))
        self.assertEqual(opened.read_text(encoding="utf-8").splitlines(),
                 [str(self.directory / "photos"), str(self.directory)])
        self.assertIn("número fuera de la lista".encode(), self.send(b"z 99\r"))

    def test_z_interactive_scrolls_within_terminal(self):
        visits = self.directory / ".local/state/nieves-terminal/directories"
        visits.parent.mkdir(parents=True)
        paths = [self.directory / f"project-{index:02}" for index in range(12)]
        visits.write_text("".join(f"{int(time.time())} {base64.b64encode(os.fsencode(path)).decode()}\n"
                                  for path in paths), encoding="ascii")
        fcntl.ioctl(self.master, termios.TIOCSWINSZ, struct.pack("HHHH", 6, 80, 0, 0))
        output = self.send(b"z\r")
        self.assertIn(b"project-00", output)
        self.assertNotIn(b"project-04", output)
        for _ in range(5):
            output = self.send(b"\x1b[B")
        self.assertIn(b"6/12", output)
        self.assertIn(b"\x1b[7m> 6", output)
        self.assertIn(b"project-05", output)
        self.assertNotIn(b"project-00", output)
        self.send(b"\x1b")

    def test_z_interactive_number_changes_directory(self):
        visits = self.directory / ".local/state/nieves-terminal/directories"
        visits.parent.mkdir(parents=True)
        paths = [self.directory / f"project-{index:02}" for index in range(12)]
        for path in paths:
            path.mkdir()
        visits.write_text("".join(f"{int(time.time())} {base64.b64encode(os.fsencode(path)).decode()}\n"
                                  for path in paths), encoding="ascii")
        self.send(b"z\r")
        output = self.send(b"0\r")
        self.assertIn("número fuera de la lista".encode(), output)
        self.assertNotIn(b"\x1b[?1049l", output)
        self.send(b"\x7f")
        oversized = b"99999999999999999999999"
        output = self.send(oversized + b"\r")
        self.assertIn("número fuera de la lista".encode(), output)
        self.assertNotIn(b"\x1b[?1049l", output)
        self.send(b"\x7f" * len(oversized))
        output = self.send(b"99\r")
        self.assertIn("número fuera de la lista".encode(), output)
        self.assertNotIn(b"\x1b[?1049l", output)
        self.assertEqual(os.readlink(f"/proc/{self.process.pid}/cwd"), str(self.directory))
        output = self.send(b"\x7f\x7f12")
        self.assertIn("Número: 12".encode(), output)
        output = self.send(b"\r")
        self.assertIn(b"\x1b[?1049l", output)
        self.assertEqual(os.readlink(f"/proc/{self.process.pid}/cwd"), str(paths[11]))
        self.assertFalse((self.directory / "opened-directories").exists())
        self.assertIn(base64.b64encode(os.fsencode(paths[11])), visits.read_bytes())

    def test_z_without_terminal_lists_without_opening(self):
        visits = self.directory / ".local/state/nieves-terminal/directories"
        visits.parent.mkdir(parents=True)
        encoded = base64.b64encode(os.fsencode(self.directory / "photos")).decode()
        visits.write_text(f"{int(time.time())} {encoded}\n", encoding="ascii")
        environment = os.environ.copy()
        for name in ("XDG_CONFIG_HOME", "XDG_DATA_HOME", "XDG_STATE_HOME", "NIEVES_PROFILE"):
            environment.pop(name, None)
        environment.update(HOME=str(self.directory), PATH=str(self.bin_directory))
        result = subprocess.run([str(ROOT / "build/nieves-shell")], cwd=self.directory,
                                env=environment, input=b"z\n", capture_output=True, timeout=5, check=True)
        self.assertIn(os.fsencode(self.directory / "photos"), result.stdout)
        self.assertFalse((self.directory / "opened-directories").exists())

    def test_z_reports_unavailable_file_manager(self):
        visits = self.directory / ".local/state/nieves-terminal/directories"
        visits.parent.mkdir(parents=True)
        encoded = base64.b64encode(os.fsencode(self.directory / "photos")).decode()
        visits.write_text(f"{int(time.time())} {encoded}\n", encoding="ascii")
        (self.bin_directory / "file-manager").unlink()
        self.send(b"z\r")
        output = self.send(b"\r")
        self.assertIn(b"z: no hay un administrador de archivos predeterminado disponible", output)
        self.assertNotIn(b"\x1b[?1049l", output)
        output = self.send(b"q")
        self.assertIn(b"\x1b]133;D;1\x07", output)
        self.assertEqual(os.readlink(f"/proc/{self.process.pid}/cwd"), str(self.directory))

    def test_cd_option_terminator(self):
        target = self.directory / "-l"
        target.mkdir()
        self.assertIn(b"\x1b]133;D;2\x07", self.send(b"cd -l\r"))
        self.assertIn(b"\x1b]133;D;0\x07", self.send(b"cd -- -l\r"))
        self.assertIn(os.fsencode(target), ANSI.sub(b"", self.send(b"/bin/pwd\r")))
        self.assertIn(b"\x1b]133;D;0\x07", self.send(b"cd --\r"))
        self.assertIn(os.fsencode(self.directory), ANSI.sub(b"", self.send(b"/bin/pwd\r")))

    def test_z_numbered_lists_help_and_selection(self):
        alpha = self.directory / "alpha directory"
        beta = self.directory / "beta directory"
        alpha.mkdir()
        beta.mkdir()
        visits = self.directory / ".local/state/nieves-terminal/directories"
        visits.parent.mkdir(parents=True)
        now = int(time.time())
        encode = lambda path: base64.b64encode(os.fsencode(path)).decode()
        visits.write_text(f"{now} {encode(alpha)}\n{now} {encode(alpha)}\n{now} {encode(beta)}\n"
                          f"{now - 7200} {encode('/old/only')}\n", encoding="ascii")
        help_output = self.send(b"z -h\r")
        self.assertIn(b"z NUMBER", help_output)
        self.assertIn(b"\x1b]133;D;0\x07", help_output)
        output = ANSI.sub(b"", self.send(b"z 1h\r"))
        self.assertIn(b"1  (2 visitas)  " + os.fsencode(alpha), output)
        self.assertIn(b"2  (1 visita)  " + os.fsencode(beta), output)
        self.assertNotIn(b"/old/only", output)
        with visits.open("a", encoding="ascii") as history:
            history.write(f"{now} {encode(beta)}\n{now} {encode(beta)}\n{now} {encode(beta)}\n")
        self.assertIn(os.fsencode(alpha), ANSI.sub(b"", self.send(b"z 1\r")))
        self.assertIn(os.fsencode(alpha), ANSI.sub(b"", self.send(b"/bin/pwd\r")))
        output = ANSI.sub(b"", self.send(b"z -l 1h\r"))
        self.assertIn(b"1  (4 visitas)  " + os.fsencode(beta), output)
        self.assertIn(os.fsencode(alpha), ANSI.sub(b"", self.send(b"z 2\r")))
        self.assertIn(os.fsencode(alpha), ANSI.sub(b"", self.send(b"/bin/pwd\r")))
        self.assertIn(b"\x1b]133;D;2\x07", self.send(b"z 0\r"))
        self.assertIn(b"\x1b]133;D;1\x07", self.send(b"z 99\r"))
        self.assertIn(b"\x1b]133;D;2\x07", self.send(b"z -unknown\r"))

    def test_z_selection_errors_and_numeric_search(self):
        visits = self.directory / ".local/state/nieves-terminal/directories"
        self.assertIn(b"\x1b]133;D;0\x07", self.send(b"z --help\r"))
        self.assertFalse(visits.exists())
        self.assertIn(b"\x1b]133;D;1\x07", self.send(b"z 1\r"))
        numeric = self.directory / "12345"
        numeric.mkdir()
        visits.parent.mkdir(parents=True, exist_ok=True)
        encoded = base64.b64encode(os.fsencode(numeric)).decode()
        visits.write_text(f"{int(time.time())} {encoded}\n", encoding="ascii")
        self.assertIn(os.fsencode(numeric), ANSI.sub(b"", self.send(b"z 1\r")))
        self.assertIn(os.fsencode(numeric), ANSI.sub(b"", self.send(b"/bin/pwd\r")))
        self.assertIn(b"\x1b]133;D;0\x07", self.send(b"z -- 12345\r"))
        self.send(b"z -l\r")
        self.send(b"cd /\r")
        numeric.rmdir()
        self.assertIn(b"\x1b]133;D;1\x07", self.send(b"z 1\r"))
        for command in (b"z -o\r", b"z -o abc\r", b"z 999999999999999999999999\r", b"z -- ''\r"):
            self.assertIn(b"\x1b]133;D;2\x07", self.send(command))
        visits.unlink()
        self.assertIn(b"no hay directorios registrados", self.send(b"z -l\r"))
        self.assertIn(b"\x1b]133;D;1\x07", self.send(b"z 1\r"))

    def test_z_expires_old_visits_and_records_successful_jumps(self):
        target = self.directory / "target folder"
        target.mkdir()
        visits = self.directory / ".local/state/nieves-terminal/directories"
        visits.parent.mkdir(parents=True)
        now = int(time.time())
        encoded = base64.b64encode(os.fsencode(target)).decode()
        expired = f"{now - 86401} {encoded}\n"
        recent = f"{now - 60} {encoded}\n"
        visits.write_text(expired + recent + expired, encoding="ascii")
        self.assertIn(b"\x1b]133;D;0\x07", self.send(b"z -h\r"))
        self.assertEqual(visits.read_text(encoding="ascii"), expired + recent + expired)
        output = ANSI.sub(b"", self.send(b"z -l\r"))
        self.assertEqual(visits.read_text(encoding="ascii"), recent)
        self.assertIn(b"1  (1 visita)  " + os.fsencode(target), output)
        self.assertIn(b"\x1b]133;D;0\x07", self.send(b"z 1\r"))
        self.assertEqual(len(visits.read_text(encoding="ascii").splitlines()), 2)
        self.assertIn(b"\x1b]133;D;0\x07", self.send(b"z trgt\r"))
        self.assertEqual(len(visits.read_text(encoding="ascii").splitlines()), 3)
        self.assertIn(b"\x1b]133;D;1\x07", self.send(b"z not-found\r"))
        self.assertEqual(len(visits.read_text(encoding="ascii").splitlines()), 3)
        output = ANSI.sub(b"", self.send(b"z -l\r"))
        self.assertIn(b"1  (3 visitas)  " + os.fsencode(target), output)
        visits.write_text(expired, encoding="ascii")
        self.assertIn(b"\x1b]133;D;1\x07", self.send(b"z 1\r"))
        self.assertEqual(visits.read_text(encoding="ascii"), "")

    def test_z_concurrent_cleanup_and_jumps(self):
        target = self.directory / "target"
        target.mkdir()
        visits = self.directory / ".local/state/nieves-terminal/directories"
        visits.parent.mkdir(parents=True)
        now = int(time.time())
        encoded = base64.b64encode(os.fsencode(target)).decode()
        visits.write_text(f"{now - 86401} {encoded}\n{now} {encoded}\n", encoding="ascii")
        environment = os.environ.copy()
        for name in ("XDG_CONFIG_HOME", "XDG_STATE_HOME", "NIEVES_PROFILE"):
            environment.pop(name, None)
        environment.update(HOME=str(self.directory), PATH=str(self.bin_directory))
        processes = [subprocess.Popen([str(ROOT / "build/nieves-shell")], cwd=self.directory,
                                      env=environment, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                      stderr=subprocess.PIPE) for _ in range(4)]
        with visits.open("r+") as locked:
            fcntl.flock(locked, fcntl.LOCK_EX)
            for process in processes:
                process.stdin.write(b"z -- target\n" * 20)
                process.stdin.close()
                process.stdin = None
            fcntl.flock(locked, fcntl.LOCK_UN)
        for process in processes:
            stdout, stderr = process.communicate(timeout=15)
            self.assertEqual(process.returncode, 0, (stdout, stderr))
        records = visits.read_text(encoding="ascii").splitlines()
        self.assertEqual(len(records), 81)
        self.assertTrue(all(record.split(" ", 1)[1] == encoded for record in records))
        self.assertTrue(all(int(record.split(" ", 1)[0]) >= now - 60 for record in records))

    def test_indicator_color_warning(self):
        (self.directory / "theme.conf").write_text(
            "tab_indicator_color=#ff0001\nstatus_error_color=red\n", encoding="utf-8"
        )
        environment = os.environ.copy()
        environment.pop("NIEVES_PROFILE", None)
        environment.update(HOME=str(self.directory), PATH=str(self.bin_directory))
        result = subprocess.run([str(ROOT / "build/nieves-shell")], cwd=self.directory,
                                env=environment, input=b"", capture_output=True, check=True)
        self.assertIn(b"tab_indicator_color es similar a status_error_color", result.stderr)

    def test_nt_runs_external_launcher(self):
        (self.bin_directory / "nt").symlink_to("/usr/bin/true")
        self.assertIn(b"\x1b]133;D;0\x07", self.send(b"nt\r"))
        self.assertIn(b"\x1b]133;D;1\x07", self.send(b"nt --reload\r"))

    def test_fnote_capture_from_shell(self):
        config = self.directory / ".config/nieves-terminal/nieves.conf"
        config.parent.mkdir(parents=True, exist_ok=True)
        config.write_text(f"fnote_dir = {self.directory}\n", encoding="utf-8")
        output = self.send(b'fnote --run "printf capture-pty; exit 7"\r')
        self.assertIn(b"\x1b]133;D;7\x07", output)
        note_directory = self.directory / self.directory.name
        notes = list(note_directory.glob("*.md"))
        self.assertEqual(len(notes), 1)
        contents = notes[0].read_text(encoding="utf-8")
        self.assertIn(f"<!-- fnote: [capture=7] {self.directory} -->", contents)
        self.assertIn("- inicio: ", contents)
        self.assertIn("✗ código 7", contents)
        self.assertIn("capture-pty", contents)
        output = ANSI.sub(b"", self.send(b"fnote -f capture-pty\r"))
        self.assertRegex(output, rb"1:\d+: capture-pty")
        self.assertIn(b"\x1b]133;D;0\x07", self.send(b'fnote -c "notas rapidas"\r'))
        self.assertEqual(len(list(note_directory.glob("notas-rapidas-*.md"))), 1)
        self.assertIn(b"\x1b]133;D;0\x07", self.send(b'fnote --run "printf named-capture" -c node\r'))
        named = list(note_directory.glob("node-*.md"))
        self.assertEqual(len(named), 1)
        self.assertIn("named-capture", named[0].read_text(encoding="utf-8"))

    @unittest.skipUnless(PDFTOPPM, "Poppler no está instalado")
    def test_preview_renders_pdf(self):
        (self.bin_directory / "pdftoppm").symlink_to(PDFTOPPM)
        bash = shutil.which("bash")
        if bash:
            (self.bin_directory / "bash").symlink_to(bash)
        objects = [
            b"<< /Type /Catalog /Pages 2 0 R >>",
            b"<< /Type /Pages /Kids [3 0 R] /Count 1 >>",
            b"<< /Type /Page /Parent 2 0 R /MediaBox [0 0 50 50] /Contents 4 0 R >>",
            b"<< /Length 0 >>\nstream\n\nendstream",
        ]
        pdf = bytearray(b"%PDF-1.4\n")
        offsets = [0]
        for index, content in enumerate(objects, 1):
            offsets.append(len(pdf))
            pdf.extend(f"{index} 0 obj\n".encode() + content + b"\nendobj\n")
        xref = len(pdf)
        pdf.extend(f"xref\n0 {len(offsets)}\n0000000000 65535 f \n".encode())
        for offset in offsets[1:]:
            pdf.extend(f"{offset:010d} 00000 n \n".encode())
        pdf.extend(f"trailer\n<< /Size {len(offsets)} /Root 1 0 R >>\nstartxref\n{xref}\n%%EOF\n".encode())
        (self.directory / "page.pdf").write_bytes(pdf)
        output = self.send(b"preview -- ~/page.pdf\r")
        self.assertIn(b"\x1b]133;D;0\x07", output)
        self.assertIn("▀".encode(), output)
        (self.bin_directory / "pdftoppm").unlink()
        output = self.send(b"preview page.pdf\r")
        self.assertIn(b"\x1b]133;D;1\x07", output)
        self.assertIn(b"no se pudo convertir el PDF", output)

    @unittest.skipUnless(shutil.which("pdftoppm", path=os.defpath), "Poppler no está instalado en la ruta del sistema")
    def test_preview_renders_pdf_with_path_wrapper(self):
        wrapper_directory = self.directory / "wrapper-bin"
        wrapper_directory.mkdir()
        wrapper = wrapper_directory / "pdftoppm"
        wrapper.write_text('#!/bin/sh\ndirname "$0" >/dev/null || exit 1\nexit 1\n', encoding="utf-8")
        wrapper.chmod(0o755)
        environment = os.environ.copy()
        environment["PATH"] = str(wrapper_directory) + os.pathsep + environment.get("PATH", "")
        result = subprocess.run(
            [sys.executable, "-m", "unittest", "tests.test_completion.CompletionTests.test_preview_renders_pdf"],
            cwd=ROOT, env=environment, capture_output=True, timeout=15,
        )
        self.assertEqual(result.returncode, 0, (result.stdout, result.stderr))

    @unittest.skipUnless(shutil.which("git"), "git no está instalado")
    def test_prompt_shows_current_git_branch_in_subdirectories(self):
        git = shutil.which("git")
        (self.bin_directory / "git").symlink_to(git)
        subprocess.run([git, "init", "-q", "-b", "refact/ui-admin-users", str(self.directory)], check=True)
        config = self.directory / ".config" / "nieves-terminal"
        config.mkdir(parents=True)
        (config / "theme.conf").write_text("git_branch_color=#719dcd\ngit_branch_font_weight=bold\n", encoding="utf-8")
        output = self.send(b"profile -p config\r")
        self.assertIn(b"\x1b[38;2;113;157;205m\x1b[1m(refact/ui-admin-users)\x1b[0m", output)
        (config / "theme.conf").write_text("git_branch_color=red\ngit_branch_font_weight=normal\n", encoding="utf-8")
        output = self.send(b"profile -p config\r")
        self.assertIn(b"\x1b[31m(refact/ui-admin-users)\x1b[0m", output)
        output = ANSI.sub(b"", self.send(b"\r"))
        self.assertIn(b" (refact/ui-admin-users) ", output)
        output = ANSI.sub(b"", self.send(b"cd photos\r"))
        self.assertIn(b" (refact/ui-admin-users) ", output)
        subprocess.run([git, "-C", str(self.directory), "symbolic-ref", "HEAD", "refs/heads/another"], check=True)
        output = ANSI.sub(b"", self.send(b"\r"))
        self.assertIn(b" (another) ", output)
        subprocess.run([git, "-C", str(self.directory), "-c", "user.name=Test", "-c", "user.email=test@example.com",
                "commit", "-q", "--allow-empty", "-m", "test"], check=True)
        subprocess.run([git, "-C", str(self.directory), "checkout", "-q", "--detach"], check=True)
        commit = subprocess.check_output([git, "-C", str(self.directory), "rev-parse", "HEAD"]).strip()[:7]
        output = ANSI.sub(b"", self.send(b"\r"))
        self.assertIn(b" (" + commit + b") ", output.split(b"\r\n")[-1])
        output = ANSI.sub(b"", self.send(b"cd /\r"))
        self.assertNotIn(b" (another) ", output.split(b"\r\n")[-1])

    @unittest.skipUnless(shutil.which("git"), "git no está instalado")
    def test_prompt_git_worktree_submodule_and_dirty(self):
        git = shutil.which("git")
        (self.bin_directory / "git").symlink_to(git)
        repository = self.directory / "photos"
        source = self.directory / "source"
        source.mkdir()
        for path, branch in ((repository, "main"), (source, "subbranch")):
            subprocess.run([git, "init", "-q", "-b", branch, str(path)], check=True)
            (path / "tracked").write_text("initial\n", encoding="utf-8")
            subprocess.run([git, "-C", str(path), "add", "tracked"], check=True)
            subprocess.run([git, "-C", str(path), "-c", "user.name=Test", "-c", "user.email=test@example.com",
                            "commit", "-q", "-m", "test"], check=True)
        subprocess.run([git, "-C", str(repository), "worktree", "add", "-q", "-b", "workbranch",
                        str(self.directory / "worktree")], check=True)
        subprocess.run([git, "-C", str(repository), "-c", "protocol.file.allow=always", "submodule", "add", "-q",
                        str(source), "module"], check=True)
        self.assertTrue((self.directory / "worktree" / ".git").is_file())
        self.assertTrue((repository / "module" / ".git").is_file())
        output = ANSI.sub(b"", self.send(b"cd worktree\r"))
        self.assertIn(b" (workbranch) ", output)
        (self.directory / "worktree" / "newfile").touch()
        self.assertNotIn(b"(workbranch*)", ANSI.sub(b"", self.send(b"\r")))
        config = self.directory / ".config" / "nieves-terminal"
        config.mkdir(parents=True)
        (config / "theme.conf").write_text("git_section_color=red\ngit_show_dirty=true\n", encoding="utf-8")
        output = self.send(b"profile -p config\r")
        self.assertIn(b"\x1b[31m(workbranch*)\x1b[0m", output)
        (self.directory / "worktree" / "newfile").unlink()
        self.assertIn(b"(workbranch)", ANSI.sub(b"", self.send(b"\r")))
        output = ANSI.sub(b"", self.send(b"cd ../photos/module\r"))
        self.assertIn(b"(subbranch)", output)
        (repository / "module" / "tracked").write_text("changed\n", encoding="utf-8")
        self.assertIn(b"(subbranch*)", ANSI.sub(b"", self.send(b"\r")))
        subprocess.run([git, "-C", str(repository / "module"), "add", "tracked"], check=True)
        self.assertIn(b"(subbranch*)", ANSI.sub(b"", self.send(b"\r")))

    @unittest.skipUnless(shutil.which("git"), "git no está instalado")
    def test_prompt_git_ahead_behind(self):
        git = shutil.which("git")
        (self.bin_directory / "git").symlink_to(git)

        def run_git(*arguments):
            subprocess.run([git, "-C", str(self.directory), *arguments], check=True,
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

        def commit(message):
            run_git("-c", "user.name=Test", "-c", "user.email=test@example.com",
                    "commit", "-q", "--allow-empty", "-m", message)

        def prompt():
            return ANSI.sub(b"", self.send(b"\r")).split(b"\r\n")[-1]

        run_git("init", "-q", "-b", "main")
        commit("initial")
        self.assertIn(b"(main)", prompt())
        run_git("branch", "upstream")
        run_git("branch", "--set-upstream-to=upstream", "main")
        self.assertIn(b"(main)", prompt())
        commit("ahead")
        self.assertIn("(main ↑1)".encode(), prompt())
        run_git("checkout", "-q", "upstream")
        run_git("branch", "--set-upstream-to=main", "upstream")
        self.assertIn("(upstream ↓1)".encode(), prompt())
        commit("behind")
        run_git("checkout", "-q", "main")
        self.assertIn("(main ↑1 ↓1)".encode(), prompt())
        config = self.directory / ".config" / "nieves-terminal"
        config.mkdir(parents=True)
        (config / "theme.conf").write_text(
            "git_show_dirty=true\ngit_branch_color=blue\ngit_ahead_color=red\ngit_behind_color=cyan\n",
            encoding="utf-8",
        )
        output = self.send(b"profile -p config\r")
        self.assertIn("(main* ↑1 ↓1)".encode(), ANSI.sub(b"", output))
        self.assertIn(b"\x1b[31m" + " ↑1".encode(), output)
        self.assertIn(b"\x1b[36m" + " ↓1".encode(), output)
        (config / "theme.conf").write_text("git_show_ahead_behind=false\n", encoding="utf-8")
        self.assertIn(b"(main)", ANSI.sub(b"", self.send(b"profile -p config\r")))
        (config / "theme.conf").write_text("git_show_ahead_behind=true\n", encoding="utf-8")
        self.send(b"profile -p config\r")
        run_git("checkout", "-q", "upstream")
        run_git("branch", "--set-upstream-to=main", "upstream")
        self.assertIn("(upstream ↑1 ↓1)".encode(), prompt())
        run_git("checkout", "-q", "--detach")
        detached = prompt()
        self.assertNotIn("↑".encode(), detached)
        self.assertNotIn("↓".encode(), detached)

    def test_prompt_git_queries_share_deadline(self):
        git = self.bin_directory / "git"
        def fake_git(count_delay):
            git.write_text(
                "#!/bin/sh\ncase \"$1\" in\n"
                "symbolic-ref) printf 'main\\n';;\n"
                "--no-optional-locks) /bin/sleep 0.12;;\n"
                f"rev-list) /bin/sleep {count_delay}; printf '1\\t1\\n';;\n"
                "esac\n",
                encoding="utf-8",
            )

        fake_git("0.16")
        git.chmod(0o755)
        config = self.directory / ".config" / "nieves-terminal"
        config.mkdir(parents=True)
        (config / "theme.conf").write_text("git_show_dirty=true\n", encoding="utf-8")
        started = time.monotonic()
        output = ANSI.sub(b"", self.send(b"profile -p config\r"))
        self.assertLess(time.monotonic() - started, 1.2)
        self.assertIn(b"(main)", output)
        self.assertNotIn("↑".encode(), output)
        git.write_text("#!/bin/sh\n/bin/sleep 5\n", encoding="utf-8")
        started = time.monotonic()
        output = ANSI.sub(b"", self.send(b"\r").split(b"\x1b[?2004h")[-1])
        self.assertLess(time.monotonic() - started, 1.2)
        self.assertNotIn(b"(main)", output)
        self.assertNotIn("↓".encode(), output)
        fake_git("5")
        started = time.monotonic()
        output = ANSI.sub(b"", self.send(b"\r"))
        self.assertLess(time.monotonic() - started, 1.2)
        self.assertIn(b"(main)", output)
        self.assertNotIn("↑".encode(), output)

    def test_prompt_exit_status_and_duration(self):
        def prompt(command):
            return self.send(command + b"\r").split(b"\x1b[?2004h")[-1]

        self.assertIn("[✗ 37]".encode(), ANSI.sub(b"", prompt(b"/bin/sh -c 'exit 37'")))
        self.assertIn("[✗ 1]".encode(), ANSI.sub(b"", prompt(b"cd /does-not-exist-nieves")))
        self.assertIn("[✗ 1]".encode(), ANSI.sub(b"", prompt(b"alias -i noexiste")))
        prompt(b'alias -c fallo "/bin/sh -c \'exit 23\'"')
        self.assertIn("[✗ 23]".encode(), ANSI.sub(b"", prompt(b"fallo")))
        self.assertIn("[✗ 130]".encode(), ANSI.sub(b"", prompt(b"/bin/sh -c 'exit 130'")))
        for signal_name in ("INT", "TERM", "SEGV", "KILL"):
            command = f"kill -{signal_name} $$".encode()
            self.assertIn(f"[✗ {signal_name}]".encode(), ANSI.sub(b"", prompt(command)))
        self.assertNotIn("[✗".encode(), ANSI.sub(b"", prompt(b"")))
        self.assertNotIn("[✓".encode(), ANSI.sub(b"", prompt(b"/bin/true")))

        config = self.directory / ".config" / "nieves-terminal"
        config.mkdir(parents=True, exist_ok=True)
        (config / "theme.conf").write_text(
            "status_min_duration=0.1\nstatus_ok_color=cyan\nstatus_error_color=#123456\n", encoding="utf-8"
        )
        prompt(b"profile -p config")
        output = prompt(b"/bin/sleep 0.2")
        self.assertRegex(output, rb"\x1b\[36m ?\[\xe2\x9c\x93 0\.[2-9]s\]")
        output = prompt(b"/bin/sh -c '/bin/sleep 0.2; exit 7'")
        self.assertRegex(output, rb"\x1b\[38;2;18;52;86m ?\[\xe2\x9c\x97 7 \xc2\xb7 0\.[2-9]s\]")
        (config / "theme.conf").write_text("status_show=false\n", encoding="utf-8")
        prompt(b"profile -p config")
        self.assertNotIn("[✗".encode(), ANSI.sub(b"", prompt(b"/bin/false")))

    def test_prompt_interrupts_foreground_process(self):
        child, master = pty.fork()
        if child == 0:
            os.chdir(self.directory)
            environment = os.environ.copy()
            environment.update(HOME=str(self.directory), PATH=str(self.bin_directory))
            environment.pop("NIEVES_PROFILE", None)
            environment.pop("XDG_CONFIG_HOME", None)
            os.execve(str(ROOT / "build/nieves-shell"), ["nieves-shell"], environment)

        def read_until(marker):
            output = bytearray()
            deadline = time.monotonic() + 5
            while marker not in output and time.monotonic() < deadline:
                if select.select([master], [], [], max(0, deadline - time.monotonic()))[0]:
                    output.extend(os.read(master, 65536))
            self.assertIn(marker, output)
            return bytes(output)

        try:
            read_until(b"\x1b[?2004h")
            os.write(master, b"/bin/sh -c 'printf READY; exec /bin/sleep 10'\r")
            read_until(b"\x1b]133;C\x07READY")
            os.write(master, b"\x03")
            output = read_until(b"\x1b[?2004h")
            output += self.read_pty_prompt(master)
            self.assertIn("[✗ INT]".encode(), ANSI.sub(b"", output))
        finally:
            os.kill(child, 9)
            os.waitpid(child, 0)
            os.close(master)

    def read_pty_prompt(self, master):
        output = bytearray()
        while select.select([master], [], [], 0.3)[0]:
            output.extend(os.read(master, 65536))
        return bytes(output)

    @unittest.skipUnless(shutil.which("git"), "git no está instalado")
    def test_prompt_git_rebase_conflict(self):
        git = shutil.which("git")
        (self.bin_directory / "git").symlink_to(git)
        repository = self.directory / "photos"
        subprocess.run([git, "init", "-q", "-b", "main", str(repository)], check=True)
        def run_git(*args, check=True):
            return subprocess.run([git, "-C", str(repository), "-c", "user.name=Test", "-c",
                                   "user.email=test@example.com", *args], check=check, capture_output=True)
        (repository / "tracked").write_text("base\n", encoding="utf-8")
        run_git("add", "tracked")
        run_git("commit", "-q", "-m", "base")
        run_git("checkout", "-q", "-b", "feature")
        (repository / "tracked").write_text("feature\n", encoding="utf-8")
        run_git("commit", "-q", "-am", "feature")
        run_git("checkout", "-q", "main")
        (repository / "tracked").write_text("main\n", encoding="utf-8")
        run_git("commit", "-q", "-am", "main")
        run_git("checkout", "-q", "feature")
        self.assertNotEqual(run_git("rebase", "main", check=False).returncode, 0)
        commit = run_git("rev-parse", "HEAD").stdout.strip()[:7]
        output = ANSI.sub(b"", self.send(b"cd photos\r"))
        self.assertIn(b" (" + commit + b") ", output)

    def test_control_arrows_move_between_words(self):
        self.send(b"/bin/echo uno   dos tres")
        self.send(b"\x1b[1;5DX\x1b[1;5D\x1b[1;5DY\x1b[1;5CZ")
        output = ANSI.sub(b"", self.send(b"\r"))
        self.assertIn(b"\x1b[?2004luno YdosZ Xtres\r\n", output)
        self.assertNotIn(b"5D", output)
        self.assertNotIn(b"5C", output)

    def test_control_arrows_handle_boundaries_and_utf8(self):
        for left, right in ((b"\x1b[1;5D", b"\x1b[1;5C"), (b"\x1b[5D", b"\x1b[5C")):
            with self.subTest(left=left, right=right):
                self.send("/bin/echo   café   dos".encode("utf-8"))
                self.send(b"\x1b[1~" + left + right + right + b"!" + right + b"?" + right)
                output = ANSI.sub(b"", self.send(b"\r"))
                self.assertIn(b"\x1b[?2004lcaf\xc3\xa9! dos?\r\n", output)

    def test_modified_arrow_sequences_do_not_insert_text(self):
        self.send(b"/bin/echo ok")
        output = ANSI.sub(b"", self.send(b"\x1b[1;2D\r"))
        self.assertIn(b"\x1b[?2004lok\r\n", output)

    def test_control_delete_removes_next_word_and_preserves_suffix(self):
        self.send(b"/bin/echo uno   dos tres")
        self.send(b"\x01" + b"\x1b[C" * 10)
        output = ANSI.sub(b"", self.send(b"\x1b[3;5~"))
        self.assertIn(b"/bin/echo    dos tres", output)
        output = ANSI.sub(b"", self.send(b"\x1b[3;5~"))
        self.assertIn(b"/bin/echo  tres", output)
        self.send(b"\x05")
        output = ANSI.sub(b"", self.send(b"\x1b[3;5~!\r"))
        self.assertIn(b"\x1b[?2004ltres!\r\n", output)
        self.send(b"/bin/echo abc")
        self.send(b"\x01" + b"\x1b[C" * 10)
        output = ANSI.sub(b"", self.send(b"\x1b[3~\r"))
        self.assertIn(b"\x1b[?2004lbc\r\n", output)
        self.send("/bin/echo café fin".encode("utf-8"))
        self.send(b"\x01" + b"\x1b[C" * 10)
        output = ANSI.sub(b"", self.send(b"\x1b[3;2~\x1b[3;5~\r"))
        self.assertIn(b"\x1b[?2004lfin\r\n", output)

    def test_control_backspace_removes_previous_word_and_preserves_suffix(self):
        self.send(b"/bin/echo uno   dos tres")
        self.send(b"\x01" + b"\x1b[C" * 19)
        output = ANSI.sub(b"", self.send(b"\x08"))
        self.assertIn(b"/bin/echo uno    tres", output)
        output = ANSI.sub(b"", self.send(b"\x17"))
        self.assertIn(b"/bin/echo  tres", output)
        output = ANSI.sub(b"", self.send(b"\r"))
        self.assertIn(b"\x1b[?2004ltres\r\n", output)
        self.send(b"/bin/echo abc")
        output = ANSI.sub(b"", self.send(b"\x7f\r"))
        self.assertIn(b"\x1b[?2004lab\r\n", output)
        self.send(b"/bin/stty erase '^H'\r")
        self.send(b"/bin/echo uno dos")
        output = ANSI.sub(b"", self.send(b"\x08"))
        self.assertIn(b"/bin/echo uno do", output)
        output = ANSI.sub(b"", self.send(b"\x7f\r"))
        self.assertIn(b"\x1b[?2004luno\r\n", output)

    def test_alias_completion_updates_and_deduplicates(self):
        self.send(b'alias -c conectar_vpn "/bin/true"\r')
        output = ANSI.sub(b"", self.send(b"conec\t"))
        self.assertIn(b"conectar_vpn", output)
        self.send(b"\x15/bin/echo conec")
        self.assertNotIn(b"conectar_vpn", ANSI.sub(b"", self.send(b"\t")))
        self.send(b"\x15./conec")
        self.assertNotIn(b"conectar_vpn", ANSI.sub(b"", self.send(b"\t")))
        self.send(b"\x15/bin/true; conec")
        self.assertIn(b"conectar_vpn", ANSI.sub(b"", self.send(b"\t")))
        self.send(b"\x15")
        self.send(b'alias -c demo-alpha "/bin/true"\r')
        self.send(b'alias -c demo-extra "/bin/true"\r')
        self.send(b"demo\t")
        output = self.send(b"\t\t")
        self.assertEqual(output.count(b"  demo-alpha"), 1)
        self.assertIn(b"  demo-extra", output)
        self.send(b"\x15alias -rm conectar_vpn\r")
        output = ANSI.sub(b"", self.send(b"conec\t"))
        self.assertNotIn(b"conectar_vpn", output)

    def test_internal_and_unique_executable(self):
        output = self.send(b"ic\t")
        self.assertIn(b"icat", ANSI.sub(b"", output))
        self.send(b"\x15")
        output = self.send(b"  ic\t")
        self.assertIn(b"  icat", ANSI.sub(b"", output))
        self.send(b"\x15")
        output = self.send(b"alo\t")
        self.assertIn(b"alone", ANSI.sub(b"", output))

    def test_common_prefix_and_double_tab_preserve_ghost(self):
        self.send(b"icat ph")
        output = self.send(b"\t")
        self.assertIn(b"icat photo", ANSI.sub(b"", output))
        output = self.send(b"\t")
        self.assertIn(b"  photo-a.png", output)
        self.assertIn(b"  photo-b.png", output)
        self.assertIn(b"  photos/", output)
        before_menu = ANSI.sub(b"", output).split(b"\r\n  photo-a.png", 1)[0]
        self.assertNotIn(b"secret.png", before_menu)
        self.assertIn(b"secret.png", output)

    def test_executable_candidates_and_history_right_arrow(self):
        self.send(b"demo")
        output = self.send(b"\t")
        self.assertIn(b"demo-", ANSI.sub(b"", output))
        output = self.send(b"\t")
        self.assertIn(b"  demo-alpha", output)
        self.assertIn(b"  demo-beta", output)
        self.send(b"\x15")
        self.send(b"demo")
        output = self.send(b"\x1b[C")
        self.assertIn(b"demo historical command", ANSI.sub(b"", output))

    def test_enter_clears_unaccepted_history_suggestion(self):
        output = self.send(b"ic")
        self.assertIn(b"at photo-secret.png", output)
        output = self.send(b"\r")
        command_line = output.split(b"\r\n", 1)[0].rstrip(b"\r")
        self.assertIn(b"\x1b[2K", command_line)
        self.assertTrue(ANSI.sub(b"", command_line).endswith(b"ic"))
        self.assertNotIn(b"photo-secret.png", command_line)
        self.assertIn(b"ic: not found", output)
        self.assertEqual((self.directory / ".nieves_history").read_text().splitlines()[-1], "ic")

    def test_enter_keeps_accepted_history_suggestion(self):
        self.send(b"icat ph")
        self.send(b"\x1b[C")
        output = self.send(b"\r")
        command_line = output.split(b"\r\n", 1)[0].rstrip(b"\r")
        self.assertIn(b"\x1b[2K", command_line)
        self.assertTrue(ANSI.sub(b"", command_line).endswith(b"icat photo-secret.png"))
        self.assertEqual((self.directory / ".nieves_history").read_text().splitlines()[-1],
                         "icat photo-secret.png")

    def test_tab_streak_resets_after_other_key(self):
        self.send(b"demo\t")
        self.send(b"\x1b[D\x1b[C")
        output = self.send(b"\t")
        self.assertNotIn(b"  demo-alpha", output)
        output = self.send(b"\t")
        self.assertIn(b"  demo-alpha", output)

    def test_complete_directory_and_preserve_suffix(self):
        self.send(b"icat photos")
        output = self.send(b"\t")
        self.assertIn(b"icat photos/", ANSI.sub(b"", output))
        self.send(b"\x15icat ph tail\x1b[D\x1b[D\x1b[D\x1b[D\x1b[D")
        output = self.send(b"\t")
        self.assertIn(b"icat photo tail", ANSI.sub(b"", output))

    def test_common_prefix_does_not_split_utf8(self):
        self.send(b"icat caf")
        output = self.send(b"\t")
        self.assertEqual(output, b"")
        output = self.send(b"\t")
        self.assertIn("caf\u00e9".encode(), output)
        self.assertIn("caf\u00ea".encode(), output)
        output.decode("utf-8")

    def test_complete_special_characters_without_execution(self):
        (self.directory / "report ;$(touch INJECTED).txt").touch()
        output = self.send(b"/bin/printf '%s\\n' rep\t")
        self.assertIn(b"report\\ \\;\\$\\(touch\\ INJECTED\\).txt", ANSI.sub(b"", output))
        self.assertFalse((self.directory / "INJECTED").exists())
        output = self.send(b"\r")
        self.assertIn(b"report ;$(touch INJECTED).txt\r\n", output)
        self.assertFalse((self.directory / "INJECTED").exists())

    def test_complete_quoted_and_escaped_paths(self):
        (self.directory / "space folder").mkdir()
        (self.directory / "space folder" / "it's $fine.txt").touch()
        output = self.send(b"/bin/echo space\t")
        self.assertIn(b"space\\ folder/", ANSI.sub(b"", output))
        output = self.send(b"it\t")
        self.assertIn(b"it\\'s\\ \\$fine.txt", ANSI.sub(b"", output))
        self.send(b"\x15")
        output = self.send(b"/bin/echo 'space folder/it\t")
        self.assertIn(b"it'\\''s $fine.txt", ANSI.sub(b"", output))
        output = self.send(b"'\r")
        self.assertIn(b"space folder/it's $fine.txt\r\n", output)

    def test_completed_paths_work_with_internal_commands(self):
        (self.directory / "space folder").mkdir()
        (self.directory / "space folder" / "image name.png").touch()
        self.send(b"cd space\t\r")
        output = self.send(b"/bin/pwd\r")
        self.assertIn(str(self.directory / "space folder").encode(), output)
        self.send(b"icat image\t")
        output = self.send(b"\r")
        self.assertIn(b"icat: no se pudo abrir 'image name.png'", output)
        self.assertNotIn(b"Uso:", output)

    def test_double_quoted_completion_before_closing_quote(self):
        (self.directory / 'dollar $ and "quote".txt').touch()
        self.send(b'/bin/printf "%s\\n" "dollar"\x1b[D')
        output = self.send(b"\t")
        self.assertIn(b'dollar \\$ and \\"quote\\".txt"', ANSI.sub(b"", output))
        self.send(b"\x1b[F")
        output = self.send(b"\r")
        self.assertIn(b'dollar $ and "quote".txt\r\n', output)

    def test_relative_and_home_directories(self):
        (self.directory / "folder with space").mkdir()
        self.send(b"cd ./folder\t\r")
        output = self.send(b"/bin/pwd\r")
        self.assertIn(str(self.directory / "folder with space").encode(), output)
        self.send(b"  cd ~/folder\t\r")
        output = self.send(b"/bin/pwd\r")
        self.assertIn(str(self.directory / "folder with space").encode(), output)
        (self.directory / "picture name.png").touch()
        self.send(b"icat ~/picture\t")
        output = self.send(b"\r")
        self.assertIn(str(self.directory / "picture name.png").encode(), output)
        self.assertIn(b"icat: no se pudo abrir", output)

    def test_multiple_candidates_with_spaces_and_controls(self):
        (self.directory / "report alpha").touch()
        (self.directory / "report beta").touch()
        (self.directory / "report\ncontrol").touch()
        (self.directory / "report\u009bcontrol").touch()
        output = self.send(b"/bin/echo rep\t")
        self.assertIn(b"report\\ ", ANSI.sub(b"", output))
        output = self.send(b"\t\t")
        self.assertIn(b"report alpha", output)
        self.assertIn(b"report beta", output)
        self.assertNotIn(b"report\ncontrol", output)
        self.assertNotIn("report\u009bcontrol".encode(), output)

    def test_paste_with_trailing_newline_waits_for_enter(self):
        output = self.send(b"\x1b[200~/bin/echo PASTE_EXECUTED\n\x1b[201~")
        self.assertIn(b"/bin/echo PASTE_EXECUTED", ANSI.sub(b"", output))
        self.assertNotIn(b"\x1b[?2004l", output)
        output = self.send(b"\r")
        self.assertIn(b"\x1b[?2004lPASTE_EXECUTED\r\n", ANSI.sub(b"", output))

    def test_multiline_paste_becomes_one_editable_line(self):
        self.send(b"/bin/echo tail\x1b[D\x1b[D\x1b[D\x1b[D")
        output = self.send(b"\x1b[200~hello\r\nworld\tagain\n\x1b[201~")
        self.assertIn(b"/bin/echo hello world againtail", ANSI.sub(b"", output))
        self.assertNotIn(b"\x1b[?2004l", output)
        output = self.send(b"\r")
        self.assertIn(b"\x1b[?2004lhello world againtail\r\n", ANSI.sub(b"", output))

    def test_pasted_control_characters_do_not_interrupt(self):
        output = self.send(b"\x1b[200~/bin/echo safe\x03text\n\x1b[201~")
        self.assertNotIn(b"^C", output)
        self.assertIn(b"/bin/echo safetext", ANSI.sub(b"", output))
        output = self.send(b"\r")
        self.assertIn(b"\x1b[?2004lsafetext\r\n", ANSI.sub(b"", output))

    def test_clear_notifies_graphical_image_layer_only_on_success(self):
        (self.bin_directory / "clear").symlink_to("/usr/bin/true")
        environment = os.environ.copy()
        environment.pop("XDG_CONFIG_HOME", None)
        environment.update(HOME=str(self.directory), PATH=str(self.bin_directory),
                           NIEVES_APP_SOCKET=str(self.directory / "missing-instance.sock"),
                           NIEVES_TAB_ID="00000000-0000-0000-0000-000000000001")
        master, slave = pty.openpty()
        try:
            process = subprocess.Popen(
                [str(ROOT / "build/nieves-shell")], cwd=self.directory,
                env=environment, stdin=subprocess.PIPE, stdout=slave, stderr=slave,
            )
            process.communicate(b"clear\n", timeout=3)
            self.assertEqual(process.returncode, 0)
            self.assertTrue(select.select([master], [], [], 1)[0], "clear no emitió el marcador gráfico")
            self.assertIn(b"\x1b]2;NIEVES_CLEAR_", os.read(master, 65536))
            (self.bin_directory / "clear").unlink()
            (self.bin_directory / "clear").symlink_to("/usr/bin/false")
            process = subprocess.Popen(
                [str(ROOT / "build/nieves-shell")], cwd=self.directory,
                env=environment, stdin=subprocess.PIPE, stdout=slave,
                stderr=subprocess.DEVNULL,
            )
            process.communicate(b"clear\n", timeout=3)
            self.assertEqual(process.returncode, 1)
            self.assertFalse(select.select([master], [], [], 0.1)[0])
            (self.bin_directory / "clear").unlink()
            (self.bin_directory / "clear").symlink_to("/usr/bin/true")
            environment.pop("NIEVES_APP_SOCKET")
            environment.pop("NIEVES_TAB_ID")
            process = subprocess.Popen(
                [str(ROOT / "build/nieves-shell")], cwd=self.directory,
                env=environment, stdin=subprocess.PIPE, stdout=slave,
                stderr=subprocess.DEVNULL,
            )
            process.communicate(b"clear\n", timeout=3)
            self.assertEqual(process.returncode, 0)
            self.assertFalse(select.select([master], [], [], 0.1)[0])
        finally:
            os.close(slave)
            os.close(master)

    def test_clear_does_not_wait_seconds_for_unresponsive_image_layer(self):
        (self.bin_directory / "clear").symlink_to("/usr/bin/true")
        socket_path = str(self.directory / "image.sock")
        environment = os.environ.copy()
        environment.pop("XDG_CONFIG_HOME", None)
        environment.update(HOME=str(self.directory), PATH=str(self.bin_directory),
                           NIEVES_IMAGE_SOCKET=socket_path)
        master, slave = pty.openpty()
        try:
            with socket.socket(socket.AF_UNIX, socket.SOCK_DGRAM) as receiver:
                receiver.bind(socket_path)
                try:
                    result = subprocess.run([str(ROOT / "build/nieves-shell")], cwd=self.directory,
                                            env=environment, input="clear\n" * 30, stdin=None,
                                            stdout=slave, stderr=slave, text=True, timeout=1.5)
                except subprocess.TimeoutExpired:
                    self.fail("clear se bloqueó esperando la capa gráfica")
                self.assertEqual(result.returncode, 0)
        finally:
            os.close(slave)
            os.close(master)


class LsColorTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.directory = Path(self.temporary.name)
        self.environment = os.environ.copy()
        self.environment.pop("XDG_CONFIG_HOME", None)
        self.environment.pop("NIEVES_PROFILE", None)
        self.environment.update(
            HOME=str(self.directory), PATH="/usr/bin:/bin", TERM="xterm", LC_ALL="C",
            LS_COLORS="di=01;34:ln=01;36:or=40;31;01:*.gz=01;31:*.old=00;90",
        )

    def tearDown(self):
        self.temporary.cleanup()

    def run_shell(self, command):
        return subprocess.run(
            [str(ROOT / "build/nieves-shell")], cwd=self.directory,
            env=self.environment, input=command + "\n", text=True,
            capture_output=True, check=True,
        )

    def test_project_theme_is_used_outside_project(self):
        shell = str(ROOT / "build/nieves-shell")
        for directory, name in ((self.directory, "outside"), (ROOT, "inside")):
            subprocess.run([shell, "--save-profile", name], cwd=directory,
                           env=self.environment, capture_output=True, text=True, check=True)
        profiles = self.directory / ".config" / "nieves-terminal" / "profiles"
        self.assertEqual((profiles / "outside.conf").read_text(),
                         (profiles / "inside.conf").read_text())

    def test_status_settings_survive_profile_save(self):
        (self.directory / "theme.conf").write_text(
            "status_ok_color=cyan\nstatus_error_color=#123456\n"
            "status_min_duration=0.25\nstatus_show=false\n", encoding="utf-8"
        )
        subprocess.run([str(ROOT / "build/nieves-shell"), "--save-profile", "status"],
                       cwd=self.directory, env=self.environment, check=True, capture_output=True)
        profile = (self.directory / ".config/nieves-terminal/profiles/status.conf").read_text()
        for setting in ("status_ok_color=cyan", "status_error_color=#123456",
                        "status_min_duration=0.25", "status_show=false"):
            self.assertIn(setting + "\n", profile)

    def test_profile_list_only_shows_available_config(self):
        self.assertEqual(self.run_shell("profile -l").stdout.splitlines(), ["default"])
        config = self.directory / "custom-config" / "nieves-terminal"
        config.mkdir(parents=True)
        self.environment["XDG_CONFIG_HOME"] = str(config.parent)
        (config / "theme.conf").mkdir()
        self.assertEqual(self.run_shell("profile -l").stdout.splitlines(), ["default"])
        (config / "theme.conf").rmdir()
        (config / "theme.conf").write_text("ls_directory_color=red\n", encoding="utf-8")
        self.assertEqual(self.run_shell("profile -l").stdout.splitlines(), ["default", "config"])

    def test_profile_command_persists_and_updates_shell(self):
        config = self.directory / ".config" / "nieves-terminal"
        profiles = config / "profiles"
        profiles.mkdir(parents=True)
        (profiles / "work.conf").write_text("ls_directory_color=cyan\n", encoding="utf-8")
        (config / "theme.conf").write_text("ls_directory_color=red\n", encoding="utf-8")
        result = self.run_shell("profile -l\nprofile -p work\n/usr/bin/printenv LS_COLORS")
        self.assertIn("default\nconfig\nwork\n", result.stdout)
        self.assertTrue(result.stdout.strip().endswith("di=00;36"))
        self.assertEqual((config / "selected-profile").read_text(), "work")
        self.assertTrue(self.run_shell("/usr/bin/printenv LS_COLORS").stdout.strip().endswith("di=00;36"))
        self.run_shell("profile -p config")
        self.assertTrue(self.run_shell("/usr/bin/printenv LS_COLORS").stdout.strip().endswith("di=00;31"))
        result = self.run_shell("profile --pick missing\n/bin/true")
        self.assertIn("no se pudo abrir el perfil", result.stderr)
        self.assertEqual((config / "selected-profile").read_text(), "config")
        self.run_shell("profile -p default")
        self.assertEqual((config / "selected-profile").read_text(), "default")

    def test_profile_startup_override_and_missing_saved_profile(self):
        config = self.directory / ".config" / "nieves-terminal"
        profiles = config / "profiles"
        profiles.mkdir(parents=True)
        (self.directory / "theme.conf").write_text("ls_directory_color=green\n", encoding="utf-8")
        (profiles / "work.conf").write_text("ls_directory_color=cyan\n", encoding="utf-8")
        (config / "selected-profile").write_text("work", encoding="utf-8")
        shell = str(ROOT / "build/nieves-shell")
        result = subprocess.run([shell, "-p", "default"], cwd=self.directory, env=self.environment,
                                input="/usr/bin/printenv NIEVES_PROFILE\n", text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout.strip(), "default")
        self.assertEqual((config / "selected-profile").read_text(), "work")
        (profiles / "work.conf").unlink()
        result = self.run_shell("/usr/bin/printenv LS_COLORS")
        self.assertTrue(result.stdout.strip().endswith("di=00;32"))
        self.assertIn("se ignoró la selección", result.stderr)

    def test_alias_lifecycle_and_execution(self):
        result = self.run_shell('alias -c "saludo" "/bin/echo hola" "Un saludo"')
        self.assertEqual(result.stderr, "")
        result = self.run_shell('saludo "mundo entero"')
        self.assertEqual(result.stdout, "hola mundo entero\n")
        result = self.run_shell("alias -l")
        self.assertIn("saludo", result.stdout)
        self.assertIn("Un saludo", result.stdout)
        self.assertIn("/bin/echo hola", result.stdout)
        result = self.run_shell('alias -ev saludo "/bin/echo adios"\nalias -ed saludo "Otra descripción"\nalias -i saludo')
        self.assertIn("/bin/echo adios", result.stdout)
        self.assertIn("Otra descripción", result.stdout)
        self.assertEqual(self.run_shell("saludo").stdout, "adios\n")
        self.run_shell("alias -rm saludo")
        result = self.run_shell("alias -l")
        self.assertNotIn("saludo", result.stdout)

    def test_alias_validation_internal_commands_and_cycles(self):
        (self.directory / "folder with spaces").mkdir()
        result = self.run_shell('alias -c entrar "cd"\nentrar "folder with spaces"\n/bin/pwd')
        self.assertIn(str(self.directory / "folder with spaces"), result.stdout)
        self.assertEqual(result.stderr, "")
        result = self.run_shell('alias -i entrar')
        self.assertIn("sin descripción", result.stdout)
        result = self.run_shell('alias --create entrar "/bin/echo cambiado" "Nueva"\n/bin/true')
        self.assertIn("--force", result.stderr)
        self.assertIn("Comando: cd", self.run_shell('alias --info entrar').stdout)
        result = self.run_shell('alias --create entrar "/bin/echo cambiado" "Nueva" --force')
        self.assertEqual(result.returncode, 0, result.stderr)
        result = self.run_shell('alias -ed entrar ""\nalias -i entrar')
        self.assertIn("sin descripción", result.stdout)
        self.assertIn("/bin/echo cambiado", result.stdout)
        for operation in ('alias -c "../outside" "echo bad"', 'alias -c cd "echo bad"',
                          'alias -c bad ""', 'alias -ev missing "echo bad"',
                          'alias -ed missing bad', 'alias -rm missing', 'alias -c short'):
            self.assertNotEqual(self.run_shell(operation + "\n/bin/true").stderr, "", operation)
        result = self.run_shell('alias -c uno dos\nalias -c dos uno\nuno\n/bin/echo siguiente')
        self.assertIn("expansión recursiva", result.stderr)
        self.assertIn("siguiente", result.stdout)
        self.assertNotIn("outside", self.run_shell("alias -l").stdout)

    def test_alias_long_options(self):
        result = self.run_shell('alias --create prueba "/bin/echo uno" "original"\n'
                                'alias --edit-value prueba "/bin/echo dos"\n'
                                'alias --edit-desc prueba "cambiada"\n'
                                'alias --info prueba\nalias --list')
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("/bin/echo dos", result.stdout)
        self.assertIn("cambiada", result.stdout)
        self.assertEqual(self.run_shell('alias --remove prueba').returncode, 0)
        self.assertNotIn("prueba", self.run_shell('alias --list').stdout)

    def test_alias_config_paths_and_corruption(self):
        config = self.directory / "xdg"
        self.environment["XDG_CONFIG_HOME"] = str(config)
        self.run_shell('alias -c trabajo "/bin/echo ok"')
        path = config / "nieves-terminal" / "aliases.conf"
        self.assertTrue(path.is_file())
        self.assertEqual(path.stat().st_mode & 0o777, 0o600)
        self.environment["XDG_CONFIG_HOME"] = "relative"
        self.assertNotIn("trabajo", self.run_shell("alias -l").stdout)
        self.environment["XDG_CONFIG_HOME"] = str(config)
        path.write_text("[broken\n", encoding="utf-8")
        result = self.run_shell('alias -c nuevo "/bin/echo no"\nhelp\n/bin/echo funcionando\nexit')
        self.assertIn("no se pudo leer", result.stderr)
        self.assertIn("funcionando", result.stdout)
        self.assertEqual(path.read_text(encoding="utf-8"), "[broken\n")

    def test_alias_rejects_symlink_and_preserves_bash_aliases(self):
        config = self.directory / ".config" / "nieves-terminal"
        config.mkdir(parents=True)
        target = self.directory / "other.conf"
        target.write_text("sin cambios", encoding="utf-8")
        (config / "aliases.conf").symlink_to(target)
        result = subprocess.run([str(ROOT / "build/nieves-shell")], cwd=self.directory,
                    env=self.environment, input='alias -c prueba "/bin/echo no"\n',
                    text=True, capture_output=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("no es un archivo regular", result.stderr)
        self.assertEqual(target.read_text(encoding="utf-8"), "sin cambios")
        (config / "aliases.conf").unlink()
        (self.directory / ".bashrc_nt").write_text("alias habitual='echo desde-bash'\n", encoding="utf-8")
        result = self.run_shell('alias -c propio "/bin/echo propio"\npropio\nhabitual')
        self.assertIn("propio\n", result.stdout)
        self.assertIn("desde-bash\n", result.stdout)

    def test_alias_concurrent_creations(self):
        processes = [subprocess.Popen([str(ROOT / "build/nieves-shell")], cwd=self.directory,
                                      env=self.environment, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                                      stderr=subprocess.PIPE, text=True) for _ in range(12)]
        for index, process in enumerate(processes):
            process.stdin.write(f'alias -c name{index} "/bin/echo {index}"\n')
            process.stdin.close()
            process.stdin = None
        for process in processes:
            stdout, stderr = process.communicate(timeout=10)
            self.assertEqual(process.returncode, 0, stderr)
            self.assertEqual(stderr, "")
            self.assertIn("guardado", stdout)
        listed = self.run_shell("alias -l")
        for index in range(12):
            self.assertIn(f"| name{index} |", listed.stdout)

    def test_alias_quoted_values_do_not_execute_during_creation(self):
        marker = self.directory / "marker"
        result = self.run_shell('alias -c prueba "/bin/echo \\\"hola mundo\\\" $(touch marker)" "Ver fotos de Nieves"')
        self.assertEqual(result.stderr, "")
        self.assertFalse(marker.exists())
        result = self.run_shell("alias -i prueba")
        self.assertIn('"hola mundo" $(touch marker)', result.stdout)
        self.assertIn("Ver fotos de Nieves", result.stdout)
        self.assertFalse(marker.exists())
        result = self.run_shell("prueba")
        self.assertEqual(result.stdout.strip(), "hola mundo")
        self.assertTrue(marker.exists())
        result = self.run_shell('alias -c tuberia "/bin/echo uno | /bin/cat" "uno | dos"\nalias -l')
        self.assertIn('uno \\| dos', result.stdout)
        self.assertIn('echo uno \\| /bin/cat', result.stdout)
        self.assertEqual(self.run_shell('tuberia').stdout.strip(), 'uno')

    def test_colors_apply_to_gnu_ls_after_bashrc(self):
        (self.directory / "theme.conf").write_text(
            "ls_color=white\nls_directory_color=#123456\nls_symlink_color=cyan\n"
            "ls_broken_symlink_color=yellow\nls_executable_color=green\n"
            "ls_archive_color=magenta\nls_old_color=red\nls_font_weight=bold\n",
            encoding="utf-8",
        )
        (self.directory / ".bashrc_nt").write_text(
            "export LS_COLORS='di=31:ln=31:or=31:ex=31:*.gz=31:*.old=31'\n",
            encoding="utf-8",
        )
        (self.directory / "directory").mkdir()
        (self.directory / "file").touch()
        (self.directory / "program").touch(mode=0o755)
        (self.directory / "archive.tar.gz").touch()
        (self.directory / "backup.old").touch()
        (self.directory / "link").symlink_to("file")
        (self.directory / "broken").symlink_to("missing")
        result = self.run_shell("/bin/ls --color=always -d directory file program archive.tar.gz backup.old link broken")
        for color, name in (
            ("01;38;2;18;52;86", "directory"), ("01;37", "file"),
            ("01;32", "program"), ("01;35", "archive.tar.gz"),
            ("01;31", "backup.old"), ("01;36", "link"), ("01;33", "broken"),
        ):
            self.assertIn(f"\x1b[{color}m{name}", result.stdout)

    def test_fallback_shell_preserves_unconfigured_rules(self):
        (self.directory / "theme.conf").write_text("ls_directory_color=green\n", encoding="utf-8")
        (self.directory / "directory").mkdir()
        (self.directory / "backup.old").touch()
        result = self.run_shell("/bin/ls --color=always -d directory backup.old")
        self.assertIn("\x1b[00;32mdirectory", result.stdout)
        self.assertIn("\x1b[00;90mbackup.old", result.stdout)

    def test_invalid_and_empty_values_leave_ls_colors_unchanged(self):
        (self.directory / "theme.conf").write_text(
            "ls_directory_color=not-a-color\nls_symlink_color=\n", encoding="utf-8"
        )
        result = self.run_shell("/usr/bin/printenv LS_COLORS")
        self.assertEqual(result.stdout.strip(), self.environment["LS_COLORS"])

    def test_user_theme_is_selectable_and_local_is_default(self):
        config = self.directory / "config" / "nieves-terminal"
        config.mkdir(parents=True)
        (config / "theme.conf").write_text("ls_directory_color=red\n", encoding="utf-8")
        (self.directory / "theme.conf").write_text("ls_directory_color=green\n", encoding="utf-8")
        self.environment["XDG_CONFIG_HOME"] = str(config.parent)
        result = self.run_shell("/usr/bin/printenv LS_COLORS")
        self.assertTrue(result.stdout.strip().endswith("di=00;32"))
        self.environment["NIEVES_PROFILE"] = "config"
        result = self.run_shell("/usr/bin/printenv LS_COLORS")
        self.assertTrue(result.stdout.strip().endswith("di=00;31"))

    def test_selected_profile_overrides_user_and_local_themes(self):
        config = self.directory / "config" / "nieves-terminal"
        profiles = config / "profiles"
        profiles.mkdir(parents=True)
        (profiles / "work.conf").write_text("ls_directory_color=cyan\n", encoding="utf-8")
        (config / "theme.conf").write_text("ls_directory_color=red\n", encoding="utf-8")
        (self.directory / "theme.conf").write_text("ls_directory_color=green\n", encoding="utf-8")
        self.environment.update(XDG_CONFIG_HOME=str(config.parent), NIEVES_PROFILE="work")
        result = self.run_shell("/usr/bin/printenv LS_COLORS")
        self.assertTrue(result.stdout.strip().endswith("di=00;36"))
        self.assertEqual(result.stderr, "")

    def test_invalid_profile_name_is_rejected(self):
        self.environment["NIEVES_PROFILE"] = "../outside"
        result = subprocess.run(
            [str(ROOT / "build/nieves-shell")], cwd=self.directory,
            env=self.environment, input="", text=True, capture_output=True,
        )
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("nombre de perfil inválido", result.stderr)

    def test_profile_save_list_select_and_no_overwrite(self):
        self.environment["XDG_CONFIG_HOME"] = str(self.directory / "config")
        (self.directory / "theme.conf").write_text(
            "ls_directory_color=cyan\nnormal_text_font_family=DejaVu Sans Mono\n"
            "normal_text_font_size=15\nwindow_width=1234\nwindow_height=700\n"
            "git_branch_color=#719dcd\ngit_branch_font_weight=bold\ngit_show_dirty=true\n"
            "git_show_ahead_behind=false\ngit_ahead_color=red\ngit_behind_color=cyan\n", encoding="utf-8"
        )
        shell = str(ROOT / "build/nieves-shell")
        saved = subprocess.run([shell, "--save-profile", "work"], cwd=self.directory,
                               env=self.environment, text=True, capture_output=True)
        self.assertEqual(saved.returncode, 0, saved.stderr)
        profile = self.directory / "config" / "nieves-terminal" / "profiles" / "work.conf"
        contents = profile.read_text(encoding="utf-8")
        self.assertIn("normal_text_font_family=DejaVu Sans Mono\n", contents)
        self.assertIn("normal_text_font_size=15\n", contents)
        self.assertIn("window_width=1234\nwindow_height=700\n", contents)
        self.assertIn("git_branch_color=#719dcd\ngit_branch_font_weight=bold\n", contents)
        self.assertIn("git_show_dirty=true\n", contents)
        self.assertIn("git_show_ahead_behind=false\ngit_ahead_color=red\ngit_behind_color=cyan\n", contents)
        self.assertEqual(profile.stat().st_mode & 0o777, 0o600)
        listed = subprocess.run([shell, "--list-profiles"], cwd=self.directory,
                                env=self.environment, text=True, capture_output=True)
        self.assertEqual(listed.stdout, "work\n")
        selected = subprocess.run([shell, "--profile", "work"], cwd=self.directory,
                                  env=self.environment, input="/usr/bin/printenv LS_COLORS\n",
                                  text=True, capture_output=True)
        self.assertEqual(selected.returncode, 0, selected.stderr)
        self.assertTrue(selected.stdout.strip().endswith("di=00;36"))
        repeated = subprocess.run([shell, "--save-profile", "work"], cwd=self.directory,
                                  env=self.environment, text=True, capture_output=True)
        self.assertNotEqual(repeated.returncode, 0)
        self.assertEqual(profile.read_text(encoding="utf-8"), contents)
        self.environment["NIEVES_PROFILE"] = "work"
        duplicate = subprocess.run([shell, "--save-profile", "copy"], cwd=self.directory,
                       env=self.environment, text=True, capture_output=True)
        self.assertEqual(duplicate.returncode, 0, duplicate.stderr)
        self.assertEqual((profile.parent / "copy.conf").read_text(encoding="utf-8"), contents)
        listed = subprocess.run([shell, "--list-profiles"], cwd=self.directory,
                    env=self.environment, text=True, capture_output=True)
        self.assertEqual(listed.stdout, "copy\nwork\n")

    def test_missing_profile_fails_without_fallback(self):
        shell = str(ROOT / "build/nieves-shell")
        result = subprocess.run([shell, "--profile", "missing"], cwd=self.directory,
                                env=self.environment, text=True, capture_output=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("no se pudo abrir el perfil", result.stderr)

    def test_profile_aliases_and_deletion(self):
        self.environment["XDG_CONFIG_HOME"] = str(self.directory / "config")
        shell = str(ROOT / "build/nieves-shell")
        profiles = self.directory / "config" / "nieves-terminal" / "profiles"
        for name in ("work", "other"):
            result = subprocess.run([shell, "--sp", name], cwd=self.directory,
                                    env=self.environment, text=True, capture_output=True)
            self.assertEqual(result.returncode, 0, result.stderr)
        result = subprocess.run([shell, "--lp"], cwd=self.directory,
                                env=self.environment, text=True, capture_output=True)
        self.assertEqual(result.stdout, "other\nwork\n")
        result = subprocess.run([shell, "--p", "work"], cwd=self.directory,
                                env=self.environment, input="/usr/bin/printenv NIEVES_PROFILE\n",
                                text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertEqual(result.stdout, "work\n")
        result = subprocess.run([shell, "--dp", "work"], cwd=self.directory,
                                env=self.environment, text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse((profiles / "work.conf").exists())
        self.assertTrue((profiles / "other.conf").exists())
        result = subprocess.run([shell, "--delete-profile", "other"], cwd=self.directory,
                                env=self.environment, text=True, capture_output=True)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertFalse((profiles / "other.conf").exists())
        result = subprocess.run([shell, "--dp", "missing"], cwd=self.directory,
                                env=self.environment, text=True, capture_output=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("no se pudo eliminar", result.stderr)
        sentinel = self.directory / "sentinel.conf"
        sentinel.write_text("keep", encoding="utf-8")
        result = subprocess.run([shell, "--delete-profile", "../../../sentinel"], cwd=self.directory,
                                env=self.environment, text=True, capture_output=True)
        self.assertNotEqual(result.returncode, 0)
        self.assertEqual(sentinel.read_text(encoding="utf-8"), "keep")

    def test_graphical_executable_exposes_profile_management_without_display(self):
        gui = str(ROOT / "build/nieves-terminal")
        if not Path(gui).exists():
            self.skipTest("El ejecutable gráfico no está compilado")
        self.environment["XDG_CONFIG_HOME"] = str(self.directory / "config")
        self.environment.pop("DISPLAY", None)
        self.environment.pop("WAYLAND_DISPLAY", None)
        saved = subprocess.run([gui, "--save-profile", "visual"], cwd=self.directory,
                               env=self.environment, text=True, capture_output=True)
        self.assertEqual(saved.returncode, 0, saved.stderr)
        listed = subprocess.run([gui, "--list-profiles"], cwd=self.directory,
                                env=self.environment, text=True, capture_output=True)
        self.assertEqual(listed.stdout, "visual\n")
        missing = subprocess.run([gui, "--profile", "missing"], cwd=self.directory,
                                 env=self.environment, text=True, capture_output=True)
        self.assertNotEqual(missing.returncode, 0)
        self.assertIn("no se pudo abrir el perfil", missing.stderr)
        saved = subprocess.run([gui, "--sp", "extra"], cwd=self.directory,
                       env=self.environment, text=True, capture_output=True)
        self.assertEqual(saved.returncode, 0, saved.stderr)
        listed = subprocess.run([gui, "--lp"], cwd=self.directory,
                    env=self.environment, text=True, capture_output=True)
        self.assertEqual(listed.stdout, "extra\nvisual\n")
        removed = subprocess.run([gui, "--dp", "extra"], cwd=self.directory,
                     env=self.environment, text=True, capture_output=True)
        self.assertEqual(removed.returncode, 0, removed.stderr)
        missing = subprocess.run([gui, "--p", "extra"], cwd=self.directory,
                     env=self.environment, text=True, capture_output=True)
        self.assertNotEqual(missing.returncode, 0)
        self.assertIn("no se pudo abrir el perfil", missing.stderr)
        removed = subprocess.run([gui, "--delete-profile", "visual"], cwd=self.directory,
                     env=self.environment, text=True, capture_output=True)
        self.assertEqual(removed.returncode, 0, removed.stderr)

    def test_default_user_path_and_relative_xdg_are_predictable(self):
        config = self.directory / ".config" / "nieves-terminal"
        config.mkdir(parents=True)
        (config / "theme.conf").write_text("ls_directory_color=blue\n", encoding="utf-8")
        (self.directory / "theme.conf").write_text("ls_directory_color=green\n", encoding="utf-8")
        self.environment["NIEVES_PROFILE"] = "config"
        for config_home in (None, "relative-config"):
            if config_home is None:
                self.environment.pop("XDG_CONFIG_HOME", None)
            else:
                self.environment["XDG_CONFIG_HOME"] = config_home
            result = self.run_shell("/usr/bin/printenv LS_COLORS")
            self.assertTrue(result.stdout.strip().endswith("di=00;34"))
            self.assertEqual(result.stderr, "")

    def test_unusable_user_theme_is_reported_when_selected(self):
        config = self.directory / "config" / "nieves-terminal" / "theme.conf"
        config.mkdir(parents=True)
        self.environment["XDG_CONFIG_HOME"] = str(config.parent.parent)
        (self.directory / "theme.conf").write_text("ls_directory_color=green\n", encoding="utf-8")
        result = self.run_shell("profile -p config\n/usr/bin/printenv LS_COLORS")
        self.assertTrue(result.stdout.strip().endswith("di=00;32"))
        self.assertIn(str(config), result.stderr)
        self.assertIn("no se pudo abrir", result.stderr)

    def test_invalid_options_report_path_line_and_preserve_valid_values(self):
        theme = self.directory / "theme.conf"
        theme.write_text(
            "ls_directory_color=green\nls_directory_color=invalid\n"
            "window_width=10\nfont_weight=heavy\nwindow_height=500\n"
            "ls_symlink_color=\nunknown_option=value\ninvalid line\n",
            encoding="utf-8",
        )
        result = self.run_shell("/usr/bin/printenv LS_COLORS")
        self.assertTrue(result.stdout.strip().endswith("di=00;32"))
        for line, detail in ((2, "ls_directory_color"), (3, "window_width"),
                             (4, "font_weight"), (7, "unknown_option"),
                             (8, "clave=valor")):
            self.assertIn(f"theme.conf:{line}:", result.stderr)
            self.assertIn(detail, result.stderr)
        self.assertNotIn("theme.conf:5:", result.stderr)
        self.assertNotIn("theme.conf:6:", result.stderr)

    def test_long_lines_are_skipped_without_affecting_following_options(self):
        (self.directory / "theme.conf").write_text(
            "#" + "x" * 5000 + "\nls_directory_color=green\n", encoding="utf-8"
        )
        result = self.run_shell("/usr/bin/printenv LS_COLORS")
        self.assertIn("theme.conf:1: línea demasiado larga", result.stderr)
        self.assertTrue(result.stdout.strip().endswith("di=00;32"))
        (self.directory / "theme.conf").write_text(
            "#" + "x" * 510 + "\nls_directory_color=green\n", encoding="utf-8"
        )
        result = self.run_shell("/usr/bin/printenv LS_COLORS")
        self.assertEqual(result.stderr, "")
        self.assertTrue(result.stdout.strip().endswith("di=00;32"))


@unittest.skipUnless(shutil.which("make") and shutil.which("cc"), "Requiere make y un compilador C")
class DependencyScriptTests(unittest.TestCase):
    def setUp(self):
        self.temporary = tempfile.TemporaryDirectory()
        self.directory = Path(self.temporary.name)
        (self.directory / "scripts").mkdir()
        (self.directory / "src").mkdir()
        (self.directory / "include").mkdir()
        shutil.copy2(ROOT / "scripts" / "check-dependencies.sh", self.directory / "scripts")
        self.environment = os.environ.copy()
        self.environment.pop("CC", None)
        self.environment.pop("PKG_CONFIG", None)

    def tearDown(self):
        self.temporary.cleanup()

    def run_checker(self):
        return subprocess.run(
            ["bash", str(self.directory / "scripts" / "check-dependencies.sh")],
            cwd="/", env=self.environment, text=True, capture_output=True,
        )

    def test_detects_missing_modules_and_headers(self):
        (self.directory / "Makefile").write_text(
            "GUI_PACKAGES := gtk4 vte-2.91-gtk4 libpcre2-8 custom-module\nSHELL_PACKAGES :=\n",
            encoding="utf-8",
        )
        fake_pkg = self.directory / "pkg-config"
        fake_pkg.write_text("#!/bin/sh\nexit 1\n", encoding="utf-8")
        fake_pkg.chmod(0o755)
        self.environment["PKG_CONFIG"] = str(fake_pkg)
        (self.directory / "src" / "example.c").write_text(
            "#include <unknown-library.h>\n", encoding="utf-8"
        )
        (self.directory / "include" / "example.h").write_text(
            "#include <unknown-library.h>\n", encoding="utf-8"
        )
        (self.directory / "extra").mkdir()
        (self.directory / "extra" / "other.c").write_text(
            "#include <another-library.h>\n", encoding="utf-8"
        )
        result = self.run_checker()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("módulo pkg-config ausente: gtk4", result.stdout)
        self.assertIn("libgtk-4-dev", result.stdout)
        self.assertIn("libvte-2.91-gtk4-dev", result.stdout)
        self.assertIn("libpcre2-dev", result.stdout)
        self.assertIn("identificar el paquete de desarrollo para custom-module", result.stdout)
        self.assertEqual(result.stdout.count("cabecera ausente: unknown-library.h"), 1)
        self.assertIn("identificar el origen de la cabecera unknown-library.h", result.stdout)
        self.assertIn("cabecera ausente: another-library.h", result.stdout)

    def test_reports_unavailable_tools_without_claiming_success(self):
        (self.directory / "Makefile").write_text("GUI_PACKAGES := gtk4\nSHELL_PACKAGES :=\n", encoding="utf-8")
        self.environment.update(CC="/no-such-compiler", PKG_CONFIG="/no-such-pkg-config")
        result = self.run_checker()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("compilador C no disponible", result.stdout)
        self.assertIn("pkg-config no está disponible", result.stdout)
        self.assertIn("no se pudieron analizar las cabeceras", result.stdout)
        self.assertIn("pkg-config", result.stdout)

    def test_detects_broken_library_link_and_known_missing_header(self):
        (self.directory / "Makefile").write_text("GUI_PACKAGES := gtk4\nSHELL_PACKAGES :=\n", encoding="utf-8")
        fake_pkg = self.directory / "pkg-config"
        fake_pkg.write_text(
            "#!/bin/sh\ncase $1 in\n"
            "  --exists) [ \"$2\" = gtk4 ] ;;\n"
            "  --cflags) exit 0 ;;\n"
            "  --libs) printf '%s\\n' -lnieves_missing_library ;;\n"
            "esac\n", encoding="utf-8",
        )
        fake_pkg.chmod(0o755)
        self.environment["PKG_CONFIG"] = str(fake_pkg)
        (self.directory / "src" / "example.c").write_text(
            "#include <gtk/nieves_missing_header.h>\n", encoding="utf-8"
        )
        result = self.run_checker()
        self.assertNotEqual(result.returncode, 0)
        self.assertIn("no se pudo enlazar el módulo gtk4", result.stdout)
        self.assertIn("cabecera ausente: gtk/nieves_missing_header.h", result.stdout)
        self.assertIn("libgtk-4-dev", result.stdout)


if __name__ == "__main__":
    unittest.main()