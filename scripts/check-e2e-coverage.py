#!/usr/bin/env python3
# -*- coding: utf-8 -*-
"""三端/三包/UI/六层 覆盖率硬校验（标准 §22.5）。

用法：
  python scripts/check-e2e-coverage.py                 # 自动取最新黑盒证据
  python scripts/check-e2e-coverage.py --evidence test/黑盒测试/evidence/bb/20261205-1804
  python scripts/check-e2e-coverage.py --json

判定（任一不满足 → 退出码 1，GATE-36/37/38 不达标）：
  端覆盖 3/3、包覆盖 3/3、UI 控件覆盖 100%、六层证据 6/6
"""
import argparse
import io
import json
import os
import re
import sys

REPO = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
BB = os.path.join(REPO, 'test', '黑盒测试')
INV = os.path.join(REPO, 'docs', 'UI-E2E-清单.md')
LAYERS = {'L1': 'L1', 'L2': 'L2', 'L3': 'L3', 'L4': 'L4', 'L5': 'L5', 'L6': 'L6'}


def latest_evidence():
    root = os.path.join(BB, 'evidence', 'bb')
    dirs = [os.path.join(root, d) for d in os.listdir(root)] if os.path.isdir(root) else []
    dirs = [d for d in dirs if os.path.isdir(d)]
    return max(dirs, key=os.path.getmtime) if dirs else ''


def inventory_ids():
    if not os.path.exists(INV):
        return []
    text = io.open(INV, encoding='utf-8').read()
    return re.findall(r'^\| (E2E-\d+)', text, re.M)


def load_cases(ev):
    p = os.path.join(ev, 'cases.json')
    if not os.path.exists(p):
        return []
    try:
        d = json.load(open(p, encoding='utf-8'))
    except Exception:
        return []
    if isinstance(d, list):
        return d
    return d.get('cases') or d.get('items') or []


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('--evidence', default='')
    ap.add_argument('--json', action='store_true')
    args = ap.parse_args()

    ev = args.evidence or latest_evidence()
    inv = inventory_ids()
    cases = load_cases(ev) if ev else []

    ends = set()
    pkgs = set()
    executed = set()
    layers = set()
    for c in cases:
        cid = str(c.get('id') or c.get('case') or '')
        end = str(c.get('end') or c.get('platform') or '').upper()
        if end in ('W', 'E', 'N'):
            ends.add(end)
        pkg = str(c.get('package') or c.get('installer') or '')
        for k in ('Setup', 'MSI', 'Portable'):
            if k.lower() in pkg.lower():
                pkgs.add(k)
        if cid in inv and str(c.get('status') or c.get('result') or '').upper() in ('PASS', 'FAIL'):
            executed.add(cid)
        for k in LAYERS:
            if str(c.get('layer') or '').upper() == k:
                layers.add(k)

    ui_cov = (len(executed) / len(inv)) if inv else 0
    out = {
        'evidence': ev,
        'inventory': len(inv),
        'executed_controls': len(executed),
        'ui_coverage': round(ui_cov, 4),
        'ends': sorted(ends), 'ends_ok': len(ends) == 3,
        'packages': sorted(pkgs), 'packages_ok': len(pkgs) == 3,
        'layers': sorted(layers), 'layers_ok': len(layers) == 6,
        'gate36': len(ends) == 3,
        'gate37': ui_cov >= 0.999,
        'gate38': len(pkgs) == 3,
    }
    out['passed'] = all((out['gate36'], out['gate37'], out['gate38'], out['layers_ok']))

    if args.json:
        print(json.dumps(out, ensure_ascii=False, indent=2))
    else:
        print('证据目录: %s' % (ev or '（无）'))
        print('端覆盖   : %s  %s' % (','.join(out['ends']) or '无', 'OK' if out['ends_ok'] else 'FAIL（要求 W/E/N）'))
        print('包覆盖   : %s  %s' % (','.join(out['packages']) or '无', 'OK' if out['packages_ok'] else 'FAIL（要求 Setup/MSI/Portable）'))
        print('UI 覆盖  : %d/%d = %.1f%%  %s' % (len(executed), len(inv), ui_cov * 100,
                                                'OK' if out['gate37'] else 'FAIL（要求 100%）'))
        print('六层证据 : %s  %s' % (','.join(out['layers']) or '无', 'OK' if out['layers_ok'] else 'FAIL（要求 L1~L6）'))
        print('\n结论: %s' % ('PASS' if out['passed'] else 'BLOCKED（GATE-36/37/38 未达标，不得出通过性结论）'))
    return 0 if out['passed'] else 1


if __name__ == '__main__':
    sys.exit(main())
