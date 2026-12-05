#!/usr/bin/env -S uv run --script
# /// script
# requires-python = ">=3.11"
# dependencies = []
# ///
"""Make firmware/test/crypto-vectors.h, the test data of test/host_crypto.c
(ctrl/ctrl_crypto.c, plan 20 M5.2 and M5.3), from tools/bbemu/btcrypto.py
and Python's hashlib and hmac:

  sample data   the Core specification's (Vol 2 Part G sections 1.1.1 and
                10, btcrypto.py's SAMPLE_* tables): Ar(0, 0) and the A'r
                round 3 input of 10.1; A'r alone with the inputs of the E21
                and E22 samples (10.2 to 10.4: X and Y as Part H Equations
                19, 20 and 22 build them); E1 (SRES and ACO); E3; the key
                length reduction for L = 1..16
  cross check   random keys and inputs (fixed seed) through btcrypto.py's
                Ar, A'r, E1, E3 and the reduction

  M5.3, Secure Simple Pairing (most significant byte first, as
  ctrl_crypto.h takes these):
  SHA-256       FIPS 180-4's examples (the empty string, "abc", the two
                block message) and messages of 0 to 130 random bytes (every
                padding case), digests from hashlib
  HMAC-SHA-256  RFC 4231's test cases 1 to 7 (keys and data as the RFC
                gives them) and random keys of 0 to 150 bytes, MACs from hmac
  P-192         Part G 7.1.1 (btcrypto.py's SAMPLE_P192, checked there):
                both public keys and the DHKey both ways; invalid public
                keys (off the curve, a coordinate >= p, the point at
                infinity as zeros, x + p for a point with a small x) and
                private keys outside 1..n-1; random key pairs through
                btcrypto.py
  f1, g, f2, f3 Part G 7.2 (SAMPLE_F1, SAMPLE_G, SAMPLE_F2, SAMPLE_F3) and
                random inputs through btcrypto.py

The legacy values least significant byte first, as ctrl_crypto.h takes them.

  uv run --script firmware/test/crypto_vectors.py > firmware/test/crypto-vectors.h
  uv run --script firmware/test/crypto_vectors.py --tables

The second prints ctrl/ctrl_crypto.c's constant tables from their
definitions (SAFER+'s e and l, SHA-256's round constants and initial hash
value), never typed; check.py and test/host_crypto.c recompute them.
"""

import hashlib
import hmac
import math
import pathlib
import random
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[2] / "tools" / "bbemu"))
import btcrypto  # noqa: E402

SEED = 20261116
N_CROSS = 8


def c(b):
    return "{ " + ", ".join("0x%02x" % v for v in b) + " }"


def cs(b):
    """bytes as a C string literal of hex escapes (the length goes beside it)"""
    return '"' + "".join("\\x%02x" % v for v in b) + '"'


def primes(k):
    out = []
    n = 2
    while len(out) < k:
        if all(n % p for p in out):
            out.append(n)
        n += 1
    return out


