"""Run the v0.1 site script through Zephyr Shell on native_sim."""
import os
import re
from pathlib import Path
import select
import signal
import subprocess
import sys
import time

app = Path(__file__).resolve().parents[1]
commands = (app / 'examples/site-v01.shell').read_text().splitlines()


def read_prompt(proc):
    data = b''
    deadline = time.monotonic() + 8
    while b'vcb> ' not in data:
        if not select.select([proc.stdout], [], [], max(0, deadline - time.monotonic()))[0]:
            raise TimeoutError(data)
        chunk = os.read(proc.stdout.fileno(), 4096)
        if not chunk:
            raise RuntimeError(data)
        data += chunk
    return data.decode(errors='replace')


def send(line, expected='VCB_OK'):
    sim.stdin.write((line + '\n').encode())
    sim.stdin.flush()
    reply = read_prompt(sim)
    if expected not in reply or ('VCB_ERROR' in reply) != (expected == 'VCB_ERROR'):
        raise AssertionError((line, expected, reply))
    return reply


with subprocess.Popen([sys.argv[1], "-uart_stdinout"], stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                      stderr=subprocess.STDOUT) as sim:
    try:
        print(read_prompt(sim).strip())
        send('vcb apply', 'VCB_ERROR')
        send('vcb create device.meanwell trial')
        send('vcb create device.meanwell trial', 'VCB_ERROR')
        send('vcb link sensor.hall1 trial.feedback', 'VCB_ERROR')
        send('vcb reset')
        for command in commands:
            if command and not command.startswith('#'):
                send(command)
        print(send('vcb list', 'backup block.charge_group provides charger'))
        send('vcb info', 'configuration=applied instances=5')
        send('vcb info gx', 'telemetry : charge_telemetry  source=manager.telemetry')
        send('vcb info multi.charger', 'service=multi.charger')
        send('vcb info unknown', 'VCB_ERROR')
        send('vcb set multi.channel uart1', 'VCB_ERROR')
        for inputs, state in [('0 1 30000 0', 'DISABLED'), ('1 0 30000 0', 'NO_SOURCE'),
                              ('1 1 0 0', 'NO_LIMIT'), ('1 1 30000 15000', 'BELOW_LIMIT'),
                              ('1 1 30000 30000', 'AT_LIMIT'), ('1 1 30000 32000', 'AT_LIMIT')]:
            result = f'SIM manager {state} gx.telemetry={inputs.split()[-1]}mA first=multi'
            send('vcb sample ' + inputs, result)
            print(result)
        send('vcb info manager', 'last_sample.hall_mA : long  value=32000')
        send('vcb sample 1 1 -1 0', 'VCB_ERROR')
        send('vcb reset')
        send('vcb sample 1 1 30000 0', 'VCB_ERROR')
        print('PASS: site graph, validation and six input scenarios')
        rules = (app / 'examples/modbus-acl.shell').read_text().splitlines()
        for line in commands + rules:
            if line and not line.startswith('#') and line != 'vcb apply':
                send(line)
        send('vcb set external.slave_id 0', 'VCB_ERROR')
        send('vcb set external.slave_id 248', 'VCB_ERROR')
        send('vcb info external', 'slave_id : uint8  min=1 max=247  set=true nullable=false default=1 value=10')
        send('vcb offset external 500')
        send('vcb grant internal 0x8 516 516')
        send('vcb apply')
        send('vcb probe internal 3 516 1', 'ALLOW external')
        send('vcb read internal 516 1', '516 = 10')
        send('vcb write internal 3 65535', '3 = 65535')
        send('vcb write external 3 23', 'VCB_ERROR')
        send('vcb write unknown 3 23', 'VCB_ERROR')
        for bad in ['-1', '65536', '1.2', 'null']:
            send(f'vcb write - 3 {bad}', 'VCB_ERROR')
        send('vcb write - 1 23', 'VCB_ERROR')
        send('vcb write - 4 23', 'VCB_ERROR')
        send('vcb read internal 3 1', '3 = 65535')
        send('vcb write - 103 42', '103 = 42')
        send('vcb read internal 103 1', '103 = 42')
        send('vcb write internal 3 0', '3 = 0')
        send('vcb read unknown 516 1', 'VCB_ERROR')
        send('vcb read external 1 2', 'VCB_ERROR')
        send('vcb sample 1 1 30000 7500', 'BELOW_LIMIT')
        send('vcb read external 1 2', '2 = 7500')
        send('vcb read external 516 1', 'VCB_ERROR')
        send('vcb read - 516 1', '516 = 10')
        send('vcb read - 1 2', '2 = 7500')
        send('vcb read - 1 1', 'VCB_ERROR')
        send('vcb read - 4 1', 'VCB_ERROR')
        send('vcb read - 101 2', 'VCB_ERROR')
        send('vcb probe internal 16 3 1', 'DENY')
        send('vcb probe internal 6 3 1', 'ALLOW backup')
        send('vcb probe external 3 0 4', 'DENY')
        send('vcb reset')
        for line in commands + rules:
            if line and not line.startswith('#') and line != 'vcb apply':
                send(line)
        send('vcb grant internal 0x8 0 65535')
        send('vcb grant external 0x8 3 3')
        send('vcb offset aux.charger 102', 'VCB_ERROR')
        send('vcb offset aux.charger 65512', 'VCB_ERROR')
        send('vcb offset aux.charger 65511')
        send('vcb offset gx 300')
        send('vcb offset gx off')
        send('vcb grant external 0x10000 3 2', 'VCB_ERROR')
        send('vcb grant internal 0x00010048 0 3')
        for mask in ['0x0', '0x10', '0x00010050', '0x100000040', '0x', '6']:
            send(f'vcb grant internal {mask} 3 3', 'VCB_ERROR')
        send('vcb grant internal 0x8 300 300')
        send('vcb grant internal 0x8 65511 65535')
        send('vcb apply')
        send('vcb info internal', 'mask:uint32, first:uint16, last:uint16')
        send('vcb info backup.charger', 'measurement : int32 [R] relative=+1 words=2 address=1..2')
        send('vcb info gx', 'status : uint16 [R] relative=+0 words=1 address=off')
        cases = [
            ('internal 3 0 5', 'DENY'),
            ('internal 3 0 4', 'ALLOW backup'),
            ('external 3 0 3', 'ALLOW backup'),
            ('external 3 0 4', 'DENY'),
            ('external 3 1 1', 'DENY'),
            ('external 6 3 1', 'DENY'),
            ('internal 6 3 1', 'ALLOW backup'),
            ('internal 16 3 1', 'ALLOW backup'),
            ('internal 16 0 4', 'DENY'),
            ('internal 3 100 4', 'ALLOW multi'),
            ('external 3 100 4', 'DENY'),
            ('internal 3 300 1', 'DENY'),
            ('internal 3 65511 4', 'ALLOW aux'),
            ('internal 3 65535 2', 'DENY'),
            ('internal 3 0 0', 'DENY'),
            ('internal 4 0 1', 'DENY'),
        ]
        for request, expected in cases:
            send('vcb probe ' + request, expected)
        send('vcb grant external 0x40 3 3', 'VCB_ERROR')
        print(f'PASS: {len(cases) + 4} Modbus permission probes and ACL validation')
        send('vcb reset')
        sim_site = (app / 'examples/sim-charger.shell').read_text().splitlines()
        for line in commands + rules + sim_site:
            if line and not line.startswith('#') and line != 'vcb apply':
                send(line)
        send('vcb apply')
        send('vcb sample 1 1 30000 0', 'BELOW_LIMIT')
        send('vcb info manager', 'source=sim.hall')
        send('vcb info gx', 'value={current_mA=')
        hall_values = set()
        deadline = time.monotonic() + 10
        while len(hall_values) < 3 and time.monotonic() < deadline:
            reply = send('vcb info sim', 'OUT hall : current_mA')
            result = re.search(r'OUT hall : current_mA  value=(\d+) mA', reply)
            assert result, reply
            hall_values.add(int(result.group(1)))
            time.sleep(.2)
        assert hall_values == {7425, 7500, 7575}, hall_values
        send('vcb write internal 303 12000', '303 = 12000')
        send('vcb sample 0 1 30000 0', 'DISABLED')
        send('vcb info sim', 'OUT hall : current_mA  value=0 mA')
        send('vcb sample 1 1 5000 0')
        reply = send('vcb info sim', 'OUT hall : current_mA')
        actual = int(re.search(r'OUT hall : current_mA  value=(\d+)', reply).group(1))
        assert 4800 < actual <= 5000, reply
        print('PASS: typed I/O values, Hall waveform at 7425/7500/7575 mA, setpoint and limit')
    finally:
        if sim.poll() is None:
            sim.send_signal(signal.SIGINT)
            try:
                sim.wait(timeout=3)
            except subprocess.TimeoutExpired:
                sim.kill()
