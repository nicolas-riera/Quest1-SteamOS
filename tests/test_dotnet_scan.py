"""What a .NET game asks of an arm64 Mono (src/steamgames/dotnet/dotnet_scan.py), on small files made here."""
import os
import struct
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "src", "steamgames", "dotnet"))
import dotnet_scan as scan  # noqa: E402


def pe(machine=0x14c, clr=None):
    """A PE32 file with one section, at 0x2000 in memory and 0x200 in the file, that holds `clr`."""
    data = clr or b""
    head = b"MZ".ljust(0x3c, b"\0") + struct.pack("<I", 0x40) + b"PE\0\0" + struct.pack("<HHIIIHH", machine, 1, 0, 0, 0, 224, 0x102)
    optional = struct.pack("<H", 0x10b).ljust(92, b"\0") + struct.pack("<I", 16)
    directories = b"".join(struct.pack("<II", 0x2000, 72) if i == 14 and clr else bytes(8) for i in range(16))
    section = b".text\0\0\0" + struct.pack("<IIII", len(data), 0x2000, len(data), 0x200) + bytes(16)
    return (head + optional + directories + section).ljust(0x200, b"\0") + data


def assembly(name, flags=1, calls=(), references=(), methods=(), texts="", resources=(), uses=None):
    """A .NET file: calls [(library, function)], methods [their ImplFlags], resources [(name, content)], uses (one of the references, a type, its member): by its method Main."""
    names, at = b"\0", {}

    def string(s):
        nonlocal names
        if s not in at:
            at[s] = len(names)
            names += s.encode() + b"\0"
        return at[s]

    libraries = sorted({c[0] for c in calls})
    blob, content, offsets = b"\0" + b"\x04key!", b"", []
    for _, c in resources:
        offsets.append(len(content))
        content += struct.pack("<I", len(c)) + c
    main = len(content)
    if uses:
        content += b"\x1a\x28" + struct.pack("<I", 0x0a000001) + b"\x2a"  # a method of 6 bytes: call the first member referred to, and return
    rows = {
        0: [struct.pack("<HHHHH", 0, string(name), 0, 0, 0)],
        1: [struct.pack("<HHH", references.index(uses[0]) + 1 << 2 | 2, string(uses[1]), string("Space"))] if uses else [],
        2: [struct.pack("<IHHHHH", 0, string("Program"), 0, 0, 1, 1)],
        6: [struct.pack("<IHHHHH", 0, impl, 0, string("m"), 0, 1) for impl in methods] +
           ([struct.pack("<IHHHHH", 0x3000 + main, 0, 0, string("Main"), 0, 1)] if uses else []) +
           [struct.pack("<IHHHHH", 0, 0, 0x2000, string(f), 0, 1) for _, f in calls],
        10: [struct.pack("<HHH", 1 << 3 | 1, string(uses[2]), 0)] if uses else [],
        26: [struct.pack("<H", string(x)) for x in libraries],
        28: [struct.pack("<HHHH", 0, (len(methods) + bool(uses) + i + 1) << 1 | 1, string(f), libraries.index(x) + 1) for i, (x, f) in enumerate(calls)],
        32: [struct.pack("<IHHHHIHHH", 0, 1, 0, 0, 0, 0, 1, string(name), 0)],
        35: [struct.pack("<HHHHIHHHH", 4, 0, 0, 0, 0, 0, string(r), 0, 0) for r in references],
        40: [struct.pack("<IIHH", o, 1, string(n), 0) for o, (n, _) in zip(offsets, resources)],
    }
    rows = {n: r for n, r in rows.items() if r}
    tables = struct.pack("<IBBBBQQ", 0, 2, 0, 0, 1, sum(1 << n for n in rows), 0) + b"".join(struct.pack("<I", len(r)) for r in rows.values()) + \
        b"".join(b"".join(r) for r in rows.values())
    streams = [(b"#~\0\0", tables), (b"#Strings\0\0\0\0", names), (b"#Blob\0\0\0", blob), (b"#US\0", b"\0" + texts.encode("utf-16-le"))]
    streams = [(n, s + bytes(-len(s) % 4)) for n, s in streams]
    root = b"BSJB" + struct.pack("<HHII", 1, 1, 0, 12) + b"v4.0.30319\0\0" + struct.pack("<HH", 0, len(streams))
    o = len(root) + sum(8 + len(n) for n, _ in streams)
    for n, s in streams:
        root += struct.pack("<II", o, len(s)) + n
        o += len(s)
    root += b"".join(s for _, s in streams)
    clr = struct.pack("<IHHIIII", 72, 2, 5, 0x2000 + 72, len(root), flags, 0) + struct.pack("<II", 0x3000, len(content))
    return pe(clr=(clr.ljust(72, b"\0") + root).ljust(0x1000, b"\0") + content)  # the resources and the code at 0x3000


