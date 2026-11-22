"""Write audio fixtures and model the native offline mix independently of the worker."""

from __future__ import annotations

import hashlib
import io
import math
import struct
import wave
from collections.abc import Callable, Sequence
from dataclasses import dataclass, field

Frame = tuple[float, ...]
WIDTHS = {"pcm_u8": 1, "pcm_s8": 1, "pcm_s16": 2, "pcm_s24": 3, "pcm_s32": 4, "pcm_f32": 4}
RANGES = {
    "pcm_u8": (0, 255),
    "pcm_s8": (-128, 127),
    "pcm_s16": (-32768, 32767),
    "pcm_s24": (-8388608, 8388607),
    "pcm_s32": (-(1 << 31), (1 << 31) - 1),
}


@dataclass(frozen=True)
class Source:
    """Decoded samples of one fixture, one tuple of channel values per sample frame."""

    rate: int
    codec: str
    frames: tuple[Frame, ...]

    @property
    def channels(self) -> int:
        return len(self.frames[0])

    def frame_count(self, fps: float) -> int:
        """Return the native frame count: trunc(duration * fps), at least one."""
        return max(1, int(len(self.frames) / self.rate * fps))


def tone(rate: int, codec: str, count: int, channels: int = 1, step: int = 37) -> Source:
    """Build a deterministic ramp with distinct values per sample and channel."""
    low, high = RANGES.get(codec, (-1, 1))
    frames = []
    for index in range(count):
        frame = []
        for channel in range(channels):
            if codec == "pcm_f32":
                frame.append(float(_f32(((index * step + channel * 101) % 2000 - 1000) / 1250)))
            else:
                span = min(high - low, 60000)
                frame.append(low + (index * step + channel * 101) % span + (high - low - span) // 2)
        frames.append(tuple(frame))
    return Source(rate, codec, tuple(frames))


def constant(rate: int, codec: str, count: int, value: float, channels: int = 1) -> Source:
    """Build a constant (DC) source."""
    return Source(rate, codec, tuple((value,) * channels for _ in range(count)))


def _f32(value: float) -> float:
    return struct.unpack("<f", struct.pack("<f", value))[0]


def _sample_bytes(codec: str, value: float, big_endian: bool = False) -> bytes:
    order = ">" if big_endian else "<"
    if codec == "pcm_f32":
        return struct.pack(order + "f", value)
    if codec == "pcm_s24":
        data = int(value).to_bytes(3, "little", signed=True)
        return data[::-1] if big_endian else data
    form = {"pcm_u8": "B", "pcm_s8": "b", "pcm_s16": "h", "pcm_s32": "i"}[codec]
    return struct.pack(order + form, int(value))


def pcm(source: Source, big_endian: bool = False) -> bytes:
    """Interleave samples in the requested byte order."""
    return b"".join(
        _sample_bytes(source.codec, value, big_endian) for frame in source.frames for value in frame
    )


def pcm_sha256(source: Source) -> str:
    return hashlib.sha256(pcm(source)).hexdigest()


def wav_file(source: Source) -> bytes:
    """Write integer PCM with the wave module and IEEE float with struct."""
    if source.codec == "pcm_f32":
        data = pcm(source)
        fmt = struct.pack(
            "<HHIIHH",
            3,
            source.channels,
            source.rate,
            source.rate * 4 * source.channels,
            4 * source.channels,
            32,
        )
        body = b"WAVE" + b"fmt " + struct.pack("<I", 16) + fmt + b"data"
        body += struct.pack("<I", len(data)) + data
        return b"RIFF" + struct.pack("<I", len(body)) + body
    buffer = io.BytesIO()
    with wave.open(buffer, "wb") as output:
        output.setnchannels(source.channels)
        output.setsampwidth(WIDTHS[source.codec])
        output.setframerate(source.rate)
        output.writeframes(pcm(source))
    return buffer.getvalue()


def _extended(rate: int) -> bytes:
    exponent = rate.bit_length() - 1
    return struct.pack(">HQ", 16383 + exponent, rate << (63 - exponent))


def aiff_file(source: Source, form: bytes = b"AIFF") -> bytes:
    """Write a big-endian AIFF fixture (8-bit samples are signed)."""
    data = pcm(source, big_endian=True)
    bits = WIDTHS[source.codec] * 8
    comm = struct.pack(">hIh", source.channels, len(source.frames), bits) + _extended(source.rate)
    body = form + b"COMM" + struct.pack(">I", 18) + comm
    body += b"SSND" + struct.pack(">III", 8 + len(data), 0, 0) + data
    if len(body) % 2:
        body += b"\0"
    return b"FORM" + struct.pack(">I", len(body)) + body


def int32_source(rate: int, count: int, channels: int = 1, step: int = 104729) -> Source:
    """32-bit integer samples spread over the full range, some needing more than 24 bits."""
    frames = []
    for index in range(count):
        frames.append(
            tuple(
                float(((index * step + channel * 7919) * 40961) % (1 << 32) - (1 << 31))
                for channel in range(channels)
            )
        )
    return Source(rate, "pcm_s32", tuple(frames))


def canonical(source: Source) -> tuple[Source, bool]:
    """The source the worker stores for a canonicalized file, and whether it is lossy.

    32-bit integers become float32 x / 2^31; every other codec keeps its samples.
    """
    if source.codec != "pcm_s32":
        return source, False
    frames = tuple(tuple(_f32(value / 2**31) for value in frame) for frame in source.frames)
    lossy = any(
        new * 2**31 != old
        for frame, original in zip(frames, source.frames, strict=True)
        for new, old in zip(frame, original, strict=True)
    )
    return Source(source.rate, "pcm_f32", frames), lossy


EXTENSIBLE_GUID_TAIL = bytes.fromhex("00001000800000aa00389b71")


def wav_extensible(source: Source, valid_bits: int | None = None) -> bytes:
    """A WAVE_FORMAT_EXTENSIBLE file with a PCM or IEEE float subformat."""
    width = WIDTHS[source.codec]
    subformat = 3 if source.codec == "pcm_f32" else 1
    block = width * source.channels
    valid = width * 8 if valid_bits is None else valid_bits
    mask = 3 if source.channels == 2 else 4
    fmt = struct.pack(
        "<HHIIHHHHI",
        0xFFFE,
        source.channels,
        source.rate,
        source.rate * block,
        block,
        width * 8,
        22,
        valid,
        mask,
    )
    fmt += struct.pack("<I", subformat) + EXTENSIBLE_GUID_TAIL
    data = pcm(source)
    body = b"WAVE" + b"fmt " + struct.pack("<I", len(fmt)) + fmt
    body += b"data" + struct.pack("<I", len(data)) + data
    if len(data) % 2:
        body += b"\0"
    return b"RIFF" + struct.pack("<I", len(body)) + body


def aifc_file(source: Source, compression: bytes) -> bytes:
    """An AIFC file: NONE (big-endian), sowt (little-endian) or fl32 (big-endian float)."""
    data = pcm(source, big_endian=compression != b"sowt")
    bits = WIDTHS[source.codec] * 8
    name = b"\x0enot compressed\0"
    comm = struct.pack(">hIh", source.channels, len(source.frames), bits)
    comm += _extended(source.rate) + compression + name
    body = b"AIFC" + b"FVER" + struct.pack(">II", 4, 0xA2805140)
    body += b"COMM" + struct.pack(">I", len(comm)) + comm
    body += b"SSND" + struct.pack(">III", 8 + len(data), 0, 0) + data
    if len(body) % 2:
        body += b"\0"
    return b"FORM" + struct.pack(">I", len(body)) + body


@dataclass
class Clip:
    source: Source
    timeline: int
    start: int
    count: int


@dataclass(frozen=True)
class GainKey:
    """One key of a sound column's volume curve; its interpolation runs to the next key."""

    frame: int
    value: float
    interpolation: str = "linear"

    def json(self) -> dict[str, object]:
        return {"frame": self.frame, "value": self.value, "interpolation": self.interpolation}


def gain_value(keys: Sequence[GainKey], frame: float) -> float:
    """Evaluate a constant and linear curve as TDoubleParam::getValue does."""
    if len(keys) == 1:
        return keys[0].value
    frame = min(max(frame, keys[0].frame), keys[-1].frame)
    after = next(index for index, key in enumerate(keys) if key.frame >= frame)
    if keys[after].frame == frame and after + 1 < len(keys):
        first, second = keys[after], keys[after + 1]
    else:
        first, second = keys[after - 1], keys[after]
    if first.interpolation == "constant":
        return second.value if frame == second.frame else first.value
    return first.value + (frame - first.frame) * (second.value - first.value) / (
        second.frame - first.frame
    )


GAIN_BLOCK = 256


def _scaled(codec: str, value: float, gain: float) -> float:
    if codec == "pcm_f32":
        return _f32(value * gain)
    if codec == "pcm_u8":
        return float(min(max(int((value - 128) * gain + 128), 0), 255))
    low, high = RANGES[codec]
    return float(min(max(int(value * gain), low), high))


def apply_gain(
    track: list[Frame], keys: Sequence[GainKey], codec: str, start: int, rate: int, fps: float
) -> list[Frame]:
    """Scale 256-sample blocks by the curve at the block's midpoint frame, clamped to 0..1."""
    if not keys:
        return track
    per_frame = rate / fps
    result = list(track)
    for first in range(0, len(track), GAIN_BLOCK):
        last = min(len(track), first + GAIN_BLOCK) - 1
        gain = min(max(gain_value(keys, start + 0.5 * (first + last) / per_frame), 0.0), 1.0)
        if gain == 1.0:
            continue
        for index in range(first, last + 1):
            result[index] = tuple(_scaled(codec, value, gain) for value in track[index])
    return result


@dataclass
class Column:
    clips: list[Clip] = field(default_factory=list)
    volume_permille: int = 1000
    audible: bool = True
    gain: tuple[GainKey, ...] = ()

    def natively_empty(self) -> bool:
        """Native sound columns are 'empty' when their clips span at most one frame."""
        if not self.clips:
            return True
        first = min(clip.timeline for clip in self.clips)
        last = max(clip.timeline + clip.count - 1 for clip in self.clips)
        return first == last


def mix_sample_count(start: int, end_exclusive: int, fps: float, rate: int) -> int:
    """Count samples as the native track builder: ceil with a 1e-8 tolerance."""
    exact = (end_exclusive - start) / fps * rate
    count = int(exact)
    return count + 1 if count < exact - 1e-8 else count


def _convert(source: Source, codec: str, channels: int, rate: int) -> list[Frame]:
    if source.rate != rate or source.codec != codec:
        raise ValueError("The model converts only the channel count of mixed sources")
    if source.channels == channels:
        return list(source.frames)
    if source.channels == 1 and channels == 2:
        return [(frame[0], frame[0]) for frame in source.frames]
    raise ValueError("The model does not average stereo sources into mono")


def _column_track(column: Column, mix: MixFormat, start: int, to: int, count: int) -> list[Frame]:
    silence = (127.0 if mix.codec == "pcm_u8" else 0.0,) * mix.channels
    track = [silence] * count
    per_frame = mix.rate / mix.fps
    for clip in sorted(column.clips, key=lambda item: item.timeline):
        begin, end = clip.timeline, clip.timeline + clip.count
        if begin < start and end < start:
            continue
        if begin > to and end > to:
            break
        first = int((clip.start + max(0, start - begin)) * per_frame)
        last = int((clip.start + clip.count - max(0, end - to)) * per_frame)
        if last <= 0 or last < first:
            continue
        samples = _convert(clip.source, mix.codec, mix.channels, mix.rate)
        top = len(samples) - 1
        target = min(max(int((begin - start) * per_frame), 0), count - 1)
        for index in range(min(max(first, 0), top), min(max(last, 0), top) + 1):
            if target >= count:
                break
            track[target] = samples[index]
            target += 1
    return track


def _variants(previous: float, value: float, volume: float) -> set[float]:
    return {
        previous * 1.0 + value * volume,
        math.fma(value, volume, previous * 1.0),
        math.fma(previous, 1.0, value * volume),
    }


def _single(results: set[float]) -> float:
    if len(results) != 1:
        raise ValueError("Fixture sample is ambiguous under floating-point contraction")
    return results.pop()


def _combine(codec: str, previous: float, value: float, volume: float) -> float:
    if codec == "pcm_f32":
        return _single({_f32(item) for item in _variants(previous, value, volume)})
    if codec == "pcm_u8":
        results = {int(item + 128) for item in _variants(previous - 128, value - 128, volume)}
    else:
        results = {int(item) for item in _variants(previous, value, volume)}
    low, high = RANGES[codec]
    return float(min(max(_single(set(results)), low), high))


@dataclass(frozen=True)
class MixFormat:
    rate: int
    codec: str
    channels: int
    fps: float


@dataclass(frozen=True)
class Mix:
    rate: int
    codec: str
    channels: int
    frames: tuple[Frame, ...]
    included: tuple[int, ...]
    excluded: tuple[tuple[int, str], ...]

    def pcm(self) -> bytes:
        return pcm(Source(self.rate, self.codec, self.frames))

    def sha256(self) -> str:
        return hashlib.sha256(self.pcm()).hexdigest()

    def wav(self) -> bytes:
        """Return the bytes the native WAV writer stores, RIFF size four bytes short."""
        data = self.pcm()
        width = WIDTHS[self.codec]
        tag = 3 if self.codec == "pcm_f32" else 1
        fmt = struct.pack(
            "<HHIIHH",
            tag,
            self.channels,
            self.rate,
            self.rate * width * self.channels,
            width * self.channels,
            width * 8,
        )
        header = b"RIFF" + struct.pack("<I", 32 + len(data)) + b"WAVE"
        return (
            header
            + b"fmt "
            + struct.pack("<I", 16)
            + fmt
            + b"data"
            + struct.pack("<I", len(data))
            + data
        )

    def peak(self) -> float:
        full = 1.0 if self.codec == "pcm_f32" else 1 << (WIDTHS[self.codec] * 8 - 1)
        return max(abs(value) / full for frame in self.frames for value in frame)

    def full_scale_count(self) -> int:
        if self.codec == "pcm_f32":
            return sum(abs(value) >= 1 for frame in self.frames for value in frame)
        low, high = RANGES[self.codec]
        return sum(value in (low, high) for frame in self.frames for value in frame)


def _plan(columns: Sequence[Column]) -> tuple[list[int], list[int], list[tuple[int, str]]]:
    native: list[int] = []
    included: list[int] = []
    excluded: list[tuple[int, str]] = []
    for index, column in enumerate(columns):
        reason = ""
        if column.natively_empty():
            reason = "empty"
        elif not column.audible:
            reason = "muted"
        elif native and column.volume_permille == 0:
            reason = "zero_volume"
        if reason in ("", "zero_volume"):
            native.append(index)
        if reason:
            excluded.append((index, reason))
        else:
            included.append(index)
    return native, included, excluded


def _promote(codec: str) -> Callable[[float], float]:
    if codec == "pcm_u8":
        return lambda value: (value - 128) * 256
    if codec == "pcm_s8":
        return lambda value: value * 256
    return lambda value: value


def offline_mix(columns: Sequence[Column], start: int, end: int, fps: float) -> Mix:
    """Model TXshSoundColumn::mixingTogetherOffline over frames [start, end]."""
    native, included, excluded = _plan(columns)
    if not native:
        raise ValueError("No audible column")
    first = min(columns[native[0]].clips, key=lambda clip: clip.timeline).source
    mix = MixFormat(first.rate, first.codec, first.channels, fps)
    count = mix_sample_count(start, end + 1, fps, mix.rate)
    initial = 127.0 if mix.codec == "pcm_u8" else 0.0
    result = [(initial,) * mix.channels] * count
    for index in native:
        if index in dict(excluded):
            continue
        volume = columns[index].volume_permille / 1000
        track = _column_track(columns[index], mix, start, end + 1, count)
        track = apply_gain(track, columns[index].gain, mix.codec, start, mix.rate, fps)
        result = [
            tuple(_combine(mix.codec, a, b, volume) for a, b in zip(old, new, strict=True))
            for old, new in zip(result, track, strict=True)
        ]
    promote = _promote(mix.codec)
    codec = "pcm_s16" if WIDTHS[mix.codec] == 1 else mix.codec
    frames = tuple(tuple(promote(value) for value in frame) for frame in result)
    return Mix(mix.rate, codec, mix.channels, frames, tuple(included), tuple(excluded))


FULL_SCALE = {"pcm_u8": 128, "pcm_s8": 128, "pcm_s16": 32768, "pcm_s24": 8388608}


def _permille(codec: str, value: float) -> int:
    """Round value / full scale * 1000 half away from zero, exactly."""
    if codec == "pcm_f32":
        scaled = value * 1000
        rounded = math.floor(abs(scaled) + 0.5)
    else:
        integer = int(value) - 128 if codec == "pcm_u8" else int(value)
        scale = FULL_SCALE[codec]
        rounded = (abs(integer) * 1000 + scale // 2) // scale
        scaled = integer
    return -rounded if scaled < 0 else rounded


def waveform(frames: Sequence[Frame], codec: str, buckets: int) -> list[dict[str, list[int]]]:
    """Per-bucket, per-channel minimum and maximum in full-scale per-mille.

    Bucket b holds samples [b * N // B, (b + 1) * N // B); B is at most N.
    """
    count = min(buckets, len(frames))
    result = []
    for bucket in range(count):
        part = frames[bucket * len(frames) // count : (bucket + 1) * len(frames) // count]
        channels = range(len(part[0]))
        result.append(
            {
                "max_permille": [_permille(codec, max(f[c] for f in part)) for c in channels],
                "min_permille": [_permille(codec, min(f[c] for f in part)) for c in channels],
            }
        )
    return result
