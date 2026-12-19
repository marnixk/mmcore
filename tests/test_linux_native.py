"""LN-01 (#453): native host build boots and runs the interpreter.

Builds ``native/mmbasic`` (headless stdio platform) and checks the acceptance
behaviour: startup banner, immediate-mode PRINT, and RUN of a ramdisk .BAS.
"""
import os
import plistlib
import re
import shutil
import socket
import struct
import subprocess
import sys
import threading
import time
import zipfile

import pytest

from native_harness import NativeSession, build_native, sdl_backend_available

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BIN = os.path.join(REPO, "native", "mmbasic")

pytestmark = pytest.mark.skipif(
    shutil.which("cc") is None or shutil.which("make") is None,
    reason="needs a host C toolchain (cc/make)",
)


@pytest.fixture(scope="module")
def mmb_linux():
    build_native()
    assert os.path.isfile(BIN), "native build produced no binary"
    return BIN


def _run(binary, text):
    proc = subprocess.run(
        [binary], input=text, text=True, capture_output=True, timeout=120
    )
    return proc.stdout + proc.stderr


def test_shutdown_unsupported_on_stdio_host(mmb_linux):
    out = _run(mmb_linux, "SHUTDOWN\n")
    assert "?SHUTDOWN" in out.upper()


def test_settings_write_failure_is_reported(mmb_linux, tmp_path):
    """A save that cannot reach storage must say so, not fail silently.

    Reproduces the live-ISO shape (C: present but not writable, e.g. after the
    MMCORE mount was lost) and checks the notice plus the absent file.
    """
    if os.name != "posix":
        pytest.skip("needs POSIX mode bits")
    if hasattr(os, "geteuid") and os.geteuid() == 0:
        pytest.skip("root can write to a 0555 directory")

    drive = tmp_path / "drive"
    cdir = drive / "C"
    cdir.mkdir(parents=True)
    os.chmod(cdir, 0o555)
    try:
        proc = subprocess.run(
            [mmb_linux],
            input="OPTION TAB 8\n",
            text=True,
            capture_output=True,
            timeout=120,
            env=dict(os.environ, MMB_DRIVE_ROOT=str(drive)),
        )
    finally:
        os.chmod(cdir, 0o755)
    out = proc.stdout + proc.stderr
    assert "settings not saved" in out, out
    assert not (cdir / ".mmbasic.ini").exists()


def test_settings_save_writes_when_storage_is_writable(mmb_linux, tmp_path):
    drive = tmp_path / "drive"
    (drive / "C").mkdir(parents=True)
    proc = subprocess.run(
        [mmb_linux],
        input="OPTION TAB 8\n",
        text=True,
        capture_output=True,
        timeout=120,
        env=dict(os.environ, MMB_DRIVE_ROOT=str(drive)),
    )
    out = proc.stdout + proc.stderr
    assert "settings not saved" not in out, out
    assert (drive / "C" / ".mmbasic.ini").is_file()


def test_native_version_header_regenerates_on_make(tmp_path):
    """#747: the native Makefile must FORCE mmb_version.h to regenerate.

    The target had no prerequisites, so once the header existed it was never
    rewritten and a docs/test-only commit left the binary reporting the
    previous ``Build <version>``. Redirect VERSION_H to a temp path so the real
    header is untouched, and bump MMB_VERSION to prove the second make
    rewrites it (a no-op second make would keep the first version).
    """
    header = str(tmp_path / "mmb_version.h")
    native = os.path.join(REPO, "native")
    for ver in ("v0.0.0-first", "v0.0.0-second"):
        subprocess.run(
            ["make", "-C", native, "VERSION_H=" + header, header],
            check=True,
            capture_output=True,
            text=True,
            env=dict(os.environ, MMB_VERSION=ver),
        )
        with open(header, encoding="utf-8") as fh:
            assert f'#define MMB_VERSION "{ver}"' in fh.read()


def test_banner_and_immediate_print(mmb_linux):
    out = _run(mmb_linux, 'PRINT 2+3\nPRINT "HELLO"\n')
    assert "MMBasic" in out
    assert "> 5" in out
    assert "> HELLO" in out


def test_native_binary_reports_current_git_describe(mmb_linux):
    """#747: native/mmbasic bakes the current git describe version.

    With mmb_version.h FORCEd, the startup banner and CREDITS match HEAD even
    after a commit that touches no build input (docs/tests only).
    """
    ver = subprocess.check_output(
        ["git", "describe", "--tags", "--always"], cwd=REPO, text=True
    ).strip()
    assert f"mmcore operating system - {ver} -" in _run(mmb_linux, 'PRINT "V"\n')
    assert f"build {ver}".lower() in _run(mmb_linux, "CREDITS\n").lower()


def test_quit_ends_headless_repl(mmb_linux):
    """QUIT at the prompt ends the headless app and drops later input."""
    proc = subprocess.run(
        [mmb_linux],
        input='PRINT "BEFORE"\nQUIT\nPRINT "AFTER"\n',
        text=True,
        capture_output=True,
        timeout=120,
    )
    out = proc.stdout + proc.stderr
    assert proc.returncode == 0
    assert "BEFORE" in out
    assert "AFTER" not in out, "QUIT must not run the next line"


def test_quit_stops_running_program(mmb_linux):
    """QUIT inside RUN stops the program and ends the app."""
    program = '10 PRINT "ONE"\n20 QUIT\n30 PRINT "TWO"\nRUN\n'
    proc = subprocess.run(
        [mmb_linux], input=program, text=True, capture_output=True, timeout=120
    )
    out = proc.stdout + proc.stderr
    assert proc.returncode == 0
    assert "ONE" in out
    assert "TWO" not in out



def test_run_ramdisk_program(mmb_linux):
    out = _run(mmb_linux, 'RUN "A:/apps/HELLO.BAS"\n')
    assert "Hello from A:/apps/HELLO.BAS" in out


def test_struct_member_array_variable_indices(mmb_linux):
    """A 2D struct-member array indexed by loop variables must not fault.

    Regression: the trace cache resolved the dotted array name with a NULL
    index vector, so member_index_off() dereferenced NULL. Bare metal read
    address 0 and aliased every element to (0, 0); the native POSIX build
    segfaulted (SIGSEGV). Each element must now round-trip.
    """
    program = (
        "10 TYPE Board\n"
        "20 cells(2, 2) AS INTEGER\n"
        "30 END TYPE\n"
        "40 DIM b AS Board\n"
        "50 FOR i = 0 TO 2\n"
        "60 FOR j = 0 TO 2\n"
        "70 b.cells(i, j) = i * 10 + j\n"
        "80 NEXT j\n"
        "90 NEXT i\n"
        "100 total = 0\n"
        "110 FOR i = 0 TO 2\n"
        "120 FOR j = 0 TO 2\n"
        "130 total = total + b.cells(i, j)\n"
        "140 NEXT j\n"
        "150 NEXT i\n"
        "160 PRINT total\n"
        "RUN\n"
        "QUIT\n"
    )
    proc = subprocess.run(
        [mmb_linux], input=program, text=True, capture_output=True, timeout=120
    )
    out = proc.stdout + proc.stderr
    assert proc.returncode == 0, out
    assert "99" in out, out


def test_runtime_and_host_resolution(mmb_linux):
    """#498: MM.RUNTIME names the native host; MM.HOST.* are its drawable."""
    native = "mac" if sys.platform == "darwin" else "linux"
    out = _run(mmb_linux, "PRINT MM.RUNTIME$\nPRINT MM.RUNTIME\n")
    assert out.count(native) >= 2, out
    assert "?SYNTAX" not in out and "ERROR" not in out.upper()
    out = _run(mmb_linux, "PRINT MM.HOST.HRES, MM.HOST.VRES\n")
    assert "640" in out and "480" in out, out


def test_sdl_integer_scale_viewport(tmp_path):
    """#498: the SDL viewport integer-scales, centres and letterboxes."""
    src = os.path.join(REPO, "tests", "sdl_scale_host.c")
    impl = os.path.join(REPO, "native", "sdl_scale.c")
    exe = os.path.join(str(tmp_path), "sdl_scale_host")
    subprocess.run(
        [
            "cc",
            "-O0",
            "-Wall",
            "-Werror",
            "-I",
            os.path.join(REPO, "native"),
            "-o",
            exe,
            src,
            impl,
        ],
        check=True,
        cwd=REPO,
    )
    out = subprocess.run([exe], check=True, capture_output=True, text=True)
    assert "all checks passed" in out.stdout


def test_libc_sprintf_shim_formats_width_and_precision(tmp_path):
    """#549: the bare-metal sprintf must honour width, zero-pad and precision.

    Native builds use libc's sprintf, so compile libc_shims.c with
    MMB_PLATFORM_POSIX to exercise the shared formatter the Circle shim wraps.
    """
    exe = os.path.join(str(tmp_path), "libc_sprintf_host")
    subprocess.run(
        [
            "cc",
            "-O0",
            "-Wall",
            "-Wextra",
            "-Werror",
            "-DMMB_PLATFORM_POSIX",
            "-o",
            exe,
            os.path.join(REPO, "tests", "libc_sprintf_host.c"),
            os.path.join(REPO, "mmbasic", "src", "libc_shims.c"),
        ],
        check=True,
        cwd=REPO,
    )
    out = subprocess.run([exe], check=True, capture_output=True, text=True)
    assert "all checks passed" in out.stdout, out.stdout + out.stderr


def test_sdl_input_line_capture(tmp_path):
    """A blocking INPUT prompt must keep routing window keys to the program.

    Regression: sdl_read_line blocked on fgetc(stdin) without pumping SDL, so
    typing at an INPUT prompt in the window froze the app.
    """
    sdl = subprocess.run(
        ["pkg-config", "--cflags", "--libs", "sdl2"],
        capture_output=True,
        text=True,
    )
    if sdl.returncode != 0:
        pytest.skip("SDL2 not found (pkg-config sdl2 missing)")
    exe = os.path.join(str(tmp_path), "sdl_input_host")
    subprocess.run(
        [
            "cc",
            "-O0",
            "-Wall",
            "-Werror",
            "-DMMB_PLATFORM_POSIX",
            "-I",
            os.path.join(REPO, "native"),
            "-I",
            os.path.join(REPO, "mmbasic", "include"),
            "-I",
            os.path.join(REPO, "mmbasic", "third_party"),
            "-I",
            os.path.join(REPO, "console"),
            *sdl.stdout.split(),
            "-o",
            exe,
            os.path.join(REPO, "tests", "sdl_input_host.c"),
            os.path.join(REPO, "native", "sdl_input.c"),
        ],
        check=True,
        cwd=REPO,
    )
    env = dict(os.environ, SDL_VIDEODRIVER="dummy")
    out = subprocess.run(
        [exe], check=True, capture_output=True, text=True, env=env
    )
    assert "all checks passed" in out.stdout