def game(tmp_path, files):
    for name, data in files.items():
        path = tmp_path / name
        path.parent.mkdir(exist_ok=True)
        path.write_bytes(data)
    return str(tmp_path)


def test_an_xna_game_is_il_whose_x86_libraries_need_a_stand_in(tmp_path, capsys):
    folder = game(tmp_path, {
        "Game.exe": assembly("Game", 3, [("steam_api", "SteamAPI_Init"), ("steam_api", "SteamAPI_Shutdown"), ("user32.dll", "SetWindowLong")],
                             ["Microsoft.Xna.Framework", "mscorlib"], [0], "SteamUser023"),
        "steam_api.dll": pe(), "Launcher.exe": pe(0x8664), "readme.dll": b"not one"})
    files, calls, native, steam = scan.scan(folder)
    assert files["Game.exe"] == ("IL, x86 only", {"Microsoft.Xna.Framework": "4.0.0.0", "mscorlib": "4.0.0.0"})
    assert calls == {"steam_api": {"SteamAPI_Init", "SteamAPI_Shutdown"}, "user32.dll": {"SetWindowLong"}}
    assert native == {"steam_api.dll": "x86", "launcher.exe": "x86-64"} and steam == ["SteamUser023"]
    scan.main(folder)
    said = capsys.readouterr().out
    assert "Game.exe  (Microsoft.Xna.Framework 4.0.0.0)" in said and "-> IL alone, with an arm64 steam_api.dll" in said
    assert "native, called by none of these: launcher.exe" in said


def test_x86_code_in_a_net_file_is_seen(tmp_path, capsys):
    """C++/CLI: its methods are machine code, and no arm64 Mono can load it. Its header may still say IL only."""
    folder = game(tmp_path, {"Game.exe": assembly("Game", 1, references=["Wrapper", "Odd"]), "Wrapper.dll": assembly("Wrapper", 16), "Odd.dll": assembly("Odd", 1, methods=[0, 1 | 4])})
    files = scan.scan(folder)[0]
    assert {n: k for n, (k, _) in files.items()} == {"Game.exe": "IL", "Wrapper.dll": "mixed", "Odd.dll": "mixed"}
    scan.main(folder)
    assert "-> not on arm64: x86 code in Odd.dll, Wrapper.dll" in capsys.readouterr().out


def test_a_mixed_file_that_the_game_does_without_does_not_stop_it(tmp_path, capsys):
    """Terraria refers to the library that XNA's developers made content with, which is x86 code: Mono looks for it when the method that uses it is compiled."""
    pipeline = "Microsoft.Xna.Framework.Content.Pipeline"
    folder = game(tmp_path, {"Game.exe": assembly("Game", 3, references=["mscorlib", pipeline], uses=(pipeline, "Importer", "Import")),
                             pipeline + ".dll": assembly(pipeline, 16), "Unused.dll": assembly("Unused", 16)})
    scan.main(folder)
    said = capsys.readouterr().out
    assert "Game.exe: Program.Main uses of %s: Space.Importer, Space.Importer.Import" % pipeline in said or "Program.Main uses of %s: Space.Importer.Import" % pipeline in said
    assert "-> IL alone" in said
    images = {}
    files = scan.scan(folder, images)[0]
    assert scan.in_the_way(images, files) == [] and images["Game.exe"].uses("mscorlib") == {}


def test_a_library_carried_inside_the_exe_is_looked_at_too(tmp_path):
    inner = assembly("ReLogic", 1, [("ReLogic.Native", "Paste")])
    folder = game(tmp_path, {"Game.exe": assembly("Game", 3, resources=[("a.txt", b"text"), ("Libraries.ReLogic.dll", inner)]), "sub/ReLogic.Native.dll": pe()})
    files, calls, native, _ = scan.scan(folder)
    assert files["Game.exe!Libraries.ReLogic.dll"][0] == "IL" and calls == {"relogic.native": {"Paste"}}
    assert scan.own("relogic.native", native) == "relogic.native.dll"


def test_the_key_of_an_assembly():
    assert scan.Image(assembly("Microsoft.Xna.Framework")).public_key() == ("Microsoft.Xna.Framework", b"key!")
