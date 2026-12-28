"""VE.Bus subset shared by the standalone bench and the Venus guest."""
import os
import struct
import termios

END = 0xff
ESCAPE = 0xfa
SYNC_SECONDS = 0.020


def checksum(frame):
    return (1 - sum(frame[2:])) & 0xff


def sync_frame(counter):
    frame = bytes((0x83, 0x83, 0xfd, counter & 0x7f, 0x55, 0x51, 0x18, 0x02))
    return frame + bytes((checksum(frame), END))


def encode(raw):
    frame = bytearray(raw[:4])
    for byte in raw[4:]:
        frame.extend((ESCAPE, byte - 0x80) if byte >= ESCAPE else (byte,))
    if checksum(frame) >= 0xfb:
        frame.append(ESCAPE)
    frame.extend((checksum(frame), END))
    return frame


def parse(frame):
    if (len(frame) < 9 or frame[2] != 0xfe or frame[-1] != END
            or checksum(frame[:-2]) != frame[-2]):
        return None
    data = bytearray(frame[:4])
    i = 4
    while i < len(frame) - 2:
        byte = frame[i]
        i += 1
        if byte == ESCAPE:
            if i == len(frame) - 2:
                break  # Checksum adjustment marker.
            byte = frame[i] + 0x80
            i += 1
            if not ESCAPE <= byte <= END:
                return None
        data.append(byte)
    return bytes(data)


class Peer:
    def __init__(self, module, log_settings=False):
        self.module = module
        self.log_settings = log_settings
        self.rx = bytearray()
        self.requests = 0
        self.settings = 0
        self.responses = 0

    def feed(self, chunk):
        self.rx.extend(chunk)
        reply = bytearray()
        while END in self.rx:
            end = self.rx.index(END) + 1
            raw = parse(self.rx[:end])
            del self.rx[:end]
            if not raw or len(raw) < 7 or raw[4:6] != b"\x00\xe6":
                continue
            command = raw[6]
            if command == 0x37 and len(raw) == 11 and raw[7] == 3:
                setting = raw[8]
                if setting not in (2, 4, 6):
                    continue
                value = int.from_bytes(raw[9:11], "little")
                self.module.vebus_setting(setting, value)
                self.module.last_request = self.module.elapsed
                self.settings += 1
                if self.log_settings:
                    print(f"SETTING {setting} VALUE {value}", flush=True)
            elif command == 0x30 and len(raw) > 7:
                self.module.last_request = self.module.elapsed
                values = self.module.values()
                payload = b"".join(struct.pack("<H", values.get(i, 0) & 0xffff) for i in raw[7:])
                reply.extend(encode(raw[:4] + b"\x00\xe6\x85" + payload))
                self.requests += 1
                self.responses += 1
        if len(self.rx) > 256:
            self.rx.clear()
        return reply


class SerialLink:
    def __init__(self, device, peer):
        self.fd = os.open(device, os.O_RDWR | os.O_NOCTTY | os.O_NONBLOCK)
        try:
            config = termios.tcgetattr(self.fd)
            config[0] = config[1] = config[3] = 0
            config[2] &= ~(termios.CSIZE | termios.PARENB | termios.CSTOPB)
            config[2] |= termios.CS8 | termios.CLOCAL | termios.CREAD
            config[4] = config[5] = termios.B9600
            config[6][termios.VMIN] = 0
            config[6][termios.VTIME] = 0
            termios.tcsetattr(self.fd, termios.TCSANOW, config)
        except BaseException:
            os.close(self.fd)
            raise
        self.peer = peer
        self.tx = bytearray()
        self.counter = 0

    def poll(self):
        for _ in range(8):
            try:
                data = os.read(self.fd, 256)
            except BlockingIOError:
                break
            if not data:
                break
            self.tx.extend(self.peer.feed(data))
        if not self.tx:
            self.tx.extend(sync_frame(self.counter))
            self.counter = (self.counter + 1) & 0x7f
        if len(self.tx) > 4096:
            raise OSError("VE.Bus transmit backlog exceeded 4096 bytes")
        try:
            count = os.write(self.fd, self.tx)
        except BlockingIOError:
            return
        del self.tx[:count]

    def close(self):
        os.close(self.fd)
