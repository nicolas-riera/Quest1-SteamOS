#!/usr/bin/env python3
"""steam_table.py LSTEAMCLIENT OUT: the part of our arm64 steam_api.dll (steam_api.c) that is a list, from Proton's sources (docs/pc-games.md).

  python3 -I steam_table.py proton/lsteamclient build/steam_table

LSTEAMCLIENT is that folder of Proton's repository. Its library for Windows' side, which Proton has for x86 alone, fills a structure for each function of each
version of Steam's interfaces and hands it to its library for Linux' side. Here is read what is in each structure, and from Steam's headers beside
them what steam_api.dll calls the function. Nothing of either is copied into our repository: OUT is made by the build.
OUT.h: the functions' names, and for each version which of them it has, as what, with which arguments. OUT.S: a function each, to be exported.
"""
import os
import re
import sys

# games that ask steam_api.dll for functions by these names began about here (2016); before it, wrappers of their own
OLDEST = 137
# the bytes of what is passed by value; "f" and "d" are in registers of their own
SIZES = {"int8_t": "1", "uint8_t": "1", "char": "1", "int16_t": "2", "uint16_t": "2", "int32_t": "4", "uint32_t": "4", "int64_t": "8", "uint64_t": "8",
         "CSteamID": "8", "CGameID": "8", "float": "f", "double": "d", "void": "v"}
# what an interface gives through a pointer, and steam_api.dll gives as a value: bytes
STRUCTURES = {"CSteamID": 8, "InputDigitalActionData_t": 2, "InputAnalogActionData_t": 13, "InputMotionData_t": 40, "SteamIPAddress_t": 20,
              "ControllerDigitalActionData_t": 2, "ControllerAnalogActionData_t": 13, "ControllerMotionData_t": 40}


def sdks(folder):
    """[(number, folder)], the oldest first."""
    found = [re.fullmatch(r"steamworks_sdk_(\d+)(\w*)", n) for n in os.listdir(folder)]
    return [(int(m[1]), os.path.join(folder, m[0])) for m in sorted((m for m in found if m), key=lambda m: (int(m[1]), m[2])) if int(m[1]) >= OLDEST]


def headers(folder):
    """{(class, version): [name in steam_api.dll of each method, as declared]}"""
    out = {}
    for _, sdk in sdks(folder):
        texts = {n: open(os.path.join(sdk, n), encoding="utf-8", errors="replace").read() for n in sorted(os.listdir(sdk)) if n.endswith(".h")}
        # "#define STEAMUSER_INTERFACE_VERSION "SteamUser023"": after the class that it is the version of
        for text in texts.values():
            text = re.sub(r"//[^\n]*|/\*.*?\*/", "", text, flags=re.S)
            text = re.sub(r"#ifdef _PS3.*?#endif", "", text, flags=re.S)
            name = None
            for m in re.finditer(r"^class (ISteam\w+)[^;{]*\{(.*?)^\};|^#define\s+\w+_VERSION\w*\s+\"(\w+)\"", text, re.S | re.M):
                if m[1]:
                    name, body = m[1], m[2]
                elif name:
                    out[name, m[3]] = methods(body, "STEAM_FLAT_NAME" in "".join(texts.values()))
    return out


def methods(body, named):
    """Overloads have a name of their own in steam_api.dll: STEAM_FLAT_NAME gives it, and before there was that (SDK 1.48) a number did."""
    out, seen = [], {}
    for flat, name in re.findall(r"(?:STEAM_FLAT_NAME\(\s*(\w+)\s*\)\s*)?(?:STEAM_\w+\([^)]*\)\s*)*(?:STEAM_PRIVATE_API\(\s*)?virtual\s+[^;(]*?(\w+)\s*\(", body):
        n = seen[name] = seen.get(name, 0) + 1
        out.append((name if n == 1 else "%s_%d" % (name, n), flat or (name if n == 1 or named else name + str(n - 2))))
    return out


def plain(text):
    """A pointer to a function or to an array is a pointer."""
    return re.sub(r"\w+\s*\(\s*\*\s*(?:W_CDECL\s+)?(\w+)\s*\)\s*(?:\([^)]*\)|\[\d+\])", r"void *\1", text)


def fields(folder):
    """{function: [(type, name)]} of each structure that goes to Linux' side: packed, so its fields follow each other"""
    with open(os.path.join(folder, "unixlib_generated.h"), encoding="utf-8") as f:
        text = plain(f.read())
    return {name: re.findall(r"^    (.*?)\b(\w+);", body, re.M) for name, body in re.findall(r"^struct (ISteam\w+)_params\n\{\n(.*?)^\};", text, re.S | re.M)}