def test_sdl_input_pump_is_rate_limited(tmp_path):
    """#1370: a BASIC line must not pay an SDL_PollEvent every time.

    The host checks in tests/sdl_input_host.c prove a key or Ctrl-C that
    arrives inside the 1 ms window is not lost (the next due poll drains the
    whole burst). This runs the same binary in --benchmark mode to report the
    per-line cost before/after the gate.
    """
    sdl = subprocess.run(
        ["pkg-config", "--cflags", "--libs", "sdl2"],
        capture_output=True,
        text=True,
    )
    if sdl.returncode != 0:
        pytest.skip("SDL2 not found (pkg-config sdl2 missing)")
    exe = os.path.join(str(tmp_path), "sdl_input_host_bench")
    subprocess.run(
        [
            "cc",
            "-O0",
            "-Wall",
            "-Werror",
            "-DMMB_PLATFORM_POSIX",
            "-I",
            os.path.join(REPO, "native"),
            "-I",
            os.path.join(REPO, "mmbasic", "include"),
            "-I",
            os.path.join(REPO, "mmbasic", "third_party"),
            "-I",
            os.path.join(REPO, "console"),
            *sdl.stdout.split(),
            "-o",
            exe,
            os.path.join(REPO, "tests", "sdl_input_host.c"),
            os.path.join(REPO, "native", "sdl_input.c"),
        ],
        check=True,
        cwd=REPO,
    )
    env = dict(os.environ, SDL_VIDEODRIVER="dummy")
    out = subprocess.run(
        [exe, "--benchmark"], check=True, capture_output=True, text=True, env=env
    )
    m = re.search(
        r"bench force_ns=([0-9.]+) limited_ns=([0-9.]+)", out.stdout
    )
    assert m, out.stdout + out.stderr
    force, limited = float(m.group(1)), float(m.group(2))
    assert limited < force * 0.5, (
        f"per-line SDL poll is not cheaper: unconditional {force:.1f} ns vs "
        f"gated {limited:.1f} ns"
    )


def test_sdl_clipboard_fallback(tmp_path):
    """#525: the SDL host clipboard falls back to an in-process buffer.

    The dummy video driver has no OS clipboard, so copy/paste must still
    round-trip within the session. Linux-native only: the bare-metal Pi
    leaves both platform clipboard hooks NULL.
    """
    sdl = subprocess.run(
        ["pkg-config", "--cflags", "--libs", "sdl2"],
        capture_output=True,
        text=True,
    )
    if sdl.returncode != 0:
        pytest.skip("SDL2 not found (pkg-config sdl2 missing)")
    exe = os.path.join(str(tmp_path), "sdl_clipboard_host")
    subprocess.run(
        [
            "cc",
            "-O0",
            "-Wall",
            "-Werror",
            "-DMMB_PLATFORM_POSIX",
            "-I",
            os.path.join(REPO, "native"),
            *sdl.stdout.split(),
            "-o",
            exe,
            os.path.join(REPO, "tests", "sdl_clipboard_host.c"),
            os.path.join(REPO, "native", "sdl_clipboard.c"),
        ],
        check=True,
        cwd=REPO,
    )
    out = subprocess.run(
        [exe],
        check=True,
        capture_output=True,
        text=True,
        env=dict(os.environ, SDL_VIDEODRIVER="dummy"),
    )
    assert "all checks passed" in out.stdout


def test_sdl_console_writes_do_not_present_per_char(tmp_path):
    """Console writes must only mark dirty, not present each character.

    Regression: sdl_console_write presented at the end of every call, so the
    line editor's one-character-per-write redraws ran one vsync frame apart and
    the prompt cursor slid across the line instead of jumping like the Pi.
    """
    exe = os.path.join(str(tmp_path), "sdl_console_present_host")
    subprocess.run(
        [
            "cc",
            "-O0",
            "-Wall",
            "-Werror",
            "-DMMB_PLATFORM_POSIX",
            "-I",
            os.path.join(REPO, "native"),
            "-I",
            os.path.join(REPO, "mmbasic", "include"),
            "-I",
            os.path.join(REPO, "mmbasic", "third_party"),
            "-I",
            os.path.join(REPO, "console"),
            "-o",
            exe,
            os.path.join(REPO, "tests", "sdl_console_present_host.c"),
            os.path.join(REPO, "native", "sdl_console.c"),
        ],
        check=True,
        cwd=REPO,
    )
    out = subprocess.run([exe], check=True, capture_output=True, text=True)
    assert "all checks passed" in out.stdout


def _run_env(binary, text, env):
    proc = subprocess.run(
        [binary], input=text, text=True, capture_output=True, timeout=120, env=env
    )
    return proc.stdout + proc.stderr


def test_posix_storage_roundtrip(mmb_linux, tmp_path):
    """LN-08 (#460): physical drive write/list/read over a host directory.

    The lowercase ``c:/a/b.txt`` read also exercises the case-insensitive
    component resolver (the host filesystem is case-sensitive).
    """
    root = tmp_path / "drives"
    env = dict(os.environ, MMB_DRIVE_ROOT=str(root))
    program = (
        'OPEN "C:/A/B.TXT" FOR OUTPUT AS #1\n'
        'PRINT #1,"HELLO STORAGE"\n'
        'CLOSE #1\n'
        'OPEN "c:/a/b.txt" FOR INPUT AS #1\n'
        'LINE INPUT #1, A$\n'
        'PRINT A$\n'
        'CLOSE #1\n'
        'DIR "C:/A"\n'
    )
    out = _run_env(mmb_linux, program, env)
    assert "HELLO STORAGE" in out
    assert "B.TXT" in out
    assert (root / "C" / "A" / "B.TXT").read_text().strip() == "HELLO STORAGE"


def test_open_append_creates_file_at_open(mmb_linux, tmp_path):
    """#1324: POSIX OPEN FOR APPEND creates the target before any write.

    It must also leave an existing file's bytes alone when nothing is written.
    """
    root = tmp_path / "drives"
    cdir = root / "C"
    cdir.mkdir(parents=True)
    (cdir / "KEEP1324.TXT").write_text("KEEP")
    env = dict(os.environ, MMB_DRIVE_ROOT=str(root))

    program = (
        'OPEN "C:/APP1324.TXT" FOR APPEND AS #1\n'
        'PRINT "["; DIR$("C:/APP1324.TXT", FILE); "]"\n'
        'CLOSE #1\n'
        'OPEN "C:/KEEP1324.TXT" FOR APPEND AS #1\n'
        'CLOSE #1\n'
    )
    out = _run_env(mmb_linux, program, env)
    assert "?FILE" not in out, out
    assert "[APP1324.TXT]" in out, out
    assert (cdir / "APP1324.TXT").is_file()
    assert (cdir / "KEEP1324.TXT").read_text() == "KEEP"


def test_open_output_and_append_create_missing_parents(mmb_linux, tmp_path):
    """#1324: the POSIX backend's create-parents behaviour is intentional."""
    root = tmp_path / "drives"
    env = dict(os.environ, MMB_DRIVE_ROOT=str(root))
    program = (
        'OPEN "C:/P1324/OUT/F.TXT" FOR OUTPUT AS #1\n'
        'CLOSE #1\n'
        'OPEN "C:/P1324/APP/G.TXT" FOR APPEND AS #1\n'
        'CLOSE #1\n'
    )
    out = _run_env(mmb_linux, program, env)
    assert "?FILE" not in out, out
    assert (root / "C" / "P1324" / "OUT" / "F.TXT").is_file()
    assert (root / "C" / "P1324" / "APP" / "G.TXT").is_file()


def test_open_write_errors_reported_at_open(mmb_linux, tmp_path):
    """#1324: a read-only C: fails at OPEN for OUTPUT and APPEND, no PRINT #."""
    if os.name != "posix":
        pytest.skip("needs POSIX mode bits")
    if hasattr(os, "geteuid") and os.geteuid() == 0:
        pytest.skip("root can write to a 0555 directory")

    cdir = tmp_path / "drive" / "C"
    cdir.mkdir(parents=True)
    os.chmod(cdir, 0o555)
    env = dict(os.environ, MMB_DRIVE_ROOT=str(tmp_path / "drive"))
    try:
        out = _run_env(
            mmb_linux,
            'OPEN "C:/.APP1324" FOR APPEND AS #1\n'
            'OPEN "C:/.OUT1324" FOR OUTPUT AS #1\n'
            'CLOSE #1\n',
            env,
        )
    finally:
        os.chmod(cdir, 0o755)
    assert out.count("?FILE") >= 2, out
    assert not (cdir / ".APP1324").exists()
    assert not (cdir / ".OUT1324").exists()


def test_open_readonly_file_reported_at_open(mmb_linux, tmp_path):
    """#1324: a writable drive with a read-only file fails at OPEN too."""
    if os.name != "posix":
        pytest.skip("needs POSIX mode bits")
    if hasattr(os, "geteuid") and os.geteuid() == 0:
        pytest.skip("root can write to a 0444 file")

    cdir = tmp_path / "drive" / "C"
    cdir.mkdir(parents=True)
    ro = cdir / "RO1324.TXT"
    ro.write_text("KEEP")
    os.chmod(ro, 0o444)
    env = dict(os.environ, MMB_DRIVE_ROOT=str(tmp_path / "drive"))
    try:
        out = _run_env(
            mmb_linux,
            'OPEN "C:/RO1324.TXT" FOR APPEND AS #1\n'
            'OPEN "C:/RO1324.TXT" FOR OUTPUT AS #1\n'
            'CLOSE #1\n',
            env,
        )
    finally:
        os.chmod(ro, 0o644)
    assert out.count("?FILE") >= 2, out
    assert ro.read_text() == "KEEP"


def test_dir_long_names_and_truncation(mmb_linux, tmp_path):
    """#666/#981: DIR lists full long names and no longer cuts a big folder.

    The structured listing raised the name cap from 80 to 256, so a long host /
    FAT name is shown whole. The entry buffer is now heap-grown until the whole
    folder fits, so neither the long nor the wide listing reports ``... more``.
    """
    root = tmp_path / "drives"
    long_dir = root / "C" / "LONG666"
    many_dir = root / "C" / "MANY666"
    long_dir.mkdir(parents=True)
    many_dir.mkdir(parents=True)
    long_name = "L" + "x" * 120 + "END666.TXT"
    (long_dir / long_name).write_text("L")
    (long_dir / "SHORT.TXT").write_text("S")
    for i in range(520):
        (many_dir / f"F{i:03d}.TXT").write_text("x")

    env = dict(os.environ, MMB_DRIVE_ROOT=str(root))
    program = (
        'DIR "C:/LONG666"\n'
        'DIR "C:/MANY666"\n'
        'DIR "C:/MANY666" /W\n'
    )
    out = _run_env(mmb_linux, program, env)
    assert long_name in out, "long name was truncated"
    assert "SHORT.TXT" in out
    # No cap remains, so neither listing is cut.
    assert "... more" not in out, out
    assert "F519.TXT" in out


def test_dir_cap_keeps_sorted_first(mmb_linux, tmp_path):
    """#981: a folder past the old 512 cap lists completely and stays sorted.

    #676 made the bounded scan keep the sorted-first entries instead of an
    arbitrary first-N cut. The buffer is now heap-grown until the whole folder
    fits, so no sorted entry is dropped and the order is preserved.
    """
    root = tmp_path / "drives"
    many_dir = root / "C" / "CAP676"
    many_dir.mkdir(parents=True)
    for i in range(520):
        (many_dir / f"F{i:03d}.TXT").write_text("x")

    env = dict(os.environ, MMB_DRIVE_ROOT=str(root))
    out = _run_env(mmb_linux, 'DIR "C:/CAP676"\n', env)
    assert "... more" not in out, out
    missing = [i for i in range(520) if f"F{i:03d}.TXT" not in out]
    assert not missing, f"entries dropped: {missing[:5]}"
    assert out.index("F000.TXT") < out.index("F519.TXT")


def test_posix_list_entries_lazy_size(mmb_linux, tmp_path):
    """#694/#981: a large host folder lists completely with correct sizes.

    The scan fills sizes only for the entries it keeps; with the caps removed
    every entry is kept, so a large folder still reports the right size.
    """
    root = tmp_path / "drives"
    many = root / "C" / "SIZE694"
    many.mkdir(parents=True)
    (many / "F000.TXT").write_text("1234567")  # size 7
    for i in range(1, 520):
        (many / f"F{i:03d}.TXT").write_text("x")  # size 1

    env = dict(os.environ, MMB_DRIVE_ROOT=str(root))
    out = _run_env(mmb_linux, 'DIR "C:/SIZE694"\n', env)
    assert re.search(r"F000\.TXT\s+7\b", out), out
    assert "... more" not in out, out
    assert "F519.TXT" in out


