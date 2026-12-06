"""Codec priming may differ, but a missing onset or later frame must still fail."""

import math
import sys
import unittest
from pathlib import Path
from unittest import mock

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
import mcp_movie_audio_cases as audio
from mcp_audio_model import Mix, mix_sample_count


class WaveformOracle(unittest.TestCase):
    def setUp(self):
        self.rate = 48000
        count = mix_sample_count(audio.START, audio.START + audio.FRAMES, 25, self.rate)
        self.samples = [round(12000 * math.sin(2 * math.pi * 440 * i / self.rate))
                        for i in range(count)]
        self.mix = Mix(self.rate, "pcm_s16", 1, tuple((x,) for x in self.samples), (), ())
        self.boundary = mix_sample_count(audio.START, audio.START + 1, 25, self.rate)
        self.reference = list(self.samples)
        # Simulate a codec's below-10-dB attack while leaving the later frames intact.
        self.reference[:self.boundary] = [round(x * 0.6) for x in self.samples[:self.boundary]]

    def check(self, decoded):
        with mock.patch.object(audio, "_codec_reference", return_value=self.reference):
            audio._check_waveform(self, decoded, self.mix, 25, "oracle", audio_path=Path("audio.wav"))

    def test_a_codec_boundary_requires_agreement_with_the_independent_encode(self):
        self.check(self.reference)

    def test_a_missing_first_frame_is_not_excused_as_codec_priming(self):
        missing = list(self.reference)
        missing[:self.boundary] = [0] * self.boundary
        with self.assertRaises(AssertionError):
            self.check(missing)

    def test_a_missing_later_frame_keeps_the_model_floor(self):
        missing = list(self.reference)
        missing[self.boundary:2 * self.boundary] = [0] * self.boundary
        with self.assertRaises(AssertionError):
            self.check(missing)

    def test_a_healthy_direct_encode_cannot_excuse_a_bad_movie(self):
        with mock.patch.object(audio, "_codec_reference", return_value=self.samples):
            with self.assertRaises(AssertionError):
                audio._check_waveform(self, self.reference, self.mix, 25, "oracle",
                                      audio_path=Path("audio.wav"))
