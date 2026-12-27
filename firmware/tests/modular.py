"""Exercise the modular runtime and its wire protocol on Zephyr native_sim."""
import os
from pathlib import Path
import re
import select
import signal
import struct
import subprocess
import sys
import tempfile
import time
import tty
from contextlib import contextmanager

APP = Path(__file__).resolve().parents[1]
EXE = Path(sys.argv[1]).resolve()
PROMPT = b"vcb> "


class Console:
    def __init__(self, process):
        self.process = process
        self.pending = b""

    def receive(self, marker=PROMPT):
        stop = time.monotonic() + 10
        while marker not in self.pending:
            if not select.select([self.process.stdout], [], [], max(0, stop-time.monotonic()))[0]:
                raise RuntimeError(f"No shell prompt in {self.pending!r}")
            chunk = os.read(self.process.stdout.fileno(), 8192)
            if not chunk:
                raise RuntimeError(self.pending.decode(errors="replace"))
            self.pending += chunk
        text, self.pending = self.pending.split(marker, 1)
        return text.decode(errors="replace")

    def keys(self, keys):
        self.process.stdin.write(keys)
        self.process.stdin.flush()

    def send(self, command, expected=None):
        self.keys((command + "\n").encode())
        result = self.receive()
        if expected is not None:
            assert expected in result, (command, expected, result)
        else:
            assert "".join(result.splitlines()).strip() == command, (command, result)
        return result


