"""Source-structure check for the resume virtual-display recreation path.

Bug seen 12 Dec 2026: on resume with no live virtual display, the host logged
"recreating one on demand" and set virtual_display_recreated_on_demand, but the
creation call was gated on allow_display_changes only (false on resume), so no
display was created. The later display-apply step still ran for the recreation
case and took over the physical monitor instead.

Run: python tests/unit/test_resume_virtual_display_recreate.py [--nvhttp-source PATH]
"""
import argparse
import pathlib
import re
import sys

parser = argparse.ArgumentParser()
parser.add_argument('--nvhttp-source', type=pathlib.Path)
args = parser.parse_args()

root = pathlib.Path(__file__).resolve().parents[2]
src = (args.nvhttp_source or root / 'src/nvhttp.cpp').read_text(encoding='utf-8')
failures = []

# 1. The creation call must also run when the resume path asked for recreation.
call = src.index('apply_virtual_display_request(request_virtual_display);')
guard = src.rfind('if (', 0, call)
guard_line = src[guard:src.index('{', guard)]
if 'virtual_display_recreated_on_demand' not in guard_line:
    failures.append('creation call is not reachable on resume recreation: ' + guard_line.strip())

# 2. The resume-recreation display apply must require a created virtual display.
m = re.search(r'const bool should_apply_display_request =(.*?);', src, re.S)
if not m:
    failures.append('should_apply_display_request not found')
else:
    expr = ' '.join(m.group(1).split())
    if 'virtual_display_recreated_on_demand' in expr and not (
        'launch_session->virtual_display' in expr.replace('virtual_display_recreated_on_demand', '')
    ):
        failures.append('display apply runs on resume recreation even if no virtual display exists: ' + expr)

if failures:
    for f in failures:
        print('FAIL', f)
    sys.exit(1)
print('PASS resume virtual-display recreation guards')
