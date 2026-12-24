"""Made-up APKs for Encore's tests (tests/test_encore_apk.py): a binary manifest as aapt writes it, a ZIP, and the two signatures
Android knows (the JAR's, and scheme v2), with throw-away keys made by openssl. No app of anybody's."""
import base64
import hashlib
import io
import struct
import subprocess
import zipfile

NAMES = {"name": 0x01010003, "value": 0x01010024, "label": 0x01010001, "versionCode": 0x0101021b, "versionName": 0x0101021c,
         "minSdkVersion": 0x0101020c, "targetSdkVersion": 0x01010270, "required": 0x0101028e}


def manifest(package="org.example.port", code=3, version="1.2", label="Example Port", min_sdk=26, devices="quest|quest2",
             vr=True, headtracking=False, category=False):
    """Binary XML of an AndroidManifest.xml."""
    tree = ("manifest", [("package", package), ("versionCode", code), ("versionName", version)], [
        ("uses-sdk", [("minSdkVersion", min_sdk), ("targetSdkVersion", 29)], []),
        *([("uses-feature", [("name", "android.hardware.vr.headtracking"), ("required", True)], [])] if headtracking else []),
        ("application", [("label", label)], [
            *([("meta-data", [("name", "com.samsung.android.vr.application.mode"), ("value", "vr_only")], [])] if vr else []),
            *([("meta-data", [("name", "com.oculus.supportedDevices"), ("value", devices)], [])] if devices else []),
            ("activity", [("name", "android.app.NativeActivity")], [("intent-filter", [], [
                ("action", [("name", "android.intent.action.MAIN")], []),
                ("category", [("name", "com.oculus.intent.category.VR" if category else "android.intent.category.LAUNCHER")], []),
            ])]),
        ]),
    ])
    strings = list(NAMES)  # the attribute names with a resource number come first: the map goes by the index

    def s(text):
        if text not in strings:
            strings.append(text)
        return strings.index(text)

    body = io.BytesIO()

    def chunk(kind, header, data):
        return struct.pack("<HHI", kind, header, 8 + len(data)) + data

    def element(node):
        tag, attributes, children = node
        out = struct.pack("<iiiiHHHHHH", 1, -1, -1, s(tag), 20, 20, len(attributes), 0, 0, 0)
        for name, v in attributes:
            raw, kind, data = -1, 0x10, v
            if isinstance(v, bool):
                kind, data = 0x12, 0xffffffff if v else 0
            elif isinstance(v, str):
                raw = data = s(v)
                kind = 0x03
            out += struct.pack("<iiiHBBI", -1, s(name), raw, 8, 0, kind, data)
        body.write(chunk(0x0102, 16, out))
        for c in children:
            element(c)
        body.write(chunk(0x0103, 16, struct.pack("<iiii", 1, -1, -1, s(tag))))

    element(tree)
    blobs, offsets = b"", []
    for text in strings:
        offsets.append(len(blobs))
        blobs += struct.pack("<H", len(text)) + text.encode("utf-16-le") + b"\0\0"
    blobs += b"\0" * (-len(blobs) % 4)
    pool = struct.pack("<IIIII", len(strings), 0, 0, 28 + 4 * len(strings), 0) + struct.pack("<%dI" % len(offsets), *offsets) + blobs
    ids = struct.pack("<%dI" % len(NAMES), *NAMES.values())
    return chunk(0x0003, 8, chunk(0x0001, 28, pool) + chunk(0x0180, 8, ids) + body.getvalue())


def openssl(*args, data=None):
    return subprocess.run(["openssl", *map(str, args)], input=data, capture_output=True, check=True).stdout


def key(folder, name):
    """A throw-away key and certificate."""
    pem, crt = folder / (name + ".key"), folder / (name + ".crt")
    if not pem.exists():
        openssl("req", "-x509", "-newkey", "rsa:2048", "-nodes", "-subj", "/CN=" + name, "-days", "30", "-keyout", pem, "-out", crt)
    return pem, crt


def files_of(**manifest_options):
    libs = manifest_options.pop("libs", ["lib/arm64-v8a/libgame.so"])
    return {"AndroidManifest.xml": manifest(**manifest_options), "classes.dex": b"dex\n" * 100, **{n: b"ELF" + n.encode() for n in libs}}


def zipped(files):
    raw = io.BytesIO()
    with zipfile.ZipFile(raw, "w", zipfile.ZIP_DEFLATED) as z:
        for name, data in files.items():
            z.writestr(name, data)
    return raw.getvalue()


def sign_v1(folder, files, who="one", extra_sf=""):
    """The JAR signature: MANIFEST.MF, the .SF with its digest, and the PKCS#7 over the .SF."""
    b64 = lambda d: base64.b64encode(hashlib.sha256(d).digest()).decode()  # noqa: E731
    mf = "Manifest-Version: 1.0\r\n\r\n" + "".join("Name: %s\r\nSHA-256-Digest: %s\r\n\r\n" % (n, b64(d)) for n, d in files.items())
    sf = "Signature-Version: 1.0\r\nSHA-256-Digest-Manifest: %s\r\n%s\r\n" % (b64(mf.encode()), extra_sf)
    pem, crt = key(folder, who)
    (folder / "sf").write_bytes(sf.encode())
    block = openssl("smime", "-sign", "-binary", "-noattr", "-md", "sha256", "-signer", crt, "-inkey", pem, "-outform", "DER",
                    "-in", folder / "sf")
    return {**files, "META-INF/MANIFEST.MF": mf.encode(), "META-INF/CERT.SF": sf.encode(), "META-INF/CERT.RSA": block}


def lp(data):
    return struct.pack("<I", len(data)) + data


def sign_v2(folder, apk, who="one"):
    """APK Signature Scheme v2 on a ZIP's bytes: the signing block goes before the central directory."""
    eocd = apk.rindex(b"PK\5\6")
    cd = struct.unpack_from("<I", apk, eocd + 16)[0]
    parts = [apk[:cd], apk[cd:eocd], apk[eocd:]]
    chunks = [p[i:i + (1 << 20)] for p in parts for i in range(0, len(p), 1 << 20)]
    top = hashlib.sha256(b"\x5a" + struct.pack("<I", len(chunks))
                         + b"".join(hashlib.sha256(b"\xa5" + struct.pack("<I", len(c)) + c).digest() for c in chunks)).digest()
    pem, crt = key(folder, who)
    der = openssl("x509", "-in", crt, "-outform", "DER")
    public = openssl("pkey", "-in", pem, "-pubout", "-outform", "DER")
    signed = lp(lp(struct.pack("<I", 0x0103) + lp(top))) + lp(lp(der)) + lp(b"")
    signature = openssl("dgst", "-sha256", "-sign", pem, data=signed)
    signer = lp(signed) + lp(lp(struct.pack("<I", 0x0103) + lp(signature))) + lp(public)
    value = lp(lp(signer))
    pair = struct.pack("<QI", 4 + len(value), 0x7109871a) + value
    size = len(pair) + 24
    block = struct.pack("<Q", size) + pair + struct.pack("<Q", size) + b"APK Sig Block 42"
    end = bytearray(parts[2])
    struct.pack_into("<I", end, 16, cd + len(block))
    return parts[0] + block + parts[1] + bytes(end)


def apk(folder, who="one", scheme=2, **manifest_options):
    files = files_of(**manifest_options)
    if scheme == 1:
        return zipped(sign_v1(folder, files, who))
    if scheme == 0:
        return zipped(files)
    return sign_v2(folder, zipped(files), who)
