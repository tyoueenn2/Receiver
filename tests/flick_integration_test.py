"""Exercise both discrete aim modes with the production App and loopback peers."""
import json
from pathlib import Path
import statistics
import sys
import tempfile
import time

from model_fault_integration_test import Control

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'tools'))
from mock_pi import MockPi
from test_sender import Sender
from integration_test import free_port


def run(executable, root):
    weights = root / 'training-target.pt'
    weights.write_text(json.dumps(dict(detections=[[200, 140, 30, 30, 0, .95]])))
    no_target = root / 'low-confidence.pt'
    no_target.write_text(json.dumps(dict(detections=[[200, 140, 30, 30, 0, .10]])))
    profile = root / 'profile.json'
    frame_port = free_port()
    pi = MockPi(0, physical=0).start()
    sender = Sender(port=frame_port, width=128, height=128, fps=60).start()
    profile.write_text(json.dumps(dict(
        bind_ip='127.0.0.1', sender_ip='127.0.0.1', pi_ip='127.0.0.1',
        frame_port=frame_port, pi_port=pi.sock.getsockname()[1], model=str(weights), max_age_ms=200,
        omni_python=sys.executable, omni_device='cpu',
        omni_worker=str(Path(__file__).with_name('fault_worker.py').resolve()),
        constant_tracking=True, trigger=dict(enabled=True), return_action=dict(enabled=True),
        calibration=dict(verified=True, context=1, layout=1, poll_us=1000, frame_width=128,
                         frame_height=128, xx=2, xy=.5, yx=0, yy=-2),
    )))
    control = Control(executable, profile)

    def state():
        return control.request()['stats']

    def configure(**settings):
        result = control.request('configure', settings=settings)
        assert result['ok'], result
        return result['stats']

    def button(mask):
        pi.physical = mask
        control.wait(lambda s: s['pi_ready'] and s['physical'] == mask,
                     f'Physical mask {mask} was not reported')

    def wait_for_detection():
        # Total inference can include work started in the previous settings epoch.
        # Wait for a newly published result before releasing a tap that needs a valid target.
        control.wait(lambda s: s['synchronized'], 'No synchronized frame clock')
        before = state()['detection_frames']
        control.wait(lambda s: s['synchronized'] and s['detection_frames'] > before,
                     'No newly published detection')

    def tap(*, fresh=True):
        button(8)
        if fresh:
            wait_for_detection()
        released = time.perf_counter_ns()
        button(0)
        return released

    def arm():
        result = control.request('arm', enabled=True)
        assert result['ok'], result
        flick = result['stats']['settings']['flick']
        if flick['mode'] and (flick['mode'] == 2 or flick['require_button']) and not pi.physical:
            # A new arm requires telemetry with the activation button released.
            # A different button transition proves that post-arm telemetry was
            # accepted even if a new detection arrives before the next Pi report.
            button(2 if flick['button'] == 1 else 1)
            button(0)
        wait_for_detection()

    def completed(previous, status=3):
        return control.wait(lambda s: s['move_command'] > previous and not s['move_active'] and
                            s['move_status'] == status, f'Move after {previous} did not finish as {status}')

    def throughput():
        before = state()['inferred']
        started = time.perf_counter()
        time.sleep(.65)
        return (state()['inferred'] - before) / (time.perf_counter() - started)

    try:
        control.wait(lambda s: s['pi_ready'] and s['synchronized'] and s['inferred'] > 5,
                     'Training worker and peers did not become ready')
        tracking_fps = throughput()
        pi.transactions.flick_supported = False
        manual = configure(flick=dict(mode=1, duration_ms=12, cooldown_ms=300))
        assert manual['settings']['flick']['require_button'] is True
        arm()
        tap()
        assert not pi.transactions.requests and not state()['flick_supported']
        pi.transactions.flick_supported = True
        control.wait(lambda s: s['flick_supported'], 'Timed flick capability was not detected')
        flick_fps = throughput()
        assert flick_fps >= .75 * tracking_fps, (tracking_fps, flick_fps)

        # Holding through re-arm or holding for multiple frames is never an activation.
        assert control.request('arm', enabled=False)['ok']
        button(8)
        arm()
        button(0)
        time.sleep(.05)
        assert not pi.transactions.requests
        button(8)
        time.sleep(.06)
        assert not pi.transactions.requests
        wait_for_detection()
        released = time.perf_counter_ns()
        button(0)
        flick = completed(0)
        command = flick['move_command']
        sent = pi.transactions.requests[-1]
        assert (sent['dx'], sent['dy'], sent['duration'], sent['button']) == (7, 4, 12000, 0), sent
        assert flick['move_residual'] == [7, 4] and pi.transactions.position == (7, 4)
        assert not pi.transactions.clicks and flick['armed'] and not flick['active']
        tap()  # During the cooldown, including after the preceding transaction completed.
        time.sleep(.05)
        assert len(pi.transactions.requests) == 1
        first_flick_ms = (sent['at'] - released) / 1e6

        configure(flick=dict(mode=2, duration_ms=12, cooldown_ms=0, require_button=False))
        assert not state()['armed']
        tap()
        assert len(pi.transactions.requests) == 1
        arm()
        time.sleep(.32)
        assert len(pi.transactions.requests) == 1
        pi.transactions.drop_flick_executes = 1
        silent_latency = []
        for _ in range(8):
            released = tap()
            silent = completed(command)
            command = silent['move_command']
            sent = pi.transactions.requests[-1]
            silent_latency.append((sent['at'] - released) / 1e6)
            assert silent['move_flags'] == 6 and silent['move_residual'] == [0, 0]
            assert pi.transactions.position == (7, 4)
            assert pi.transactions.clicks[-1] == (command, (14, 8))
        assert len(pi.transactions.clicks) == 8
        assert not pi.click_requests and not any(row['dx'] or row['dy'] for row in pi.commands)

        configure(flick=dict(duration_ms=180, settle_ms=500))
        arm()
        tap()
        control.wait(lambda s: s['move_active'] and s['move_command'] > command,
                     'Long flick did not start')
        assert not control.request('configure', settings=dict(flick=dict(mode=0)))['ok']
        assert not control.request('arm', enabled=True)['ok']
        tap()
        assert control.request('cancel_flick')['ok']
        cancelled = completed(command, status=11)
        command = cancelled['move_command']
        assert cancelled['move_residual'] == [0, 0] and not cancelled['move_flags'] & 2
        assert len(pi.transactions.requests) == 10 and len(pi.transactions.clicks) == 8

        sender.paused = True
        time.sleep(.27)
        tap(fresh=False)
        control.wait(lambda s: 'No fresh detection' in s['flick_status'], 'Stale target was not rejected')
        assert len(pi.transactions.requests) == 10
        sender.paused = False

        configure(model=str(no_target))
        control.wait(lambda s: not s['loading'] and s['settings']['model'] == str(no_target),
                     'Low-confidence training fixture did not load')
        arm()
        tap()
        control.wait(lambda s: 'No eligible target' in s['flick_status'], 'Invalid target was not rejected')
        assert len(pi.transactions.requests) == 10

        configure(model=str(weights), flick=dict(max_counts=5))
        control.wait(lambda s: not s['loading'] and s['settings']['model'] == str(weights),
                     'Training fixture did not reload')
        arm()
        tap()
        control.wait(lambda s: 'maximum flick displacement' in s['flick_status'], 'Count cap was not enforced')
        assert len(pi.transactions.requests) == 10

        configure(flick=dict(max_counts=256, duration_ms=12, settle_ms=0, press_ms=600))
        arm()
        tap()
        control.wait(lambda s: len(pi.transactions.clicks) == 9 and s['move_active'], 'Long press did not start')
        pi.telemetry_enabled = False
        disconnected = completed(command, status=11)
        command = disconnected['move_command']
        assert disconnected['move_flags'] & 1
        control.wait(lambda s: pi.transactions.records[(pi.transactions.requests[-1]['session'], command)]
                     ['status'] == 11, 'ReleaseAll did not cancel the peer transaction')
        pi.telemetry_enabled = True
        control.wait(lambda s: s['pi_ready'], 'Mouse telemetry did not recover')
        time.sleep(.1)
        assert len(pi.transactions.clicks) == 9
        tap()
        recovered = completed(command)
        assert recovered['move_residual'] == [0, 0] and len(pi.transactions.clicks) == 10

        command = recovered['move_command']
        pi.transactions.pixel_steps_supported = False
        configure(flick=dict(mode=1, step_px=7, require_button=True))
        arm()
        tap()
        assert not state()['flick_steps_supported'] and state()['move_command'] == command
        pi.transactions.pixel_steps_supported = True
        control.wait(lambda s: s['flick_steps_supported'], 'Pixel step capability was not detected')

        position = pi.transactions.position
        tap()
        stepped = completed(command)
        command = stepped['move_command']
        # The signed cross-axis fixture maps (7, 4) counts to (16, -8) pixels.
        expected = [(3, 2), (2, 1), (2, 1)]
        assert [(x, y) for id_, x, y in pi.transactions.outward_steps if id_ == command] == expected
        assert pi.transactions.position == (position[0] + 7, position[1] + 4)
        assert stepped['move_residual'] == [7, 4] and len(pi.transactions.clicks) == 10

        configure(flick=dict(mode=2, press_ms=10))
        arm()
        position = pi.transactions.position
        tap()
        stepped = completed(command)
        command = stepped['move_command']
        assert [(x, y) for id_, x, y in pi.transactions.outward_steps if id_ == command] == expected
        assert pi.transactions.clicks[-1] == (command, (position[0] + 7, position[1] + 4))
        assert stepped['move_residual'] == [0, 0] and pi.transactions.position == position
        assert len(pi.transactions.clicks) == 11

        configure(flick=dict(mode=1, require_button=False, step_px=0, cooldown_ms=700))
        wait_for_detection()
        assert not state()['armed'] and state()['move_command'] == command
        configure(confidence=.99)
        arm()
        assert pi.physical == 0 and state()['move_command'] == command
        assert configure(confidence=.45)['armed']
        automatic = completed(command)
        sent = pi.transactions.requests[-1]
        assert (sent['dx'], sent['dy'], sent['button']) == (7, 4, 0), sent
        assert automatic['move_residual'] == [7, 4] and len(pi.transactions.clicks) == 11
        wait_for_detection()
        assert state()['move_command'] == automatic['move_command']

        configure(flick=dict(mode=0), return_action=dict(enabled=False), trigger=dict(enabled=False))
        arm()
        control.wait(lambda s: s['active'] and s['sent'] > 0, 'Continuous tracking did not resume')
        print(f'Receiver synthetic inference {tracking_fps:.1f} fps tracking, {flick_fps:.1f} fps armed flick. '
              f'Tap release to proxy admission {first_flick_ms:.2f} ms flick, '
              f'{statistics.median(silent_latency):.2f} ms median / {max(silent_latency):.2f} ms max silent '
              '(one dropped request). Zero landing and completed-return count error.')
    finally:
        control.close()
        sender.stop()
        pi.stop()


if __name__ == '__main__':
    with tempfile.TemporaryDirectory(prefix='receiver-flick-pipeline-') as directory:
        run(sys.argv[1], Path(directory))