def test_recursive_dir_does_not_cut_a_large_folder(mmb_linux, tmp_path):
    """#674: DIR /S scans each folder with the entries API, not a 1 KB buffer.

    The recursive walk used to read every directory into a fixed 1024-byte
    newline buffer, so a folder with a few hundred entries was silently cut
    before matching. Every seeded file must come back now.
    """
    root = tmp_path / "drives"
    folder = root / "C" / "RDEEP" / "SUB"
    folder.mkdir(parents=True)
    for i in range(300):
        (folder / f"file{i:03d}.bas").write_text("x")

    env = dict(os.environ, MMB_DRIVE_ROOT=str(root))
    out = _run_env(mmb_linux, 'DIR /S "C:/RDEEP"\n', env)
    assert "SUB/" in out, out
    missing = [i for i in range(300) if f"file{i:03d}.bas" not in out]
    assert not missing, f"recursive listing dropped {len(missing)} files: {missing[:5]}"


def test_recursive_dir_lists_a_large_tree(mmb_linux, tmp_path):
    """#674/#981: DIR /S lists a tree past the old 4096-result cap.

    Results accumulate as structured entries; the array is now heap-grown so a
    large tree lists completely instead of being cut at DIR_RESULT_MAX.
    """
    root = tmp_path / "drives"
    top = root / "C" / "RTREE"
    top.mkdir(parents=True)
    for d in range(10):
        sub = top / f"D{d}"
        sub.mkdir()
        for i in range(420):
            (sub / f"f{i:04d}.txt").write_text("x")

    env = dict(os.environ, MMB_DRIVE_ROOT=str(root))
    out = _run_env(mmb_linux, 'DIR /S "C:/RTREE"\n', env)
    assert "... more" not in out, out
    assert "D0/" in out, out
    for d in range(10):
        assert f"D{d}/f0000.txt" in out, f"missing D{d}/f0000.txt"
        assert f"D{d}/f0419.txt" in out, f"missing D{d}/f0419.txt"


def test_default_drive_root_creates_only_c(mmb_linux, tmp_path):
    """Default root is $HOME/.mmbasic; only the persistent C: drive is created."""
    home = tmp_path / "home"
    home.mkdir()
    env = dict(os.environ, HOME=str(home))
    env.pop("MMB_DRIVE_ROOT", None)
    _run_env(mmb_linux, "", env)
    assert (home / ".mmbasic" / "C").is_dir()
    for letter in "DEFGH":
        assert not (home / ".mmbasic" / letter).exists()
    for letter in "CDEFGH":
        assert not (home / letter).exists()


def test_unmounted_d_drive_is_absent(mmb_linux, tmp_path):
    """D: is not created unless --drive mounts it."""
    root = tmp_path / "root"
    env = dict(os.environ, MMB_DRIVE_ROOT=str(root))
    out = _run_env(mmb_linux, 'DIR "D:/"\n', env)
    assert (root / "C").is_dir()
    assert not (root / "D").exists()
    assert "?DRIVE" in out.upper()


def test_drive_cli_mount(mmb_linux, tmp_path):
    """--drive DIR binds that host directory to the D: drive."""
    mount = tmp_path / "usb"
    mount.mkdir()
    env = dict(os.environ, MMB_DRIVE_ROOT=str(tmp_path / "root"))
    program = (
        'OPEN "D:/F.TXT" FOR OUTPUT AS #1\n'
        'PRINT #1,"ON D"\n'
        'CLOSE #1\n'
        'DIR "D:/"\n'
    )
    proc = subprocess.run(
        [mmb_linux, "--drive", str(mount)],
        input=program,
        text=True,
        capture_output=True,
        timeout=120,
        env=env,
    )
    out = proc.stdout + proc.stderr
    assert "F.TXT" in out
    assert (mount / "F.TXT").read_text().strip() == "ON D"


def test_posix_drive_label_and_eject(mmb_linux, tmp_path):
    """#518/#523: a mounted drive shows a friendly name and can be ejected."""
    mount = tmp_path / "usb"
    mount.mkdir()
    (mount / "F.TXT").write_text("hi")
    env = dict(os.environ, MMB_DRIVE_ROOT=str(tmp_path / "root"))
    program = (
        'DRIVE "D:"\n'
        "DRIVE\n"
        'EJECT "D:"\n'
        'DIR "D:/"\n'
    )
    proc = subprocess.run(
        [mmb_linux, "--drive", str(mount)],
        input=program,
        text=True,
        capture_output=True,
        timeout=120,
        env=env,
    )
    out = proc.stdout + proc.stderr
    assert 'D: USB "usb"' in out, out
    assert "D: USB ejected" in out, out
    # Once ejected the volume is gone until it is re-inserted.
    assert "?DRIVE" in out.upper(), out


def test_posix_hotplug_seen_during_pause(mmb_linux, tmp_path):
    """#1417: drive hotplug is still noticed within ~1 s inside PAUSE.

    The PAUSE spin only walks the host drives on a one-second gate; this
    checks the notice still appears while a long PAUSE is running.
    """
    import time

    root = tmp_path / "root"
    root.mkdir()
    env = dict(os.environ, MMB_DRIVE_ROOT=str(root))
    p = subprocess.Popen(
        [mmb_linux],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        bufsize=1,
        env=env,
    )

    try:
        p.stdin.write("PAUSE 3000\n")
        p.stdin.flush()
        # Let boot finish and the PAUSE spin take its initial drive snapshot,
        # then plug the drive in; the one-second gate must notice it.
        time.sleep(0.8)
        (root / "D").mkdir(parents=True, exist_ok=True)
        time.sleep(1.5)
        p.stdin.write("QUIT\n")
        p.stdin.flush()
        out = p.communicate(timeout=15)[0]
    finally:
        if p.poll() is None:
            p.kill()
    assert "D: USB mounted" in out, out


def test_posix_hotplug_notice(mmb_linux, tmp_path):
    """#518/#523: a volume appearing/disappearing raises a notice."""
    import time

    root = tmp_path / "root"
    env = dict(os.environ, MMB_DRIVE_ROOT=str(root))
    p = subprocess.Popen(
        [mmb_linux],
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        bufsize=1,
        env=env,
    )

    def send(line):
        p.stdin.write(line + "\n")
        p.stdin.flush()
        time.sleep(0.4)

    try:
        send("PRINT 1")
        (root / "D").mkdir(parents=True, exist_ok=True)
        send("PRINT 2")
        (root / "D").rmdir()
        send("PRINT 3")
        send("QUIT")
        out = p.communicate(timeout=10)[0]
    finally:
        if p.poll() is None:
            p.kill()
    assert "D: USB mounted" in out, out
    assert "D: USB removed" in out, out


def test_posix_storage_case_insensitive_listing(mmb_linux, tmp_path):
    """LN-08 (#460): DIR glob matching is case-insensitive."""
    root = tmp_path / "drives"
    env = dict(os.environ, MMB_DRIVE_ROOT=str(root))
    subprocess.run([mmb_linux], input="", text=True, capture_output=True, env=env)
    target = root / "C" / "Mixed.TXT"
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_text("x")
    out = _run_env(mmb_linux, 'DIR "C:/mixed.*"\n', env)
    assert "Mixed.TXT" in out


def test_posix_dir_large_listing(mmb_linux, tmp_path):
    """#621: a large host directory lists in one scan, folders first.

    Exercises the POSIX backend's dirent fast path and the O(n log n) listing
    sort; every seeded name must come back, with the folder ahead of the files.
    """
    root = tmp_path / "root"
    many = root / "C" / "MANY"
    many.mkdir(parents=True)
    (many / "SUB").mkdir()
    for i in range(300):
        (many / f"file{i:03d}.txt").write_text("x")
    env = dict(os.environ, MMB_DRIVE_ROOT=str(root))
    out = _run_env(mmb_linux, 'DIR "C:/MANY"\n', env)
    assert "SUB/" in out, out
    assert "file000.txt" in out, out
    assert "file299.txt" in out, out
    # Sorted folders-first: SUB precedes the files.
    assert out.index("SUB/") < out.index("file000.txt")
    # Case-insensitive glob still resolves the mixed-case directory.
    out2 = _run_env(mmb_linux, 'DIR "c:/many/sub"\n', env)
    assert "?DIRECTORY" not in out2.upper(), out2


SDL_BIN = os.path.join(REPO, "native", "mmcore")


def _ppm_pixels(path):
    with open(path, "rb") as f:
        assert f.readline().strip() == b"P6"
        w, h = map(int, f.readline().split())
        f.readline()
        data = f.read()
    return w, h, data


def _run_sdl_dump(mmb_linux, program, tmp_path, name):
    if not os.path.isfile(SDL_BIN):
        pytest.skip("SDL2 backend not built (pkg-config sdl2 missing)")
    ppm = os.path.join(str(tmp_path), name + ".ppm")
    env = dict(os.environ, SDL_VIDEODRIVER="dummy", MMB_SDL_DUMP=ppm)
    subprocess.run(
        [SDL_BIN],
        input=program,
        text=True,
        capture_output=True,
        timeout=120,
        env=env,
    )
    assert os.path.isfile(ppm), "expected a framebuffer dump"
    return _ppm_pixels(ppm)


def test_ansi_console_renders_text(mmb_linux, tmp_path):
    """LN-05 (#457): the ANSI console paints text into the framebuffer."""
    w, h, data = _run_sdl_dump(mmb_linux, 'PRINT "RENDER ME"\n', tmp_path, "text")
    nonblack = sum(
        1 for i in range(0, len(data), 3) if data[i] or data[i + 1] or data[i + 2]
    )
    assert nonblack > 100, "no text pixels rendered"


def test_ansi_console_colour(mmb_linux, tmp_path):
    """LN-05 (#457): SGR colour from COLOUR reaches the framebuffer."""
    w, h, data = _run_sdl_dump(
        mmb_linux, 'COLOUR 10\nPRINT "GREENPIX"\n', tmp_path, "green"
    )
    green = 0
    for i in range(0, len(data), 3):
        r, g, b = data[i], data[i + 1], data[i + 2]
        if g > r + 40 and g > b + 40:
            green += 1
    assert green > 50, "expected green glyph pixels for COLOUR 10"


def _pixel_at(data, w, x, y):
    i = (y * w + x) * 3
    return data[i], data[i + 1], data[i + 2]


@pytest.mark.parametrize("bits", [8, 16])
def test_print_paper_matches_cls_fill(mmb_linux, tmp_path, bits):
    """#1462: PRINT cell paper must be byte-identical to the CLS fill.

    Native text used to paint its paper from its own 16-colour ANSI palette
    while CLS went through mmb_pix_store. The two agreed for 16-bit modes but
    not 8-bit, where the RGB332 quantiser maps the CGA colours differently.
    Every palette entry is checked on a fresh cleared screen.
    """
    for bg in range(16):
        fg = 0 if bg == 15 else 15
        program = (
            f"MODE 8,{bits}\n"
            f"COLOR {fg},{bg}\n"
            "CLS\n"
            'PRINT "MMMM"\n'
        )
        w, h, data = _run_sdl_dump(
            mmb_linux, program, tmp_path, f"paper_{bits}_{bg}"
        )
        colors = set(zip(data[0::3], data[1::3], data[2::3]))
        fill = _pixel_at(data, w, w - 20, h - 20)
        fg_rgb = (0, 0, 0) if fg == 0 else (255, 255, 255)
        assert colors <= {fill, fg_rgb}, (
            bits,
            bg,
            sorted(colors - {fill, fg_rgb}),
        )
        assert fg_rgb in colors, (bits, bg, "text was not drawn")