def icbrt(x):
    """the floor of the cube root of x, exact"""
    lo, hi = 0, 1 << (x.bit_length() // 3 + 1)
    while lo < hi:
        m = (lo + hi + 1) // 2
        if m ** 3 <= x:
            lo = m
        else:
            hi = m - 1
    return lo


def tables():
    """ctrl_crypto.c's constant tables from their definitions"""
    e = [pow(45, i, 257) % 256 for i in range(256)]
    lg = [0] * 256
    for i, v in enumerate(e):
        lg[v] = i
    # FIPS 180-4 4.2.2 and 5.3.3: the first 32 bits of the fractional parts of the cube
    # roots of the first 64 primes and of the square roots of the first 8 primes
    k = [icbrt(p << 96) & 0xFFFFFFFF for p in primes(64)]
    h0 = [math.isqrt(p << 64) & 0xFFFFFFFF for p in primes(8)]
    out = []
    for name, t in (("cr_exp", e), ("cr_log", lg)):
        out.append("static const uint8_t %s[256] = {" % name)
        for i in range(0, 256, 16):
            out.append("\t" + ", ".join("0x%02x" % v for v in t[i:i + 16]) + ",")
        out.append("};")
    out.append("static const uint32_t cr_sha_k[64] = {")
    for i in range(0, 64, 8):
        out.append("\t" + ", ".join("0x%08xU" % v for v in k[i:i + 8]) + ",")
    out.append("};")
    out.append("static const uint32_t cr_sha_h0[8] = {")
    out.append("\t" + ", ".join("0x%08xU" % v for v in h0) + ",")
    out.append("};")
    print("\n".join(out))


def main():
    if btcrypto.self_test(open("/dev/null", "w")):
        sys.exit("crypto_vectors.py: btcrypto.py fails its own sample data checks")
    h = bytes.fromhex
    out = []
    w = out.append
    w("/* crypto-vectors.h: made by test/crypto_vectors.py from tools/bbemu/btcrypto.py; do not edit */")
    w("")
    w("struct cv_safer { const char *name; int prime; uint8_t key[16], in[16], out[16]; };")
    w("struct cv_e1 { const char *name; uint8_t key[16], rand[16], addr[6], sres[4], aco[12]; };")
    w("struct cv_e3 { const char *name; uint8_t key[16], rand[16], cof[12], kc[16]; };")
    w("struct cv_reduce { const char *name; unsigned l; uint8_t kc[16], kc_l[16]; };")
    w("")

    # ---- sample data
    z = bytes(16)
    ar00, r3 = (h(v) for v in btcrypto.SAMPLE_AR)
    assert btcrypto.ar(z, z) == ar00
    w("/* Part G 10.1, first test: Ar(0, 0), and the A'r round 3 input after adding the round 1")
    w(" * input (A'r under K~ of the zero key on Ar(0, 0)) */")
    w("static const uint8_t cv_r3_in[16] = %s;" % c(ar00))
    w("static const uint8_t cv_r3_want[16] = %s;" % c(r3))
    w("")
    safer = [("Part G 10.1 Ar(0, 0)", 0, z, z, ar00)]
    for i, (rand, addr, ka) in enumerate(btcrypto.SAMPLE_E21, 1):
        rand, addr, ka = h(rand), h(addr), h(ka)
        x = rand[:15] + bytes([rand[15] ^ 6])          # Equation 19
        y = bytes(addr[j % 6] for j in range(16))
        assert btcrypto.ar_prime(x, y) == ka == btcrypto.e21(rand, addr)
        safer.append(("Part G 10.2 E21 test %d A'r" % i, 1, x, y, ka))
    for i, (rand, pin, addr, ka) in enumerate(btcrypto.SAMPLE_E22, 1):
        rand, pin, addr, ka = h(rand), h(pin), h(addr), h(ka)
        p = (pin + addr)[:16]                          # Equation 20
        n = len(p)
        x = bytes(p[j % n] for j in range(16))         # Equation 22
        y = rand[:15] + bytes([rand[15] ^ n])
        assert btcrypto.ar_prime(x, y) == ka == btcrypto.e22(rand, pin, addr)
        safer.append(("Part G 10.%d E22 test %d A'r (PIN' %d bytes)" % (4 if addr else 3, i, n), 1, x, y, ka))
    w("static const struct cv_safer cv_safer_sample[] = {")
    for name, prime, key, x, o in safer:
        w('\t{ "%s", %d, %s,\n\t  %s,\n\t  %s },' % (name, prime, c(key), c(x), c(o)))
    w("};")
    w("")
    w("static const struct cv_e1 cv_e1_sample[] = {")
    for i, (rand, addr, key, sres, aco) in enumerate(btcrypto.SAMPLE_E1, 1):
        w('\t{ "Part G 10.1 E1 test %d", %s,\n\t  %s,\n\t  %s, %s,\n\t  %s },'
          % (i, c(h(key)), c(h(rand)), c(h(addr)), c(h(sres)), c(h(aco))))
    w("};")
    w("")
    w("static const struct cv_e3 cv_e3_sample[] = {")
    for i, (rand, aco, key, kenc) in enumerate(btcrypto.SAMPLE_E3, 1):
        w('\t{ "Part G 10.5 E3 test %d", %s,\n\t  %s,\n\t  %s,\n\t  %s },'
          % (i, c(h(key)), c(h(rand)), c(h(aco)), c(h(kenc))))
    w("};")
    w("")
    w("/* Part G 1.1.1 writes both keys most significant byte first; here byte 0 is the least */")
    w("static const struct cv_reduce cv_reduce_sample[] = {")
    for L, kenc, ks in btcrypto.SAMPLE_REDUCE:
        w('\t{ "Part G 1.1.1 L = %d", %d, %s,\n\t  %s },'
          % (L, L, c(h(kenc)[::-1]), c(h(ks)[::-1])))
    w("};")
    w("")

    # ---- cross check against btcrypto.py
    rng = random.Random(SEED)
    rb = lambda n: bytes(rng.getrandbits(8) for _ in range(n))  # noqa: E731
    w("/* random inputs (seed %d) through btcrypto.py */" % SEED)
    w("static const struct cv_safer cv_safer_cross[] = {")
    for prime in (0, 1):
        for i in range(N_CROSS):
            key, x = rb(16), rb(16)
            o = (btcrypto.ar_prime if prime else btcrypto.ar)(key, x)
            w('\t{ "btcrypto %s %d", %d, %s,\n\t  %s,\n\t  %s },'
              % ("A'r" if prime else "Ar", i + 1, prime, c(key), c(x), c(o)))
    w("};")
    w("")
    w("static const struct cv_e1 cv_e1_cross[] = {")
    for i in range(N_CROSS):
        key, rand, addr = rb(16), rb(16), rb(6)
        sres, aco = btcrypto.e1(key, rand, addr)
        w('\t{ "btcrypto E1 %d", %s,\n\t  %s,\n\t  %s, %s,\n\t  %s },'
          % (i + 1, c(key), c(rand), c(addr), c(sres), c(aco)))
    w("};")
    w("")
    w("static const struct cv_e3 cv_e3_cross[] = {")
    for i in range(N_CROSS):
        key, rand, cof = rb(16), rb(16), rb(12)
        w('\t{ "btcrypto E3 %d", %s,\n\t  %s,\n\t  %s,\n\t  %s },'
          % (i + 1, c(key), c(rand), c(cof), c(btcrypto.e3(key, rand, cof))))
    w("};")
    w("")
    w("static const struct cv_reduce cv_reduce_cross[] = {")
    for L in range(1, 17):
        for i in range(2):
            kc = rb(16) if i else bytes([0xFF] * 16)
            w('\t{ "btcrypto reduction L = %d %s", %d, %s,\n\t  %s },'
              % (L, "random" if i else "all ones", L, c(kc), c(btcrypto.reduce_key(kc, L))))
    w("};")
    ssp(w, h, rb)
    print("\n".join(out))


def ssp(w, h, rb):
    """M5.3: SHA-256, HMAC-SHA-256, P-192, f1, g, f2, f3 (most significant byte first)"""
    be = lambda v, n: int(v).to_bytes(n, "big")  # noqa: E731
    w("")
    w("/* ---- M5.3, Secure Simple Pairing: most significant byte first */")
    w("")
    w("struct cv_sha { const char *name; uint32_t n; const char *m; uint8_t md[32]; };")
    w("struct cv_hmac { const char *name; uint32_t kn; const char *k; uint32_t n; const char *m; uint8_t mac[32]; };")
    w("struct cv_p192 { const char *name; uint8_t priv_a[24], priv_b[24], pub_a[48], pub_b[48], dhkey[24]; };")
    w("struct cv_pub { const char *name; uint8_t pub[48]; };")
    w("struct cv_priv { const char *name; uint8_t priv[24]; };")
    w("struct cv_f1 { const char *name; uint8_t u[24], v[24], x[16], z, out[16]; };")
    w("struct cv_g { const char *name; uint8_t u[24], v[24], x[16], y[16]; uint32_t out, six; };")
    w("struct cv_f2 { const char *name; uint8_t w[24], n1[16], n2[16], a1[6], a2[6], out[16]; };")
    w("struct cv_f3 { const char *name; uint8_t w[24], n1[16], n2[16], r[16], iocap[3], a1[6], a2[6], out[16]; };")
    w("")

    # SHA-256: FIPS 180-4's examples (the NIST examples for SHA-256: one block "abc", the
    # 448 bit two block message, and the empty string), then random messages of every length
    # up to 130 bytes (every padding case: 55, 56, 63, 64 bytes and two blocks)
    sha = [("FIPS 180-4 the empty string", b""), ("FIPS 180-4 abc", b"abc"),
           ("FIPS 180-4 the two block message",
            b"abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq")]
    samples = [("SHA", len(sha))]
    for n in range(131):
        sha.append(("random %d bytes" % n, rb(n)))
    w("static const struct cv_sha cv_sha[] = {")
    for name, m in sha:
        w('\t{ "SHA-256 %s", %d, %s,\n\t  %s },' % (name, len(m), cs(m), c(hashlib.sha256(m).digest())))
    w("};")
    w("")

    # HMAC-SHA-256: RFC 4231 section 4 (test cases 1 to 7), then random keys and messages
    hm = [("RFC 4231 test case 1", b"\x0b" * 20, b"Hi There"),
          ("RFC 4231 test case 2", b"Jefe", b"what do ya want for nothing?"),
          ("RFC 4231 test case 3", b"\xaa" * 20, b"\xdd" * 50),
          ("RFC 4231 test case 4", bytes(range(1, 26)), b"\xcd" * 50),
          ("RFC 4231 test case 5", b"\x0c" * 20, b"Test With Truncation"),
          ("RFC 4231 test case 6", b"\xaa" * 131, b"Test Using Larger Than Block-Size Key - Hash Key First"),
          ("RFC 4231 test case 7", b"\xaa" * 131,
           b"This is a test using a larger than block-size key and a larger than block-size data. "
           b"The key needs to be hashed before being used by the HMAC algorithm.")]
    samples.append(("HMAC", len(hm)))
    for kn in (0, 1, 16, 24, 32, 63, 64, 65, 100, 150):
        hm.append(("random key %d bytes" % kn, rb(kn), rb(kn % 77 + 3)))
    w("static const struct cv_hmac cv_hmac[] = {")
    for name, k, m in hm:
        w('\t{ "HMAC-SHA-256 %s", %d, %s,\n\t  %d, %s,\n\t  %s },'
          % (name, len(k), cs(k), len(m), cs(m), c(hmac.new(k, m, hashlib.sha256).digest())))
    w("};")
    w("")

    # P-192: Part G 7.1.1, then random pairs and the smallest and largest private keys
    def pub(pt):
        return be(pt[0], 24) + be(pt[1], 24)
    p192 = []
    for i, (ska, skb, pax, pay, dh) in enumerate(btcrypto.SAMPLE_P192, 1):
        a, b = int(ska, 16), int(skb, 16)
        pa, pb = btcrypto.p192_public(a), btcrypto.p192_public(b)
        assert pub(pa) == h(pax + pay)
        assert be(btcrypto.p192_dhkey(b, pa), 24) == be(btcrypto.p192_dhkey(a, pb), 24) == h(dh)
        p192.append(("Part G 7.1.1 set %d" % i, a, b, pa, pb, int(dh, 16)))
    samples.append(("P192", len(p192)))
    rng = random.Random(SEED + 1)
    n = btcrypto.P192_R
    for i in range(N_CROSS):
        a, b = rng.randrange(1, n), rng.randrange(1, n)
        pa, pb = btcrypto.p192_public(a), btcrypto.p192_public(b)
        d = btcrypto.p192_dhkey(b, pa)
        assert d == btcrypto.p192_dhkey(a, pb)
        p192.append(("btcrypto random %d" % (i + 1), a, b, pa, pb, d))
    for name, a in (("2", 2), ("3", 3), ("n - 3", n - 3), ("(n - 1) / 2", (n - 1) // 2), ("2^191", 1 << 191)):
        b = rng.randrange(1, n)
        pa, pb = btcrypto.p192_public(a), btcrypto.p192_public(b)
        d = btcrypto.p192_dhkey(b, pa)
        assert d == btcrypto.p192_dhkey(a, pb)
        p192.append(("btcrypto private A = %s" % name, a, b, pa, pb, d))
    w("static const struct cv_p192 cv_p192[] = {")
    for name, a, b, pa, pb, d in p192:
        w('\t{ "P-192 %s", %s,\n\t  %s,\n\t  %s,\n\t  %s,\n\t  %s },'
          % (name, c(be(a, 24)), c(be(b, 24)), c(pub(pa)), c(pub(pb)), c(be(d, 24))))
    w("};")
    w("")

    # public keys a DHKey must refuse
    p = btcrypto.P192_P
    gx, gy = btcrypto.P192_G
    # a point whose x is small enough that x + p still fits in 192 bits (x <= 2^64): x + p
    # is the same x modulo p, so only the range check refuses it (p = 3 mod 4: the square
    # root of r is r^((p + 1) / 4) when r has one)
    x = 0
    while True:
        r = (x ** 3 - 3 * x + btcrypto.P192_B) % p
        y = pow(r, (p + 1) // 4, p)
        if y * y % p == r:
            break
        x += 1
    assert btcrypto.p192_on_curve((x, y)) and x + p < 1 << 192
    bad = [("G with y + 1 (off the curve)", gx, gy + 1),
           ("G with x + 1 (off the curve)", gx + 1, gy),
           ("x = p", p, gy), ("y = p", gx, p), ("y = 2^192 - 1", gx, (1 << 192) - 1),
           ("x and y all ones", (1 << 192) - 1, (1 << 192) - 1),
           ("x + p of the point with x = %d" % x, x + p, y),
           ("the point at infinity as zeros", 0, 0),
           ("x = 0, y = p", 0, p),
           ("x = 0, y = 1", 0, 1)]
    w("/* the point of the curve with the smallest x (%d), on the curve; with x + p refused below */" % x)
    w("static const uint8_t cv_small_x[48] = %s;" % c(be(x, 24) + be(y, 24)))
    w("static const struct cv_pub cv_bad_pub[] = {")
    for name, bx, by in bad:
        assert bx >= p or by >= p or not btcrypto.p192_on_curve((bx, by))
        w('\t{ "%s", %s },' % (name, c(be(bx, 24) + be(by, 24))))
    w("};")
    w("static const struct cv_priv cv_bad_priv[] = {")
    for name, v in (("0", 0), ("n", n), ("n + 1", n + 1), ("2^192 - 1", (1 << 192) - 1)):
        w('\t{ "%s", %s },' % (name, c(be(v, 24))))
    w("};")
    # micro-ecc's Montgomery ladder runs over k + n or k + 2n (whichever has bit 192 set) and
    # cannot pass through the point at infinity: a prefix of that scalar of n (k = 1), n - 1
    # (k = n - 2, n - 1) or (n - 1) / 2 (k = n - 2, n - 1 again) makes it return 0, never a
    # wrong point; a random draw meets one with probability 3 / 2^192
    w("static const struct cv_priv cv_ladder_priv[] = {")
    for name, v in (("1", 1), ("n - 2", n - 2), ("n - 1", n - 1)):
        w('\t{ "%s", %s },' % (name, c(be(v, 24))))
    w("};")
    w("")

    # f1, g, f2, f3: Part G 7.2, then random inputs
    f1 = [("Part G 7.2 f1 set %s" % s, h(u), h(v), h(x), int(z, 16), h(o))
          for s, u, v, x, z, o in btcrypto.SAMPLE_F1]
    g = [("Part G 7.2 g set %s" % s, h(u), h(v), h(x), h(y), int(o, 16), int(six))
         for s, u, v, x, y, o, six in btcrypto.SAMPLE_G]
    f2 = []
    for s, wk, n1, n2, kid, a1, a2, o in btcrypto.SAMPLE_F2:
        assert int(kid, 16) == btcrypto.KEYID_BTLK
        f2.append(("Part G 7.2 f2 set %s" % s, h(wk), h(n1), h(n2), h(a1), h(a2), h(o)))
    f3 = [("Part G 7.2 f3 set %s (IOcap %s)" % (s, io), h(wk), h(n1), h(n2), h(r), h(io), h(a1), h(a2), h(o))
          for s, wk, n1, n2, r, io, a1, a2, o in btcrypto.SAMPLE_F3]
    samples += [("F1", len(f1)), ("G", len(g)), ("F2", len(f2)), ("F3", len(f3))]
    iv = lambda b: int.from_bytes(b, "big")  # noqa: E731
    for i in range(N_CROSS):
        u, v, x, y, z = rb(24), rb(24), rb(16), rb(16), rb(1)[0]
        f1.append(("btcrypto f1 %d" % (i + 1), u, v, x, z, be(btcrypto.f1(iv(u), iv(v), iv(x), z), 16)))
        o = btcrypto.g(iv(u), iv(v), iv(x), iv(y))
        g.append(("btcrypto g %d" % (i + 1), u, v, x, y, o, o % 10 ** 6))
        wk, n1, n2, r, io, a1, a2 = rb(24), rb(16), rb(16), rb(16), rb(3), rb(6), rb(6)
        f2.append(("btcrypto f2 %d" % (i + 1), wk, n1, n2, a1, a2,
                   be(btcrypto.f2(iv(wk), iv(n1), iv(n2), btcrypto.KEYID_BTLK, iv(a1), iv(a2)), 16)))
        f3.append(("btcrypto f3 %d" % (i + 1), wk, n1, n2, r, io, a1, a2,
                   be(btcrypto.f3(iv(wk), iv(n1), iv(n2), iv(r), iv(io), iv(a1), iv(a2)), 16)))
    w("static const struct cv_f1 cv_f1[] = {")
    for name, u, v, x, z, o in f1:
        w('\t{ "%s", %s,\n\t  %s,\n\t  %s, 0x%02x,\n\t  %s },' % (name, c(u), c(v), c(x), z, c(o)))
    w("};")
    w("static const struct cv_g cv_g[] = {")
    for name, u, v, x, y, o, six in g:
        w('\t{ "%s", %s,\n\t  %s,\n\t  %s,\n\t  %s, 0x%08xU, %dU },' % (name, c(u), c(v), c(x), c(y), o, six))
    w("};")
    w("static const struct cv_f2 cv_f2[] = {")
    for name, wk, n1, n2, a1, a2, o in f2:
        w('\t{ "%s", %s,\n\t  %s,\n\t  %s,\n\t  %s, %s,\n\t  %s },'
          % (name, c(wk), c(n1), c(n2), c(a1), c(a2), c(o)))
    w("};")
    w("static const struct cv_f3 cv_f3[] = {")
    for name, wk, n1, n2, r, io, a1, a2, o in f3:
        w('\t{ "%s", %s,\n\t  %s,\n\t  %s,\n\t  %s,\n\t  %s, %s, %s,\n\t  %s },'
          % (name, c(wk), c(n1), c(n2), c(r), c(io), c(a1), c(a2), c(o)))
    w("};")
    w("")
    w("/* each array above starts with this many samples of the specifications, the rest are")
    w(" * cross checks */")
    for name, k in samples:
        w("#define CV_%s_SAMPLES %d" % (name, k))


if __name__ == "__main__":
    if sys.argv[1:] == ["--tables"]:
        tables()
    else:
        main()
