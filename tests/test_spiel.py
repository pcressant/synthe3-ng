# SPDX-License-Identifier: GPL-2.0-or-later
"""Spiel provider on a private session bus, started by D-Bus activation."""
import os
import shutil
import subprocess
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
PROVIDER = ROOT / 'build/synthe3-ng-spiel'
CLIENT = ROOT / 'build/check_spiel'
RENDER = ROOT / 'build/render_api'
TEXT = 'Bonjour, ceci est un essai.'


def fnv(data):
    h = 2166136261
    for b in data:
        h = ((h ^ b) * 16777619) & 0xffffffff
    return f'{h:08x}'


@unittest.skipUnless(PROVIDER.exists() and CLIENT.exists() and shutil.which('dbus-daemon'),
                     'make spiel and dbus-daemon required')
class SpielTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.tmp = tempfile.TemporaryDirectory()
        tmp = Path(cls.tmp.name)
        (tmp / 'services').mkdir()
        template = (ROOT / 'config/org.synthe3ng.Speech.Provider.service.in').read_text()
        (tmp / 'services/org.synthe3ng.Speech.Provider.service').write_text(
            template.replace('@LIBEXECDIR@', str(PROVIDER.parent)))
        (tmp / 'bus.conf').write_text(f'''<busconfig><type>session</type>
<listen>unix:dir={tmp}</listen><servicedir>{tmp}/services</servicedir>
<policy context="default"><allow send_destination="*"/><allow receive_sender="*"/><allow own="*"/></policy>
</busconfig>''')
        cls.bus = subprocess.Popen(
            ['dbus-daemon', f'--config-file={tmp}/bus.conf', '--nofork', '--print-address=1'],
            stdout=subprocess.PIPE, stderr=subprocess.DEVNULL, text=True,
            env={k: v for k, v in os.environ.items() if not k.startswith('DBUS_')})
        cls.env = dict(os.environ, DBUS_SESSION_BUS_ADDRESS=cls.bus.stdout.readline().strip())

    @classmethod
    def tearDownClass(cls):
        cls.bus.terminate()
        cls.bus.wait()
        cls.tmp.cleanup()

    def speak(self, *args):
        out = subprocess.run([str(CLIENT), *args], env=self.env, capture_output=True,
                             text=True, timeout=60, check=True).stdout
        return out.splitlines()

    @unittest.skipUnless(shutil.which('gdbus'), 'gdbus required')
    def test_voice_properties(self):
        out = subprocess.run(
            ['gdbus', 'call', '--session', '-d', 'org.synthe3ng.Speech.Provider',
             '-o', '/org/synthe3ng/Speech/Provider', '-m',
             'org.freedesktop.DBus.Properties.Get', 'org.freedesktop.Speech.Provider',
             'Voices'], env=self.env, capture_output=True, text=True, check=True).stdout
        self.assertIn("'org.synthe3ng.Speech.Provider.Voice.Michel'", out)
        self.assertIn('audio/x-spiel,format=S16LE,channels=1,rate=22050', out)
        self.assertIn("['fr', 'fr-FR']", out)
        self.assertIn('uint64 11', out)  # EVENTS_WORD | EVENTS_SENTENCE | EVENTS_SSML_MARK

    @unittest.skipUnless(RENDER.exists(), 'make api required')
    def test_default_settings_match_engine_defaults(self):
        tmp = Path(self.tmp.name)
        (tmp / 'in.txt').write_text(TEXT)
        for factor, level in (('1', '4'), ('2', '15')):
            subprocess.run([str(RENDER), tmp / 'in.txt', tmp / 'out.pcm', level, '5', '0', '0'],
                           check=True, capture_output=True)
            pcm = (tmp / 'out.pcm').read_bytes()
            self.assertEqual(self.speak('-r', factor, TEXT)[-2:],
                             [f'samples {len(pcm) // 2}', f'crc {fnv(pcm)}'])

    def test_rate_is_logarithmic(self):
        samples = {r: int(self.speak('-r', r, TEXT)[-2].split()[1]) for r in ('0.5', '1', '2')}
        self.assertGreater(samples['0.5'], samples['1'])
        self.assertGreater(samples['1'], samples['2'])

    def test_ssml_marks_in_order_within_audio(self):
        lines = self.speak('-s', '<?xml version="1.0"?><speak>Avant <mark name="un"/> la '
                           'marque, puis <mark name="deux"/> la fin.<mark name="fin"/></speak>')
        marks = [l.split() for l in lines if l.startswith('mark ')]
        total = int(lines[-2].split()[1])
        self.assertEqual([m[1] for m in marks], ['un', 'deux', 'fin'])
        positions = [int(m[2]) for m in marks]
        self.assertEqual(positions, sorted(positions))
        self.assertTrue(0 < positions[0] and positions[-1] <= total)

    def events(self, text, *opts):
        """(kind, slice of text, sample) for word and sentence events."""
        result = []
        for line in self.speak(*opts, text):
            f = line.split()
            if f[0] in ('word', 'sentence'):
                result.append((f[0], text[int(f[1]):int(f[2])], int(f[3])))
        return result

    def test_word_and_sentence_ranges_in_plain_text(self):
        text = "Bonjour, ceci est un essai. Deuxième phrase ! Et l'œuvre « finale »… Fin"
        events = self.events(text)
        self.assertEqual([e[1] for e in events if e[0] == 'word'],
                         ['Bonjour', 'ceci', 'est', 'un', 'essai', 'Deuxième', 'phrase',
                          'Et', "l'œuvre", 'finale', 'Fin'])
        self.assertEqual([e[1] for e in events if e[0] == 'sentence'],
                         ['Bonjour, ceci est un essai.', 'Deuxième phrase !',
                          "Et l'œuvre « finale »…", 'Fin'])
        samples = [e[2] for e in events]
        self.assertEqual(samples, sorted(samples))

    def test_sentence_spanning_fragments(self):
        long = ' '.join(['mot'] * 100) + '.'
        events = self.events(long + ' Fin.')
        self.assertEqual([e[1] for e in events if e[0] == 'sentence'], [long, 'Fin.'])
        self.assertEqual(sum(e[0] == 'word' for e in events), 101)

    def test_word_ranges_point_into_raw_ssml(self):
        text = ('<?xml version="1.0"?>\n<speak>Le <emphasis>chat</emphasis> &amp; le '
                'chien. <mark name="m"/>Ça <![CDATA[marche]]> bien ?<!-- note --> '
                '<mark name="n">ignoré</mark>Oui.</speak>')
        events = self.events(text, '-s')
        self.assertEqual([e[1] for e in events if e[0] == 'word'],
                         ['Le', 'chat', 'le', 'chien', 'Ça', 'marche', 'bien', 'Oui'])
        self.assertEqual([e[1] for e in events if e[0] == 'sentence'],
                         ['Le <emphasis>chat</emphasis> &amp; le chien.',
                          'Ça <![CDATA[marche]]> bien ?', 'Oui.'])

    def test_word_ranges_in_malformed_ssml(self):
        events = self.events('<speak>mal formé <b> sans fin. Encore', '-s')
        self.assertEqual([e[1] for e in events if e[0] == 'word'],
                         ['mal', 'formé', 'sans', 'fin', 'Encore'])

    def test_processing_instruction_with_quote(self):
        # Found by fuzzing: a quote inside <?...?> is not an attribute value;
        # the instruction ends at the first ?>, and '">' after it is text.
        text = '<speak><?a "?>">Bonjour le monde.</speak>'
        events = self.events(text, '-s')
        self.assertEqual([e[1] for e in events if e[0] == 'word'],
                         ['Bonjour', 'le', 'monde'])
        self.assertEqual([e[1] for e in events if e[0] == 'sentence'],
                         ['Bonjour le monde.'])

    def test_hyphen_before_digit_still_minus(self):
        # Only NVDA silences it (client_symbols); Spiel keeps the engine's "moins".
        glued = self.speak('toto-2.4')[-1]
        self.assertNotEqual(glued, self.speak('toto 2.4')[-1])
        self.assertEqual(glued, self.speak('toto moins 2.4')[-1])

    def test_plain_text_is_not_parsed_as_ssml(self):
        self.assertNotIn('mark x', '\n'.join(self.speak('a <mark name="x"/> b')))

    def test_malformed_ssml_still_speaks(self):
        lines = self.speak('-s', '<speak>mal formé <mark name="x"> sans fin')
        self.assertGreater(int(lines[-2].split()[1]), 0)

    def test_unknown_voice_rejected(self):
        self.assertEqual(self.speak('-v', 'autre', 'test'),
                         ['error org.freedesktop.DBus.Error.InvalidArgs'])

    def test_cancellation_leaves_provider_usable(self):
        reference = self.speak(TEXT)
        self.assertEqual(self.speak('-c', 'Un long texte. ' * 300), ['cancelled'])
        self.assertEqual(self.speak(TEXT), reference)


if __name__ == '__main__':
    unittest.main()