def _is_prompt_grey(rgb):
    r, g, b = rgb
    return (
        abs(r - g) <= 20
        and abs(g - b) <= 20
        and 120 <= r <= 200
        and r + g + b < 620
    )


def _solid_grey_cell(data, w, col, row):
    hits = 0
    for y in range(16):
        for x in range(8):
            i = ((row * 16 + y) * w + col * 8 + x) * 3
            if _is_prompt_grey((data[i], data[i + 1], data[i + 2])):
                hits += 1
    return hits >= 90


def test_prompt_block_cursor_visible(mmb_linux, tmp_path):
    """The SDL prompt must show a solid block cursor like the Pi (issue: no
    active cursor in the AppImage window)."""
    w, h, data = _run_sdl_dump(mmb_linux, "PRINT 1+1\n", tmp_path, "cursor")
    found = [
        (col, row)
        for row in range(20)
        for col in range(24)
        if _solid_grey_cell(data, w, col, row)
    ]
    assert found, "no solid prompt cursor in the SDL framebuffer"


def test_prompt_cursor_survives_mode(mmb_linux, tmp_path):
    """MODE repaints the screen; the prompt cursor must come back."""
    w, h, data = _run_sdl_dump(mmb_linux, "MODE 8\n", tmp_path, "cursor_mode")
    found = [
        (col, row)
        for row in range(20)
        for col in range(30)
        if _solid_grey_cell(data, w, col, row)
    ]
    assert found, "prompt cursor missing after MODE"


@pytest.mark.parametrize("command", ["HELP", "WORDPAD"])
def test_fullscreen_apps_hide_prompt_cursor(mmb_linux, tmp_path, command):
    """The REPL cursor/prompt must not survive into a full-screen TUI app."""
    w, h, data = _run_sdl_dump(mmb_linux, command + "\n", tmp_path, command.lower())
    found = [
        (col, row)
        for row in range(4)
        for col in range(12)
        if _solid_grey_cell(data, w, col, row)
    ]
    assert not found, f"{command} shows a stale prompt cursor at {found}"


def test_console_lf_returns_carriage(mmb_linux, tmp_path):
    """LF must behave as CR+LF, else lines staircase to the right."""
    program = 'CLS\nPRINT "AA"\nPRINT "BB"\n'
    w, h, data = _run_sdl_dump(mmb_linux, program, tmp_path, "crlf")
    rows_left = 0
    for y in range(h):
        base = y * w * 3
        if any(data[base + x * 3 + c] for x in range(8) for c in range(3)):
            rows_left += 1
    assert rows_left >= 2, "lines did not return to column 0"


def test_graphics_shapes_and_readback(mmb_linux, tmp_path):
    """LN-07 (#459): MODE/PIXEL/BOX paint the framebuffer and PIXEL() reads."""
    program = (
        "MODE 8,16\n"
        "CLS RGB(0,0,0)\n"
        "PIXEL 10,10,RGB(255,0,0)\n"
        "BOX 200,200,50,50,1,RGB(0,255,0)\n"
        "PRINT PIXEL(10,10)\n"
    )
    w, h, data = _run_sdl_dump(mmb_linux, program, tmp_path, "shapes")
    assert _pixel_at(data, w, 10, 10) == (255, 0, 0)
    # Box sits below the echoed command rows (y > 80).
    assert _pixel_at(data, w, 200, 200) == (0, 255, 0)
    assert _pixel_at(data, w, 249, 249) == (0, 255, 0)
    assert _pixel_at(data, w, 225, 225) == (0, 0, 0)


SCENE = [
    "CLS",
    "BOX 60,120,200,150,GREEN",
    "LINE 60,120,260,270,RED",
    "CIRCLE 440,200,90,CYAN",
    "LINE 340,120,540,120,YELLOW",
    "PIXEL 500,300,MAGENTA",
]


def _is_red(p):
    r, g, b = p
    return r > 150 and g < 130 and b < 130


def _is_green(p):
    r, g, b = p
    return g > 150 and r < 130 and b < 130


def _is_blue(p):
    r, g, b = p
    return b > 150 and r < 130 and g < 130


def _is_yellow(p):
    r, g, b = p
    return r > 150 and g > 150 and b < 130


def _is_black(p):
    return all(c < 40 for c in p)


def _magick(*args):
    for tool in ("magick", "convert"):
        try:
            r = subprocess.run([tool, *args], capture_output=True)
            if r.returncode == 0 and r.stdout:
                return r.stdout
        except FileNotFoundError:
            pass
    return None


def _shape_pixels(mmb_linux, tmp_path, name, commands):
    w, h, data = _run_sdl_dump(mmb_linux, commands, tmp_path, name)
    return lambda x, y: _pixel_at(data, w, x, y)


def test_graphics_pixel_and_shapes(mmb_linux, tmp_path):
    """LN-21 (#473): exact per-pixel checks matching the Pi graphics tests."""
    p = _shape_pixels(
        mmb_linux, tmp_path, "pixel", "CLS\nPIXEL 300,300,RED\n"
    )
    assert _is_red(p(300, 300))
    assert _is_black(p(300, 340))

    p = _shape_pixels(
        mmb_linux, tmp_path, "line", "CLS\nLINE 50,200,300,200,GREEN\n"
    )
    assert _is_green(p(175, 200))
    assert _is_black(p(175, 260))

    p = _shape_pixels(
        mmb_linux, tmp_path, "box", "CLS\nBOX 100,120,200,150,BLUE\n"
    )
    assert _is_blue(p(200, 120))
    assert _is_blue(p(100, 195))
    assert _is_black(p(200, 195))

    p = _shape_pixels(
        mmb_linux, tmp_path, "circle", "CLS\nCIRCLE 320,240,100,YELLOW\n"
    )
    assert _is_yellow(p(420, 240))
    assert _is_black(p(320, 240))

    p = _shape_pixels(
        mmb_linux,
        tmp_path,
        "circle_fill",
        "CLS\nCIRCLE 200,180,60,1,RGB(255,0,0),RGB(0,255,0)\n",
    )
    assert _is_green(p(200, 180))
    assert _is_red(p(260, 180))
    assert _is_black(p(270, 180))


SPAN_SCENE = (
    "LINE 20,30,300,30,RGB(255,0,0)\n"
    "LINE 40,50,220,180,RGB(0,255,0)\n"
    "BOX 60,200,120,60,1,RGB(0,0,255),RGB(255,255,0)\n"
    "CIRCLE 450,150,50,1,RGB(255,0,255),RGB(0,255,255)\n"
)

# Sampled coordinates across every span primitive: the two line ends and mid,
# a box edge and its fill, the circle fill and rim, and one background pixel.
SPAN_SAMPLES = (
    (20, 30), (160, 30), (300, 30),
    (40, 50), (220, 180),
    (60, 200), (179, 259), (100, 220),
    (450, 150), (500, 150), (400, 400),
)


def test_graphics_span_fast_path_visible_live_surface(mmb_linux, tmp_path):
    """#1082: 1px spans drawn straight to the visible page land exactly.

    The span fast path now covers the display page, so the live surface must
    still show the same pixels the old per-pixel plot path produced (LINE,
    BOX fill and CIRCLE fill all funnel through the shared span writer).
    """
    p = _shape_pixels(
        mmb_linux,
        tmp_path,
        "span_visible",
        "MODE 8,16\nCLS\n" + SPAN_SCENE,
    )
    assert _is_red(p(160, 30))
    assert _is_green(p(40, 50))
    assert _is_green(p(220, 180))
    assert _is_blue(p(60, 200))
    assert _is_yellow(p(100, 220))
    assert _is_blue(p(179, 259))
    assert (0, 255, 255) == p(450, 150)  # circle fill cyan
    assert (255, 0, 255) == p(500, 150)  # circle stroke magenta
    assert _is_black(p(400, 400))


def test_graphics_span_fast_path_matches_hidden_page(mmb_linux, tmp_path):
    """#1082: the visible-page span path stores the same pixels as a hidden page.

    Draw the scene twice, to page 0 (visible, dirty/tracked) and page 1
    (hidden), and compare PIXEL() readback at the sampled points.
    """
    reads = ';",";'.join(f"PIXEL({x},{y},P)" for x, y in SPAN_SAMPLES)
    lines = (
        ["MODE 8,16", "PAGE WRITE 0", "CLS"]
        + SPAN_SCENE.splitlines()
        + ["PAGE WRITE 1", "CLS"]
        + SPAN_SCENE.splitlines()
        + ["FOR P=0 TO 1", f'PRINT "PAGE";P;":";{reads}', "NEXT P"]
    )
    program = "".join(f"{10 * (i + 1)} {line}\n" for i, line in enumerate(lines))
    out = _run(mmb_linux, program + "RUN\n")
    pages = re.findall(r"PAGE(\d):([\d,]+)", out)
    assert len(pages) == 2, out
    visible = [int(v) for v in pages[0][1].split(",")]
    hidden = [int(v) for v in pages[1][1].split(",")]
    assert visible == hidden, (visible, hidden)
    assert sum(1 for v in visible if v & 0xFFFFFF) >= 8, visible


def test_scene_matches_pi_golden(mmb_linux, tmp_path):
    """LN-21 (#473): the CMM2 scene matches the Pi golden within 2%."""
    golden = os.path.join(REPO, "tests", "golden", "scene.png")
    if not os.path.isfile(golden):
        pytest.skip("no golden scene")
    w, h, data = _run_sdl_dump(mmb_linux, "\n".join(SCENE) + "\n", tmp_path, "scene")
    assert (w, h) == (1280, 720)
    ref = _magick(golden, "-depth", "8", "rgb:-")
    if ref is None:
        pytest.skip("ImageMagick not available")
    n = min(len(ref), len(data))
    diff = 0
    for i in range(0, n, 3):
        d = max(
            abs(data[i] - ref[i]),
            abs(data[i + 1] - ref[i + 1]),
            abs(data[i + 2] - ref[i + 2]),
        )
        if d > 5:
            diff += 1
    ratio = diff / (n / 3)
    assert ratio < 0.02, "scene differs from Pi golden by %.4f%%" % (ratio * 100)


def test_audio_backend_runs(mmb_linux, tmp_path):
    """LN-10 (#462): PLAY TONE drives the SDL audio hooks without crashing."""
    if not os.path.isfile(SDL_BIN):
        pytest.skip("SDL2 backend not built (pkg-config sdl2 missing)")
    env = dict(
        os.environ,
        SDL_VIDEODRIVER="dummy",
        SDL_AUDIODRIVER="dummy",
        MMB_DRIVE_ROOT=str(tmp_path / "root"),
    )
    proc = subprocess.run(
        [SDL_BIN],
        input='PLAY TONE 440,50\nPAUSE 200\nPRINT "AUDIO_OK"\n',
        text=True,
        capture_output=True,
        timeout=60,
        env=env,
    )
    assert proc.returncode == 0
    assert "AUDIO_OK" in (proc.stdout + proc.stderr)


def _run_sdl_timed(tmp_path, first_line, quit_line, wait, extra_env=None, args=None):
    if not os.path.isfile(SDL_BIN):
        pytest.skip("SDL2 backend not built (pkg-config sdl2 missing)")
    import time as _time

    env = dict(os.environ, SDL_VIDEODRIVER="dummy", MMB_DRIVE_ROOT=str(tmp_path / "root"))
    if extra_env:
        env.update(extra_env)
    p = subprocess.Popen(
        [SDL_BIN] + list(args or []),
        stdin=subprocess.PIPE,
        stdout=subprocess.PIPE,
        stderr=subprocess.STDOUT,
        text=True,
        env=env,
    )
    p.stdin.write(first_line)
    p.stdin.flush()
    _time.sleep(wait)
    p.stdin.write(quit_line)
    p.stdin.flush()
    _time.sleep(0.2)
    p.stdin.close()
    out = p.stdout.read()
    p.wait(timeout=20)
    return out, p.returncode


