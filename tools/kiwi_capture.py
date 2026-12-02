#!/usr/bin/env python3
"""
kiwi_capture.py - live mirror + clean recording of the Kiwi tamagotchi screen.

The ESP32 streams its 128x128 RGB565 framebuffer over USB serial.
This script shows it in a window (scaled up, nearest-neighbour = crisp pixels)
and can record a constant-30fps video and PNG screenshots for editing.

Install:
    pip3 install pyserial numpy opencv-python
    brew install ffmpeg          # optional: enables ProRes recording for Resolve

Run (close `pio device monitor` first, the port can only be open once):
    python3 kiwi_capture.py                      # auto-finds /dev/cu.usbmodem*
    python3 kiwi_capture.py --port /dev/cu.usbmodem1101 --scale 8

Keys in the window:
    r = start/stop recording      s = save screenshot PNG      q / Esc = quit

Protocol v2 (device -> Mac), little-endian:
    b"KIWIFRM2" | uint16 width | uint16 height | uint8 format | uint32 payload_len |
    uint32 crc32(payload) | uint32 frame_id | payload
    format 0 = raw RGB565 (w*h*2 bytes)
    format 1 = RLE: repeated [uint8 count (1-255)][uint16 RGB565 color]
    crc32 = standard CRC-32 (same as Python zlib.crc32; "123456789" -> 0xCBF43926)
Frames that fail the checksum are dropped, never printed. Readable log lines from the
device are printed to this terminal; binary junk is discarded.
Mac -> device: b"v" = start streaming, b"x" = stop streaming.
"""
import argparse, glob, os, shutil, struct, subprocess, sys, time, zlib
from datetime import datetime

import numpy as np

MAGIC = b"KIWIFRM2"
HEADER = struct.Struct("<HHBIII")    # width, height, format, payload_len, crc32, frame_id
RLE_DTYPE = np.dtype([("n", "u1"), ("c", "<u2")])
FPS = 30


def decode_pixels(fmt, payload, w, h):
    """Returns a (h, w) uint16 RGB565 array, or None if the payload doesn't add up."""
    if fmt == 0:
        if len(payload) != w * h * 2:
            return None
        return np.frombuffer(payload, dtype="<u2").reshape(h, w)
    if fmt == 1:
        if len(payload) % 3:
            return None
        runs = np.frombuffer(payload, dtype=RLE_DTYPE)
        if runs.size == 0 or (runs["n"] == 0).any():
            return None
        px = np.repeat(runs["c"], runs["n"].astype(np.int64))
        if px.size != w * h:
            return None
        return px.reshape(h, w)
    return None


def rgb565_to_bgr(px):
    r = ((px >> 11) & 0x1F).astype(np.uint16)
    g = ((px >> 5) & 0x3F).astype(np.uint16)
    b = (px & 0x1F).astype(np.uint16)
    # expand to 8-bit with bit replication (exact 0..255 range)
    r8 = ((r << 3) | (r >> 2)).astype(np.uint8)
    g8 = ((g << 2) | (g >> 4)).astype(np.uint8)
    b8 = ((b << 3) | (b >> 2)).astype(np.uint8)
    return np.dstack([b8, g8, r8])


class FrameParser:
    """Pulls checksummed frames out of the byte stream.
    feed() returns (frames, text) where frames = [(w, h, px565)] and text = readable log bytes."""

    MAX_W = MAX_H = 512

    def __init__(self):
        self.buf = bytearray()
        self.bad = 0                                   # frames dropped (checksum/length)

    def feed(self, data):
        self.buf += data
        frames, text = [], bytearray()
        while True:
            i = self.buf.find(MAGIC)
            if i < 0:
                keep = len(MAGIC) - 1                  # magic may be split across reads
                if len(self.buf) > keep:
                    text += self.buf[:-keep]
                    del self.buf[:-keep]
                break
            if i > 0:
                text += self.buf[:i]
                del self.buf[:i]
            need = len(MAGIC) + HEADER.size
            if len(self.buf) < need:
                break
            w, h, fmt, n, crc, _fid = HEADER.unpack_from(self.buf, len(MAGIC))
            sane = (0 < w <= self.MAX_W and 0 < h <= self.MAX_H and fmt in (0, 1)
                    and 0 < n <= w * h * 3)
            if not sane:
                del self.buf[:len(MAGIC)]              # bogus header: resync on next magic
                self.bad += 1
                continue
            if len(self.buf) < need + n:
                break                                  # wait for the rest of the frame
            payload = bytes(self.buf[need:need + n])
            if (zlib.crc32(payload) & 0xFFFFFFFF) != crc:
                del self.buf[:len(MAGIC)]              # corrupted: drop, resync
                self.bad += 1
                continue
            del self.buf[:need + n]
            px = decode_pixels(fmt, payload, w, h)
            if px is None:
                self.bad += 1
                continue
            frames.append((w, h, px))
        return frames, clean_text(text)


