#!/usr/bin/env python3
"""What Venture's Java half lacks of Android's public API, classes, methods and fields: src/encore/android-api.txt (docs/quest-games.md,
"What Venture lacks of Android").

  python3 tools/encore_api.py android.txt venture-framework.jar > src/encore/android-api.txt

android.txt is the API of Android 10, the Quest 1's last one, as Android's own project publishes it (Apache-2.0):
https://android.googlesource.com/platform/prebuilts/sdk/+/refs/heads/main/29/public/api/android.txt
To be run again with each version of Venture. tests/test_encore_api.py."""
import importlib.util
import os
import re
import sys

PLAIN = dict(boolean="Z", byte="B", char="C", short="S", int="I", long="J", float="F", double="D", void="V")
# An empty answer is worse than none where a game asks for work to be done: a picture not drawn, a file not opened, a query without rows. And
# Java's own classes are the Java machine's
LEFT_OUT = ("android/R", "android/opengl/", "android/system/", "android/database/", "java/", *("javax/%s/" % p for p in (
    "crypto", "net", "security", "sql", "xml")), "dalvik/", "org/")
# Whole parts of a telephone that no game calls: their classes that are not there stay so
NOT_ADDED = tuple("android/%s/" % p for p in (
    "accounts", "app/admin", "app/backup", "app/job", "app/slice", "app/usage", "companion", "drm", "gesture", "icu", "inputmethodservice", "media/tv",
    "mtp", "nfc", "preference", "print", "printservice", "provider", "renderscript", "security", "se", "service", "speech", "telecom", "telephony"))
OBJECT = {("equals", "(Ljava/lang/Object;)Z"), ("hashCode", "()I"), ("toString", "()Ljava/lang/String;"), ("finalize", "()V"),
          ("clone", "()Ljava/lang/Object;")}
ANNOTATION = re.compile(r"@[\w.]+(\((?:[^()]|\([^()]*\))*\))?\s*")
WORDS = {"public", "protected", "static", "final", "abstract", "default", "synchronized", "native"}


def setup():
    here = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
    spec = importlib.util.spec_from_file_location("encore_setup", os.path.join(here, "src", "encore", "encore-setup.py"))
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def bare(text):
    """Without what is between < and >."""
    out, deep = "", 0
    for c in text:
        deep += (c == "<") - (c == ">")
        if not deep and c != ">":
            out += c
    return out.strip()


def split(text):
    """At the commas that are in no brackets."""
    out, deep = [""], 0
    for c in text:
        deep += (c in "<(") - (c in ">)")
        if c == "," and not deep:
            out.append("")
        else:
            out[-1] += c
    return [x.strip() for x in out if x.strip()]


def path(name):
    """android.view.View.OnClickListener: android/view/View$OnClickListener. A name without a package is one of java.lang."""
    parts = (name if "." in name else "java.lang." + name).split(".")
    top = next((i for i, p in enumerate(parts) if p[:1].isupper()), len(parts) - 1)
    return "/".join(parts[:top + 1]) + "".join("$" + p for p in parts[top + 1:])


def bounds(text):
    """<T extends android.view.View, U>: what a type of its own is for the Java machine."""
    out = {}
    for one in split(text[text.index("<") + 1:text.rindex(">")]):
        name, _, more = one.partition(" extends ")
        out[bare(name)] = bare(more.split("&")[0]) or "Object"
    return out


def kind(text, own):
    """A type as it is in a class file."""
    text = bare(text)
    text = text[:-3] + "[]" if text.endswith("...") else text
    name = text.replace("[]", "")
    return "[" * text.count("[]") + (PLAIN.get(name) or "L%s;" % path(own.get(name, name)))