def test_term_demo_session(mmb_linux, tmp_path):
    """LN-15 (#467): TERM's local demo host renders and the menu appears."""
    out, rc = _run_sdl_timed(tmp_path, 'TERM "demo",23\n', "\x01x\n", 1.2)
    assert rc == 0
    assert "SYNTAX ERROR" not in out
    assert ("Echo ON" in out) or ("Bookmarks" in out) or ("Boxed" in out)


def test_term_native_presents_session(mmb_linux, tmp_path):
    """TERM must present its session page on the native framebuffer.

    Regression for the black window on `--term host:port`: with no async DMA
    hook the present fell back to the generic path, which sources
    ``display_page`` (the console page) while TERM paints PAGE 2, so the
    session was never shown.
    """
    if not os.path.isfile(SDL_BIN):
        pytest.skip("SDL2 backend not built (pkg-config sdl2 missing)")
    ppm = os.path.join(str(tmp_path), "term.ppm")
    env = dict(os.environ, SDL_VIDEODRIVER="dummy", MMB_SDL_DUMP=ppm)
    subprocess.run(
        [SDL_BIN, "--term", "demo"],
        input="",
        text=True,
        capture_output=True,
        timeout=60,
        env=env,
    )
    w, h, data = _ppm_pixels(ppm)
    nonblack = sum(
        1 for i in range(0, len(data), 3) if data[i] or data[i + 1] or data[i + 2]
    )
    assert nonblack > 200, "TERM painted nothing to the native framebuffer"


def test_connect_loopback_session(mmb_linux, tmp_path):
    """LN-17 (#469) / LN-20 (#472): CONNECT displays data from a TCP server."""
    import socket
    import threading
    import time

    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", 0))
    srv.listen(1)
    port = srv.getsockname()[1]

    def serve():
        conn, _ = srv.accept()
        conn.sendall(b"HELLO TELNET\r\n")
        time.sleep(1.5)
        conn.close()
        srv.close()

    threading.Thread(target=serve, daemon=True).start()
    out, rc = _run_sdl_timed(
        tmp_path, 'CONNECT "127.0.0.1",%d\n' % port, "\x01x\n", 1.0
    )
    assert rc == 0
    assert "HELLO TELNET" in out


def test_tcp_client_loopback(mmb_linux, tmp_path):
    """LN-18 (#470): TCP client connect/send/recv over POSIX sockets."""
    import socket
    import threading
    import time

    srv = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
    srv.setsockopt(socket.SOL_SOCKET, socket.SO_REUSEADDR, 1)
    srv.bind(("127.0.0.1", 0))
    srv.listen(1)
    port = srv.getsockname()[1]
    got = {}

    def serve():
        conn, _ = srv.accept()
        got["req"] = conn.recv(64)
        conn.sendall(b"PONG\n")
        time.sleep(0.2)
        conn.close()
        srv.close()

    thread = threading.Thread(target=serve, daemon=True)
    thread.start()

    program = (
        'OPEN "TCP:127.0.0.1:%d" AS #1\n'
        "PAUSE 200\n"
        'PRINT #1,"PING"\n'
        "PAUSE 200\n"
        "LINE INPUT #1, A$\n"
        "PRINT A$\n"
        "CLOSE #1\n" % port
    )
    env = dict(os.environ, MMB_DRIVE_ROOT=str(tmp_path / "root"))
    out = _run_env(mmb_linux, program, env)
    thread.join(timeout=5)
    assert got.get("req") == b"PING\n"
    assert "PONG" in out


@pytest.mark.parametrize("command", ["FILES", "WORDPAD", "HELP", "AFK"])
def test_tui_apps_render(mmb_linux, tmp_path, command):
    """The fullscreen apps take over the framebuffer through the TUI hooks."""
    w, h, data = _run_sdl_dump(mmb_linux, command + "\n", tmp_path, command)
    nonblack = sum(
        1 for i in range(0, len(data), 3) if data[i] or data[i + 1] or data[i + 2]
    )
    assert nonblack > 500, "app painted nothing"


def test_sdl_backend_headless(mmb_linux):
    """LN-03 (#455): SDL2 core opens a window and runs the interpreter.

    Uses the dummy video driver so the check is headless; the process exits on
    stdin EOF.
    """
    if not os.path.isfile(SDL_BIN):
        pytest.skip("SDL2 backend not built (pkg-config sdl2 missing)")

    env = dict(os.environ, SDL_VIDEODRIVER="dummy")
    proc = subprocess.run(
        [SDL_BIN],
        input='PRINT 2+3\nPRINT "HELLO"\n',
        text=True,
        capture_output=True,
        timeout=120,
        env=env,
    )
    out = proc.stdout + proc.stderr
    assert proc.returncode == 0
    assert "MMBasic" in out
    assert "5" in out
    assert "HELLO" in out


def test_quit_ends_sdl_app(mmb_linux):
    """QUIT at the prompt closes the SDL app instead of returning a prompt."""
    if not os.path.isfile(SDL_BIN):
        pytest.skip("SDL2 backend not built (pkg-config sdl2 missing)")
    env = dict(os.environ, SDL_VIDEODRIVER="dummy")
    proc = subprocess.run(
        [SDL_BIN],
        input='PRINT "BEFORE"\nQUIT\nPRINT "AFTER"\n',
        text=True,
        capture_output=True,
        timeout=120,
        env=env,
    )
    out = proc.stdout + proc.stderr
    assert proc.returncode == 0
    assert "BEFORE" in out
    assert "AFTER" not in out, "QUIT must end the SDL app"


def test_prompt_ctrl_u_clears_line_native(mmb_linux, tmp_path):
    """#1203: Ctrl+U clears the REPL input line on the native SDL/KMS target."""
    if not sdl_backend_available():
        pytest.skip("SDL2 backend not built (pkg-config sdl2 missing)")
    s = NativeSession(tmp_path)
    s.text("PRINT 111")
    s.key("ctrl+u")
    s.text("PRINT 222")
    s.key("enter")
    s.quit()
    out = s.run()
    assert "?SYNTAX" not in out.upper(), out
    assert "222" in out, out


def test_prompt_ctrl_w_deletes_word_native(mmb_linux, tmp_path):
    """#1203: Ctrl+W deletes back to the word start on the native target."""
    if not sdl_backend_available():
        pytest.skip("SDL2 backend not built (pkg-config sdl2 missing)")
    s = NativeSession(tmp_path)
    s.text("PRINT 12345")
    s.key("ctrl+w")
    s.text("99")
    s.key("enter")
    s.quit()
    out = s.run()
    assert "?SYNTAX" not in out.upper(), out
    assert "1234599" not in out, out
    assert "99" in out, out


def test_prompt_ctrl_l_keeps_line_native(mmb_linux, tmp_path):
    """#1203: Ctrl+L clears the screen but keeps the input line (native)."""
    if not sdl_backend_available():
        pytest.skip("SDL2 backend not built (pkg-config sdl2 missing)")
    s = NativeSession(tmp_path)
    s.text("PRINT 77")
    s.key("ctrl+l")
    s.key("enter")
    s.quit()
    out = s.run()
    assert "?SYNTAX" not in out.upper(), out
    assert "77" in out, out
    assert "\x1b[H\x1b[2J" in out, repr(out)


def test_sdl_harness_commands_run_during_run(mmb_linux, tmp_path):
    """#1399: feed/text/shot script commands execute while a program is RUNning.

    The main SDL loop is blocked during RUN.  Without polling the harness from
    the platform input path, the commands after ``feed RUN`` never run and an
    INKEY$ menu loop sits there until the external watchdog kills it.
    """
    if not sdl_backend_available():
        pytest.skip("SDL2 backend not built (pkg-config sdl2 missing)")
    s = NativeSession(tmp_path)
    s.feed("10 K$=INKEY$")
    s.feed('20 IF K$="" THEN GOTO 10')
    s.feed('30 PRINT "GOT:";K$')
    s.feed("40 END")
    s.feed("RUN")
    s.wait_ms(300)
    shot = s.shot("during-run.ppm")
    s.wait_ms(100)
    s.text("a")
    s.wait_ms(300)
    s.quit()
    out = s.run(timeout=15)
    assert s._proc is not None and s._proc.returncode == 0, out
    # The key injected during RUN reached the program's INKEY$ loop.
    assert "GOT:" in out and ("GOT:a" in out or "GOT:A" in out), out
    # The shot command also ran during RUN and produced a real PPM.
    assert os.path.isfile(shot) and os.path.getsize(shot) > 0, shot
    with open(shot, "rb") as f:
        assert f.read(2) == b"P6"


def test_editor_ctrl_o_empty_untitled_after_c_drive_native(mmb_linux, tmp_path):
    """#1382: Ctrl+O on an empty untitled EDIT buffer after C: must not SIGSEGV.

    The native SDL target crashed in outline_scan() because an untitled tab
    has a NULL document buffer.  The outline must open and the app stay alive.
    """
    if not sdl_backend_available():
        pytest.skip("SDL2 backend not built (pkg-config sdl2 missing)")
    drive = tmp_path / "drive"
    (drive / "C").mkdir(parents=True)
    s = NativeSession(
        tmp_path, env={"MMB_DRIVE_ROOT": str(drive)}, binary=SDL_BIN
    )
    s.feed("C:")
    s.feed("PRINT CWD$")
    s.feed("EDIT")
    s.wait_ms(300)
    s.key("ctrl+o")
    s.wait_ms(400)
    s.key("esc")
    s.wait_ms(200)
    s.key("alt+x")
    s.wait_ms(200)
    s.feed("PRINT 42")
    s.quit()
    out = s.run(timeout=60)
    assert s._proc.returncode == 0, out
    assert "C:/" in out, out
    assert "Outline" in out, out
    assert "42" in out, out


def _make_app(path):
    """A minimal packaged app: a zip with MAIN.BAS at the root."""
    with zipfile.ZipFile(path, "w") as z:
        z.writestr("MAIN.BAS", 'PRINT "APP MARKER"\n')
    return path


def _app_env(tmp_path):
    return dict(os.environ, MMB_DRIVE_ROOT=str(tmp_path / "root"))


def test_cli_app_runs_package_headless(mmb_linux, tmp_path):
    """#490: a positional .app runs as an app VM and the process exits."""
    app = _make_app(tmp_path / "HELLO.APP")
    proc = subprocess.run(
        [mmb_linux, str(app)],
        input="",
        text=True,
        capture_output=True,
        timeout=120,
        env=_app_env(tmp_path),
    )
    out = proc.stdout + proc.stderr
    assert proc.returncode == 0
    assert "APP MARKER" in out
    assert "> " not in out, "app VM must not drop to a REPL prompt"


def test_cli_app_repl_flag_stays(mmb_linux, tmp_path):
    """#490: --repl returns to the REPL after the package ends."""
    app = _make_app(tmp_path / "STAY.APP")
    proc = subprocess.run(
        [mmb_linux, "--repl", str(app)],
        input="PRINT 2+3\n",
        text=True,
        capture_output=True,
        timeout=120,
        env=_app_env(tmp_path),
    )
    out = proc.stdout + proc.stderr
    assert proc.returncode == 0
    assert "APP MARKER" in out
    assert "> 5" in out, "--repl should leave a working prompt"


