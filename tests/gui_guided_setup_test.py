"""Render the guided shortcut step and exercise its check without mouse hover."""
import json
from pathlib import Path
import subprocess
import sys
import tempfile


def run(executable):
    with tempfile.TemporaryDirectory(prefix="receiver-guided-") as temporary:
        command = [str(Path(executable).resolve()), "--smoke-test", "--test-guided-setup", "--compact"]
        result = subprocess.run(command, cwd=temporary, timeout=15,
                                creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
        state = json.loads((Path(temporary) / "gui-smoke-state.json").read_text())
        assert result.returncode == 0, state
        assert state["guided_step"] == 3 and state["guided_delete_seen"], state
        assert state["guided_blocker"] == "Start preview to check the video source.", state
        assert state["passive_only"] and not state["guided_video_checked"], state
        assert not any(state[k] for k in ("armed", "active_app_running", "active_app_inferred",
                                          "active_app_sent", "preview_window_open")), state
        assert (Path(temporary) / "gui-smoke.bmp").stat().st_size > 10000
        print("Guided setup recognized Delete with no pointer hover and never started mouse output.")


if __name__ == "__main__":
    run(sys.argv[1])
