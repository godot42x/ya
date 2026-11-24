#!/usr/bin/env python3
"""编辑器开关有效性审计：每个开关渲染 A/B 两帧并比较平均亮度。

存在的理由：方向光阴影开关曾经「看着能点、画面不变」——shadow pass 停了，采样侧还在读上一帧
的贴图。只读代码看不出这一类，必须让画面自己回答。新开关请加进 PROBES。

用法：python3 Script/automation/render/switch_audit.py [scene]
  结果写到 /tmp/switch_audit.json 与 /tmp/switch_audit.tsv；changed=false 的行要人工判断
  是开关无效，还是被前置开关屏蔽（例如 SSAO 关着时，模糊/半径当然没有区别）。
"""

from __future__ import annotations

import json
import shutil
import subprocess
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parents[3]
CFG = ROOT / 'Engine/Saved/Config/Runtime.json'
BAK = Path('/tmp/switch_audit_pristine.json')
TSV = Path('/tmp/switch_audit.tsv')

# name, key, A, B, prerequisites (set in both arms)
PROBES = [
    ('dirEnabled', 'render.deferred.shadow.directionalEnabled', True, False, {}),
    ('pointEnabled', 'render.deferred.shadow.pointLightEnabled', True, False, {}),
    ('filter', 'render.deferred.shadow.filter', 0, 2, {}),
    ('bias', 'render.deferred.shadow.bias', 0.0005, 0.05, {}),
    ('normalBias', 'render.deferred.shadow.normalBias', 0.05, 1.0, {}),
    ('stableFit', 'render.deferred.shadow.directionalStableFit', True, False, {}),
    ('cascades', 'render.deferred.shadow.directionalCascades', 1, 3, {}),
    ('distance', 'render.deferred.shadow.directionalDistance', 40.0, 200.0, {}),
    ('resolution', 'render.deferred.shadow.resolution', 512, 2048, {}),
    ('ssao', 'render.deferred.ssaoEnabled', False, True, {}),
    ('ssaoBlur', 'render.deferred.ssao.blur', False, True,
     {'render.deferred.ssaoEnabled': True}),
    ('ssaoRadius', 'render.deferred.ssao.radius', 0.15, 3.0,
     {'render.deferred.ssaoEnabled': True}),
]

CASCADE_PREREQUISITE = 'render.deferred.shadow.directionalCascades'


def set_key(document, dotted, value):
    node = document
    parts = dotted.split('.')
    for part in parts[:-1]:
        node = node.setdefault(part, {})
    node[parts[-1]] = value


def apply(prerequisites, key, value):
    shutil.copyfile(BAK, CFG)
    document = json.loads(CFG.read_text())
    for extra, extra_value in prerequisites.items():
        set_key(document, extra, extra_value)
    set_key(document, key, value)
    CFG.write_text(json.dumps(document, indent=4))


def render(name, arm, scene):
    out = f'/tmp/sw_{name}_{arm}.png'
    result = subprocess.run(
        [str(ROOT / 'ya'), 'shot', 'PerfLab', '--scene', scene, '--out', out, '--frame', '60'],
        capture_output=True, text=True)
    for line in result.stdout.splitlines():
        if line.startswith('shot:') and 'mean=' in line:
            return float(line.split('mean=')[1].split()[0])
    return None


def main():
    scene = sys.argv[1] if len(sys.argv) > 1 else 'Content/Scenes/Lights_50.scene.json'
    shutil.copyfile(CFG, BAK)
    rows = []
    for name, key, a, b, prerequisites in PROBES:
        prereq = dict(prerequisites)
        if key.startswith('render.deferred.shadow.'):
            prereq.setdefault(CASCADE_PREREQUISITE, 4)
        apply(prereq, key, a)
        mean_a = render(name, 'a', scene)
        apply(prereq, key, b)
        mean_b = render(name, 'b', scene)
        rows.append({'setting': name, 'a': a, 'b': b, 'mean_a': mean_a,
                     'mean_b': mean_b, 'changed': mean_a != mean_b})
    shutil.copyfile(BAK, CFG)
    lines = []
    for row in rows:
        flag = 'yes' if row['changed'] else 'NO'
        lines.append(f"{row['setting']}\t{row['a']}\t{row['b']}\t{row['mean_a']}\t{row['mean_b']}\t{flag}")
    TSV.write_text('\n'.join(lines) + '\n')
    Path('/tmp/switch_audit.json').write_text(json.dumps(rows, indent=2))
    print(TSV.read_text())
    return 0 if all(row['changed'] for row in rows) else 1


if __name__ == '__main__':
    raise SystemExit(main())