def test_cli_app_sdl_sealed_no_repl(mmb_linux, tmp_path):
    """#490: the SDL build runs an .app and exits with no REPL."""
    if not os.path.isfile(SDL_BIN):
        pytest.skip("SDL2 backend not built (pkg-config sdl2 missing)")
    app = _make_app(tmp_path / "SDLAPP.APP")
    env = dict(os.environ, SDL_VIDEODRIVER="dummy", MMB_DRIVE_ROOT=str(tmp_path / "root"))
    proc = subprocess.run(
        [SDL_BIN, str(app)],
        input="",
        text=True,
        capture_output=True,
        timeout=120,
        env=env,
    )
    out = proc.stdout + proc.stderr
    assert proc.returncode == 0
    assert "APP MARKER" in out
    assert "> " not in out


def test_cli_term_sealed_exits(mmb_linux, tmp_path):
    """#491: --term runs a sealed TERM session; Ctrl+C cannot reach a prompt."""
    out, rc = _run_sdl_timed(
        tmp_path,
        "",
        "\x03\x01x\n",  # Ctrl+C then Alt+X (quit)
        1.2,
        args=["--term", "demo"],
    )
    assert rc == 0
    assert ("Echo ON" in out) or ("Bookmarks" in out) or ("Boxed" in out)
    assert "> " not in out, "sealed TERM must not drop to a REPL prompt"


def test_cli_term_host_parser(mmb_linux, tmp_path):
    """#491: --term accepts host:port; a failed connect exits, no REPL."""
    proc = subprocess.run(
        [mmb_linux, "--term", "127.0.0.1:1"],
        input="",
        text=True,
        capture_output=True,
        timeout=120,
        env=_app_env(tmp_path),
    )
    out = proc.stdout + proc.stderr
    assert proc.returncode == 0
    assert "> " not in out


@pytest.mark.skipif(
    sys.platform != "darwin" or shutil.which("iconutil") is None,
    reason="macOS app packaging needs darwin + iconutil",
)
def test_macos_app_bundle(mmb_linux, tmp_path):
    """Package the SDL build into a self-contained mmcore.app + zip."""
    if not os.path.isfile(SDL_BIN):
        pytest.skip("SDL2 backend not built (pkg-config sdl2 missing)")
    dist = tmp_path / "dist"
    env = dict(os.environ, DIST=str(dist), MMCORE_SKIP_SIGN="1", VERSION="9.9.9")
    subprocess.run(
        ["bash", os.path.join(REPO, "scripts", "package-macos-app.sh")],
        cwd=REPO,
        check=True,
        capture_output=True,
        text=True,
        env=env,
    )

    app = dist / "mmcore.app"
    contents = app / "Contents"
    exe = contents / "MacOS" / "mmcore"
    fw = contents / "Frameworks" / "libSDL2-2.0.0.dylib"
    assert exe.is_file()
    assert fw.is_file(), "SDL2 must be bundled into the app"
    assert (contents / "Resources" / "AppIcon.icns").is_file()

    with open(contents / "Info.plist", "rb") as f:
        plist = plistlib.load(f)
    assert plist["CFBundleIdentifier"] == "com.marnixk.mmcore"
    assert plist["CFBundleExecutable"] == "mmcore"
    assert plist["CFBundleShortVersionString"] == "9.9.9"

    deps = subprocess.run(
        ["otool", "-L", str(exe)], check=True, capture_output=True, text=True
    ).stdout
    assert "@rpath/libSDL2-2.0.0.dylib" in deps, "install name must be rewritten"

    # The shipped bundle is universal: both the executable and the bundled
    # SDL2 dylib must carry arm64 and x86_64 slices.
    arches = subprocess.run(
        ["lipo", "-archs", str(exe)], check=True, capture_output=True, text=True
    ).stdout.split()
    assert "arm64" in arches and "x86_64" in arches
    fw_arches = subprocess.run(
        ["lipo", "-archs", str(fw)], check=True, capture_output=True, text=True
    ).stdout.split()
    assert "arm64" in fw_arches and "x86_64" in fw_arches

    with zipfile.ZipFile(dist / "mmcore-macos-universal.zip") as z:
        names = z.namelist()
    assert any(n.startswith("mmcore.app/Contents/MacOS/mmcore") for n in names)

    # arm64 refuses to launch a modified, unsigned binary, so ad-hoc sign the
    # bundled dylib and app before the headless smoke test.
    for target in (fw, app):
        subprocess.run(
            ["codesign", "--force", "--sign", "-", str(target)],
            check=True,
            capture_output=True,
        )
    proc = subprocess.run(
        [str(exe)],
        input='PRINT "MACOS_BUNDLE_OK"\nCREDITS\n',
        text=True,
        capture_output=True,
        timeout=120,
        env=dict(os.environ, SDL_VIDEODRIVER="dummy"),
    )
    out = proc.stdout + proc.stderr
    assert "MACOS_BUNDLE_OK" in out
    # #780: the binary baked into the bundle must report the clean release
    # version (v-prefixed to match the console), not the pre-tag git-describe
    # suffix that a HEAD-before-tag build would embed.
    assert "v9.9.9" in out, f"bundle must report v9.9.9, got: {out[-500:]}"
    assert "9.9.9-" not in out, "no git-describe suffix in the bundled binary"


@pytest.mark.skipif(
    sys.platform != "darwin",
    reason="macOS app packaging needs darwin",
)
def test_macos_release_requires_notarization(tmp_path):
    """A release build must refuse to produce an unnotarized bundle."""
    env = dict(
        os.environ,
        DIST=str(tmp_path / "dist"),
        MMCORE_REQUIRE_NOTARY="1",
        MMCORE_SKIP_SIGN="1",
        VERSION="9.9.9",
    )
    proc = subprocess.run(
        ["bash", os.path.join(REPO, "scripts", "package-macos-app.sh")],
        cwd=REPO,
        text=True,
        capture_output=True,
        env=env,
    )
    assert proc.returncode != 0
    assert "NOTARY" in (proc.stdout + proc.stderr).upper()


def test_native_packaging_derives_icons_from_branding():
    """#537/#1463: AppImage and .app icons derive from the website favicon art."""
    gen = open(os.path.join(REPO, "scripts", "gen-appicon.py"), encoding="utf-8").read()
    mac = open(
        os.path.join(REPO, "scripts", "package-macos-app.sh"), encoding="utf-8"
    ).read()
    lin = open(
        os.path.join(REPO, "scripts", "package-linux-appimage.sh"), encoding="utf-8"
    ).read()
    assert "assets" in gen and "mmcore-app-icon.png" in gen
    assert "mmcore-app-icon.svg" in gen, "documented single source of truth"
    assert "gen-appicon.py" in mac and "--iconset" in mac
    assert "gen-appicon.py" in lin and "--hicolor" in lin and "mmcore.png" in lin
    assert "--hicolor" in gen
    for name in ("mmcore-app-icon.svg", "mmcore-app-icon.png"):
        assert os.path.isfile(os.path.join(REPO, "assets", "branding", name)), name
    for name in ("mmcore-app-icon-preview-light.png", "mmcore-app-icon-preview-dark.png"):
        assert os.path.isfile(os.path.join(REPO, "assets", "branding", name)), name


def test_native_packaging_bakes_release_version_into_binary():
    """#780: both packaging scripts pass an explicit VERSION into the native
    build as MMB_VERSION (clean, v-prefixed like the console build), so the
    in-app banner/CREDITS show the release version rather than the pre-tag
    git-describe suffix. An unset VERSION keeps the git-describe dev fallback.
    """
    mac = open(
        os.path.join(REPO, "scripts", "package-macos-app.sh"), encoding="utf-8"
    ).read()
    lin = open(
        os.path.join(REPO, "scripts", "package-linux-appimage.sh"), encoding="utf-8"
    ).read()
    for text in (mac, lin):
        assert 'MMB_VERSION="v${VERSION#v}"' in text, (
            "explicit VERSION must be v-prefixed"
        )
        assert "describe --tags" in text, "git-describe dev fallback missing"
    # The resolved value must reach the make invocation that compiles the binary.
    assert 'MMB_VERSION="${MMB_VERSION}"' in mac
    assert 'build-native.sh" MMB_VERSION="${MMB_VERSION}"' in lin


def test_window_identity_and_taskbar_icon():
    """#630: window title `mmcore`, SDL app identity, runtime icon, StartupWMClass."""
    video = open(os.path.join(REPO, "native", "sdl_video.c"), encoding="utf-8").read()
    gen = open(os.path.join(REPO, "scripts", "gen-appicon.py"), encoding="utf-8").read()
    lin = open(
        os.path.join(REPO, "scripts", "package-linux-appimage.sh"), encoding="utf-8"
    ).read()
    make = open(os.path.join(REPO, "native", "Makefile"), encoding="utf-8").read()
    assert 'SDL_CreateWindow("mmcore"' in video
    assert "SDL_HINT_APP_ID" in video
    assert "SDL_HINT_VIDEO_X11_WMCLASS" in video
    assert "SDL_SetWindowIcon" in video
    assert "--carray" in gen and "mmcore_icon" in make
    assert "gen-appicon.py --carray" in make
    assert "StartupWMClass=mmcore" in lin


NTP_UNIX_DELTA = 2208988800
NTP_TARGET = 1790157296  # 2026-09-23 09:54:56 UTC


def _ntp_server(srv, target, got):
    srv.settimeout(20)
    try:
        data, addr = srv.recvfrom(512)
    except OSError:
        return
    got.append(data)
    resp = bytearray(48)
    resp[0] = (4 << 3) | 4  # LI 0, VN 4, mode 4 (server)
    resp[24:32] = data[40:48]  # originate echoes our transmit nonce
    resp[40:44] = struct.pack("!I", target + NTP_UNIX_DELTA)
    srv.sendto(bytes(resp), addr)


def test_ntp_sync_from_loopback_server(mmb_linux):
    """The native UDP transport really speaks NTP and applies the timezone."""
    srv = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
    srv.bind(("127.0.0.1", 0))
    port = srv.getsockname()[1]
    got = []
    th = threading.Thread(
        target=_ntp_server, args=(srv, NTP_TARGET, got), daemon=True
    )
    th.start()
    cmds = [
        f'OPTION NTP SERVER "127.0.0.1:{port}"',
        'OPTION TIMEZONE "Europe/Amsterdam"',
        "NTP",
        "PRINT DATETIME$(EPOCH(NOW))",
        "PRINT TIME$",
        "QUIT",
    ]
    try:
        proc = subprocess.Popen(
            [mmb_linux],
            stdin=subprocess.PIPE,
            stdout=subprocess.PIPE,
            stderr=subprocess.STDOUT,
            text=True,
        )
        out, _ = proc.communicate("\n".join(cmds) + "\n", timeout=90)
    finally:
        srv.close()
    th.join(timeout=5)
    assert got, "NTP server saw no request"
    assert "Time synced:" in out, out
    # Amsterdam standard time is UTC+1: 09:54:56 UTC -> 10:54:56 local.
    assert "23-09-2026 10:54:5" in out, out
    assert "10:54:5" in out, out
    assert "?SYNTAX ERROR" not in out.upper(), out


def test_fullscreen_flag_help_and_headless_noop(mmb_linux, tmp_path):
    """#617: the shared CLI lists --fullscreen; the headless build ignores it."""
    proc = subprocess.run(
        [mmb_linux, "--help"], capture_output=True, text=True, timeout=60
    )
    assert "--fullscreen" in (proc.stdout + proc.stderr)
    proc = subprocess.run(
        [mmb_linux, "--fullscreen"],
        input='PRINT 2+3\n',
        text=True,
        capture_output=True,
        timeout=120,
        env=_app_env(tmp_path),
    )
    out = proc.stdout + proc.stderr
    assert proc.returncode == 0
    assert "> 5" in out


