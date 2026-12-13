"""Stand-in for the claude CLI in tests.

Writes its arguments and stdin to FAKE_CLAUDE_RECORD, then prints the stream-json
lines of FAKE_CLAUDE_STREAM. FAKE_CLAUDE_SLEEP makes it hang (for cancel tests).
"""
import json
import os
import sys
import time

prompt = sys.stdin.read()
record = os.environ.get("FAKE_CLAUDE_RECORD")
if record:
    with open(record, "w", encoding="utf-8") as f:
        json.dump({"argv": sys.argv[1:], "stdin": prompt,
                   "has_api_key": "ANTHROPIC_API_KEY" in os.environ}, f)
with open(os.environ["FAKE_CLAUDE_STREAM"], encoding="utf-8") as f:
    for line in f:
        sys.stdout.write(line)
        sys.stdout.flush()
time.sleep(float(os.environ.get("FAKE_CLAUDE_SLEEP", "0")))
sys.exit(int(os.environ.get("FAKE_CLAUDE_EXIT", "0")))
