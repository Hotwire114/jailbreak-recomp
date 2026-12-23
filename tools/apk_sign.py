"""Make and sign the Android app (APK) in plain Python: no Java, no Android build tools.

apk_sign.py --base base.apk --dex classes.dex --lib libmain.so --assets DIR --key KEY.json --out OUT.apk

The base APK (the manifest, made once by aapt2 when the release is packaged) and classes.dex
(SDL's Java side and the app's own activities, also made at packaging time) hold no game code.
This adds the player's own game library and the first-run setup files, aligns the archive the
way zipalign does (stored entries on 4-byte boundaries) and signs it with APK Signature Scheme
v2 (Android 7+; the app needs Android 10) with an RSA key made on the player's PC the first time
(KEY.json; the same key must sign later builds, or Android refuses them as updates).

Independently authored from the published formats (APK Signature Scheme v2, X.509/DER,
PKCS #1 v1.5). LGPL-2.1-or-later."""
import argparse, hashlib, io, json, os, secrets, struct, sys, time, zipfile

# ---- RSA (key generation and PKCS #1 v1.5 SHA-256 signatures) ------------------------------
SMALL_PRIMES = [p for p in range(3, 2000) if all(p % q for q in range(2, int(p ** .5) + 1))]

def probable_prime(n, rounds=40):
    if n < 2: return False
    for p in SMALL_PRIMES:
        if n % p == 0: return n == p
    d, r = n - 1, 0
    while d % 2 == 0: d //= 2; r += 1
    for _ in range(rounds):
        a = secrets.randbelow(n - 3) + 2
        x = pow(a, d, n)
        if x in (1, n - 1): continue
        for _ in range(r - 1):
            x = pow(x, 2, n)
            if x == n - 1: break
        else: return False
    return True

def new_prime(bits):
    while True:
        c = secrets.randbits(bits) | (1 << (bits - 1)) | (1 << (bits - 2)) | 1
        if probable_prime(c): return c

