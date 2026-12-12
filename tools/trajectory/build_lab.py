"""Embed the compiled browser module in a self-contained offline page."""
import base64
from pathlib import Path
import sys

template = Path(__file__).with_name("lab.html").read_text(encoding="utf8")
module = base64.b64encode(Path(sys.argv[1]).read_bytes()).decode("ascii")
Path(sys.argv[2]).write_text(template.replace("WASM_BYTES", module), encoding="utf8")
