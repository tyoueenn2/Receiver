"""Exercise the ordinary preset start path with simulated video and mouse peers."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile

from gui_smoke import MockPi, Sender, free_port


def run(executable):
    with tempfile.TemporaryDirectory(prefix="receiver-preset-") as temporary:
        root = Path(temporary)
        user_settings = root / "user-settings"
        user_settings.mkdir()
        frame_port = free_port()
        sender = Sender(port=frame_port).start()
        pi = MockPi(port=0).start()
        try:
            setup = {"frame_port": 5000, "sender_ip": "192.0.2.1"}
            (user_settings / "setup.json").write_text(json.dumps(setup))
            preset = {
                "name": "Saved practice setup",
                "practice": True,
                "settings": {
                    "bind_ip": "127.0.0.1",
                    "sender_ip": "127.0.0.1",
                    "pi_ip": "127.0.0.1",
                    "frame_port": frame_port,
                    "pi_port": pi.sock.getsockname()[1],
                },
            }
            (user_settings / "session-presets.json").write_text(
                json.dumps({"version": 1, "presets": [preset]})
            )
            result = subprocess.run(
                [str(Path(executable).resolve()), "--smoke-test", "--test-session-preset", "--compact"],
                cwd=root,
                timeout=15,
                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
            )
            state = json.loads((root / "gui-smoke-state.json").read_text())
            assert result.returncode == 0, state
            assert state["session_preset"] == preset["name"], state
            assert state["session_frame_port"] == frame_port and state["active_app_running"], state
            assert state["active_app_inferred"] and not state["armed"] and not state["gui_error"], state
            assert all(not c["dx"] and not c["dy"] and not c["buttons"] for c in pi.commands)
            assert json.loads((user_settings / "setup.json").read_text()) == setup
            print("Saved preset started on its own video port and remained disarmed.")
        finally:
            sender.stop()
            pi.stop()


if __name__ == "__main__":
    run(sys.argv[1])
