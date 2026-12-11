#!/usr/bin/env python3
"""Frame Tap U - puente para PC: Switch Frame Tap -> PC -> Wii U GamePad (pantalla Stream).

    python puente.py IP_DE_LA_SWITCH [--gamepad IP_DEL_GAMEPAD]

Necesita ffmpeg en el PATH y la libreria wupstream (wupstream.dll / libwupstream.so) junto a este archivo.
SPDX-License-Identifier: GPL-3.0-or-later
"""
import argparse
import collections
import ctypes as C
import os
import shutil
import socket
import struct
import subprocess
import sys
import threading
import time

PORT = 9950
W, H = 854, 480
FRAME_BYTES = W * H * 4
HEADER = struct.Struct("<4sHHIIIIII")          # magia, version, flags, ancho, alto, edad, largo, -, secuencia
F_VIDEO, F_KEY, F_AUDIO, F_STATUS, F_INPUT = 2, 4, 8, 16, 128
MAX_PAYLOAD = 16 * 1024 * 1024
MAX_QUEUE = 30                                 # cuadros esperando al decodificador

BGRA = 1
# botones de wupstream -> bits HidNpadButton de la Switch (18 = HOME, con el boton TV)
BUTTONS = ((0x8000, 0), (0x4000, 1), (0x2000, 2), (0x1000, 3), (0x10000, 4), (0x20000, 5),
           (0x0020, 6), (0x0010, 7), (0x0080, 8), (0x0040, 9), (0x0008, 10), (0x0004, 11),
           (0x0800, 12), (0x0200, 13), (0x0400, 14), (0x0100, 15), (0x40000, 18))
STICK_MAX = 1100


class Input(C.Structure):                      # wupstream_input_t
    _fields_ = [("buttons", C.c_uint32), ("lx", C.c_int), ("ly", C.c_int), ("rx", C.c_int), ("ry", C.c_int),
                ("touched", C.c_int), ("tx", C.c_int), ("ty", C.c_int), ("accel", C.c_int * 3),
                ("gyro", C.c_int * 3), ("volume", C.c_int), ("backlight", C.c_int), ("battery", C.c_int),
                ("charging", C.c_int), ("plugged", C.c_int), ("report", C.c_uint8 * 128)]


def load_library():
    here = os.path.dirname(os.path.abspath(__file__))
    name = "wupstream.dll" if os.name == "nt" else "libwupstream.so"
    path = os.environ.get("WUPSTREAM_LIB") or os.path.join(here, name)
    if not os.path.isfile(path):
        sys.exit("Falta %s. Descarga el paquete del puente desde GitHub Actions (ver LEEME.md)." % name)
    lib = C.CDLL(path)
    lib.wupstream_open.restype = C.c_void_p
    lib.wupstream_open.argtypes = [C.c_char_p, C.c_int, C.c_char_p]
    lib.wupstream_frame.argtypes = [C.c_void_p, C.c_char_p, C.c_int, C.c_int]
    lib.wupstream_audio.argtypes = [C.c_void_p, C.c_char_p, C.c_int]
    lib.wupstream_input.argtypes = [C.c_void_p, C.POINTER(Input)]
    lib.wupstream_close.argtypes = [C.c_void_p]
    lib.wupstream_close.restype = None
    return lib


