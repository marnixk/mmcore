"""QEMU test harness for the raspberrypi-mmbasic bare-metal console.

The harness boots a Circle-based ``kernel8.img`` under ``qemu-system-aarch64``
(emulating a Raspberry Pi 3) and drives it the way a real user would:

* it injects keystrokes over the emulated PL011 serial console,
* it reads the console's serial output back (exact, deterministic),
* it captures the emulated HDMI framebuffer via the QEMU monitor and reads the
  on-screen text with OCR.

This is the foundation for a large regression suite: once the MMBasic core
from ``picomite-fork`` is ported onto Circle, each language feature can be
verified by typing a program and asserting on the console output.

QEMU ``raspi3b`` has no onboard NIC. Optional ``usb-net`` (SLIRP user
networking) attaches Circle's USB CDC Ethernet driver; see
``qemu_usb_net_args()``. Default tests omit it so USB enumerate/DHCP does
not slow the suite.

Known emulation limitation (#1050): QEMU's ``bcm2835-fb`` device scans a
framebuffer whose physical width is not a multiple of 4 out with one pixel of
horizontal drift per row. That is a host defect -- the guest framebuffer memory
is written correctly -- so ``screen_pixels``/``screen_pixel`` (which read the
emulated scanout) can be skewed for those modes. MODE 19 (1366 px) and MODE 20
(683 px) keep those exact widths on purpose (#1052), so assert their graphics
through the console's own ``PIXEL(x, y)`` function, which reads guest memory
rather than the scanout.
"""

from __future__ import annotations

import json
import os
import shutil
import socket
import subprocess
import tempfile
import threading
import time

try:
    import fcntl
except ImportError:  # pragma: no cover - Windows has no fcntl
    fcntl = None  # type: ignore[assignment]


class HarnessError(RuntimeError):
    pass


# Cross-process "QEMU lane" lock. Booting QEMU and draining its serial console
# are CPU-heavy, and running many instances at once makes a slow boot sample
# garbage. Every live console holds this lane: ordinary consoles take a shared
# lock (many may run together), while a test marked ``qemu_exclusive`` holds it
# exclusively so no other QEMU instance competes for CPU. The lock is
# re-entrant within a process (a module and its per-test consoles overlap); an
# exclusive acquire upgrades the process-wide shared lock and the release
# downgrades it again when shared consoles remain (#1518).
_QEMU_LANE_LOCK = os.path.join(
    os.path.dirname(os.path.dirname(os.path.abspath(__file__))),
    ".pytest-qemu.lock",
)
_lane_guard = threading.RLock()
_lane_shared = 0
_lane_exclusive = 0
_lane_fh = None


def _acquire_qemu_lane(exclusive: bool) -> None:
    global _lane_shared, _lane_exclusive, _lane_fh
    if fcntl is None:
        return
    with _lane_guard:
        if _lane_fh is None:
            _lane_fh = open(_QEMU_LANE_LOCK, "w")
            fcntl.flock(
                _lane_fh.fileno(), fcntl.LOCK_EX if exclusive else fcntl.LOCK_SH
            )
        elif exclusive and _lane_exclusive == 0:
            fcntl.flock(_lane_fh.fileno(), fcntl.LOCK_EX)
        if exclusive:
            _lane_exclusive += 1
        else:
            _lane_shared += 1


def _release_qemu_lane(exclusive: bool = False) -> None:
    global _lane_shared, _lane_exclusive, _lane_fh
    if fcntl is None:
        return
    with _lane_guard:
        if exclusive:
            if _lane_exclusive == 0:
                return
            _lane_exclusive -= 1
        else:
            if _lane_shared == 0:
                return
            _lane_shared -= 1
        if _lane_fh is None:
            return
        if _lane_shared == 0 and _lane_exclusive == 0:
            fcntl.flock(_lane_fh.fileno(), fcntl.LOCK_UN)
            _lane_fh.close()
            _lane_fh = None
        elif _lane_exclusive == 0:
            fcntl.flock(_lane_fh.fileno(), fcntl.LOCK_SH)


