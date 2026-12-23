"""Steam's 2D stream client crashed as it took its window's icon away (src/v4l2shim/quest1_streamclient.c, 2026-12-23).

A stand-in for SDL's OpenVR driver reads the icon as it does; the shim, preloaded as on the headset, keeps the client from it.
"""
import os
import shutil
import subprocess
import sys

import pytest

from conftest import ROOT

SDL = """#include <stdbool.h>
#include <stdio.h>
bool SDL_SetWindowIcon(void *w, void *icon) { printf("icon %d\\n", ((int *)icon)[2]); (void)w; return true; }
"""
CLIENT = """#include <stdbool.h>
#include <stdio.h>
bool SDL_SetWindowIcon(void *w, void *icon);
int main(void) { int s[4] = {0, 0, 64, 64}; setbuf(stdout, NULL);
  SDL_SetWindowIcon(s, s); SDL_SetWindowIcon(s, NULL); puts("still here"); return 0; }
"""


@pytest.mark.skipif(not sys.platform.startswith("linux") or not shutil.which("gcc"), reason="needs Linux and gcc")
def test_no_icon_does_not_reach_sdl(tmp_path):
    (tmp_path / "sdl.c").write_text(SDL)
    (tmp_path / "client.c").write_text(CLIENT)
    cc = ["gcc", "-std=gnu11", "-O2"]
    sdl, shim = str(tmp_path / "libSDL3.so.0"), str(tmp_path / "shim.so")
    subprocess.run(cc + ["-fPIC", "-shared", "-Wl,-soname,libSDL3.so.0", "-o", sdl, str(tmp_path / "sdl.c")], check=True)
    subprocess.run(cc + ["-fPIC", "-shared", "-fvisibility=hidden", "-o", shim,
                         os.path.join(ROOT, "src", "v4l2shim", "quest1_streamclient.c"), "-ldl"], check=True)

    def run(name, preload):
        exe = str(tmp_path / name)
        subprocess.run(cc + ["-o", exe, str(tmp_path / "client.c"), sdl, "-Wl,-rpath," + str(tmp_path)], check=True)
        env = dict(os.environ, LD_PRELOAD=preload)
        return subprocess.run([exe], env=env, capture_output=True, text=True)

    assert run("streaming_client", "").returncode < 0  # as it was
    r = run("streaming_client", shim)
    assert r.returncode == 0 and r.stdout == "icon 64\nstill here\n"
    assert run("another", shim).returncode < 0  # only the stream client's call is left out
