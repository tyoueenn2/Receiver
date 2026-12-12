"""Exercise the assembled offline HTML in a fresh Chromium profile."""
from pathlib import Path
import re
import subprocess
import sys
import tempfile

browser, page = sys.argv[1:]
html = Path(page).read_text(encoding="utf8")
test = Path(__file__).with_suffix(".js").read_text(encoding="utf8")
with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as tmp:
    target = Path(tmp).resolve() / "browser-test.html"
    target.write_text(html.replace("</script>", "</script><script>" + test + "</script>", 1),
                      encoding="utf8")
    result = subprocess.run(
        [browser, "--headless=new", "--disable-gpu", "--no-first-run",
         f"--user-data-dir={tmp}/profile", "--dump-dom", target.as_uri()],
        stdout=subprocess.PIPE, timeout=45, check=True)
    body = re.search(rb"<body[^>]*>", result.stdout)
    if not body or b'data-result="PASS"' not in body[0]:
        raise SystemExit(f"Trajectory lab failed: {body[0] if body else 'missing body'}")
    print("Live mouse, range, release, strength and tracking passed")
