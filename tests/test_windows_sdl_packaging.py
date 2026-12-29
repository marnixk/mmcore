"""Windows packages must include SDL3 when SDL2 is provided by sdl2-compat."""

import os
import shutil
import subprocess
import sys
import zipfile

import pytest

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def executable(path, content):
    path.write_text(content)
    path.chmod(0o755)


@pytest.mark.parametrize(
    "kind,has_sdl3",
    [("classic", False), ("classic", True), ("compat", True), ("compat", False)],
)
@pytest.mark.parametrize("with_objdump", [True, False])
def test_package_windows_sdl_runtime(tmp_path, kind, has_sdl3, with_objdump):
    repo = tmp_path / "repo"
    (repo / "scripts").mkdir(parents=True)
    (repo / "native").mkdir()
    shutil.copy(os.path.join(REPO, "scripts", "package-windows.sh"), repo / "scripts")
    executable(repo / "scripts" / "sign-windows-exe.sh", "#!/usr/bin/env bash\nexit 0\n")
    (repo / "scripts" / "gen-appicon.py").write_text(
        "import sys\nopen(sys.argv[-1], 'wb').write(b'icon')\n"
    )
    (repo / "native" / "mmcore.exe").write_bytes(b"exe")

    sdl = tmp_path / "sdl"
    (sdl / "bin").mkdir(parents=True)
    (sdl / "bin" / "SDL2.dll").write_bytes(
        b"\x00sdl2-compat\x00SDL3.dll\x00" if kind == "compat" else b"classic SDL2"
    )
    (sdl / "bin" / "libwinpthread-1.dll").write_bytes(b"winpthread")
    if has_sdl3:
        (sdl / "bin" / "SDL3.dll").write_bytes(b"sdl3")
        (sdl / "bin" / "libsdl3dep.dll").write_bytes(b"sdl3 dependency")

    tools = tmp_path / "tools"
    tools.mkdir()
    executable(tools / "objdump", """#!/bin/bash
case "$2" in
  *mmcore.exe) echo 'DLL Name: SDL2.dll'; echo 'DLL Name: libwinpthread-1.dll' ;;
  *SDL3.dll) echo 'DLL Name: libsdl3dep.dll'; echo 'DLL Name: KERNEL32.dll' ;;
esac
""")
    executable(tools / "zip", """#!""" + sys.executable + """
import os, sys, zipfile
with zipfile.ZipFile(sys.argv[-2], 'w') as z:
    for name in sorted(os.listdir('.')):
        z.write(name)
""")

    env = dict(os.environ)
    env.update({
        "SKIP_BUILD": "1",
        "SDL2_ROOT": str(sdl),
        "DIST": str(repo / "dist"),
        "CC": str(tools / "no-such-compiler"),
        "OBJDUMP": str(tools / "objdump"),
        "PATH": str(tools) + os.pathsep + env.get("PATH", ""),
        "MMCORE_REQUIRE_WIN_SIGN": "",
        "MMCORE_SKIP_WIN_SIGN": "1",
    })
    env.pop("MINGW_PREFIX", None)

    if not with_objdump:
        # Hide objdump while retaining the other utilities used by the script.
        bare = tmp_path / "bare"
        bare.mkdir()
        for name in ("bash", "dirname", "rm", "mkdir", "cp", "sed", "tr", "grep", "ls", "cat"):
            found = shutil.which(name)
            assert found, name
            (bare / name).symlink_to(found)
        (bare / "python3").symlink_to(sys.executable)
        (bare / "zip").symlink_to(tools / "zip")
        env["PATH"] = str(bare)
        env.pop("OBJDUMP")

    result = subprocess.run(
        ["bash", str(repo / "scripts" / "package-windows.sh")],
        env=env, text=True, capture_output=True,
    )
    archive = repo / "dist" / "mmcore-windows-x86_64.zip"
    if kind == "compat" and not has_sdl3:
        if any(os.path.isfile(os.path.join(d, "SDL3.dll")) for d in ("/mingw64/bin", "/clang64/bin")):
            pytest.skip("host toolchain provides SDL3.dll")
        assert result.returncode != 0
        assert "SDL3.dll was not found" in result.stderr
        assert not archive.exists()
        return

    assert result.returncode == 0, result.stdout + result.stderr
    with zipfile.ZipFile(archive) as z:
        names = set(z.namelist())
        if kind == "compat":
            assert z.read("SDL3.dll") == b"sdl3"
            if with_objdump:
                assert "libsdl3dep.dll" in names
        else:
            assert "SDL3.dll" not in names
        assert {"mmcore.exe", "SDL2.dll", "libwinpthread-1.dll"} <= names
        assert "KERNEL32.dll" not in names