def kind(arguments, structure):
    """How steam_api.c passes a function on, a letter for what it gives and one for each argument, or None where it is more than a structure filled:
    v nothing, 1 2 4 8 the bytes of a number, f float, d double, s a text, i an interface (whose version is the last argument), A to J a structure of
    4 to 40 bytes; o an argument that tells where a text goes"""
    given = dict((n, t.strip()) for t, n in structure)
    text = given.get("_ret", "void")
    if text == "struct u_buffer":
        out = "s"
    elif text == "struct u_iface":
        out = "i"
    elif text.endswith("*"):
        size = STRUCTURES.get(text[:-1].strip())
        if not size:
            return None
        out = chr(ord("A") + (size + 3) // 4 - 1)
    else:
        out = SIZES.get(text)
    text_out = "_str" in given  # goes before the answer
    if [n for _, n in structure] != ["u_iface"] + ["_str"] * text_out + ["_ret"] * ("_ret" in given) + [n for _, n in arguments]:
        return None
    for type_, _ in arguments:
        letter = "o" if text_out and type_.endswith("**") else "8" if type_.endswith("*") else SIZES.get(re.sub(r"\bconst\b", "", type_).strip())
        if not letter or not out:
            return None
        out += letter
    return out if text_out == ("o" in out) else None


def tables(folder):
    """[(class, version, [(method as lsteamclient names it, kind)])]"""
    out, structures = [], fields(folder)
    for name in sorted(os.listdir(folder)):
        if not re.fullmatch(r"winISteam\w+\.c", name):
            continue
        with open(os.path.join(folder, name), encoding="utf-8") as f:
            text = plain(f.read())
        declared = {n: [re.fullmatch(r"(.*?)(\w+)", a.strip(), re.S).groups() for a in arguments.split(",")[1:] if not a.endswith("_ret")]
                    for n, arguments in re.findall(r"^[^\n(]*?__thiscall win(ISteam\w+)\(([^{;]*?)\)\s*\{", text, re.M)}
        for table, body in re.findall(r"__ASM_VTABLE\(win(\w+),(.*?)\);", text, re.S):
            cls, version = table.split("_", 1)
            methods_ = re.findall(r"VTABLE_ADD_FUNC\(win%s_(\w+)\)" % table, body)
            out.append((cls, version, [(m, kind([(t.strip(), n) for t, n in declared[f]], structures[f]) if f in declared and f in structures else None)
                                       for m in methods_ for f in [table + "_" + m]]))
    return out


def make(folder):
    """{name in steam_api.dll: number}, [(class, version, [(number, method, kind)])]"""
    named, functions, versions = headers(folder), {}, []
    for cls, version, methods_ in tables(folder):
        if (cls, version) in named:
            flat = dict(named[cls, version])
            versions.append((cls, version, [(functions.setdefault("SteamAPI_%s_%s" % (cls, flat.get(m, m)), len(functions) + 1), m, k) for m, k in methods_]))
    return functions, versions


def write(functions, versions, out):
    with open(out + ".h", "w", newline="\n") as f:
        f.write("enum { FUNCTIONS = %d };\nstatic const char *const function_names[FUNCTIONS] = {\n\t0,\n" % (len(functions) + 1))
        f.write("".join('\t"%s",\n' % n for n in functions) + "};\n")
        f.write("struct method { unsigned short number; const char *name, *kind; };\n")
        for i, (_, _, rows) in enumerate(versions):
            f.write("static const struct method methods_%d[] = {%s};\n" % (i, ", ".join('{%d, "%s", %s}' % (n, m, '"%s"' % k if k else "0") for n, m, k in rows)))
        f.write("static const struct version { const char *of, *name; const struct method *methods; int count; } versions[] = {\n")
        f.write("".join('\t{"%s", "%s", methods_%d, %d},\n' % (c, v, i, len(r)) for i, (c, v, r) in enumerate(versions)) + "};\n")
    with open(out + ".S", "w", newline="\n") as f:
        f.write("\t.text\n" + "".join("\t.globl %s\n%s:\n\tmov w17, #%d\n\tb steam_call\n" % (n, n, i) for n, i in functions.items()))
        f.write('\t.section .drectve,"yni"\n' + "".join('\t.ascii " -export:%s"\n' % n for n in functions))


if __name__ == "__main__":
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    made = make(sys.argv[1])
    write(*made, sys.argv[2])
    print("%d functions, %d versions of interfaces; not passed on: %s" % (len(made[0]), len(made[1]), ", ".join(sorted({"%s_%s" % (c, m) for c, _, r in made[1] for _, m, k in r if not k}))))
