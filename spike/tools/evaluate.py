"""Compare hand-labeled and detected TSV files by cue and nearest unused onset."""
import csv
import statistics
import sys
from collections import defaultdict

def read(path):
    events = defaultdict(list)
    with open(path, encoding="utf-8-sig") as f:
        for row in csv.DictReader(f, delimiter="\t"):
            events[row["class"]].append(float(row["seconds"]))
    return events

if __name__ == "__main__":
    expected, found = map(read, sys.argv[1:3])
    tolerance = float(sys.argv[3]) if len(sys.argv) > 3 else .100
    for name in sorted(expected.keys() | found.keys()):
        remaining = sorted(found[name])
        errors = []
        for t in sorted(expected[name]):
            if not remaining:
                break
            match = min(remaining, key=lambda v: abs(v-t))
            if abs(match-t) <= tolerance:
                remaining.remove(match)
                errors.append((match-t)*1000)
        print(name, "matched", len(errors), "missed", len(expected[name])-len(errors),
              "extra", len(remaining))
        if errors:
            print("  median signed %.2f ms, mean absolute %.2f ms, max absolute %.2f ms" %
                  (statistics.median(errors), statistics.mean(map(abs, errors)), max(map(abs, errors))))