def clean_text(raw):
    """Keep readable log text, throw away binary junk so the terminal never floods."""
    if not raw:
        return b""
    printable = sum(1 for b in raw if 32 <= b < 127 or b in (9, 10, 13))
    if printable < 0.9 * len(raw):
        return b""
    return bytes(b for b in raw if 32 <= b < 127 or b in (9, 10, 13))


class Recorder:
    """Constant-FPS recorder. ProRes 422 HQ via ffmpeg if available, else lossless PNG-in-AVI."""

    def __init__(self, size, outdir):
        stamp = datetime.now().strftime("%Y%m%d_%H%M%S")
        self.proc = None
        self.writer = None
        w, h = size
        if shutil.which("ffmpeg"):
            self.path = os.path.join(outdir, f"kiwi_{stamp}.mov")
            self.proc = subprocess.Popen(
                ["ffmpeg", "-loglevel", "error", "-y",
                 "-f", "rawvideo", "-pix_fmt", "bgr24", "-s", f"{w}x{h}", "-r", str(FPS),
                 "-i", "-", "-c:v", "prores_ks", "-profile:v", "3",
                 "-pix_fmt", "yuv422p10le", self.path],
                stdin=subprocess.PIPE)
        else:
            import cv2
            self.path = os.path.join(outdir, f"kiwi_{stamp}.avi")
            self.writer = cv2.VideoWriter(self.path, cv2.VideoWriter_fourcc(*"png "), FPS, (w, h))
        print(f"[rec] recording -> {self.path}")

    def write(self, frame):
        if self.proc:
            self.proc.stdin.write(frame.tobytes())
        else:
            self.writer.write(frame)

    def close(self):
        if self.proc:
            self.proc.stdin.close()
            self.proc.wait()
        else:
            self.writer.release()
        print(f"[rec] saved {self.path}")


def find_port():
    ports = sorted(glob.glob("/dev/cu.usbmodem*") + glob.glob("/dev/ttyACM*"))
    if not ports:
        sys.exit("No board found. Plug it in, close `pio device monitor`, or pass --port.")
    return ports[0]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--port")
    ap.add_argument("--scale", type=int, default=8, help="upscale factor (8 -> 1024x1024)")
    ap.add_argument("--out", default="kiwi_captures")
    a = ap.parse_args()

    import serial, cv2
    os.makedirs(a.out, exist_ok=True)
    port = a.port or find_port()
    ser = serial.Serial(port, 115200, timeout=0)
    time.sleep(0.3)
    ser.write(b"v")                                    # ask the device to start streaming
    print(f"[kiwi] streaming from {port}. r = record, s = screenshot, q = quit")

    parser = FrameParser()
    latest, rec, frames_in, last_fps_t = None, None, 0, time.time()
    next_tick = time.time()
    cv2.namedWindow("Kiwi", cv2.WINDOW_AUTOSIZE)
    try:
        while True:
            data = ser.read(65536)
            if data:
                frames, text = parser.feed(data)
                if text:
                    sys.stdout.write(text.decode("utf-8", "replace"))
                    sys.stdout.flush()
                for w, h, px in frames:
                    img = rgb565_to_bgr(px)
                    latest = cv2.resize(img, (w * a.scale, h * a.scale), interpolation=cv2.INTER_NEAREST)
                    frames_in += 1

            now = time.time()
            if now >= next_tick:                       # fixed 30 fps clock: repeat the latest frame
                next_tick += 1.0 / FPS
                if next_tick < now:                    # fell behind, don't spiral
                    next_tick = now + 1.0 / FPS
                if latest is not None:
                    cv2.imshow("Kiwi", latest)
                    if rec:
                        rec.write(latest)
            if now - last_fps_t >= 2:
                cv2.setWindowTitle("Kiwi", f"Kiwi  |  received {frames_in / (now - last_fps_t):.1f} fps"
                                   f"  |  dropped {parser.bad}" + ("  |  REC" if rec else ""))
                frames_in, last_fps_t = 0, now

            key = cv2.waitKey(1) & 0xFF
            if key in (ord("q"), 27):
                break
            if key == ord("r"):
                if rec:
                    rec.close(); rec = None
                elif latest is not None:
                    rec = Recorder((latest.shape[1], latest.shape[0]), a.out)
            if key == ord("s") and latest is not None:
                p = os.path.join(a.out, f"kiwi_{datetime.now():%Y%m%d_%H%M%S_%f}.png")
                cv2.imwrite(p, latest)
                print(f"[shot] {p}")
    finally:
        try:
            ser.write(b"x")                            # stop streaming
        except Exception:
            pass
        if rec:
            rec.close()
        ser.close()
        cv2.destroyAllWindows()


if __name__ == "__main__":
    main()