def test_sdl_fullscreen_flag_headless(mmb_linux, tmp_path):
    """#617: native/mmcore accepts --fullscreen and runs under the dummy driver."""
    if not os.path.isfile(SDL_BIN):
        pytest.skip("SDL2 backend not built (pkg-config sdl2 missing)")
    env = dict(
        os.environ, SDL_VIDEODRIVER="dummy", MMB_DRIVE_ROOT=str(tmp_path / "root")
    )
    proc = subprocess.run(
        [SDL_BIN, "--fullscreen"],
        input='PRINT "FS_OK"\nQUIT\n',
        text=True,
        capture_output=True,
        timeout=120,
        env=env,
    )
    out = proc.stdout + proc.stderr
    assert proc.returncode == 0
    assert "FS_OK" in out


def test_sdl_video_window_setup(tmp_path):
    """#617/#630: window title `mmcore` and idempotent fullscreen bookkeeping.

    Runs under SDL_VIDEODRIVER=dummy; the dummy driver still reports the
    desktop-fullscreen flag, so the set/toggle transitions are exercised.
    """
    sdl = subprocess.run(
        ["pkg-config", "--cflags", "--libs", "sdl2"],
        capture_output=True,
        text=True,
    )
    if sdl.returncode != 0:
        pytest.skip("SDL2 not found (pkg-config sdl2 missing)")
    exe = os.path.join(str(tmp_path), "sdl_video_host")
    subprocess.run(
        [
            "cc",
            "-O0",
            "-Wall",
            "-Werror",
            "-DMMB_PLATFORM_POSIX",
            "-I",
            os.path.join(REPO, "native"),
            "-I",
            os.path.join(REPO, "mmbasic", "include"),
            "-I",
            os.path.join(REPO, "mmbasic", "third_party"),
            "-I",
            os.path.join(REPO, "console"),
            *sdl.stdout.split(),
            "-o",
            exe,
            os.path.join(REPO, "tests", "sdl_video_host.c"),
            os.path.join(REPO, "native", "sdl_video.c"),
            os.path.join(REPO, "native", "sdl_scale.c"),
        ],
        check=True,
        cwd=REPO,
    )
    out = subprocess.run(
        [exe],
        check=True,
        capture_output=True,
        text=True,
        env=dict(os.environ, SDL_VIDEODRIVER="dummy"),
    )
    assert "all checks passed" in out.stdout


def _sdl_pkg_config():
    r = subprocess.run(
        ["pkg-config", "--cflags", "--libs", "sdl2"],
        capture_output=True,
        text=True,
    )
    if r.returncode != 0:
        pytest.skip("SDL2 not found (pkg-config sdl2 missing)")
    return r.stdout.split()


def test_sdl_present_dirty_rect_host(tmp_path):
    """#1080: present converts/uploads only the changed rectangle.

    A graphics-heavy program changes a small part of the screen between
    presents; the dirty-rectangle contract is checked in a host build of
    sdl_video.c (compiled with the SDL libraries after the sources so the
    link resolves on distributions that default to --as-needed).
    """
    exe = os.path.join(str(tmp_path), "sdl_video_dirty_host")
    subprocess.run(
        [
            "cc",
            "-O0",
            "-Wall",
            "-Werror",
            "-DMMB_PLATFORM_POSIX",
            "-I",
            os.path.join(REPO, "native"),
            "-I",
            os.path.join(REPO, "mmbasic", "include"),
            "-I",
            os.path.join(REPO, "mmbasic", "third_party"),
            "-I",
            os.path.join(REPO, "console"),
            "-o",
            exe,
            os.path.join(REPO, "tests", "sdl_video_dirty_host.c"),
            os.path.join(REPO, "native", "sdl_video.c"),
            os.path.join(REPO, "native", "sdl_scale.c"),
            *_sdl_pkg_config(),
        ],
        check=True,
        cwd=REPO,
    )
    out = subprocess.run(
        [exe],
        check=True,
        capture_output=True,
        text=True,
        env=dict(os.environ, SDL_VIDEODRIVER="dummy"),
    )
    assert "all checks passed" in out.stdout


def test_sdl_present_is_dirty_rect_and_rate_limited():
    """#1080/#1367: the RUN poll must not present per line, and there is one
    display-period grid for both the present and the scanout alignment.

    check_break runs per line; an unconditional present there (or a full-frame
    conversion in sdl_video_present) made a LINE loop pay ~a vblank per line on
    a Chromebook. Guard the structural properties, since the timing guard below
    only catches a gross regression. The deterministic pacing test lives in
    tests/sdl_video_dirty_host.c.
    """
    video = open(
        os.path.join(REPO, "native", "sdl_video.c"), encoding="utf-8"
    ).read()
    plat = open(
        os.path.join(REPO, "native", "platform_sdl.c"), encoding="utf-8"
    ).read()
    # Only the dirty rectangles are converted and uploaded, as a list.
    assert "sdl_video_mark_dirty_rect" in video
    assert "SDL_DIRTY_MAX" in video
    assert "sdl_video_dirty_rect_at" in video
    assert "SDL_UpdateTexture(s_tex, &src" in video
    # #1083/#1090: only the letterbox bands are cleared, not the whole
    # drawable, but the whole texture is copied every present. SDL's
    # accelerated renderer flips back buffers on present, so a partial copy
    # would leave older-frame cells untouched and ghost in fullscreen.
    assert "SDL_RenderCopy(s_ren, s_tex, 0, &dst)" in video
    assert "SDL_RenderCopy(s_ren, s_tex, &src" not in video
    assert "sdl_scale_map_rect" not in video
    assert "SDL_RenderFillRect" in video
    assert "SDL_RenderClear(s_ren)" not in video
    # #1367/#1380: one microsecond display grid gates the line-loop present.
    # There is no millisecond limiter in the platform and no separate
    # frame-wait clock; the alignment wait reuses this grid.
    assert "sdl_video_present_due" in plat
    assert "SDL_PRESENT_MIN_MS" not in plat
    assert "sdl_frame_wait" not in video
    assert "sdl_video_frame_period_us" in video
    assert "sdl_pace_step" in video
    assert "sdl_pace_peek" in video
    # #1380: the scanout alignment is split by platform. A software renderer
    # or a KMS/DRM driver copies straight into scanout and waits for the grid
    # boundary before that copy; an accelerated/composited window does not.
    assert "SDL_RENDERER_SOFTWARE" in video
    assert "kmsdrm" in video and '"drm"' in video
    assert "MMB_SDL_ALIGN_PRESENT" in video
    assert "sdl_video_present_aligns" in video
    assert "present_align_wait" in video
    # The bounded wait sits inside the aligned branch (which also brackets the
    # wait with the frame-profiler hooks) and only runs there; the
    # forced/program-boundary present passes 0 so it stays immediate.
    align_branch = video.split("if (align)", 1)[1].split(
        "SDL_RenderPresent", 1
    )[0]
    assert "present_align_wait();" in align_branch
    assert "flush_present(0)" in video
    # SDL_Delay survives only in the bounded alignment sleep, not as a second
    # clock in the present path.
    assert video.count("SDL_Delay(") == 1
    # Deliberately no blocking renderer vsync (#1367): a blocking present
    # stalls the interpreter and its SETTICK/ON KEY handlers.
    assert "SDL_RENDERER_PRESENTVSYNC)" not in video
    assert "sdl_video_present_is_vsynced" in video
    # A page copy/blit to the displayed page presents at the program frame
    # boundary; the line-loop poll is the bounded fallback.
    assert "sdl_video_present();" in plat
    assert "sdl_video_present_now" in video


def test_native_console_and_tui_mark_rects_not_whole_screen():
    """#1081: the ANSI console and TUI mark only the cells they touch.

    A PRINT loop / HELP/WORDPAD writes a few cells per present; the whole-screen
    mark made every present convert and upload a full 1366x768 frame. Guard the
    per-cell call sites structurally; the exact console rectangles are checked
    behaviourally in tests/sdl_console_present_host.c.
    """
    console = open(
        os.path.join(REPO, "native", "sdl_console.c"), encoding="utf-8"
    ).read()
    tui = open(os.path.join(REPO, "native", "sdl_tui.c"), encoding="utf-8").read()
    for name, text in (("console", console), ("tui", tui)):
        assert "sdl_video_mark_dirty_rect" in text, name
    # The whole-screen mark survives only for whole-screen fills (reset/fill/
    # restore, TUI prepare); the incremental writers use rectangles.
    assert console.count("sdl_video_mark_dirty()") == 3
    assert tui.count("sdl_video_mark_dirty()") == 1


def test_tui_glyph_marks_one_cell_not_per_pixel(tmp_path):
    """#1379: a TUI glyph marks its cell once, not 128 pixel rects.

    After #1367 the dirty list is a bounded scan, so marking per pixel made a
    full-screen redraw pay a ~16x factor. Checked behaviourally in a host build
    of sdl_tui.c: each glyph/scaled glyph/fill records one enclosing rect.
    """
    exe = os.path.join(str(tmp_path), "sdl_tui_dirty_host")
    subprocess.run(
        [
            "cc",
            "-O0",
            "-Wall",
            "-Werror",
            "-DMMB_PLATFORM_POSIX",
            "-I",
            os.path.join(REPO, "native"),
            "-I",
            os.path.join(REPO, "mmbasic", "include"),
            "-I",
            os.path.join(REPO, "mmbasic", "third_party"),
            "-I",
            os.path.join(REPO, "console"),
            "-o",
            exe,
            os.path.join(REPO, "tests", "sdl_tui_dirty_host.c"),
            os.path.join(REPO, "native", "sdl_tui.c"),
        ],
        check=True,
        cwd=REPO,
    )
    out = subprocess.run([exe], check=True, capture_output=True, text=True)
    assert "all checks passed" in out.stdout


def test_graphics_present_is_not_per_line(mmb_linux, tmp_path):
    """#1080: drawing to the visible page must not cost a present per line.

    Compare the actual SDL_RenderPresent count of the same 256-line loop on
    the visible page (which presents) and on a hidden page (no present, the
    fast path). Counting presents keeps the guard deterministic under CPU
    contention, unlike the old wall-clock ratio; a present-per-line regression
    would add ~256 presents on the visible loop.

    The display-grid scanout alignment is disabled so a present does not wait
    for the next frame boundary here; the pacing/alignment contract itself is
    covered deterministically in tests/sdl_video_dirty_host.c.
    """
    if not os.path.isfile(SDL_BIN):
        pytest.skip("SDL2 backend not built (pkg-config sdl2 missing)")

    def run_count(name, page_write):
        count_file = tmp_path / f"presents-{name}.txt"
        program = (
            "10 MODE 19\n"
            f"20 {page_write}\n"
            "30 FOR y=0 TO 127\n"
            "40 LINE 0,y,320,y,RGB(y*2,0,0)\n"
            "50 LINE 0,y+128,320,y+128,RGB(255-y*2,0,0)\n"
            "60 NEXT y\n"
            '70 PRINT "DONE"\n'
            "RUN\n"
        )
        env = dict(
            os.environ,
            SDL_VIDEODRIVER="dummy",
            MMB_SDL_SERIAL="1",
            MMB_SDL_ALIGN_PRESENT="0",
            MMB_SDL_PRESENT_COUNT=str(count_file),
            MMB_DRIVE_ROOT=str(tmp_path / f"root-{name}"),
        )
        proc = subprocess.run(
            [SDL_BIN],
            input=program,
            text=True,
            capture_output=True,
            timeout=180,
            env=env,
        )
        assert proc.returncode == 0, proc.stdout + proc.stderr
        assert "DONE" in proc.stdout, proc.stdout + proc.stderr
        assert count_file.is_file(), "present counter was not written"
        return int(count_file.read_text().strip())

    visible = run_count("visible", "REM")
    hidden = run_count("hidden", "PAGE WRITE 1")
    extra = visible - hidden
    assert extra < 128, (
        f"visible-page 256-line loop added {extra} presents over the hidden "
        f"page ({visible} vs {hidden}); the RUN poll is presenting per line "
        "again"
    )