def qemu_usb_net_args(
    hostfwd: str | list[str] | None = None,
    dump: str | None = None,
    guestfwd: str | None = None,
) -> list[str]:
    """QEMU flags for Circle USB CDC Ethernet (``-device usb-net``).

    ``hostfwd`` is a SLIRP rule such as ``tcp::8080-:80`` (host→guest), or a
    list of rules (QEMU needs a repeated ``hostfwd=`` key for each one, not a
    comma-joined list).
    ``guestfwd`` is a SLIRP rule such as ``tcp:10.0.2.100:23-tcp:HOST:23``
    (guest→host/Internet). Guest→host without guestfwd uses ``10.0.2.2``.
    DHCP typically assigns ``10.0.2.15``.
    ``dump`` is a pcap path for ``filter-dump`` on that netdev (wire capture).
    """
    netdev = "user,id=net0"
    if hostfwd:
        rules = hostfwd if isinstance(hostfwd, (list, tuple)) else [hostfwd]
        for rule in rules:
            netdev += f",hostfwd={rule}"
    if guestfwd:
        netdev += f",guestfwd={guestfwd}"
    args = ["-netdev", netdev, "-device", "usb-net,netdev=net0"]
    if dump:
        args += [
            "-object",
            f"filter-dump,id=fnet0,netdev=net0,file={dump}",
        ]
    return args


def _is_prompt_line(ln: str) -> bool:
    if ln == ">":
        return True
    # OPTION PROMPT CWD: A:/> or A:/DIR>
    if ln.endswith(">") and len(ln) >= 3 and ln[1] == ":":
        return True
    return False


def prompt_at_buffer_end(buf: bytes, prompt: bytes) -> bool:
    """True when ``buf`` ends with the console prompt on a fresh line.

    The console echoes the typed command, so a ``>`` inside it -- the ``<>``
    not-equal operator, ``IF x > y`` -- must not be mistaken for the prompt.
    Only a prompt that follows a line terminator counts, so the trailing ``>``
    of a still-arriving echo is ignored and the whole echoed line is available
    to :meth:`MMBasicConsole._extract_response` (#1211).
    """
    stripped = buf.rstrip()
    if not stripped:
        return False
    # Anything on the first line is the echoed command, not its prompt.
    start = max(stripped.rfind(b"\n"), stripped.rfind(b"\r")) + 1
    if start == 0:
        return False
    last = stripped[start:].decode(errors="replace").strip()
    if _is_prompt_line(last):
        return True
    token = prompt.decode(errors="replace").strip()
    return bool(token) and last == token


