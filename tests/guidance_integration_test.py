"""Exercise capability fallback, stationary guidance and cancellation over real UDP."""
import json
import sys
import tempfile
import time
from pathlib import Path

from integration_test import MockPi, Sender, free_port, wait_for
from process_capture import collect_logged_output, start_logged_process, stop_logged_process


def main(executable):
    with tempfile.TemporaryDirectory() as directory:
        root = Path(directory)
        frame_port, pi_port = free_port(), free_port()
        while frame_port == pi_port:
            pi_port = free_port()
        profile = root / 'guidance.json'
        profile.write_text(json.dumps(dict(frame_port=frame_port, pi_port=pi_port, max_age_ms=80,
            humanization=dict(enabled=True, path=8, approach_strength=17, hold_strength=31),
            direction=dict(enabled=True, slow_strength=0))))
        pi = MockPi(pi_port).start()
        sender = Sender(port=frame_port, width=160, height=160, fps=90).start()
        log = root / 'receiver.log'
        process = start_logged_process([executable, '--profile', str(profile), '--simulate', '--arm',
                                        '--seconds', '0', '--log-interval-ms', '100'], log)
        try:
            def live():
                return [event for event in pi.guidance_events.copy() if event['engagement']]

            wait_for(lambda: 'Waiting for Pi USB proxy with guidance support' in
                     log.read_text(errors='replace'), 'Receiver did not report unsupported Pi guidance')
            assert not live() and not any(c['dx'] or c['dy'] for c in pi.commands)
            pi.transactions.guidance_supported = True
            wait_for(lambda: sum(0 < p['step'][0] <= 2 and p['remaining'] > 0 for p in live()) >= 2,
                     'Still hand did not get repeated targetward steps')
            first = live()[0]['engagement']
            assert all(p['engagement'] == first and p['mask'] == 2 and p['approach'] == 17 and
                       p['hold'] == 0 and p['step'][1] == 0 and p['remaining'] <= 30_000_000 for p in live())
            assert not any(c['dx'] or c['dy'] for c in pi.commands)

            sender.paused = True
            wait_for(lambda: pi.guidance_events and not pi.guidance_events[-1]['engagement'],
                     'Stale capture did not cancel guidance')
            count = len(live())
            time.sleep(.12)
            assert len(live()) == count
            sender.paused = False
            wait_for(lambda: len(live()) > count, 'Fresh capture did not restore guidance')
            assert live()[-1]['engagement'] == first

            pi.physical = 0
            wait_for(lambda: pi.guidance_events and not pi.guidance_events[-1]['engagement'],
                     'Activation release did not cancel guidance')
            count = len(live())
            time.sleep(.12)
            assert len(live()) == count
            pi.physical = 2
            wait_for(lambda: len(live()) > count, 'Reactivation did not restore guidance')
            assert live()[-1]['engagement'] > first
        finally:
            stop_logged_process(process)
            print(collect_logged_output(process, log, timeout=5))
            sender.stop()
            pi.stop()


if __name__ == '__main__':
    main(str(Path(sys.argv[1]).resolve()))
