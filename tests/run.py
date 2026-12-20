#!/usr/bin/env python3
"""Golden-output test runner. Each tests/cases/*.em file states its expected
stdout with `// expect: <line>` comments, and optionally
`// expect runtime error: <substring>` or `// expect compile error`."""
import os
import re
import subprocess
import sys

binary = os.path.abspath(sys.argv[1] if len(sys.argv) > 1 else "./ember")
cases = os.path.join(os.path.dirname(__file__), "cases")
failed = 0
names = sorted(f for f in os.listdir(cases) if f.endswith(".em"))
for name in names:
    path = os.path.join(cases, name)
    src = open(path).read()
    expected = re.findall(r"// expect: ?(.*)", src)
    rt = re.search(r"// expect runtime error: (.*)", src)
    ce = "// expect compile error" in src
    p = subprocess.run([binary, path], capture_output=True, text=True, timeout=60)
    out = p.stdout.splitlines()
    problems = []
    if out != expected:
        problems.append(f"stdout mismatch\n    want {expected}\n    got  {out}")
    if rt:
        if p.returncode != 70 or rt.group(1).strip() not in p.stderr:
            problems.append(f"expected runtime error {rt.group(1)!r}, got exit {p.returncode}: {p.stderr.strip()}")
    elif ce:
        if p.returncode != 65:
            problems.append(f"expected compile error, got exit {p.returncode}")
    elif p.returncode != 0:
        problems.append(f"exit {p.returncode}: {p.stderr.strip()}")
    if "Sanitizer" in p.stderr:
        problems.append("sanitizer report:\n" + p.stderr)
    status = "ok" if not problems else "FAIL"
    print(f"{status:4} {name}")
    for pr in problems:
        print("    " + pr)
    failed += bool(problems)
mode = " (GC stress)" if os.environ.get("EMBER_GC_STRESS") else ""
print(f"\n{len(names) - failed}/{len(names)} passed{mode}")
sys.exit(1 if failed else 0)
