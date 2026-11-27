#!/usr/bin/env python3
"""编辑器开关有效性审计：每个开关渲染 A/B 两帧并比较平均亮度。

存在的理由：方向光阴影开关曾经「看着能点、画面不变」——shadow pass 停了，采样侧还在读上一帧
的贴图。只读代码看不出这一类，必须让画面自己回答。新开关请加进 PROBES。

用法：
  python3 Script/automation/render/switch_audit.py                  # 全部
  python3 Script/automation/render/switch_audit.py --probes=12:24   # 只跑一段（长跑可切片）

结果增量写入 /tmp/switch_audit.tsv：一次长跑被中断也不丢已经付过代价的行。
changed=false 的行要人工判断是开关无效，还是被前置开关屏蔽（例如 SSAO 关着时模糊/半径当然没区别）。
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
CASCADE_PREREQUISITE = 'render.deferred.shadow.directionalCascades'

# name, key, A, B, prerequisites (applied in both arms)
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
    # The mode is the switch: there is no per-filter boolean to probe any more.
    ('aaFxaa', 'render.antialiasing', 'off', 'fxaa', {}),
    ('aaTaa', 'render.antialiasing', 'off', 'taa', {}),
    ('taaBlend', 'render.deferred.taa.historyBlend', 0.0, 0.95,
     {'render.antialiasing': 'taa'}),
    ('fxaaEdge', 'render.postprocess.fxaa.edgeThreshold', 0.05, 0.5,
     {'render.antialiasing': 'fxaa'}),
    ('ssr', 'render.deferred.ssrEnabled', False, True, {}),
    ('ssrDistance', 'render.deferred.ssr.maxDistance', 1.0, 40.0,
     {'render.deferred.ssrEnabled': True}),
    ('ssrSteps', 'render.deferred.ssr.stepCount', 4, 64,
     {'render.deferred.ssrEnabled': True}),
    ('iblDiffuse', 'render.deferred.light.enablePBRDiffuseIBL', True, False, {}),
    ('iblSpecular', 'render.deferred.light.enablePBRSpecularIBL', True, False, {}),
    ('toneMapping', 'render.postprocess.basic.tonemapping.enabled', True, False, {}),
    ('exposure', 'render.postprocess.basic.tonemapping.exposure', 0.2, 2.0, {}),
    ('toneCurve', 'render.postprocess.basic.tonemapping.curve', 0, 1, {}),
    ('gammaCorrection', 'render.postprocess.basic.output.gammaCorrection', True, False, {}),
    ('gamma', 'render.postprocess.basic.output.gamma', 1.0, 2.6, {}),
    ('bloom', 'render.postprocess.bloom.enabled', False, True, {}),
    ('bloomStrength', 'render.postprocess.bloom.strength', 0.2, 2.0,
     {'render.postprocess.bloom.enabled': True}),
    ('grayscale', 'render.postprocess.basic.grayscale', 0, 1, {}),
    ('inversion', 'render.postprocess.basic.inversion', False, True, {}),
]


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
    # launch-ok: an automation harness that prints its own step log; ./ya never reaches it
    result = subprocess.run(
        [str(ROOT / 'ya'), 'shot', 'PerfLab', '--scene', scene,
         '--out', out, '--frame', '60'],
        capture_output=True, text=True)
    for line in result.stdout.splitlines():
        if line.startswith('shot:') and 'mean=' in line:
            return float(line.split('mean=')[1].split()[0])
    return None


def main():
    scene = 'Content/Scenes/Lights_50.scene.json'
    lo, hi = 0, len(PROBES)
    for argument in sys.argv[1:]:
        if argument.startswith('--probes='):
            lo, hi = (int(part) for part in argument.split('=', 1)[1].split(':'))
        else:
            scene = argument

    # One run at a time: two audits share the same Runtime.json and the same backup,
    # and interleaved writes produce numbers that look plausible and mean nothing.
    lock = Path('/tmp/switch_audit.lock')
    try:
        lock.unlink()
    except FileNotFoundError:
        pass
    try:
        lock.touch(exist_ok=False)
    except FileExistsError:
        print('another switch audit is running')
        return 2

    shutil.copyfile(CFG, BAK)
    TSV.write_text('setting\ta\tb\tmean_a\tmean_b\tchanged\n')
    rows = []
    try:
        for name, key, a, b, prerequisites in PROBES[lo:hi]:
            prereq = dict(prerequisites)
            if key.startswith('render.deferred.shadow.'):
                prereq.setdefault(CASCADE_PREREQUISITE, 4)
            apply(prereq, key, a)
            mean_a = render(name, 'a', scene)
            apply(prereq, key, b)
            mean_b = render(name, 'b', scene)
            row = {'setting': name, 'a': a, 'b': b, 'mean_a': mean_a,
                   'mean_b': mean_b, 'changed': mean_a != mean_b}
            rows.append(row)
            flag = 'yes' if row['changed'] else 'NO'
            with TSV.open('a') as handle:
                handle.write(
                    f"{name}\t{a}\t{b}\t{mean_a}\t{mean_b}\t{flag}\n")
    finally:
        shutil.copyfile(BAK, CFG)
        try:
            lock.unlink()
        except FileNotFoundError:
            pass
    print(TSV.read_text())
    return 0 if all(row['changed'] for row in rows) else 1


if __name__ == '__main__':
    raise SystemExit(main())