class MMBasicConsole:
    """Controls one QEMU instance running the bare-metal console."""

    def __init__(
        self,
        kernel: str,
        machine: str = "raspi3b",
        qemu: str = "qemu-system-aarch64",
        boot_timeout: float = 25.0,
        ready_marker: bytes = b"HELP ME",
        prompt: bytes = b"> ",
        extra_qemu: list[str] | None = None,
        exclusive: bool = False,
    ) -> None:
        if not os.path.isfile(kernel):
            raise HarnessError(f"kernel image not found: {kernel}")
        self.kernel = os.path.abspath(kernel)
        self.machine = machine
        self.qemu = qemu
        self.boot_timeout = boot_timeout
        self.ready_marker = ready_marker
        self.prompt = prompt
        self.extra_qemu = extra_qemu or []
        self.exclusive = exclusive
        self.boot_log = b""

        self._tmp = tempfile.mkdtemp(prefix="mmb-harness-")
        self._ser_path = os.path.join(self._tmp, "serial.sock")
        self._mon_path = os.path.join(self._tmp, "monitor.sock")
        self._qmp_path = os.path.join(self._tmp, "qmp.sock")
        self._proc: subprocess.Popen | None = None
        self._ser: socket.socket | None = None
        self._mon: socket.socket | None = None
        self._qmp: socket.socket | None = None
        self._qemu_log_fh = None
        self._lane_held = False

    # -- lifecycle ---------------------------------------------------------
    def start(self) -> "MMBasicConsole":
        cmd = [
            self.qemu,
            "-M", self.machine,
            "-kernel", self.kernel,
            "-display", "none",
            "-serial", f"unix:{self._ser_path},server,nowait",
            "-monitor", f"unix:{self._mon_path},server,nowait",
            "-qmp", f"unix:{self._qmp_path},server,nowait",
        ]
        cmd.extend(self.extra_qemu)
        log_path = os.path.join(self._tmp, "qemu.log")
        self._qemu_log_fh = open(log_path, "wb")
        _acquire_qemu_lane(self.exclusive)
        self._lane_held = True
        self._proc = subprocess.Popen(
            cmd, stdout=self._qemu_log_fh, stderr=subprocess.STDOUT
        )
        try:
            self._ser = self._connect(self._ser_path)
            self._mon = self._connect(self._mon_path)
            self._ser.settimeout(0.4)
            self._qmp_connect()

            # wait for the firmware to announce it is ready, then the prompt
            deadline = time.time() + self.boot_timeout
            seen = b""
            got_marker = False
            while time.time() < deadline:
                chunk = self._recv(self._ser)
                if chunk:
                    seen += chunk
                    if self.ready_marker in seen:
                        got_marker = True
                    if got_marker and self.prompt in seen:
                        self.boot_log = seen
                        return self
                else:
                    time.sleep(0.05)
            raise HarnessError(
                f"console did not become ready within {self.boot_timeout}s; "
                f"saw: {seen!r}"
            )
        except BaseException:
            self.stop()
            raise

    def _connect(self, path: str) -> socket.socket:
        deadline = time.time() + 10
        while time.time() < deadline:
            if os.path.exists(path):
                try:
                    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                    s.connect(path)
                    return s
                except OSError:
                    pass
            time.sleep(0.05)
        raise HarnessError(f"timed out connecting to {path}")

    def stop(self) -> None:
        if self._qmp is not None:
            self._qmp.close()
            self._qmp = None
        try:
            if self._mon is not None:
                try:
                    self._mon.sendall(b"quit\n")
                    time.sleep(0.2)
                except OSError:
                    pass
                self._mon.close()
        finally:
            self._mon = None
        if self._ser is not None:
            self._ser.close()
            self._ser = None
        if self._proc is not None:
            try:
                self._proc.wait(timeout=5)
            except subprocess.TimeoutExpired:
                self._proc.kill()
            self._proc = None
        if self._qemu_log_fh is not None:
            try:
                self._qemu_log_fh.close()
            except OSError:
                pass
            self._qemu_log_fh = None
        if self._lane_held:
            self._lane_held = False
            _release_qemu_lane(self.exclusive)
        shutil.rmtree(self._tmp, ignore_errors=True)

    def __enter__(self) -> "MMBasicConsole":
        return self.start()

    def __exit__(self, *exc) -> None:
        self.stop()

    # -- serial I/O --------------------------------------------------------
    @staticmethod
    def _recv(sock: socket.socket) -> bytes:
        try:
            return sock.recv(4096)
        except socket.timeout:
            return b""
        except OSError:
            return b""

    def drain(self, quiet: float = 0.2, timeout: float = 12.0) -> bytes:
        """Read until the line is quiet, or until timeout if output never stops."""
        assert self._ser is not None
        buf = b""
        last = time.time()
        start = last
        while time.time() - last < quiet:
            if time.time() - start >= timeout:
                break
            chunk = self._recv(self._ser)
            if chunk:
                buf += chunk
                last = time.time()
        return buf

    def send_line(self, text: str, timeout: float = 3.0) -> str:
        """Type ``text`` + Enter and return the response text (between the
        echoed command and the next prompt)."""
        assert self._ser is not None
        # Clear any late output from the previous command before sending.
        # quiet/timeout must exceed the socket timeout or a slow backlog left
        # over from the previous test contaminates this response (#389).
        self.drain(quiet=0.25, timeout=2.5)
        self._ser.sendall(text.encode() + b"\r")

        deadline = time.time() + timeout
        buf = b""
        # the response is complete once the next prompt arrives on its own line
        while time.time() < deadline:
            chunk = self._recv(self._ser)
            if chunk:
                buf += chunk
            if prompt_at_buffer_end(buf, self.prompt):
                break
        return self._extract_response(buf, text)

    def send_keys(self, data: bytes, timeout: float = 3.0) -> str:
        """Send raw keystrokes (no automatic Enter) and return text up to the next prompt."""
        assert self._ser is not None
        self.drain(quiet=0.25, timeout=2.5)
        self._ser.sendall(data)

        deadline = time.time() + timeout
        buf = b""
        while time.time() < deadline:
            chunk = self._recv(self._ser)
            if chunk:
                buf += chunk
            if prompt_at_buffer_end(buf, self.prompt):
                break
        return self._extract_response(buf, "")

    def _extract_response(self, raw: bytes, echoed: str) -> str:
        text = raw.decode(errors="replace")
        # strip the echoed command and surrounding prompt/whitespace
        lines = [ln.strip() for ln in text.replace("\r", "\n").split("\n")]
        lines = [ln for ln in lines if ln and ln != echoed.strip()]
        cleaned = [ln for ln in lines if not _is_prompt_line(ln)]
        return "\n".join(cleaned).strip()

    # -- screen (framebuffer) ---------------------------------------------
    def _monitor_drain(self) -> bytes:
        assert self._mon is not None
        acc = b""
        self._mon.settimeout(0.15)
        while True:
            try:
                chunk = self._mon.recv(65536)
            except OSError:
                break
            if not chunk:
                break
            acc += chunk
        return acc

    def _monitor_cmd(self, cmd: str) -> None:
        self._monitor_drain()
        assert self._mon is not None
        self._mon.sendall(cmd.encode() + b"\n")
        time.sleep(0.5)

    # -- QMP keyboard (press/release independent of each other) ------------
    def _qmp_connect(self) -> None:
        self._qmp = self._connect(self._qmp_path)
        self._qmp.settimeout(0.1)
        self._qmp_read()
        self._qmp_cmd({"execute": "qmp_capabilities"})

    def _qmp_read(self, timeout: float = 2.0) -> list:
        """Read QMP JSON messages until one line is available or timeout."""
        assert self._qmp is not None
        buf = b""
        deadline = time.time() + timeout
        while time.time() < deadline:
            try:
                chunk = self._qmp.recv(65536)
            except OSError:
                if buf:
                    break
                continue
            if not chunk:
                break
            buf += chunk
            if b"\r\n" in buf:
                break
        out = []
        for line in buf.split(b"\r\n"):
            line = line.strip()
            if not line:
                continue
            try:
                out.append(json.loads(line))
            except ValueError:
                pass
        return out

    def _qmp_cmd(self, obj: dict, timeout: float = 2.0) -> dict | None:
        assert self._qmp is not None
        self._qmp.sendall(json.dumps(obj).encode() + b"\n")
        deadline = time.time() + timeout
        while time.time() < deadline:
            for msg in self._qmp_read():
                if "return" in msg or "error" in msg:
                    return msg
        return None

    def key_event(self, qcode: str, down: bool) -> None:
        """Press or release one key through QEMU's input layer.

        qcode uses QEMU key names: ``ctrl``, ``alt``, ``shift``, ``up``,
        ``down``, ``left``, ``right``, ``ret``, ``home``, ``end`` as well as
        single characters. Unlike the monitor ``sendkey`` command this keeps
        other held keys down, so Ctrl+Alt can be held while tapping arrows.
        """
        self._qmp_cmd(
            {
                "execute": "input-send-event",
                "arguments": {
                    "events": [
                        {
                            "type": "key",
                            "data": {
                                "down": down,
                                "key": {"type": "qcode", "data": qcode},
                            },
                        }
                    ]
                },
            }
        )

    def key_down(self, qcode: str) -> None:
        self.key_event(qcode, True)

    def key_up(self, qcode: str) -> None:
        self.key_event(qcode, False)

    def key_tap(self, qcode: str) -> None:
        self.key_event(qcode, True)
        self.key_event(qcode, False)

    def _unique_capture_path(self, suffix: str) -> str:
        """Return a fresh, unused path for one capture inside ``self._tmp``.

        Default captures and fallback destinations must never share a path:
        a later capture would overwrite the earlier image, so a golden compare
        would end up diffing an image against itself (#894).
        """
        fd, path = tempfile.mkstemp(prefix="fb-", suffix=suffix, dir=self._tmp)
        os.close(fd)
        return path

    def screendump(self, dest_ppm: str | None = None) -> str:
        """Capture the emulated framebuffer to a .ppm file and return its path.

        With no destination each call gets a distinct file, so consecutive
        captures do not clobber one another.
        """
        if dest_ppm is None:
            dest_ppm = self._unique_capture_path(".ppm")
        last_err = "screendump did not produce a file"
        for _ in range(4):
            self.drain(quiet=0.02, timeout=0.2)
            try:
                if os.path.exists(dest_ppm):
                    os.remove(dest_ppm)
            except OSError:
                pass
            self._monitor_cmd(f"screendump {dest_ppm}")
            self._monitor_drain()
            deadline = time.time() + 8
            while time.time() < deadline:
                if os.path.exists(dest_ppm) and os.path.getsize(dest_ppm) > 0:
                    return dest_ppm
                self.drain(quiet=0.02, timeout=0.15)
                time.sleep(0.1)
            time.sleep(0.4)
        raise HarnessError(last_err)

    def capture_png(
        self, dest_png: str | None = None, strict: bool = False
    ) -> str:
        """Capture the framebuffer to a .png file and return its path.

        Callers often pass a fixed artifact path (for example under
        ``/opt/cursor/artifacts``) that may not exist or be writable outside
        the editor host.  Fall back to a distinct temp file next to the
        screendump so the capture still succeeds without ever reusing a path
        a later capture (or golden compare) would overwrite (#894).

        With ``strict=True`` the requested destination must be honoured: if
        ImageMagick cannot write ``dest_png``, raise :class:`HarnessError`
        instead of silently substituting a temp path.  Use this for golden
        regeneration and other callers that must not mistake a fallback for a
        successful write (#906).
        """
        ppm = self.screendump()
        png = dest_png or self._unique_capture_path(".png")
        result = subprocess.run(
            ["convert", ppm, png], check=False, capture_output=True
        )
        if result.returncode != 0 and dest_png:
            if strict:
                detail = result.stderr.decode(errors="replace").strip()
                raise HarnessError(
                    f"capture_png could not write {dest_png!r}: {detail}"
                )
            png = self._unique_capture_path(".png")
            subprocess.run(["convert", ppm, png], check=True, capture_output=True)
        elif result.returncode != 0:
            raise subprocess.CalledProcessError(
                result.returncode, result.args, result.stdout, result.stderr
            )
        return png

    def screen_size(self) -> tuple[int, int]:
        """Return the emulated HDMI framebuffer (width, height) in pixels."""
        png = self.capture_png()
        out = subprocess.run(
            ["identify", "-format", "%w %h", png],
            check=True, capture_output=True, text=True,
        ).stdout.split()
        return int(out[0]), int(out[1])

    @staticmethod
    def _parse_pixel_colour(out: str) -> tuple[int, int, int]:
        low = out.lower()
        if "(" in out and ")" in out:
            inner = out[out.find("(") + 1 : out.find(")")]
            parts = [p.strip() for p in inner.replace("%", "").split(",") if p.strip()]
            if len(parts) >= 3:
                r, g, b = (int(float(p)) for p in parts[:3])
                return r, g, b
            if len(parts) == 1 and (low.startswith("gray") or low.startswith("grey")):
                n = int(float(parts[0]))
                return (n, n, n)
        named = {
            "black": (0, 0, 0),
            "white": (255, 255, 255),
            "red": (255, 0, 0),
            "green": (0, 128, 0),
            "lime": (0, 255, 0),
            "blue": (0, 0, 255),
        }
        key = low.split("(")[0].split()[0]
        if key in named:
            return named[key]
        raise HarnessError(f"unparsed pixel colour: {out!r}")

    def screen_pixels(self, coords) -> list[tuple[int, int, int]]:
        """Return (r, g, b) for each (x, y) in coords, capturing once.

        One screendump and one ImageMagick invocation replace a capture per
        pixel, which is the difference between seconds and minutes for tests
        that scan a region.
        """
        coords = list(coords)
        if not coords:
            return []
        png = self.capture_png()
        fmt = "\n".join(f"%[pixel:p{{{x},{y}}}]" for x, y in coords)
        out = subprocess.run(
            ["convert", png, "-format", fmt, "info:"],
            check=True, capture_output=True, text=True,
        ).stdout
        values = [ln for ln in out.splitlines() if ln.strip()]
        if len(values) != len(coords):
            raise HarnessError(
                f"expected {len(coords)} pixels, got {len(values)}"
            )
        return [self._parse_pixel_colour(v) for v in values]

    def screen_pixel(self, x: int, y: int) -> tuple[int, int, int]:
        """Return the (r, g, b) colour of the framebuffer pixel at (x, y)."""
        return self.screen_pixels([(x, y)])[0]

    def image_diff_ratio(self, golden_png: str, fuzz: str = "12%") -> float:
        """Fraction of pixels that differ between the current screen and a
        golden image (ImageMagick absolute-error metric)."""
        png = self.capture_png()
        proc = subprocess.run(
            ["compare", "-metric", "AE", "-fuzz", fuzz, png, golden_png, "null:"],
            capture_output=True, text=True,
        )
        # AE count is reported on stderr (e.g. "1234" or "1.2e+03")
        token = proc.stderr.strip().split()[0].replace(",", "")
        diff = float(token)
        info = subprocess.run(
            ["identify", "-format", "%w %h", golden_png],
            check=True, capture_output=True, text=True,
        ).stdout.split()
        total = int(info[0]) * int(info[1])
        return diff / total if total else 1.0

    def ocr_screen(
        self,
        crop: str | None = "640x300+0+0",
        scale: int = 300,
        threshold: int = 40,
    ) -> str:
        """Screendump the framebuffer and OCR the (preprocessed) text.

        Small bitmap fonts OCR poorly at native size, so the region is
        cropped, converted to high-contrast grayscale and upscaled first.
        """
        ppm = self.screendump()
        png = ppm.replace(".ppm", ".png")
        convert = ["convert", ppm]
        if crop:
            convert += ["-crop", crop, "+repage"]
        convert += [
            "-colorspace", "Gray",
            "-threshold", f"{threshold}%",
            "-resize", f"{scale}%",
            png,
        ]
        subprocess.run(convert, check=True, capture_output=True)
        out = subprocess.run(
            ["tesseract", png, "stdout", "--psm", "6"],
            check=True, capture_output=True, text=True,
        )
        return out.stdout

    def wait_ocr(
        self,
        needle: str,
        timeout: float = 20.0,
        crop: str | None = "640x400+160+0",
        interval: float = 0.5,
    ) -> str:
        """Poll the HDMI framebuffer until OCR contains ``needle`` (case-insensitive)."""
        deadline = time.time() + timeout
        last = ""
        while time.time() < deadline:
            self.drain(quiet=0.02, timeout=0.15)
            last = self.ocr_screen(crop=crop)
            if needle.lower() in last.lower():
                return last
            time.sleep(interval)
        return last