def new_key(bits=2048, e=65537):
    while True:
        p, q = new_prime(bits // 2), new_prime(bits // 2)
        if p == q: continue
        n, phi = p * q, (p - 1) * (q - 1)
        if n.bit_length() != bits or phi % e == 0: continue
        return {'n': n, 'e': e, 'd': pow(e, -1, phi)}

SHA256_DIGEST_INFO = bytes.fromhex('3031300d060960864801650304020105000420')

def rsa_sign(key, data):
    k = (key['n'].bit_length() + 7) // 8
    t = SHA256_DIGEST_INFO + hashlib.sha256(data).digest()
    em = b'\x00\x01' + b'\xff' * (k - len(t) - 3) + b'\x00' + t
    return pow(int.from_bytes(em, 'big'), key['d'], key['n']).to_bytes(k, 'big')

# ---- DER ------------------------------------------------------------------------------------
def der(tag, body):
    n = len(body)
    if n < 0x80: ln = bytes([n])
    else:
        b = n.to_bytes((n.bit_length() + 7) // 8, 'big'); ln = bytes([0x80 | len(b)]) + b
    return bytes([tag]) + ln + body
def seq(*items): return der(0x30, b''.join(items))
def integer(v):
    b = v.to_bytes(max(1, (v.bit_length() + 8) // 8), 'big')
    return der(0x02, b)
def oid(s):
    parts = [int(x) for x in s.split('.')]
    out = bytes([parts[0] * 40 + parts[1]])
    for p in parts[2:]:
        enc = [p & 0x7F]; p >>= 7
        while p: enc.append(0x80 | (p & 0x7F)); p >>= 7
        out += bytes(reversed(enc))
    return der(0x06, out)
NULL = b'\x05\x00'
RSA_ENC = seq(oid('1.2.840.113549.1.1.1'), NULL)
SHA256_RSA = seq(oid('1.2.840.113549.1.1.11'), NULL)

def public_key_info(key):
    return seq(RSA_ENC, der(0x03, b'\x00' + seq(integer(key['n']), integer(key['e']))))

def utc_time(t):
    return der(0x17, time.strftime('%y%m%d%H%M%SZ', time.gmtime(t)).encode())
def gen_time(t):
    return der(0x18, time.strftime('%Y%m%d%H%M%SZ', time.gmtime(t)).encode())

def certificate(key, name='Jailbreak Recomp (built on your PC)'):
    rdn = seq(der(0x31, seq(oid('2.5.4.3'), der(0x0C, name.encode()))))
    now = int(time.time()) - 86400
    tbs = seq(der(0xA0, integer(2)), integer(secrets.randbits(63)), SHA256_RSA, rdn,
              seq(utc_time(now), gen_time(now + 100 * 365 * 86400)), rdn, public_key_info(key))
    return seq(tbs, SHA256_RSA, der(0x03, b'\x00' + rsa_sign(key, tbs)))

def load_key(path):
    if os.path.isfile(path):
        j = json.load(open(path))
        key = {k: int(j[k], 16) for k in ('n', 'e', 'd')}
        return key, bytes.fromhex(j['cert'])
    key = new_key()
    cert = certificate(key)
    os.makedirs(os.path.dirname(os.path.abspath(path)), exist_ok=True)
    tmp = path + '.new'
    with open(tmp, 'w') as f:
        json.dump({'note': 'Signs the Android app built on this PC. Keep it: later builds must use the same key.',
                   **{k: format(key[k], 'x') for k in ('n', 'e', 'd')}, 'cert': cert.hex()}, f)
    os.replace(tmp, path)
    return key, cert

# ---- the archive ----------------------------------------------------------------------------
def build_zip(base, dex, lib, assets, abi='arm64-v8a', extra_libs=()):
    """Entries in a fixed order; stored entries 4-byte aligned (zipalign -p 4 equivalent)."""
    out = io.BytesIO()
    entries = []
    with zipfile.ZipFile(base) as z:
        for info in z.infolist():
            if info.filename.startswith('META-INF/'): continue
            entries.append((info.filename, z.read(info.filename), info.compress_type))
    entries.append(('classes.dex', open(dex, 'rb').read(), zipfile.ZIP_DEFLATED))
    entries.append((f'lib/{abi}/libmain.so', open(lib, 'rb').read(), zipfile.ZIP_DEFLATED))
    for extra in extra_libs:   # libraries libmain.so needs that the phone lacks (a Termux build: libc++_shared.so)
        entries.append((f'lib/{abi}/' + os.path.basename(extra), open(extra, 'rb').read(), zipfile.ZIP_DEFLATED))
    for root, _, files in sorted(os.walk(assets)):
        for f in sorted(files):
            p = os.path.join(root, f)
            entries.append(('assets/' + os.path.relpath(p, assets).replace(os.sep, '/'), open(p, 'rb').read(), zipfile.ZIP_DEFLATED))
    with zipfile.ZipFile(out, 'w') as z:
        for name, data, ct in entries:
            zi = zipfile.ZipInfo(name, date_time=(2026, 1, 1, 0, 0, 0))
            zi.compress_type = ct
            zi.create_system = 0
            if ct == zipfile.ZIP_STORED:
                at = out.tell() + 30 + len(name.encode())
                zi.extra = b'\x00' * ((4 - at % 4) % 4)
            z.writestr(zi, data)
    return out.getvalue()

def find_eocd(apk):
    i = apk.rfind(b'PK\x05\x06', max(0, len(apk) - 65557))
    if i < 0: raise SystemExit('apk_sign: no end of central directory')
    cd_size, cd_off = struct.unpack('<II', apk[i + 12:i + 20])
    return i, cd_off, cd_size

def lp(b): return struct.pack('<I', len(b)) + b

def chunk_digest(sections):
    digests = []
    for s in sections:
        for o in range(0, len(s), 1 << 20):
            c = s[o:o + (1 << 20)]
            digests.append(hashlib.sha256(b'\xa5' + struct.pack('<I', len(c)) + c).digest())
    return hashlib.sha256(b'\x5a' + struct.pack('<I', len(digests)) + b''.join(digests)).digest()

def sign_v2(apk, key, cert):
    eocd, cd_off, cd_size = find_eocd(apk)
    entries, cd, end = apk[:cd_off], apk[cd_off:cd_off + cd_size], bytearray(apk[eocd:])
    ALG = 0x0103   # RSASSA-PKCS1-v1_5 with SHA2-256
    digest = chunk_digest([entries, cd, bytes(end)])   # EOCD's CD offset = the block's offset (unchanged here)
    signed = lp(lp(struct.pack('<I', ALG) + lp(digest))) + lp(lp(cert)) + lp(b'')
    signer = lp(signed) + lp(lp(struct.pack('<I', ALG) + lp(rsa_sign(key, signed)))) + lp(public_key_info(key))
    value = lp(lp(signer))
    pair = struct.pack('<Q', 4 + len(value)) + struct.pack('<I', 0x7109871A) + value
    size = len(pair) + 8 + 16
    block = struct.pack('<Q', size) + pair + struct.pack('<Q', size) + b'APK Sig Block 42'
    struct.pack_into('<I', end, 16, cd_off + len(block))
    return entries + block + cd + bytes(end)

def main():
    a = argparse.ArgumentParser()
    a.add_argument('--base', required=True); a.add_argument('--dex', required=True)
    a.add_argument('--lib', required=True); a.add_argument('--assets', required=True)
    a.add_argument('--key', required=True); a.add_argument('--out', required=True)
    a.add_argument('--abi', default='arm64-v8a')
    o = a.parse_args()
    key, cert = load_key(o.key)
    apk = sign_v2(build_zip(o.base, o.dex, o.lib, o.assets, o.abi), key, cert)
    tmp = o.out + '.part'
    open(tmp, 'wb').write(apk)
    os.replace(tmp, o.out)
    print(f'apk_sign: {o.out} ({len(apk) >> 20} MB)')

if __name__ == '__main__':
    main()
