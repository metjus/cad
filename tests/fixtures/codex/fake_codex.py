"""Stand-in for the codex CLI in tests.

Writes its arguments and stdin to FAKE_CODEX_RECORD, then prints the JSONL lines of
FAKE_CODEX_STREAM. `codex --version` and `codex login status` answer from
FAKE_CODEX_LOGIN ("chatgpt", "apikey" or "none").
"""
import json
import os
import sys
import time

args = sys.argv[1:]
if args == ["--version"]:
    print("codex-cli 0.140.0")
    sys.exit(0)
if args[:2] == ["login", "status"]:
    login = os.environ.get("FAKE_CODEX_LOGIN", "chatgpt")
    if login == "chatgpt":
        print("Logged in using ChatGPT", file=sys.stderr)
        sys.exit(0)
    if login == "apikey":
        print("Logged in using an API key - sk-proj-***", file=sys.stderr)
        sys.exit(0)
    print("Not logged in", file=sys.stderr)
    sys.exit(1)
prompt = sys.stdin.read()
record = os.environ.get("FAKE_CODEX_RECORD")
if record:
    with open(record, "w", encoding="utf-8") as f:
        json.dump({"argv": args, "stdin": prompt,
                   "has_api_key": "OPENAI_API_KEY" in os.environ}, f)
with open(os.environ["FAKE_CODEX_STREAM"], encoding="utf-8") as f:
    for line in f:
        sys.stdout.write(line)
        sys.stdout.flush()
time.sleep(float(os.environ.get("FAKE_CODEX_SLEEP", "0")))
sys.exit(int(os.environ.get("FAKE_CODEX_EXIT", "0")))
