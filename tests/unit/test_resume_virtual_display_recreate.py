"""Source-structure check for the resume virtual-display recreation path.

Bug seen 12 Dec 2026: on resume with no live virtual display, the host logged
"recreating one on demand" and set virtual_display_recreated_on_demand, but the
creation call was gated on allow_display_changes only (false on resume), so no
display was created. The later display-apply step still ran for the recreation
case and took over the physical monitor instead.

Run: python tests/unit/test_resume_virtual_display_recreate.py [--nvhttp-source PATH] [--webrtc-source PATH] [--rtsp-header PATH]
"""
import argparse
import pathlib
import re
import sys

parser = argparse.ArgumentParser()
parser.add_argument('--nvhttp-source', type=pathlib.Path)
parser.add_argument('--webrtc-source', type=pathlib.Path)
parser.add_argument('--rtsp-header', type=pathlib.Path)
args = parser.parse_args()

root = pathlib.Path(__file__).resolve().parents[2]
nvhttp_src = (args.nvhttp_source or root / 'src/nvhttp.cpp').read_text(encoding='utf-8')
webrtc_src = (args.webrtc_source or root / 'src/webrtc_stream.cpp').read_text(encoding='utf-8')
rtsp_hdr = (args.rtsp_header or root / 'src/rtsp.h').read_text(encoding='utf-8')
failures = []

# 1. Shared predicate in src/rtsp.h must require a live recreated virtual display.
ready_match = re.search(
    r'bool\s+recreated_virtual_display_ready\s*\([^)]*\)[^{]*\{(.*?)\}',
    rtsp_hdr,
    re.S,
)
if not ready_match:
    failures.append('rtsp.h: recreated_virtual_display_ready predicate not found')
else:
    body = ' '.join(ready_match.group(1).split())
    for label, pattern in (
        ('session.virtual_display_recreated_on_demand', r'\bsession\.virtual_display_recreated_on_demand\b'),
        ('session.virtual_display', r'\bsession\.virtual_display\b'),
        ('!session.virtual_display_device_id.empty()', r'!\s*session\.virtual_display_device_id\.empty\(\)'),
    ):
        if not re.search(pattern, body):
            failures.append(f'rtsp.h: recreated_virtual_display_ready missing {label!r}: {body}')

apply_match = re.search(
    r'bool\s+should_apply_session_display_request\s*\([^)]*\)[^{]*\{(.*?)\}',
    rtsp_hdr,
    re.S,
)
if not apply_match:
    failures.append('rtsp.h: should_apply_session_display_request predicate not found')
else:
    body = ' '.join(apply_match.group(1).split())
    if not (
        re.search(r'\ballow_display_changes\b', body)
        and re.search(r'\brecreated_virtual_display_ready\s*\(\s*session\s*\)', body)
    ):
        failures.append(
            'rtsp.h: should_apply_session_display_request does not combine allow_display_changes and recreated_virtual_display_ready: '
            + body
        )

# 2. In src/nvhttp.cpp, the creation call must also run when the resume path asked for recreation.
call_idx = nvhttp_src.find('apply_virtual_display_request(request_virtual_display);')
if call_idx == -1:
    failures.append('nvhttp.cpp: apply_virtual_display_request call not found')
else:
    guard = nvhttp_src.rfind('if (', 0, call_idx)
    if guard == -1:
        failures.append('nvhttp.cpp: enclosing if-guard for apply_virtual_display_request not found')
    else:
        guard_line = nvhttp_src[guard:nvhttp_src.index('{', guard)]
        if 'virtual_display_recreated_on_demand' not in guard_line:
            failures.append('nvhttp.cpp: creation call is not reachable on resume recreation: ' + guard_line.strip())

# 3. Both src/nvhttp.cpp and src/webrtc_stream.cpp must gate display apply on the shared predicate.
for label, src in (('nvhttp.cpp', nvhttp_src), ('webrtc_stream.cpp', webrtc_src)):
    m = re.search(r'const bool should_apply_display_request\s*=(.*?);', src, re.S)
    if not m:
        failures.append(f'{label}: should_apply_display_request not found')
        continue
    expr = ' '.join(m.group(1).split())
    if 'should_apply_session_display_request(allow_display_changes, *launch_session)' not in expr:
        failures.append(
            f'{label}: should_apply_display_request must use shared predicate should_apply_session_display_request: {expr}'
        )
    tail = src[m.end():m.end() + 400]
    if 'if (should_apply_display_request)' not in tail:
        failures.append(f'{label}: should_apply_display_request is not used to gate display apply')

if failures:
    for f in failures:
        print('FAIL', f)
    sys.exit(1)
print('PASS resume virtual-display recreation guards')
