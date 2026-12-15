"""Decode synthetic Sunshine packets and check color, timing and random access."""

import csv
import sys
from io import BytesIO
from pathlib import Path

import av
import numpy as np


def expected_bars():
    """Convert scRGB bars to full-range 10-bit YCbCr using BT.2020 and PQ."""
    colors = np.array([[t, t, t] for t in (0, 10, 80, 320, 1000)] +
                      [[80, 0, 0], [0, 80, 0], [0, 0, 80]])
    matrix = np.array([[.627402, .329292, .043306], [.069095, .919544, .011360],
                       [.016394, .088028, .895578]])
    z = (colors @ matrix.T / 10000) ** (2610 / 16384)
    pq = ((3424 / 4096 + 2413 * z / 128) / (1 + 2392 * z / 128)) ** (2523 / 32)
    y = pq @ np.array([.2627, .678, .0593])
    cb = (pq[:, 2] - y) / (2 * (1 - .0593))
    cr = (pq[:, 0] - y) / (2 * (1 - .2627))
    return np.rint([1023 * y, 512 + 1023 * cb, 512 + 1023 * cr])


def verify_hdr(filename, width, height):
    codec = 'hevc' if filename.suffix == '.hevc' else 'obu'
    target = expected_bars()
    keys, chunks = [], []
    error = 0
    count = 0
    with av.open(str(filename), format=codec) as source:
        for packet in source.demux(video=0):
            if packet.size:
                chunks.append(bytes(packet))
            for frame in packet.decode():
                count += 1
                assert not frame.is_corrupt and (frame.width, frame.height) == (width, height)
                assert (frame.format.name, frame.color_range, frame.color_primaries,
                        frame.color_trc, frame.colorspace) == ('yuv420p10le', 2, 9, 16, 9)
                if frame.key_frame:
                    keys.append(count)
                samples = []
                for p in frame.planes:
                    pixels = np.frombuffer(p, dtype='<u2').reshape(p.height, -1)[:, :p.width]
                    x = np.int32(np.arange(1, 16, 2) * p.width / 16)
                    samples.append(np.median(pixels[p.height // 2 - 8:p.height // 2 + 8, x], axis=0))
                error = max(error, np.abs(np.array(samples) - target).max())
        assert source.streams.video[0].profile == ('Main 10' if codec == 'hevc' else 'Main')
    assert count == len(chunks) == 120 and keys[:2] == [1, 5] and error <= 12, (count, keys, error)
    for key in keys:
        with av.open(BytesIO(chunks[key - 1]), format=codec) as stream:
            f = next(stream.decode(video=0))
            assert f.key_frame and not f.is_corrupt and f.format.name == 'yuv420p10le'
            assert (f.width, f.height) == (width, height)
            assert (f.color_primaries, f.color_trc, f.colorspace) == (9, 16, 9)
    print(f'PASS {filename.name} {width}x{height} 10-bit PQ, {count} frames, keys {keys}, max error {error}')


def verify_sdr(folder):
    with (folder / 'probe-av1-8.csv').open(encoding='utf8') as f:
        rows = list(csv.DictReader(f))
    assert [int(r['pts']) for r in rows] == list(range(1, 121))
    lag = [int(r['submitted']) - int(r['pts']) for r in rows]
    assert lag[0] == 0 and min(lag) >= 0 and max(lag) <= 1
    with av.open(str(folder / 'probe-av1-8.obu'), format='obu') as stream:
        count = 0
        for f in stream.decode(video=0):
            count += 1
            assert f.format.name == 'yuv420p' and not f.is_corrupt
            if count in (1, 5):
                assert f.key_frame
        assert count == 120
    print(f'PASS AV1 8-bit, {count} frames, max lag {max(lag)}')


if __name__ == '__main__':
    if not __debug__:
        raise RuntimeError('Python assertions must be enabled')
    root = Path(sys.argv[1])
    verify_sdr(root)
    for extension in ('obu', 'hevc'):
        verify_hdr(root / f'probe-main10.{extension}', int(sys.argv[2]), int(sys.argv[3]))
