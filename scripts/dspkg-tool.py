#!/usr/bin/env python3
"""Host side of dspkg, the DSi package manager (docs/DSPKG.md). Python 3 and the openssl command, nothing else.

  dspkg-tool.py keygen [NAME]            make a signing key: ~/.dspkg/NAME.pem (secret) and NAME.pub (default NAME: dsix); the
                                         public half also goes to rootfs/etc/dspkg/keys/NAME.pub for install-rootfs-files.sh
  dspkg-tool.py pubkey PEM               print a key's public half as the 64 hex digits the DSi's /etc/dspkg/keys/ wants
  dspkg-tool.py pack SRC OUTDIR          SRC holds CONTROL, and the files under SRC/root/usr/local/ or SRC/root/opt/ (or without the
                                         root/); writes OUTDIR/NAME_VERSION.dspkg
  dspkg-tool.py index REPO [--key PEM]   write REPO/INDEX from REPO/*.dspkg, and sign it (INDEX.sig) if a key is given
                                         (or the key's PEM text is in $DSPKG_SIGNING_KEY)
  dspkg-tool.py sign REPO --key PEM      sign an existing REPO/INDEX
  dspkg-tool.py verify REPO PUB          check REPO/INDEX.sig and every package's SHA-256, as the DSi will
  dspkg-tool.py serve REPO [PORT]        serve REPO over plain HTTP (a local mirror; default port 8000)
"""
import gzip, hashlib, io, os, re, subprocess, sys, tarfile, tempfile, time

ALLOWED = ("usr/local/", "opt/")
FIELDS = ("Name", "Version", "Depends", "Description")


def die(msg):
    sys.exit("dspkg-tool: " + msg)


def openssl(*args, data=None):
    try:
        r = subprocess.run(["openssl", *args], input=data, capture_output=True)
    except FileNotFoundError:
        die("the openssl command is missing (sudo apt install openssl)")
    if r.returncode:
        die("openssl %s failed: %s" % (args[0], r.stderr.decode(errors="replace").strip()))
    return r.stdout


def key_file(arg):
    """A PEM path, or the PEM text from $DSPKG_SIGNING_KEY written to a private temp file."""
    if arg:
        return arg, None
    pem = os.environ.get("DSPKG_SIGNING_KEY", "")
    if not pem.strip():
        return None, None
    fd, path = tempfile.mkstemp(suffix=".pem")
    os.write(fd, pem.strip().encode() + b"\n")
    os.close(fd)
    return path, path


def pubkey_hex(pem):
    der = openssl("pkey", "-in", pem, "-pubout", "-outform", "DER")
    if len(der) != 44:
        die("%s is not an Ed25519 key" % pem)
    return der[-32:].hex()


def cmd_keygen(name="dsix"):
    d = os.path.expanduser("~/.dspkg")
    os.makedirs(d, mode=0o700, exist_ok=True)
    pem, pub = os.path.join(d, name + ".pem"), os.path.join(d, name + ".pub")
    if os.path.exists(pem):
        die("%s already exists; not overwriting a key" % pem)
    old = os.umask(0o077)
    openssl("genpkey", "-algorithm", "ed25519", "-out", pem)
    os.umask(old)
    h = pubkey_hex(pem)
    text = "# dspkg signing key %s, made %s\n%s\n" % (name, time.strftime("%Y-%m-%d"), h)
    repo_pub = os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "rootfs", "etc", "dspkg", "keys", name + ".pub")
    for p in (pub, repo_pub):
        os.makedirs(os.path.dirname(p), exist_ok=True)
        with open(p, "w") as f:
            f.write(text)
    print("secret key: %s  (keep it; never commit it)" % pem)
    print("public key: %s and %s" % (pub, os.path.normpath(repo_pub)))
    print(h)


def read_control(path):
    c = {}
    with open(path) as f:
        for line in f:
            if not line.strip() or line.startswith("#"):
                continue
            k, _, v = line.partition(":")
            c[k.strip().capitalize()] = v.strip()
    for k in ("Name", "Version", "Description"):
        if not c.get(k):
            die("%s: no %s:" % (path, k))
    if not re.fullmatch(r"[a-z0-9][a-z0-9.-]*", c["Name"]):
        die("%s: Name must be lower-case letters, digits, . and -" % path)
    if not re.fullmatch(r"[A-Za-z0-9][A-Za-z0-9.-]*", c["Version"]):	# GitHub renames release assets with other characters
        die("%s: Version may hold letters, digits, . and -" % path)
    c["Depends"] = ",".join(d.strip() for d in c.get("Depends", "").replace(" ", ",").split(",") if d.strip()) or "-"
    c["Description"] = " ".join(c["Description"].split())
    return c


