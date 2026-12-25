#version 450

struct UiInstance {
  vec4 rect;    // x, y, w, h (physical px)
  vec4 clip;    // x, y, w, h (physical px)
  vec4 radii;   // tl, tr, br, bl  OR  p0.xy, p1.xy  OR  mascot gaze/hop/blink
  vec4 color;   // primary RGBA  OR  mascot (id, time, mood, dark)
  vec4 color2;  // border / gradient end / hatch stripe / p2.xy / mascot (breath, tilt, happy, hover)
  vec4 uv;      // glyph uv  OR  arc (start, sweep)  OR  hatch (period, duty, angle)  OR  dash (dash, gap, phase)
  vec4 params;  // x=kind, y=border_or_thickness, z=blur_or_radius_or_gamma, w=opacity_mul
};

layout(std430, set = 0, binding = 0) readonly buffer InstanceBuffer {
  UiInstance instances[];
};

layout(push_constant) uniform PushConstants {
  vec4 viewport;     // xy = width, height; z = target_is_srgb (0 or 1); w = dpr
  vec4 windowShape;  // x = corner_radius_px; y = mask_pass (>0.5 for window corner mask)
} pc;

layout(location = 0) out vec2 vLocalPos;
layout(location = 1) out vec2 vLocalUv;
layout(location = 2) flat out vec2 vSize;
layout(location = 3) flat out vec4 vClip;
layout(location = 4) flat out vec4 vRadii;
layout(location = 5) flat out vec4 vColor;
layout(location = 6) flat out vec4 vColor2;
layout(location = 7) flat out vec4 vUv;
layout(location = 8) flat out vec4 vParams;

const vec2 kCorners[6] = vec2[6](
  vec2(0.0, 0.0),
  vec2(1.0, 0.0),
  vec2(1.0, 1.0),
  vec2(0.0, 0.0),
  vec2(1.0, 1.0),
  vec2(0.0, 1.0)
);

void main() {
  vec2 corner = kCorners[gl_VertexIndex];
  if (pc.windowShape.y > 0.5) {
    gl_Position = vec4(corner * 2.0 - 1.0, 0.0, 1.0);
    vLocalPos = corner * pc.viewport.xy;
    vLocalUv = corner;
    vSize = pc.viewport.xy;
    vClip = vec4(0.0, 0.0, pc.viewport.xy);
    vRadii = vec4(pc.windowShape.x);
    vColor = vec4(0.0);
    vColor2 = vec4(0.0);
    vUv = vec4(0.0);
    vParams = vec4(11.0, 0.0, 0.0, 1.0);
    return;
  }

  UiInstance inst = instances[gl_InstanceIndex];
  vec2 px = inst.rect.xy + corner * inst.rect.zw;
  vec2 ndc = (px / pc.viewport.xy) * 2.0 - 1.0;

  gl_Position = vec4(ndc, 0.0, 1.0);
  vLocalPos = corner * inst.rect.zw;
  vLocalUv = corner;
  vSize = inst.rect.zw;
  vClip = inst.clip;
  vRadii = inst.radii;
  vColor = inst.color;
  vColor2 = inst.color2;
  vUv = inst.uv;
  vParams = inst.params;
}