@contextmanager
def boot(config):
    proc = subprocess.Popen([str(EXE), "-rt", "-uart_stdinout"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                            stderr=subprocess.STDOUT, env={**os.environ, "VCB_CONFIG": str(config)})
    console = Console(proc)
    try:
        boot_log = console.receive()
        yield console, boot_log
    finally:
        if proc.poll() is None:
            proc.send_signal(signal.SIGINT)
            try:
                proc.wait(timeout=3)
            except subprocess.TimeoutExpired:
                proc.kill()
                proc.wait()


def crc(data):
    value = 0xFFFF
    for byte in data:
        value ^= byte
        for _ in range(8):
            value = (value >> 1) ^ (0xA001 if value & 1 else 0)
    return struct.pack("<H", value)


def rtu(fd, body):
    os.write(fd, body + crc(body))
    response = bytearray()
    stop = time.monotonic() + 4
    while time.monotonic() < stop:
        if select.select([fd], [], [], max(0, stop-time.monotonic()))[0]:
            response.extend(os.read(fd, 256))
            if len(response) >= 3:
                function = response[1]
                length = 5 if function & 128 else 5+response[2] if function in (3, 4) else 8
                if len(response) >= length:
                    break
    assert len(response) >= 5 and response[-2:] == crc(response[:-2]), response
    return bytes(response[:-2])


def ve_command(fd, command, address, payload=b""):
    body = struct.pack("<HB", address, 0) + payload
    checksum = (0x55 - command - sum(body)) & 0xFF
    request = f":{command:X}{body.hex().upper()}{checksum:02X}\n".encode()
    os.write(fd, request)
    received = bytearray()
    prefix = f":{command:X}{struct.pack('<H', address).hex().upper()}".encode()
    deadline = time.monotonic() + 4
    while time.monotonic() < deadline:
        for line in received.splitlines():
            if (command == 7 and line == request.strip()) or not line.startswith(prefix) or len(line) < 11:
                continue
            try:
                flags = int(line[6:8], 16)
                data = bytes.fromhex(line[8:-2].decode())
                check = int(line[-2:], 16)
            except ValueError:
                continue
            if (command + sum(struct.pack("<HB", address, flags)) + sum(data) + check) & 0xFF != 0x55:
                continue
            assert flags == 0, (request, line)
            return data
        if not select.select([fd], [], [], max(0, deadline - time.monotonic()))[0]:
            break
        received += os.read(fd, 4096)
    raise AssertionError((request, received))


def ve_write(fd, address, payload):
    return ve_command(fd, 8, address, payload)


def ve_read(fd, address, width):
    data = ve_command(fd, 7, address)
    assert len(data) == width, (address, data)
    return int.from_bytes(data, "little")


def ve_frame(fd, voltage, current):
    received = bytearray()
    deadline = time.monotonic() + 5
    while time.monotonic() < deadline:
        for part in received.split(b"\r\nPID\t")[1:]:
            marker = b"\r\nChecksum\t"
            end = part.find(marker)
            if end < 0 or len(part) < end + len(marker) + 1:
                continue
            frame = b"\r\nPID\t" + part[:end + len(marker) + 1]
            if sum(frame) & 0xFF:
                continue
            if f"\r\nV\t{voltage}\r\n".encode() in frame and f"\r\nI\t{current}\r\n".encode() in frame:
                return bytes(frame)
        if not select.select([fd], [], [], max(0, deadline - time.monotonic()))[0]:
            break
        received += os.read(fd, 4096)
    raise AssertionError((voltage, current, received))


def configure(console, path):
    for line in path.read_text().splitlines():
        if line and not line.startswith("#"):
            console.send(line)
    console.send("config validate")
    console.send("sim start")


with tempfile.TemporaryDirectory() as tmp:
    startup = Path(tmp) / "startup.conf"
    with boot(startup) as (shell, banner):
        shell.send("object types", "charge_manager")
        shell.send("object types", "clamp")
        shell.send("show channels", "name=uart2")
        shell.send("channel count", "3")
        shell.send("channel info 1", "type=RS485")
        shell.send("channel set 1 baudrate 38400")
        shell.send("channel info 1", "baudrate=38400")
        shell.send("channel set 1 baudrate 19200")
        shell.send("channel claim 0 test")
        shell.send("channel info 0", "owner=test")
        shell.send("channel claim 0 other", "Channel already claimed")
        shell.send("channel free 0")
        shell.send("modbus server add missing 99", "Invalid server or channel index")
        configure(shell, APP / "examples/modular-site.conf")
        shell.send("object set backup rise_i_ma 0")
        time.sleep(.2)
        shell.send("show channels", "name=uart2 type=RS485")
        shell.send("show info internal", "channel_index=1 slave_id=1")
        shell.send("object create blocked min", "Stop the simulation")
        shell.send("sim stop")
        shell.send("modbus expose backup.missing 2000", "No matching exposure path")
        shell.send("modbus server add duplicate 1")
        shell.send("config validate", "Channel already belongs to another Modbus server")
        shell.send("modbus server delete duplicate")
        shell.send("sim start")
        shell.send("sim stop")
        shell.send("object create incomplete min")
        shell.send("sim start", "Invalid mapping")
        shell.send("sim status", "STOPPED")
        shell.send("show info incomplete", "incomplete  min")
        shell.send("object delete incomplete")
        shell.send("sim start")
        order = shell.send("sim order", "Object")
        assert order.index("plc_enable") < order.index("backup/aux") < order.index("simulated_charger")
        shell.send("show links", "backup/aux.out.target_i_mA -> sim.in.current_request_mA")
        shell.send("link list backup/aux", "sim.in.current_request_mA")
        info = shell.send("show info backup", "OUT target_i_mA")
        assert "OUT target_i_mA" in info and "target_i_mA" in info
        assert "modbus=" not in info and "offset=" not in info
        shell.send("show info sim", "1000")
        shell.send("show info plc_enable", "3000")
        assert "Parameter" in info and "Modbus" in info
        time.sleep(.25)
        shell.send("modbus read input 1000 2", "1001 = 30000")
        shell.send("modbus read input 1002 2", "1003 = 52400")
        shell.send("modbus read input 1004 2", "1005 = 30000")
        shell.send("modbus read input 2000 2", "Modbus exception 2")

        # New stateless node with typed bindings, including a rejected bool-to-u32 edge.
        shell.send("sim stop")
        shell.send("object create cap min")
        shell.send("object create floor max")
        shell.send("object create bound clamp")
        shell.send("link connect plc_enable.out.value cap.in.a")
        shell.send("config validate", "Incompatible port type or record shape")
        shell.send("link disconnect cap.in.a")
        shell.send("link connect plc_current.out.value cap.in.a")
        shell.send("link connect plc_voltage.out.value cap.in.b")
        shell.send("link connect plc_current.out.value floor.in.a")
        shell.send("link connect plc_voltage.out.value floor.in.b")
        shell.send("object set bound min 30000")
        shell.send("object set bound max 56000")
        shell.send("link connect bound.out.value bound.in.value")
        shell.send("config validate")
        shell.send("link disconnect bound.in.value")
        shell.send("link connect plc_voltage.out.value bound.in.value")
        shell.send("sim start")
        time.sleep(.25)
        assert re.search(r"OUT value\s+uint32\s+30000", shell.send("show info cap", "OUT value"))
        assert re.search(r"OUT value\s+uint32\s+56000", shell.send("show info bound", "OUT value"))
        shell.send("object set bound max 40000")
        time.sleep(.2)
        assert re.search(r"OUT value\s+uint32\s+40000", shell.send("show info bound", "OUT value"))
        shell.send("object set bound max 56000")
        shell.send("sim stop")
        shell.send("object create broken clamp")
        shell.send("link connect plc_current.out.value broken.in.value")
        shell.send("object set broken min 56000")
        shell.send("object set broken max 30000")
        shell.send("sim start", "Invalid data")
        shell.send("sim status", "STOPPED")
        shell.send("show info broken", "broken  clamp")
        shell.send("link disconnect broken.in.value")
        shell.send("object delete broken")
        shell.send("sim start")
        assert re.search(r"OUT value\s+uint32\s+30000", shell.send("show info plc_current", "OUT value"))
        print("PASS typed instances, module init/step status and math")

        shell.send("link connect --help", "connect <output> <input>")
        shell.keys(b"link connect gx_current_limit.out.v\t\n")
        assert "gx_current_limit.out.value" in shell.receive()
        shell.keys(b"link connect gx_current_limit.out.value sim.in.current_s\t\n")
        assert "sim.in.current_setpoint_mA" in shell.receive()
        shell.keys(b"object set backup max_i\t30000\n")
        assert "object set backup max_i_mA 30000" in shell.receive()
        shell.keys(b"modbus server set internal slave_\t1\n")
        assert "modbus server set internal slave_id 1" in shell.receive()
        print("PASS extended positional completion")
        shell.send("sim stop")
        shell.send("sim start")
        shell.keys(b"show inf\tsi\t\n")
        assert "simulated_charger" in shell.receive()
        shell.keys(b"monitor sim.out.*\n")
        output = shell.receive(b"q / Ctrl+C exit")
        assert "I/O monitor" in output and "sim.out.current_mA" in output
        shell.keys(b"+")
        assert "500 ms" in shell.receive(b"q / Ctrl+C exit")
        shell.keys(b"q")
        assert "\x1b[?1049l" in shell.receive()
        shell.keys(b"monitor --interval 200 backup.*.target_i_mA\n")
        output = shell.receive(b"q / Ctrl+C exit")
        assert "I/O monitor" in output and "backup.out.target_i_mA" in output
        device = re.search(r"modbus_uart2 connected to pseudotty: (/dev/pts/\d+)", banner).group(1)
        fd = os.open(device, os.O_RDWR | os.O_NOCTTY)
        try:
            tty.setraw(fd)
            assert rtu(fd, struct.pack(">BBHH", 1, 4, 1004, 2)) == struct.pack(
                ">BBBHH", 1, 4, 4, 0, 30000)
        finally:
            os.close(fd)
        shell.keys(b"\x03")
        assert "\x1b[?1049l" in shell.receive()
        shell.keys(b"\x1b[A")
        shell.receive(b"monitor --interval 200 backup.*.target_i_mA")
        shell.keys(b"\x15sim status\n")
        assert "RUNNING" in shell.receive()
        print("PASS hierarchical help, TAB, prompt, history and interactive monitor")

        device = re.search(r"uart_1 connected to pseudotty: (/dev/pts/\d+)", banner).group(1)
        fd = os.open(device, os.O_RDWR | os.O_NOCTTY)
        try:
            tty.setraw(fd)
            time.sleep(.35)
            info = shell.send("show info sim", "OUT voltage_mV")
            assert re.search(r"OUT current_mA\s+int32\s+30000", info), info
            assert re.search(r"OUT voltage_mV\s+uint32\s+52400", info), info
            ve_frame(fd, 52400, 30000)

            # Current-only DVCC retains the local voltage limit.
            ve_write(fd, 0x200E, b"\x05")
            ve_write(fd, 0x2015, struct.pack("<H", 50))
            time.sleep(.35)
            info = shell.send("show info gx_current_limit", "OUT value")
            assert re.search(r"OUT value\s+uint32\s+5000", info), info
            info = shell.send("show info sim", "OUT voltage_mV")
            assert re.search(r"OUT current_mA\s+int32\s+5000", info), info
            assert re.search(r"OUT voltage_mV\s+uint32\s+52400", info), info
            assert ve_read(fd, 0x2015, 2) == 50
            assert ve_read(fd, 0x2001, 2) == 5240
            ve_frame(fd, 52400, 5000)

            # A voltage command adds CV control and live readback/measurements.
            ve_write(fd, 0x2001, struct.pack("<H", 5200))
            time.sleep(.35)
            info = shell.send("show info gx_voltage_limit", "OUT value")
            assert re.search(r"OUT value\s+uint32\s+52000", info), info
            info = shell.send("show info sim", "OUT voltage_mV")
            assert re.search(r"OUT current_mA\s+int32\s+5000", info), info
            assert re.search(r"OUT voltage_mV\s+uint32\s+52000", info), info
            assert ve_read(fd, 0x2015, 2) == 50
            assert ve_read(fd, 0x2001, 2) == 5200
            assert ve_read(fd, 0xEDD5, 2) == 5200
            assert ve_read(fd, 0xEDD7, 2) == 50
            assert b"\r\nCS\t252\r\n" in ve_frame(fd, 52000, 5000)

            # Local Modbus limits remain clamped below the GX limits.
            shell.send("modbus write 3002 0 4000", "3003 = 4000")
            shell.send("modbus write 3004 0 51000", "3005 = 51000")
            time.sleep(.35)
            info = shell.send("show info sim", "OUT voltage_mV")
            assert re.search(r"OUT current_mA\s+int32\s+4000", info), info
            assert re.search(r"OUT voltage_mV\s+uint32\s+51000", info), info
            ve_frame(fd, 51000, 4000)
            shell.send("modbus write 3002 0 30000", "3003 = 30000")
            shell.send("modbus write 3004 0 56000", "3005 = 56000")
            time.sleep(.35)

            ve_write(fd, 0x2015, struct.pack("<H", 0))
            time.sleep(.35)
            info = shell.send("show info sim", "OUT voltage_mV")
            assert re.search(r"OUT current_mA\s+int32\s+0", info), info
            assert re.search(r"OUT voltage_mV\s+uint32\s+52000", info), info
            ve_frame(fd, 52000, 0)

            ve_write(fd, 0x2015, struct.pack("<H", 50))
            ve_write(fd, 0x2001, struct.pack("<H", 0))
            time.sleep(.35)
            info = shell.send("show info sim", "OUT voltage_mV")
            assert re.search(r"OUT current_mA\s+int32\s+0", info), info
            assert re.search(r"OUT voltage_mV\s+uint32\s+0", info), info
            assert ve_read(fd, 0x2001, 2) == 0
            ve_frame(fd, 0, 0)

            ve_write(fd, 0x2001, struct.pack("<H", 5200))
            time.sleep(.35)
            ve_frame(fd, 52000, 5000)
            ve_write(fd, 0x200E, b"\x00")
            time.sleep(.35)
            info = shell.send("show info sim", "OUT voltage_mV")
            assert re.search(r"OUT current_mA\s+int32\s+30000", info), info
            assert re.search(r"OUT voltage_mV\s+uint32\s+52400", info), info
            assert ve_read(fd, 0x2015, 2) == 300
            assert ve_read(fd, 0x2001, 2) == 5240
            ve_frame(fd, 52400, 30000)
        finally:
            os.close(fd)
        print("PASS live VE.Direct V/I, current+voltage DVCC limits, readback and stand-alone")

        uart = {}
        for role in ("modbus_uart2", "modbus_uart6"):
            device = re.search(role + r" connected to pseudotty: (/dev/pts/\d+)", banner).group(1)
            uart[role] = os.open(device, os.O_RDWR | os.O_NOCTTY)
            tty.setraw(uart[role])
        try:
            internal, external = uart.values()
            assert rtu(internal, struct.pack(">BBHH", 1, 3, 3000, 1)) == bytes([1, 3, 2, 0, 1])
            assert rtu(internal, struct.pack(">BBHH", 1, 4, 1000, 2)) == struct.pack(
                ">BBBHH", 1, 4, 4, 0, 30000)
            assert rtu(internal, struct.pack(">BBHH", 1, 4, 3000, 1)) == bytes([1, 4, 2, 0, 1])
            assert rtu(internal, struct.pack(">BBHH", 1, 3, 1000, 2)) == struct.pack(
                ">BBBHH", 1, 3, 4, 0, 30000)

            # Holding writes reach the writable OUT directly.
            cmd = struct.pack(">BBHHBHH", 1, 16, 3002, 2, 4, 0, 4000)
            assert rtu(internal, cmd) == cmd[:6]
            assert rtu(internal, struct.pack(">BBHH", 1, 3, 3002, 2)) == struct.pack(
                ">BBBHH", 1, 3, 4, 0, 4000)
            time.sleep(.25)
            assert rtu(external, struct.pack(">BBHH", 10, 4, 1000, 2)) == struct.pack(
                ">BBBHH", 10, 4, 4, 0, 4000)
            assert rtu(external, struct.pack(">BBHH", 10, 3, 1000, 2)) == struct.pack(
                ">BBBHH", 10, 3, 4, 0, 4000)
            assert rtu(internal, struct.pack(">BBHH", 1, 6, 1000, 0)) == bytes([1, 0x86, 2])

            external_disable = struct.pack(">BBHH", 10, 6, 3000, 0)
            assert rtu(external, external_disable) == external_disable
            time.sleep(.25)
            assert re.search(r"OUT current_mA\s+int32\s+0", shell.send("show info sim", "OUT current_mA"))
            shell.send("modbus write 3000 1", "3000 = 1")
            shell.send("modbus write 3002 0 30000", "3003 = 30000")
            shell.send("sim stop")
            shell.send("object create value_test modbus_value_u32")
            shell.send("object set value_test default 12345")
            shell.send("object set value_test min 10000")
            shell.send("object set value_test max 20000")
            shell.send("object create fixed const_u32")
            shell.send("object set fixed value 12345")
            shell.send("modbus expose fixed.value 3062", "const ARG cannot be exposed")
            shell.send("modbus expose value_test.out.value 3030")
            shell.send("modbus expose fixed.out.value 3060")
            shell.send("modbus expose gx_valid.out.value 3020")
            shell.send("modbus expose backup.in.enable 3040")
            shell.send("sim start")
            assert rtu(internal, struct.pack(">BBHH", 1, 4, 3030, 2)) == struct.pack(
                ">BBBHH", 1, 4, 4, 0, 12345)
            assert rtu(internal, struct.pack(">BBHH", 1, 4, 3040, 1)) == bytes([1, 4, 2, 0, 1])
            assert rtu(internal, struct.pack(">BBHH", 1, 4, 3060, 2)) == struct.pack(
                ">BBBHH", 1, 4, 4, 0, 12345)
            shell.send("object set fixed value 5", "Stop the simulation before changing a constant")
            command = struct.pack(">BBHH", 10, 6, 3000, 0)
            assert rtu(external, command) == command
            time.sleep(.25)
            assert re.search(r"OUT current_mA\s+int32\s+0", shell.send("show info sim", "OUT current_mA"))
            shell.send("modbus write 3000 1", "3000 = 1")

            invalid_bool = struct.pack(">BBHHBHH", 1, 16, 3000, 1, 2, 0, 2)
            assert rtu(internal, invalid_bool) == bytes([1, 0x90, 3])
            assert rtu(internal, struct.pack(">BBHH", 1, 3, 3000, 1)) == bytes([1, 3, 2, 0, 1])

            atomic = struct.pack(">BBHHBH", 1, 16, 3020, 1, 2, 0)
            assert rtu(internal, atomic) == atomic[:6]
            assert rtu(internal, struct.pack(">BBHH", 1, 3, 3020, 1)) == bytes([1, 3, 2, 0, 0])
            invalid_atomic = struct.pack(">BBHHBH", 1, 16, 3020, 1, 2, 2)
            assert rtu(internal, invalid_atomic) == bytes([1, 0x90, 3])
            assert rtu(internal, struct.pack(">BBHH", 1, 3, 3020, 1)) == bytes([1, 3, 2, 0, 0])
            restore_bool = struct.pack(">BBHHBH", 1, 16, 3020, 1, 2, 1)
            assert rtu(internal, restore_bool) == restore_bool[:6]

            arg_write = struct.pack(">BBHHBHH", 1, 16, 3030, 2, 4, 0, 12000)
            assert rtu(internal, arg_write) == arg_write[:6]
            assert rtu(internal, struct.pack(">BBHH", 1, 3, 3030, 2)) == struct.pack(
                ">BBBHH", 1, 3, 4, 0, 12000)
            time.sleep(.2)
            assert rtu(internal, struct.pack(">BBHH", 1, 4, 3030, 2)) == struct.pack(
                ">BBBHH", 1, 4, 4, 0, 12000)
            out_of_range = struct.pack(">BBHHBHH", 1, 16, 3030, 2, 4, 0, 25000)
            assert rtu(internal, out_of_range) == bytes([1, 0x90, 3])
            assert rtu(internal, struct.pack(">BBHH", 1, 3, 3030, 2)) == struct.pack(
                ">BBBHH", 1, 3, 4, 0, 12000)
            print("PASS FC04 I/O, direct modbus_value writes, const protection and atomic writes")

            # Transport settings and save are Shell operations, not Modbus registers.
            shell.send("config save", "Save scheduled at end of cycle")
            time.sleep(.25)
            shell.send("show startup-config", "Charger runtime configuration v5")
            shell.send("sim stop")
            shell.send("modbus server set internal slave_id 37")
            shell.send("show info internal", "slave_id=37")
            shell.send("config save")
            shell.send("sim start")
            assert rtu(internal, struct.pack(">BBHH", 1, 3, 3000, 1)) == bytes([1, 3, 2, 0, 1])
        finally:
            for fd in uart.values():
                os.close(fd)

    saved = startup.read_text()
    assert "modbus server set internal slave_id 37" in saved
    assert "object create plc_enable modbus_value_bool" in saved
    assert "object create value_test modbus_value_u32" in saved
    assert "object set value_test default 12345" in saved
    assert "object set backup max_u_mV 52400" not in saved
    assert "object create fixed const_u32" in saved
    assert "modbus expose sim.out.current_mA 1000" in saved
    assert "modbus expose sim.out.voltage_mV 1002" in saved
    assert "modbus expose gx_valid.out.value 3020" in saved
    assert "modbus expose backup.in.enable 3040" in saved
    assert "sim.out.*" not in saved
    with boot(startup) as (shell, banner):
        assert re.search(r"OUT value\s+uint32\s+30000", shell.send("show info plc_current", "OUT value"))
        device = re.search(r"modbus_uart2 connected to pseudotty: (/dev/pts/\d+)", banner).group(1)
        fd = os.open(device, os.O_RDWR | os.O_NOCTTY)
        try:
            tty.setraw(fd)
            assert rtu(fd, struct.pack(">BBHH", 37, 3, 3000, 1)) == bytes([37, 3, 2, 0, 1])
        finally:
            os.close(fd)
    print("PASS full command-file save, default recovery and boot-only Slave ID")

