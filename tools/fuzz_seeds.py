#!/usr/bin/env python3
"""Seed the libFuzzer corpora from upstream/testSentences.txt (Latin-1)."""
import pathlib
import sys

root = pathlib.Path(__file__).resolve().parent.parent
out = pathlib.Path(sys.argv[1])
lines = [l for l in (root / "upstream/testSentences.txt").read_bytes().split(b"\n") if l.strip()]
for name in ("render", "text", "stream", "module", "nvda", "spiel"):
    (out / name).mkdir(parents=True, exist_ok=True)
for i, latin1 in enumerate(lines):
    latin1 = latin1.rstrip(b"\r")[:240]
    utf8 = latin1.decode("latin-1").encode()
    params = bytes([i % 16, 6, (i * 37) % 201, 100])
    (out / "render" / f"{i:04}").write_bytes(params + latin1)
    # One append (length byte 63 keeps op < 200), a mark, the rest, a finish.
    ops = bytes([63]) + utf8[:64] + bytes([210]) + bytes([63]) + utf8[64:128] + bytes([240])
    (out / "text" / f"{i:04}").write_bytes(bytes([i % 6]) + ops)
    (out / "stream" / f"{i:04}").write_bytes(ops)
    # NVDA end to end: rate, pitch, inflection, volume, cancel, flags, then the
    # same operations. Short: every fragment is rendered.
    if i < 80:
        nvda = bytes([(i * 13) % 201 - 100 & 255, 0, i % 2 * 60, 0, 3 if i % 10 == 9 else 0, i % 4])
        (out / "nvda" / f"{i:04}").write_bytes(nvda + bytes([47]) + utf8[:48] + bytes([210, 245, 30]) + bytes([15]) + utf8[48:64] + bytes([230]))

# Module: header (type, punctuation, spelling, rate, pitch, range, volume, event,
# flags) then the message, as Orca sends it (plain text, SSML with marks, keys).
ssml = [
    b'<speak><mark name="__spd_1"/>Bonjour <mark name="a"/>le monde.</speak>',
    b'<speak>Fichier <emphasis>important</emphasis> &amp; <say-as interpret-as="characters">abc</say-as></speak>',
    b'<speak><prosody rate="fast">Vite</prosody><![CDATA[ x < y ]]><mark name="__spd_2"/></speak>',
    b'Texte <b>mal ferm\xc3\xa9 <mark name="z">',
    b'<!DOCTYPE x [<!ENTITY e "boum">]><speak>&e;</speak>',
    b'<speak>Caf\xc3\xa9, \xe2\x80\x9cguillemets\xe2\x80\x9d \xe2\x80\x94 \xe2\x82\xac 12,5</speak>',
    # Marks with no text around them, and a mark wrapping (skipped) text.
    b'<speak><mark name="a"/></speak>',
    b'<speak> <mark name="__spd_1"/> <mark name="b"/> </speak>',
    b'<speak>Un <mark name="m">texte cach\xc3\xa9</mark> deux.</speak>',
]
# Longer than one 240-byte fragment, marks in both: PAUSE arrives during the
# first fragment, the second one is walked without rendering.
long_ssml = (b'<speak>' + b'Phrase assez longue pour remplir un fragment. ' * 6 +
             b'<mark name="__spd_1"/>Suite <mark name="__spd_2"/>et fin.</speak>')

keys = [b"space", b"Return", b"a", b".", b"\xe2\x82\xac", b"shift_a"]
n = 0
def module(header, message):
    global n
    (out / "module" / f"{n:04}").write_bytes(bytes(header) + message)
    n += 1
for i, m in enumerate(ssml):
    module([0, i % 4, i % 2, 0, 0, 50, 0, 0, 0], m)
    module([0, 3, 0, 20, 236, 0, 100, (i + 1) * 4 + i % 3, 1], m)
for poll in (1, 2, 4):
    module([0, 0, 0, 0, 0, 0, 0, poll << 2 | 1, 0], long_ssml)
for i, k in enumerate(keys):
    module([2 + i % 2, 1, 0, 0, 0, 0, 0, 0, 1], k)
for i, latin1 in enumerate(lines[:60]):
    module([i % 5, i % 4, i % 3 == 1, 0, 0, i % 2 * 60, 0, 0, i % 2],
           latin1.rstrip(b"\r").decode("latin-1").encode())

# Spiel: flags (bit 0 SSML, bit 1 real engine), rate, pitch, then the text.
for i, m in enumerate(ssml + [long_ssml]):
    (out / "spiel" / f"s{i:03}").write_bytes(bytes([1 | (i % 2) * 2, i % 16, 64]) + m)
for i, latin1 in enumerate(lines[:60]):
    (out / "spiel" / f"t{i:03}").write_bytes(
        bytes([(i % 2) * 2, 64 + i, 64]) + latin1.rstrip(b"\r").decode("latin-1").encode())
