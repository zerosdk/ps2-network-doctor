#!/usr/bin/env python3
"""
verify_eeprom.py - Build 0001 EEPROM image verifier (host-side, Python stdlib only)
Read-only, no network.

Usage:
    verify_eeprom.py IMAGE.BIN [IMAGE_B.BIN]

With one image:
    - Require exactly 128 bytes
    - For both little- and big-endian word order print w0..w3
    - Print sum(w0..w2) (16-bit)
    - Print checksum = MATCH|MISMATCH
    - MAC from w0..w2 (low byte of each word first)
    - When mismatched: Inferred word0 for checksum match: %04X = (w3 - w1 - w2) & 0xFFFF
    - Print SHA-256
    - Print Words 4..63 equal FFFF: N of 60

With two images:
    - Print IDENTICAL, SAME WORD DATA: opposite word byte order, or each differing word

Exit codes:
    0 = ok
    1 = error
    2 = bad usage

Self-test:
    verify_eeprom.py --self-test
    Temporary file outside the project, then delete only that file:
    words FF00 711F 419B B6BA + 60 x FFFF, little-endian, 128 bytes.
    Must print:
        SHA-256 a48ff2e768c31b7578b471c8b9722cc29102b3365ad3d356c75c35d0f275332d
        checksum = MISMATCH
        Inferred word0 for checksum match: 0400
        Words 4..63 equal FFFF: 60 of 60
    Big-endian form must hash to e0312c98e0daa6dcc246458c81e2c9483534c2dd89880512d86f1197494d9541
"""

import sys
import os
import hashlib
import struct
import tempfile

EXPECTED_LE_SHA256 = "a48ff2e768c31b7578b471c8b9722cc29102b3365ad3d356c75c35d0f275332d"
EXPECTED_BE_SHA256 = "e0312c98e0daa6dcc246458c81e2c9483534c2dd89880512d86f1197494d9541"


def read_words_le(data):
    """Read 64 little-endian 16-bit words from 128 bytes."""
    return list(struct.unpack('<64H', data))


def read_words_be(data):
    """Read 64 big-endian 16-bit words from 128 bytes."""
    return list(struct.unpack('>64H', data))


def compute_checksum(words):
    """Compute 16-bit sum of words 0..2."""
    return (words[0] + words[1] + words[2]) & 0xFFFF


def compute_mac(words):
    """MAC from w0..w2 (low byte of each word first, then high byte).

    Each word contributes its low byte followed by its high byte, giving a
    6-byte MAC. Example: w0=0400 w1=711F w2=419B -> 00 04 1F 71 9B 41."""
    return bytes([b for w in words[0:3] for b in (w & 0xFF, (w >> 8) & 0xFF)])


def analyze_image(words, label):
    """Analyze a single image's words and print results."""
    print("--- %s ---" % label)
    print("w0=%04X w1=%04X w2=%04X w3=%04X" % (words[0], words[1], words[2], words[3]))
    s = compute_checksum(words)
    print("sum(w0..w2) = %04X" % s)
    match = (s == words[3])
    print("checksum = %s" % ("MATCH" if match else "MISMATCH"))
    mac = compute_mac(words)
    print("MAC = %s" % mac.hex().upper())
    if not match:
        inferred = (words[3] - words[1] - words[2]) & 0xFFFF
        print("Inferred word0 for checksum match: %04X" % inferred)
    ffff_count = sum(1 for w in words[4:] if w == 0xFFFF)
    print("Words 4..63 equal FFFF: %d of 60" % ffff_count)