def _build_sdl_framebuffer_host(tmp_path, name, extra=()):
    sdl = subprocess.run(
        ["pkg-config", "--cflags", "--libs", "sdl2"],
        capture_output=True,
        text=True,
    )
    if sdl.returncode != 0:
        pytest.skip("SDL2 not found (pkg-config sdl2 missing)")
    exe = os.path.join(str(tmp_path), name)
    subprocess.run(
        [
            "cc",
            "-O0",
            "-Wall",
            "-Werror",
            "-DMMB_PLATFORM_POSIX",
            "-I",
            os.path.join(REPO, "native"),
            "-I",
            os.path.join(REPO, "mmbasic", "include"),
            "-I",
            os.path.join(REPO, "mmbasic", "third_party"),
            "-I",
            os.path.join(REPO, "console"),
            *extra,
            *sdl.stdout.split(),
            "-o",
            exe,
            os.path.join(REPO, "tests", "sdl_framebuffer_host.c"),
            os.path.join(REPO, "native", "sdl_video.c"),
            os.path.join(REPO, "native", "sdl_scale.c"),
        ],
        check=True,
        cwd=REPO,
    )
    return exe


def test_sdl_framebuffer_default_driver(tmp_path):
    """#828: a KMSDRM build defaults the driver but never overrides one."""
    env = {k: v for k, v in os.environ.items() if k != "SDL_VIDEODRIVER"}

    fb = _build_sdl_framebuffer_host(
        tmp_path, "sdl_framebuffer_fb", ["-DMMB_SDL_FRAMEBUFFER=1"]
    )
    out = subprocess.run(
        [fb, "fb"], check=True, capture_output=True, text=True, env=env
    )
    assert "all checks passed" in out.stdout

    desktop = _build_sdl_framebuffer_host(tmp_path, "sdl_framebuffer_desktop")
    out = subprocess.run(
        [desktop, "desktop"],
        check=True,
        capture_output=True,
        text=True,
        env=env,
    )
    assert "all checks passed" in out.stdout


def test_double_flag_help_and_headless_noop(mmb_linux, tmp_path):
    """#736/#739: the shared CLI lists --double; the headless build ignores it."""
    proc = subprocess.run(
        [mmb_linux, "--help"], capture_output=True, text=True, timeout=60
    )
    assert "--double" in (proc.stdout + proc.stderr)
    proc = subprocess.run(
        [mmb_linux, "--double"],
        input='PRINT 2+3\n',
        text=True,
        capture_output=True,
        timeout=120,
        env=_app_env(tmp_path),
    )
    out = proc.stdout + proc.stderr
    assert proc.returncode == 0
    assert "> 5" in out


# Report the framebuffer and host-drawable sizes as `D1 w,h,hostw,hosth`.
_D1 = (
    'PRINT "D1 " + STR$(MM.HRES) + "," + STR$(MM.VRES) + ","'
    ' + STR$(MM.HOST.HRES) + "," + STR$(MM.HOST.VRES)'
)


def _d1_dims(out):
    """Every `D1 w,h,hostw,hosth` line as an int tuple."""
    return [
        tuple(int(v) for v in m)
        for m in re.findall(r"D1 (\d+),(\d+),(\d+),(\d+)", out)
    ]


def test_sdl_double_flag_headless(tmp_path):
    """#736/#739: --double opens a 2x window and MODE keeps the 2x client."""
    if not os.path.isfile(SDL_BIN):
        pytest.skip("SDL2 backend not built (pkg-config sdl2 missing)")
    env = dict(
        os.environ, SDL_VIDEODRIVER="dummy", MMB_DRIVE_ROOT=str(tmp_path / "root")
    )
    proc = subprocess.run(
        [SDL_BIN, "--double"],
        input=f"{_D1}\nMODE 7\n{_D1}\nQUIT\n",
        text=True,
        capture_output=True,
        timeout=120,
        env=env,
    )
    out = proc.stdout + proc.stderr
    assert proc.returncode == 0, out
    dims = _d1_dims(out)
    assert len(dims) == 2, out
    # The host drawable is twice the framebuffer, with no letterbox.
    for fw, fh, hw, hh in dims:
        assert (hw, hh) == (2 * fw, 2 * fh), out
    # MODE 7 is 320x240, so the resized window must stay 640x480, not 1:1.
    assert dims[1] == (320, 240, 640, 480), out


def test_sdl_double_fullscreen_interplay(tmp_path):
    """#736/#739: --double --fullscreen, and Alt+Enter, restore a 2x window."""
    if not os.path.isfile(SDL_BIN):
        pytest.skip("SDL2 backend not built (pkg-config sdl2 missing)")
    env = dict(
        os.environ, SDL_VIDEODRIVER="dummy", MMB_DRIVE_ROOT=str(tmp_path / "root")
    )
    harness = tmp_path / "harness.txt"

    # Startup fullscreen plus --double: leaving fullscreen restores 2x, not 1:1.
    harness.write_text("key alt+enter\n" f"feed {_D1}\n" "quit\n")
    proc = subprocess.run(
        [SDL_BIN, "--double", "--fullscreen"],
        text=True,
        capture_output=True,
        timeout=120,
        env=dict(env, MMB_SDL_HARNESS=str(harness)),
    )
    out = proc.stdout + proc.stderr
    assert proc.returncode == 0, out
    dims = _d1_dims(out)
    assert len(dims) == 1, out
    fw, fh, hw, hh = dims[0]
    assert (hw, hh) == (2 * fw, 2 * fh), out

    # From a windowed --double, Alt+Enter in and out must land back at 2x.
    harness.write_text("key alt+enter\n" "key alt+enter\n" f"feed {_D1}\n" "quit\n")
    proc = subprocess.run(
        [SDL_BIN, "--double"],
        text=True,
        capture_output=True,
        timeout=120,
        env=dict(env, MMB_SDL_HARNESS=str(harness)),
    )
    out = proc.stdout + proc.stderr
    assert proc.returncode == 0, out
    dims = _d1_dims(out)
    assert len(dims) == 1, out
    fw, fh, hw, hh = dims[0]
    assert (hw, hh) == (2 * fw, 2 * fh), out


def _build_ntp_host(tmp_path, name, *defines):
    """Compile tests/ntp_host.c + the real ntp.c against the NTP shims."""
    exe = os.path.join(str(tmp_path), name)
    subprocess.run(
        [
            "cc",
            "-O0",
            "-Wall",
            "-Wextra",
            "-Werror",
            *defines,
            "-I",
            os.path.join(REPO, "tests", "ntp_shim"),
            "-o",
            exe,
            os.path.join(REPO, "tests", "ntp_host.c"),
            os.path.join(REPO, "mmbasic", "src", "ntp.c"),
        ],
        check=True,
        cwd=REPO,
    )
    return exe


def test_ntp_boot_autosync_host_build_is_disabled(tmp_path):
    """#1181: the POSIX host/desktop build never auto-syncs.

    net_posix.c reports the network as always available, so the boot poll would
    otherwise reach the developer's real network from the test harness. The
    host build compiles the real ntp.c without MMB_NTP_AUTOSYNC: even with the
    link ready and OPTION NTP ON the fake exchange must never be called.
    """
    exe = _build_ntp_host(tmp_path, "ntp_host", "-DMMB_PLATFORM_POSIX")
    for scenario in ("host_off", "host_forced_on"):
        out = subprocess.run(
            [exe, scenario], capture_output=True, text=True, timeout=60
        )
        assert out.returncode == 0, out.stdout + out.stderr
        assert "all checks passed" in out.stdout


def test_ntp_boot_autosync_framebuffer_waits_for_link(tmp_path):
    """#1181: the framebuffer/ISO build syncs at boot and waits for the link.

    Compiled with MMB_NTP_AUTOSYNC (as the FB target defines it), the fake
    clock/link show: offline polls stay quiet, a link that appears triggers an
    immediate sync, failures retry inside a bounded window, and a link that
    appears after that window still gets a fresh attempt.
    """
    exe = _build_ntp_host(
        tmp_path, "ntp_auto", "-DMMB_PLATFORM_POSIX", "-DMMB_NTP_AUTOSYNC"
    )
    for scenario in ("offline", "linkup", "retry_window", "late_linkup"):
        out = subprocess.run(
            [exe, scenario], capture_output=True, text=True, timeout=60
        )
        assert out.returncode == 0, out.stdout + out.stderr
        assert "all checks passed" in out.stdout


def test_ntp_autosync_scoped_to_framebuffer_target():
    """#1181: only the framebuffer/ISO target opts into boot auto-sync.

    The host stdio and desktop SDL builds share MMB_PLATFORM_POSIX but must
    keep the gate off, so MMB_NTP_AUTOSYNC is defined inside the FB block only.
    """
    make = open(os.path.join(REPO, "native", "Makefile"), encoding="utf-8").read()
    assert "-DMMB_NTP_AUTOSYNC=1" in make
    fb_at = make.index("ifneq ($(FB),")
    assert "-DMMB_NTP_AUTOSYNC=1" in make[fb_at : fb_at + 800], (
        "auto-sync must be an FB-target opt-in"
    )

def test_term_bookmarks_reload_after_file_replaced(mmb_linux, tmp_path):
    """Reloading after a suspend/resume remount must not keep a stale stream.

    Native storage keeps one open FILE* per volume.  A remount (or a file
    replaced underneath it) can leave that stream on the old inode, reading
    EOF or stale bytes, which made TERM show an empty bookmark list until a
    reboot.  Replace the file between two TERM sessions and check the second
    session reads the new content.
    """
    if not os.path.isfile(SDL_BIN):
        pytest.skip("SDL2 backend not built (pkg-config sdl2 missing)")
    drive = tmp_path / "drive"
    cdir = drive / "C"
    cdir.mkdir(parents=True)
    cfg = cdir / ".termconfig"

    def write_cfg(name):
        tmp = cdir / ".termconfig.new"
        tmp.write_text(
            "# TERM bookmarks\n\n[bm.0]\nname=%s\nhost=demo\nport=23\n" % name
        )
        os.replace(tmp, cfg)

    def enter_term_and_list(session):
        session.feed("TERM")
        session.wait_ms(600)
        session.key("f10")
        session.wait_ms(300)
        session.text("b")
        session.wait_ms(400)

    def leave_term(session):
        session.key("f10")
        session.wait_ms(300)
        session.text("x")
        session.wait_ms(800)

    write_cfg("Alpha")
    s = NativeSession(tmp_path, env={"MMB_DRIVE_ROOT": str(drive)}, binary=SDL_BIN)
    enter_term_and_list(s)
    # Order the file replacement against the guest instead of racing a sleep:
    # the first list must be read before Beta replaces the file on disk.
    first_list = s.mark("first-list.seen")
    s.start()
    s.wait_mark(first_list)

    write_cfg("Beta")    # same path, new inode
    leave_term(s)
    enter_term_and_list(s)
    second_list = s.mark("second-list.seen")
    s.wait_mark(second_list)
    s.quit()
    out = s.wait(timeout=60)
    assert out.count("Bookmarks\nAlpha") >= 1, out
    assert out.count("Bookmarks\nBeta") >= 1, out
