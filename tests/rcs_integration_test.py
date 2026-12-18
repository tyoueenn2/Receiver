"""Exercise timed reference changes with simulated UDP capture and mouse telemetry."""
import json
from pathlib import Path
import sys
import tempfile

from integration_test import MockPi, Sender, free_port, wait_for
from process_capture import collect_logged_output, start_logged_process, stop_logged_process


def main(executable):
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        pi = MockPi(port=0).start()
        sender = Sender(port=free_port(), width=160, height=160, fps=90).start()
        profile = root / 'profile.json'
        log = root / 'receiver.log'
        # The simulated target center is 32 pixels right of the frame center.
        points = [dict(x=0, y=0, delay_ms=0), dict(x=64, y=0, delay_ms=80)]
        profile.write_text(json.dumps(dict(frame_port=sender.target[1], pi_port=pi.sock.getsockname()[1],
            max_age_ms=100, rcs=dict(enabled=True, smooth=False, pattern=dict(name='test', points=points)))))
        process = start_logged_process([executable, '--profile', str(profile), '--simulate', '--arm',
                                        '--seconds', '0'], log)
        try:
            def motion(sign):
                start = len(pi.commands)
                wait_for(lambda: sum(cmd['dx'] * sign > 0 for cmd in pi.commands[start:]) >= 3,
                         f'Missing horizontal motion with sign {sign}')

            motion(1)
            for _ in range(2):
                pi.physical = 3
                motion(-1)
                pi.physical = 2
                motion(1)
            assert all(not c['buttons'] for c in pi.commands)
        finally:
            stop_logged_process(process)
            print(collect_logged_output(process, log, timeout=5))
            sender.stop()
            pi.stop()


if __name__ == '__main__':
    main(str(Path(sys.argv[1]).resolve()))