def main():
    if len(sys.argv) == 2 and sys.argv[1] == "--self-test":
        return self_test()

    if len(sys.argv) < 2 or len(sys.argv) > 3:
        print("Usage: verify_eeprom.py IMAGE.BIN [IMAGE_B.BIN]")
        print("       verify_eeprom.py --self-test")
        return 2

    path_a = sys.argv[1]
    path_b = sys.argv[2] if len(sys.argv) == 3 else None

    if not os.path.isfile(path_a):
        print("Error: file not found: %s" % path_a)
        return 1

    try:
        with open(path_a, 'rb') as f:
            data_a = f.read()
    except IOError as e:
        print("Error reading %s: %s" % (path_a, e))
        return 1

    if len(data_a) != 128:
        print("Error: %s is %d bytes, expected exactly 128" % (path_a, len(data_a)))
        return 1

    words_a_le = read_words_le(data_a)
    words_a_be = read_words_be(data_a)

    analyze_image(words_a_le, path_a + " (little-endian)")
    print("SHA-256 = %s" % hashlib.sha256(data_a).hexdigest())

    # Big-endian form: re-pack LE-interpreted words as big-endian bytes, then hash
    data_a_be = struct.pack('>64H', *words_a_le)
    analyze_image(words_a_be, path_a + " (big-endian)")
    print("SHA-256 = %s" % hashlib.sha256(data_a_be).hexdigest())

    if path_b is not None:
        if not os.path.isfile(path_b):
            print("Error: file not found: %s" % path_b)
            return 1
        try:
            with open(path_b, 'rb') as f:
                data_b = f.read()
        except IOError as e:
            print("Error reading %s: %s" % (path_b, e))
            return 1

        if len(data_b) != 128:
            print("Error: %s is %d bytes, expected exactly 128" % (path_b, len(data_b)))
            return 1

        words_b_le = read_words_le(data_b)
        words_b_be = read_words_be(data_b)

        print("--- COMPARISON ---")
        if data_a == data_b:
            print("IDENTICAL")
        elif words_a_le == words_b_be:
            print("SAME WORD DATA: opposite word byte order")
        else:
            diffs = [(i, words_a_le[i], words_b_le[i])
                     for i in range(64) if words_a_le[i] != words_b_le[i]]
            for i, wa, wb in diffs:
                print("word %2d: %04X vs %04X" % (i, wa, wb))

    return 0


def self_test():
    """Run self-test with a temporary file outside the project."""
    # Build test data: FF00 711F 419B B6BA + 60 x FFFF, little-endian
    words = [0xFF00, 0x711F, 0x419B, 0xB6BA] + [0xFFFF] * 60
    data = struct.pack('<64H', *words)

    # Write to temp file outside project
    tmpdir = tempfile.gettempdir()
    tmp_path = os.path.join(tmpdir, "verify_eeprom_selftest.bin")
    try:
        with open(tmp_path, 'wb') as f:
            f.write(data)

        print("SELF-TEST: %s" % tmp_path)
        print("File size: %d bytes" % len(data))

        # Little-endian analysis
        words_le = read_words_le(data)
        print("w0=%04X w1=%04X w2=%04X w3=%04X" %
              (words_le[0], words_le[1], words_le[2], words_le[3]))
        s = compute_checksum(words_le)
        print("sum(w0..w2) = %04X" % s)
        match = (s == words_le[3])
        print("checksum = %s" % ("MATCH" if match else "MISMATCH"))
        mac = compute_mac(words_le)
        print("MAC = %s" % mac.hex().upper())
        if not match:
            inferred = (words_le[3] - words_le[1] - words_le[2]) & 0xFFFF
            print("Inferred word0 for checksum match: %04X" % inferred)
        ffff_count = sum(1 for w in words_le[4:] if w == 0xFFFF)
        print("Words 4..63 equal FFFF: %d of 60" % ffff_count)
        le_sha = hashlib.sha256(data).hexdigest()
        print("SHA-256 (LE) = %s" % le_sha)

        # Big-endian analysis
        words_be = read_words_be(data)
        be_data = struct.pack('>64H', *words)
        be_sha = hashlib.sha256(be_data).hexdigest()
        print("SHA-256 (BE) = %s" % be_sha)

        # Verify expected values
        ok = True
        if le_sha != EXPECTED_LE_SHA256:
            print("FAIL: LE SHA-256 mismatch")
            print("  Got:      %s" % le_sha)
            print("  Expected: %s" % EXPECTED_LE_SHA256)
            ok = False
        # For this test data, checksum SHOULD be MISMATCH (sum != stored)
        if match:
            print("FAIL: checksum should be MISMATCH (got MATCH)")
            ok = False
        inferred_check = (words_le[3] - words_le[1] - words_le[2]) & 0xFFFF
        if inferred_check != 0x0400:
            print("FAIL: inferred word0 should be 0400, got %04X" % inferred_check)
            ok = False
        if ffff_count != 60:
            print("FAIL: FFFF count should be 60, got %d" % ffff_count)
            ok = False
        # Big-endian form: re-pack words as big-endian, then hash
        be_data = struct.pack('>64H', *words)
        be_sha = hashlib.sha256(be_data).hexdigest()
        if be_sha != EXPECTED_BE_SHA256:
            print("FAIL: BE SHA-256 mismatch")
            print("  Got:      %s" % be_sha)
            print("  Expected: %s" % EXPECTED_BE_SHA256)
            ok = False

        if ok:
            print("SELF-TEST: ALL CHECKS PASSED")
            return 0
        else:
            print("SELF-TEST: FAILED")
            return 1
    finally:
        # Delete only the temp file
        if os.path.exists(tmp_path):
            os.remove(tmp_path)


if __name__ == "__main__":
    sys.exit(main())