def flat_ram(data):
    """RAM a bFLT (uClinux flat) binary needs to run, in bytes: text, data and bss, its stack and relocations; 0 if not bFLT."""
    if len(data) < 64 or data[:4] != b"bFLT":
        return 0
    w = [int.from_bytes(data[4 + 4 * i:8 + 4 * i], "big") for i in range(9)]
    rev, entry, data_start, data_end, bss_end, stack, reloc_start, reloc_count, flags = w
    return bss_end + stack + 4 * reloc_count


def cmd_pack(src, outdir):
    c = read_control(os.path.join(src, "CONTROL"))
    if os.path.isdir(os.path.join(src, "root")):
        src = os.path.join(src, "root")
    entries, ram, isize = [], 0, 0
    for top in ("usr", "opt"):
        for dirpath, dirnames, filenames in os.walk(os.path.join(src, top)):
            dirnames.sort()
            rel = os.path.relpath(dirpath, src).replace(os.sep, "/")
            entries.append(rel)
            for fn in sorted(filenames):
                entries.append(rel + "/" + fn)
    payload = [e for e in entries if e not in ("usr", "opt")]
    if not payload:
        die("%s: no files under usr/local/ or opt/" % src)
    for e in payload:
        if not (e + "/").startswith(ALLOWED) and e != "usr/local":
            die("%s: %s is outside /usr/local and /opt" % (src, e))
    os.makedirs(outdir, exist_ok=True)
    out = os.path.join(outdir, "%s_%s.dspkg" % (c["Name"], c["Version"]))
    mtime = int(os.environ.get("SOURCE_DATE_EPOCH", time.time()))
    buf = io.BytesIO()
    with tarfile.open(fileobj=buf, mode="w", format=tarfile.USTAR_FORMAT) as tar:
        def add(name, path):
            nonlocal ram, isize
            ti = tar.gettarinfo(path, name)
            ti.uid = ti.gid = 0
            ti.uname = ti.gname = "root"
            ti.mtime = mtime
            if ti.issym():
                if "/" in ti.linkname or ti.linkname in ("", ".."):
                    die("%s: link %s -> %s leaves its directory" % (src, name, ti.linkname))
                tar.addfile(ti)
            elif ti.isdir():
                ti.mode = 0o755
                isize += 1
                tar.addfile(ti)
            elif ti.isfile():
                with open(path, "rb") as f:
                    data = f.read()
                ti.mode = 0o755 if os.access(path, os.X_OK) else 0o644
                ram = max(ram, flat_ram(data))
                isize += (len(data) + 1023) // 1024
                tar.addfile(ti, io.BytesIO(data))
            else:
                die("%s: %s is not a file, directory or link" % (src, name))
        ctl = "".join("%s: %s\n" % (k, c[k]) for k in FIELDS)
        ti = tarfile.TarInfo("CONTROL")
        ti.size, ti.mode, ti.mtime, ti.uname, ti.gname = len(ctl), 0o644, mtime, "root", "root"
        tar.addfile(ti, io.BytesIO(ctl.encode()))
        for e in payload:
            add(e, os.path.join(src, e))
    with open(out, "wb") as f:
        with gzip.GzipFile(fileobj=f, mode="wb", mtime=mtime, compresslevel=9, filename="") as gz:
            gz.write(buf.getvalue())
    print("%s: %d bytes, %d KB installed, %s" % (out, os.path.getsize(out), isize,
          "%d KB RAM to run" % ((ram + 1023) // 1024) if ram else "no flat binaries"))


def package_facts(path):
    with tarfile.open(path, "r:gz") as tar:
        names = tar.getnames()
        if "CONTROL" not in names:
            die("%s: no CONTROL" % path)
        tmp = tar.extractfile("CONTROL").read().decode()
        isize, ram = 0, 0
        for m in tar.getmembers():
            if m.isfile() and m.name != "CONTROL":
                isize += (m.size + 1023) // 1024
                head = tar.extractfile(m).read(64)
                if head[:4] == b"bFLT":
                    ram = max(ram, flat_ram(head))
            elif m.isdir():
                isize += 1
    c = {}
    for line in tmp.splitlines():
        k, _, v = line.partition(":")
        c[k.strip()] = v.strip()
    return c, isize, (ram + 1023) // 1024


def cmd_index(repo, key=None, serial=None):
    pkgs = sorted(f for f in os.listdir(repo) if f.endswith(".dspkg"))
    if not pkgs:
        die("no .dspkg files in %s" % repo)
    lines, seen = [], {}
    for fn in pkgs:
        path = os.path.join(repo, fn)
        c, isize, ram = package_facts(path)
        if fn != "%s_%s.dspkg" % (c["Name"], c["Version"]):
            die("%s: the name should be %s_%s.dspkg" % (fn, c["Name"], c["Version"]))
        if c["Name"] in seen:
            die("two versions of %s: %s and %s (keep one)" % (c["Name"], seen[c["Name"]], fn))
        seen[c["Name"]] = fn
        data = open(path, "rb").read()
        lines.append("pkg %s %s %d %s %d %d %s %s" % (c["Name"], c["Version"], len(data), hashlib.sha256(data).hexdigest(),
                     isize, ram, c.get("Depends") or "-", c["Description"]))
    serial = serial or int(time.time())
    text = "dspkg-index 1\nserial %d\ndate %s\n%s\n" % (serial, time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime()), "\n".join(lines))
    with open(os.path.join(repo, "INDEX"), "w") as f:
        f.write(text)
    print("%s/INDEX: %d packages, serial %d" % (repo, len(lines), serial))
    pem, tmp = key_file(key)
    if pem:
        try:
            cmd_sign(repo, pem)
        finally:
            if tmp: os.unlink(tmp)
    else:
        sig = os.path.join(repo, "INDEX.sig")
        if os.path.exists(sig): os.unlink(sig)
        print("not signed (no --key and no $DSPKG_SIGNING_KEY)")


def cmd_sign(repo, pem):
    idx = os.path.join(repo, "INDEX")
    sig = openssl("pkeyutl", "-sign", "-inkey", pem, "-rawin", "-in", idx)
    if len(sig) != 64:
        die("unexpected signature length %d" % len(sig))
    with open(idx + ".sig", "w") as f:
        f.write(sig.hex() + "\n")
    print("%s.sig: signed by key %s" % (idx, pubkey_hex(pem)))


def cmd_verify(repo, pub):
    """What the DSi does, done with openssl: the signature, then each package's SHA-256."""
    h = "".join(l.strip() for l in open(pub) if not l.startswith("#"))
    sig = bytes.fromhex(open(os.path.join(repo, "INDEX.sig")).read().strip())
    der = bytes.fromhex("302a300506032b6570032100") + bytes.fromhex(h)
    with tempfile.TemporaryDirectory() as t:
        open(os.path.join(t, "k.der"), "wb").write(der)
        open(os.path.join(t, "s"), "wb").write(sig)
        r = subprocess.run(["openssl", "pkeyutl", "-verify", "-pubin", "-keyform", "DER", "-inkey", os.path.join(t, "k.der"),
                            "-rawin", "-in", os.path.join(repo, "INDEX"), "-sigfile", os.path.join(t, "s")], capture_output=True)
    if r.returncode:
        die("BAD signature on %s/INDEX" % repo)
    print("signature good")
    bad = 0
    for line in open(os.path.join(repo, "INDEX")):
        f = line.split()
        if f and f[0] == "pkg":
            p = os.path.join(repo, "%s_%s.dspkg" % (f[1], f[2]))
            ok = os.path.exists(p) and hashlib.sha256(open(p, "rb").read()).hexdigest() == f[4]
            print("%-16s %s" % (f[1], "ok" if ok else "MISSING OR CHANGED"))
            bad += not ok
    sys.exit(1 if bad else 0)


def cmd_serve(repo, port=8000):
    import http.server, functools
    h = functools.partial(http.server.SimpleHTTPRequestHandler, directory=repo)
    print("serving %s on port %s; on the DSi, /etc/dspkg/sources: pc http://<this PC's address>:%s <key>" % (repo, port, port))
    http.server.ThreadingHTTPServer(("", int(port)), h).serve_forever()


def main(a):
    if not a or a[0] in ("-h", "--help", "help"):
        print(__doc__); return
    c, rest = a[0], a[1:]
    key = None
    if "--key" in rest:
        i = rest.index("--key"); key = rest[i + 1]; del rest[i:i + 2]
    if c == "keygen": cmd_keygen(*rest[:1])
    elif c == "pubkey" and len(rest) == 1: print(pubkey_hex(rest[0]))
    elif c == "pack" and len(rest) == 2: cmd_pack(*rest)
    elif c == "index" and len(rest) == 1: cmd_index(rest[0], key)
    elif c == "sign" and len(rest) == 1 and key: cmd_sign(rest[0], key)
    elif c == "verify" and len(rest) == 2: cmd_verify(*rest)
    elif c == "serve" and len(rest) in (1, 2): cmd_serve(*rest)
    else: die("bad arguments; see dspkg-tool.py --help")


if __name__ == "__main__":
    main(sys.argv[1:])
