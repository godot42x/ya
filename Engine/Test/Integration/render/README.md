# Render measurement scripts

Every script here answers one question and prints numbers; none of them is a build step.
They all run the engine through `--automation-config` and a fixed capture frame, so the same
command produces the same image.

## Shadow

| script | question it answers |
| --- | --- |
| `bias_margin_probe.py` | how much of the shipped shadow bias is margin vs load-bearing, and what the acne floor is (R-05) |
| `path_parity_probe.py` | **does one `ShadowSettings` mean one thing on all three shading paths** -- the deferred pipeline and both forward shaders -- measured as the shadow footprint each produces (W4 / task-12 acceptance) |
| `run_point_shadow_parity.py` | point-shadow cube-array behaviour across backends |

`path_parity_probe.py` is the acceptance gate for anything that changes how a shadow is
sampled: it renders the same scene four times (`{deferred,forward} x {shadows on, shadows off}`)
and reports the shadow footprint, self-shadowing on open ground at two thresholds, and the
ratio between the paths. Two things about it are load-bearing:

* the pipeline is switched through the automation document (`smoke.renderPipeline.target`), set
  at host tick 1, so a whole capture runs in one strategy;
* it reads the `render pipeline switch to <Name>` line out of each log and warns when the
  requested pipeline is not the one that rendered. Without that the two runs could be the same
  pipeline and every comparison would "agree" for the wrong reason.

It forces `--log-level=info` for that reason (the default `warn` hides the line).

```bash
uv run --python 3.12 python Engine/Test/Integration/render/path_parity_probe.py \
    --scene Example/HelloMaterial/Content/Scenes/ShadowStability.scene.json \
    --runtime-bin build/macosx/arm64/release/ya-runtime --out /tmp/path-parity
# --filter hard removes PCF from both paths: any residual ratio is then a value difference
# rather than a filtering difference.
# --lights point|spot measures another light class (R-05b/R-05c). The "shadows off" frame is
#   produced by switching off exactly that class, so nothing else in the shading changes.
# --bias-texels / --normal-bias-texels override the slack and the offset, which is how a
#   before/after is taken on ONE binary: the point path's old behaviour is 61 texel on
#   PointShadowParity (its clamp stood for ~1.2 world units there).
```

Point-light baseline (2026-11-04, `PointShadowParity`, 2 omni lights at farPlane 45, 512 faces):

Baselines (2026-11-04, `ShadowStability`, Medium/1024/2 cascades, 0.05/1.5 texel):

| filter | deferred shadow px | forward shadow px | ratio |
| --- | --- | --- | --- |
| PCF_Low, before the forward path had any filtering | 44,312 | 38,707 | 0.8735 |
| PCF_Low, after the shared `Common/ShadowPcf.slang` | 44,312 | 44,282 | **0.999** |
| Hard (single tap on both paths) | 38,731 | 38,707 | 0.999 |

## Others

`run_aa_mode_parity.py`, `run_backend_parity.py`, `run_bench_abba.py`,
`run_display_compose_parity.py`, `run_forward_taa_history.py`, `run_ssao_blur_parity.py`,
`run_taa_parity.py`, `pose_matched_probe.py`, `smoke_runtime.py`, `verify_*.py`: see each
script`s own docstring for what it measures and which plan line owns it.

One of them is worth naming here because it locks a rule rather than a picture:
`verify_backend_restart.py` asserts that a backend change is a restart, not an in-place switch.
It records a backend through the live `set_render_api`, checks the answer is `restart_required`
with the running backend echoed back, checks the key reached `Engine/Saved/Config/Runtime.json`,
then launches again and checks the device banner that came up belongs to the recorded backend
and the other backend's banner is absent. That banner pair is the one claim an exit code cannot
fake. It needs a built editor and a desktop session; it restores `render.apiRequested` when done;
`--selftest` checks the checks themselves against fabricated answers and needs neither.