def stick(v):
    dead = STICK_MAX // 10
    a = abs(v)
    if a < dead:
        return 0
    a = min(32767, (a - dead) * 32767 // (STICK_MAX - dead))
    return a if v > 0 else -a


def pad_message(buttons, lx, ly, rx, ry):
    out = 0
    for mask, bit in BUTTONS:
        if buttons & mask:
            out |= 1 << bit
    return struct.pack("<4sIQiiii", b"SFTI", 1, out, stick(lx), stick(ly), stick(rx), stick(ry))


class Bridge:
    def __init__(self, switch, lib, pad):
        self.sock, self.lib, self.pad = switch, lib, pad
        self.stop = threading.Event()
        self.why = ""
        self.send_lock = threading.Lock()
        self.video = collections.deque()
        self.video_ready = threading.Condition()
        self.need_key = True
        self.picture = bytes(FRAME_BYTES)      # negro hasta que llegue la imagen
        self.input_seen = 0.0
        self.ffmpeg = subprocess.Popen(
            ["ffmpeg", "-hide_banner", "-loglevel", "error",
             "-fflags", "nobuffer", "-flags", "low_delay", "-probesize", "32", "-analyzeduration", "0",
             "-threads", "1", "-f", "h264", "-i", "pipe:0",
             "-vf", "scale=%d:%d:flags=bilinear:in_color_matrix=bt709" % (W, H),
             "-fps_mode", "passthrough", "-pix_fmt", "bgra", "-f", "rawvideo", "-flush_packets", "1", "pipe:1"],
            stdin=subprocess.PIPE, stdout=subprocess.PIPE)

    def end(self, why):
        if not self.stop.is_set():
            self.why = why
            self.stop.set()
        with self.video_ready:
            self.video_ready.notify_all()

    def send(self, data):
        with self.send_lock:
            self.sock.sendall(data)

    def read_exact(self, n):
        buf = bytearray()
        while len(buf) < n:
            d = self.sock.recv(n - len(buf))
            if not d:
                raise ConnectionError("la Switch cerro la conexion")
            buf += d
        return bytes(buf)

    def receive(self):                         # Switch -> audio al GamePad, video a la cola
        self.send(b"SFTK")
        last_ask = time.monotonic()
        while not self.stop.is_set():
            magic, version, flags, width, height, _, length, _, _ = HEADER.unpack(self.read_exact(HEADER.size))
            if magic != b"SFTR" or version != 2 or length > MAX_PAYLOAD:
                raise ConnectionError("datos no validos de la Switch")
            if flags & F_INPUT:
                self.input_seen = time.monotonic()
            data = self.read_exact(length)
            if flags & F_STATUS or not data:
                continue
            if flags & F_AUDIO:
                if width == 48000 and height == 2:
                    self.lib.wupstream_audio(self.pad, data[:length // 4 * 4], length // 4)
            elif flags & F_VIDEO:
                with self.video_ready:
                    if len(self.video) >= MAX_QUEUE:      # el PC no da abasto: saltar hasta otro cuadro clave
                        self.video.clear()
                        self.need_key = True
                    if flags & F_KEY:
                        self.need_key = False
                    if not self.need_key:
                        self.video.append(data)
                        self.video_ready.notify()
                if self.need_key and time.monotonic() - last_ask > 0.5:
                    self.send(b"SFTK")
                    last_ask = time.monotonic()

    def feed_decoder(self):
        while not self.stop.is_set():
            with self.video_ready:
                while not self.video and not self.stop.is_set():
                    self.video_ready.wait(0.2)
                if self.stop.is_set():
                    return
                data = self.video.popleft()
            self.ffmpeg.stdin.write(data)
            self.ffmpeg.stdin.flush()

    def read_decoder(self):                    # solo se guarda la imagen mas nueva
        while not self.stop.is_set():
            frame = self.ffmpeg.stdout.read(FRAME_BYTES)
            if len(frame) < FRAME_BYTES:
                raise ConnectionError("ffmpeg se detuvo")
            self.picture = frame

    def controls(self):
        state, last, sent = Input(), b"", 0.0
        while not self.stop.is_set():
            if self.lib.wupstream_input(self.pad, C.byref(state)):
                self.end("el GamePad se desconecto")
                return
            now = time.monotonic()
            if now - self.input_seen < 3:
                msg = pad_message(state.buttons, state.lx, state.ly, state.rx, state.ry)
                if msg != last or now - sent >= 0.1:
                    self.send(msg)
                    last, sent = msg, now
            time.sleep(0.008)

    def guard(self, fn):
        try:
            fn()
        except (OSError, ValueError) as e:
            self.end(str(e) or "error de conexion")

    def run(self):
        threads = [threading.Thread(target=self.guard, args=(f,), daemon=True)
                   for f in (self.receive, self.feed_decoder, self.read_decoder, self.controls)]
        for t in threads:
            t.start()
        try:
            while not self.stop.is_set():      # wupstream_frame marca el ritmo del GamePad (59,94 Hz)
                if self.lib.wupstream_frame(self.pad, self.picture, W * 4, BGRA):
                    self.end("el GamePad se desconecto")
        except KeyboardInterrupt:
            self.end("detenido")
        finally:
            self.end("detenido")
            try:
                self.sock.shutdown(socket.SHUT_RDWR)
            except OSError:
                pass
            self.ffmpeg.kill()
            self.ffmpeg.wait()
            for t in threads:
                t.join(2)
        return self.why


def main():
    ap = argparse.ArgumentParser(description="Puente Switch Frame Tap -> Wii U GamePad")
    ap.add_argument("switch", help="IP de la Switch")
    ap.add_argument("--gamepad", help="IP del GamePad (si no se encuentra solo)")
    args = ap.parse_args()

    if not shutil.which("ffmpeg"):
        sys.exit("No se encontro ffmpeg. Instalalo y vuelve a abrir la terminal.")
    lib = load_library()

    print("Buscando el GamePad (abre Stream con el boton - en el Homebrew Menu)...")
    pad = lib.wupstream_open(args.gamepad.encode() if args.gamepad else None, 30000, b"Frame Tap U")
    if not pad:
        sys.exit("No respondio ningun GamePad.")
    try:
        try:
            sock = socket.create_connection((args.switch, PORT), timeout=5)
        except OSError as e:
            sys.exit("No se pudo conectar a la Switch (%s). Revisa Connection: Network y cierra otros visores." % e)
        sock.settimeout(6)
        sock.setsockopt(socket.IPPROTO_TCP, socket.TCP_NODELAY, 1)
        print("Conectado. Para salir: HOME en el GamePad > Disconnect, o Ctrl+C aqui.")
        with sock:
            print("Fin:", Bridge(sock, lib, pad).run())
    finally:
        lib.wupstream_close(pad)


if __name__ == "__main__":
    main()