def read_api(lines):
    """{class: (what it comes from, {(name, descriptor): its words}, the types of its own, its kind)}. A field's descriptor has no brackets."""
    api, package, here = {}, "", None
    for line in lines:
        line = ANNOTATION.sub("", line.rstrip())
        if line.startswith("package "):
            package = line.split()[1]
        elif re.match(r"  \S.*\{$", line) and (m := re.match(r"  (?:[\w-]+ )*?(class|interface|enum|@interface) ([\w.]+)(.*)\{$", line)):
            rest = m[3].strip()
            own = {}
            if rest.startswith("<"):
                deep = [0]
                for c in rest:
                    deep.append(deep[-1] + (c == "<") - (c == ">"))
                own = bounds(rest[:deep.index(0, 1)])
            above = bare(rest).split()
            if m[1] == "enum":
                above[:0] = ["extends", "java.lang.Enum"]
            elif m[1] == "@interface":
                above = ["java.lang.annotation.Annotation"]
            if m[1] in ("class", "enum") and "extends" not in above:
                above[:0] = ["java.lang.Object"]
            here = path(package + "." + m[2])
            api[here] = ([path(w) for w in above if w not in ("extends", "implements")], {}, own, m[1])
        elif m := re.match(r"    (?:field|enum_constant) (?:(?:public|protected|final|transient|volatile) )*(static )?(?:final )?([^ =][^=]*) (\w+)( = .*)?;", line):
            if not m[4] and api[here][3] != "interface":  # one with a value is written into the game's own code
                api[here][1][m[3], kind(m[2], api[here][2])] = ["static"] * bool(m[1])
        elif m := re.match(r"    ctor (.+?)\((.*)\)[^)]*;$", line):
            given = "".join(kind(re.sub(r"\s+\w+$", "", a), api[here][2]) for a in split(m[2]))
            api[here][1]["<init>", "(%s)V" % given] = []
        elif m := re.match(r"    method (.+?)\((.*)\)[^)]*;$", line):
            head, own = m[1], dict(api[here][2])
            words = []
            while (word := head.split(" ", 1))[0] in WORDS:
                words.append(word[0])
                head = word[1]
            if head.startswith("<"):
                deep = [0]
                for c in head:
                    deep.append(deep[-1] + (c == "<") - (c == ">"))
                end = deep.index(0, 1)
                own.update(bounds(head[:end]))
                head = head[end:].strip()
            back, name = head.rsplit(" ", 1)
            given = "".join(kind(re.sub(r"\s+\w+$", "", a), own) for a in split(m[2]))
            api[here][1][name, "(%s)%s" % (given, kind(back, own))] = words
    return api


def lacking(api, jar):
    """{class: [(name, descriptor, words)]} of the classes that lack something; a class that is not there at all has all that is its own.
    jar: {class: (what it comes from, its methods and fields)}. Somebody unknown among its forebears: not told."""
    wanted = {c for c in api if not c.startswith(LEFT_OUT) and (c in jar or not c.startswith(NOT_ADDED))}
    java = re.compile("java/(io|lang|math|net|nio|security|text|time|util)/")

    def has(name, member, seen=()):
        if name == "java/lang/Object":
            return member in OBJECT
        if name in seen:
            return False
        above, members = jar.get(name) or api.get(name, (None, {}))[:2]
        return above is None or member in members or any(has(a, member, seen + (name,)) for a in above)

    def there(text):  # Class.getMethods of a class fails for one type that is nowhere, in any of its methods
        return all(t in jar or t in wanted or java.match(t) for t in re.findall(r"L([^;]+);", text))

    out = {}
    for c in sorted(wanted):
        members = [(*m, words) for m, words in sorted(api[c][1].items()) if there(m[1])]
        if c in jar:  # (a constructor would have to do something)
            members = [m for m in members if m[0] != "<init>" and not has(c, m[:2])]
        elif not there("".join("L%s;" % a for a in api[c][0])):
            continue
        if members or c not in jar:
            out[c] = members
    return out


def main(api, jar):
    m = setup()
    with open(api, encoding="utf-8") as f:
        wanted = read_api(f)
    known = m.forebears(jar)
    sys.stdout.reconfigure(newline="\n")
    print("# Made by tools/encore_api.py from the public API of Android 10 (Apache-2.0, the Android Open Source Project) and Venture %s.\n"
          "# A class and what it lacks; one that is not there at all has its kind and what it comes from too. + is static, - an interface's method\n"
          "# without a body." % m.VERSION)
    for name, members in lacking(wanted, known).items():
        above, _, _, kind = wanted[name]
        print(name if name in known else " ".join([name, kind, *above]))
        for member, descriptor, words in members:
            bodiless = kind == "interface" and "(" in descriptor and not {"static", "default"} & set(words)
            print(" " + member + (" " if "(" not in descriptor else "") + descriptor + ("+" if "static" in words else "-" if bodiless else ""))


if __name__ == "__main__":
    main(*sys.argv[1:])
