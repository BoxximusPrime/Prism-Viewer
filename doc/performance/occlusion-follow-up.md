# Occlusion culling follow up

Occlusion culling is working in the live viewer. There may be further opportunities to improve rejection coverage and CPU cost; leave that tuning for a later performance pass.

The November 6, 2026 wall-facing capture contained 294 frames over 2.44 seconds with a stationary camera:

- Occlusion removed 387 of 722 camera-frustum survivors (54%), leaving 335 instances.
- It rejected 1,157 potential draw calls per frame, with 1,069 still submitted. That is about 52% of the combined draw workload, inferred from the counters.
- Culling cost 0.155 ms median and 0.228 ms p99. Every captured frame reused existing coverage.

The remaining instances may include hidden geometry retained by conservative bounds or incomplete coverage. Aggregate counters do not identify those objects or prove that they can safely be culled. This capture also does not measure net speedup or moving-camera rebuild cost.

When revisiting this:

- Identify why objects survive: bounds, clipping, blocker eligibility, coverage gaps or work limits. Use that evidence to decide whether tighter bounds or better occluder selection would help.
- Profile the cached culling path to see whether its CPU cost can be reduced.
- Compare full-length captures of the same view with culling enabled and `--no-occlusion`; measure camera movement separately.

Preserve conservative visibility and independent reflection-probe visibility. Future shadow passes need their own caster visibility; objects hidden from the camera can still cast visible shadows.

Evidence: [live capture analysis](2026-11-06-live-occlusion-audit.json), [implementation and verification](2026-11-06-occlusion-culling.json).
