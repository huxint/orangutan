#version 450

layout(set = 0, binding = 1) uniform sampler2D uGlyphAtlas;

layout(push_constant) uniform PushConstants {
  vec4 viewport;     // xy = width, height; z = target_is_srgb; w = dpr
  vec4 windowShape;  // x = corner_radius_px; y = mask_pass (>0.5 for window corner mask)
} pc;

layout(location = 0) in vec2 vLocalPos;
layout(location = 1) in vec2 vLocalUv;
layout(location = 2) flat in vec2 vSize;
layout(location = 3) flat in vec4 vClip;
layout(location = 4) flat in vec4 vRadii;
layout(location = 5) flat in vec4 vColor;
layout(location = 6) flat in vec4 vColor2;
layout(location = 7) flat in vec4 vUv;
layout(location = 8) flat in vec4 vParams;

layout(location = 0) out vec4 outColor;

vec3 srgbToLinear(vec3 c) {
  vec3 low = c / 12.92;
  vec3 high = pow((c + 0.055) / 1.055, vec3(2.4));
  return mix(low, high, step(vec3(0.04045), c));
}

// ============================================================================
// 2D UI Analytical SDF Primitives
// ============================================================================

float sdRoundedBox(vec2 p, vec2 b, vec4 radii) {
  float r_right = (p.y > 0.0) ? radii.z : radii.y;
  float r_left  = (p.y > 0.0) ? radii.w : radii.x;
  float r = (p.x > 0.0) ? r_right : r_left;
  r = min(r, min(b.x, b.y));
  vec2 q = abs(p) - b + vec2(r);
  return min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - r;
}

float sdSegment(vec2 p, vec2 a, vec2 b) {
  vec2 pa = p - a;
  vec2 ba = b - a;
  float h = clamp(dot(pa, ba) / max(dot(ba, ba), 1e-6), 0.0, 1.0);
  return length(pa - ba * h);
}

float sdTriangle(vec2 p, vec2 p0, vec2 p1, vec2 p2) {
  vec2 e0 = p1 - p0;
  vec2 e1 = p2 - p1;
  vec2 e2 = p0 - p2;
  vec2 v0 = p - p0;
  vec2 v1 = p - p1;
  vec2 v2 = p - p2;
  vec2 pq0 = v0 - e0 * clamp(dot(v0, e0) / max(dot(e0, e0), 1e-6), 0.0, 1.0);
  vec2 pq1 = v1 - e1 * clamp(dot(v1, e1) / max(dot(e1, e1), 1e-6), 0.0, 1.0);
  vec2 pq2 = v2 - e2 * clamp(dot(v2, e2) / max(dot(e2, e2), 1e-6), 0.0, 1.0);
  float s = sign(e0.x * e2.y - e0.y * e2.x);
  vec2 d = min(min(
    vec2(dot(pq0, pq0), s * (v0.x * e0.y - v0.y * e0.x)),
    vec2(dot(pq1, pq1), s * (v1.x * e1.y - v1.y * e1.x))),
    vec2(dot(pq2, pq2), s * (v2.x * e2.y - v2.y * e2.x)));
  return -sqrt(d.x) * sign(d.y);
}

float sdArc(vec2 p, float radius, float startAngle, float sweepAngle, float halfThick) {
  if (sweepAngle < 0.0) {
    startAngle += sweepAngle;
    sweepAngle = -sweepAngle;
  }
  const float TWO_PI = 6.28318530718;
  float lenP = length(p);
  if (sweepAngle >= TWO_PI - 1e-4) {
    return abs(lenP - radius) - halfThick;
  }
  float ang = (lenP > 1e-6) ? atan(p.y, p.x) : startAngle;
  float halfSweep = sweepAngle * 0.5;
  float rel = ang - startAngle - halfSweep;
  rel = mod(rel + 3.14159265359, TWO_PI) - 3.14159265359;
  if (abs(rel) <= halfSweep) {
    return abs(lenP - radius) - halfThick;
  }
  vec2 e0 = vec2(cos(startAngle), sin(startAngle)) * radius;
  vec2 e1 = vec2(cos(startAngle + sweepAngle), sin(startAngle + sweepAngle)) * radius;
  return min(length(p - e0), length(p - e1)) - halfThick;
}

float sdEllipse2(vec2 p, vec2 r) {
  vec2 q = p / max(r, vec2(1e-4));
  float k0 = length(q);
  float k1 = length(p / max(r * r, vec2(1e-4)));
  return k0 * (k0 - 1.0) / max(k1, 1e-5);
}

float smin2(float a, float b, float k) {
  float h = clamp(0.5 + 0.5 * (b - a) / max(k, 1e-4), 0.0, 1.0);
  return mix(b, a, h) - k * h * (1.0 - h);
}

float smax2(float a, float b, float k) {
  return -smin2(-a, -b, k);
}

float sdHeart2(vec2 q) {
  q.x = abs(q.x);
  if (q.y + q.x > 1.0) {
    return length(q - vec2(0.25, 0.75)) - 0.35355339;
  }
  vec2 m = q - 0.5 * max(q.x + q.y, 0.0);
  return sqrt(min(dot(q - vec2(0.0, 1.0), q - vec2(0.0, 1.0)), dot(m, m))) * sign(q.x - q.y);
}

float sdRefreshHalf(vec2 q, float halfS) {
  float a = sdArc(q, 7.0, -2.55, 2.25, halfS);
  vec2 tip = vec2(6.69, -2.07);
  float w1 = sdSegment(q, tip, vec2(7.7, -4.9)) - halfS;
  float w2 = sdSegment(q, tip, vec2(4.0, -3.7)) - halfS;
  return min(a, min(w1, w2));
}

mat2 rot2(float a) {
  float c = cos(a);
  float s = sin(a);
  return mat2(c, -s, s, c);
}

// Premultiplied-correct layer composite: src over dst.
vec4 blendOver(vec4 dst, vec4 src) {
  float outA = src.a + dst.a * (1.0 - src.a);
  vec3 outRgb = (outA > 0.0001)
      ? (src.rgb * src.a + dst.rgb * dst.a * (1.0 - src.a)) / outA
      : vec3(0.0);
  return vec4(outRgb, outA);
}

// ============================================================================
// Animated 2D Analytical-SDF Vector Mascots (kind == 7)
// Combinatorial procedural silhouettes (8 shapes x 9 studio palettes x 8 SDF
// accessories x 6 motion personalities) with directional warmth, optical-LOD
// rim sheen, expressions, blinking eyes, and cursor gaze tracking — razor-sharp
// from 18px badges to 128px hero portraits.
// ============================================================================

void applyMascotPalette(int palId,
                        inout vec3 bodyCol,
                        inout vec3 hiCol,
                        inout vec3 loCol,
                        inout bool luminousEyes) {
  if (palId == 1) {
    // Tangerine
    bodyCol = vec3(0.941, 0.439, 0.224);
    hiCol   = vec3(0.992, 0.608, 0.376);
    loCol   = vec3(0.804, 0.306, 0.141);
    luminousEyes = false;
  } else if (palId == 2) {
    // Amber
    bodyCol = vec3(0.933, 0.690, 0.165);
    hiCol   = vec3(0.996, 0.835, 0.380);
    loCol   = vec3(0.792, 0.525, 0.094);
    luminousEyes = false;
  } else if (palId == 3) {
    // Emerald
    bodyCol = vec3(0.255, 0.718, 0.510);
    hiCol   = vec3(0.443, 0.847, 0.651);
    loCol   = vec3(0.165, 0.549, 0.388);
    luminousEyes = false;
  } else if (palId == 4) {
    // Sky
    bodyCol = vec3(0.278, 0.569, 0.953);
    hiCol   = vec3(0.490, 0.745, 0.996);
    loCol   = vec3(0.184, 0.420, 0.812);
    luminousEyes = false;
  } else if (palId == 5) {
    // Coral
    bodyCol = vec3(0.882, 0.333, 0.275);
    hiCol   = vec3(0.969, 0.490, 0.408);
    loCol   = vec3(0.718, 0.220, 0.188);
    luminousEyes = true;
  } else if (palId == 6) {
    // Violet
    bodyCol = vec3(0.518, 0.388, 0.925);
    hiCol   = vec3(0.678, 0.557, 0.988);
    loCol   = vec3(0.396, 0.271, 0.788);
    luminousEyes = true;
  } else if (palId == 7) {
    // Teal
    bodyCol = vec3(0.118, 0.710, 0.651);
    hiCol   = vec3(0.325, 0.855, 0.796);
    loCol   = vec3(0.067, 0.533, 0.494);
    luminousEyes = false;
  } else if (palId == 8) {
    // Rose
    bodyCol = vec3(0.902, 0.365, 0.553);
    hiCol   = vec3(0.980, 0.553, 0.698);
    loCol   = vec3(0.745, 0.239, 0.420);
    luminousEyes = true;
  } else if (palId == 9) {
    // Slate
    bodyCol = vec3(0.373, 0.439, 0.541);
    hiCol   = vec3(0.541, 0.612, 0.722);
    loCol   = vec3(0.251, 0.306, 0.396);
    luminousEyes = true;
  }
}

vec4 shadeMascot2D() {
  int id       = int(vColor.x + 0.5);
  float time   = vColor.y;
  int mood     = int(vColor.z + 0.5);
  float isDark = vColor.w;

  int palId    = int(vParams.y + 0.5);
  int accId    = int(vParams.z + 0.5);
  int behId    = int(vUv.x + 0.5);

  float lookX  = vRadii.x;
  float lookY  = vRadii.y;
  float hopY   = vRadii.z;
  float blink  = clamp(vRadii.w, 0.0, 1.0);

  float breath = vColor2.x;
  float tilt   = vColor2.y;
  float happy  = clamp(vColor2.z, 0.0, 1.0);
  float hover  = clamp(vColor2.w, 0.0, 1.0);

  // Subtle motion energy scalar driven by behavior personality
  float energy = (behId == 2) ? 1.45 : ((behId == 3) ? 0.55 : ((behId == 4) ? 1.25 : ((behId == 5) ? 1.35 : 1.0)));

  float minDim = max(min(vSize.x, vSize.y), 12.0);
  float px = 2.0 / minDim;
  float aa = px * 0.62;

  // Optical sizing LODs: iconic simplicity at 18-28px, delicate craft details at 36-72px+
  float detailVis = smoothstep(24.0, 42.0, minDim);
  float heroVis   = smoothstep(38.0, 56.0, minDim);

  // Normalized coordinates [-1, 1] with +Y upward
  vec2 p = (vLocalUv * 2.0 - 1.0) * vec2(1.0, -1.0);

  vec4 outCol = vec4(0.0);

  // Soft grounding shadow on larger hero portraits (>= 44px)
  float shadowVis = smoothstep(42.0, 64.0, minDim);
  if (shadowVis > 0.001) {
    float sScale = 1.0 - clamp(hopY * 1.4, 0.0, 0.35);
    float dSh = sdEllipse2(p - vec2(0.0, -0.78), vec2(0.46 * sScale, 0.075 * sScale));
    float shCov = 1.0 - smoothstep(-0.08, 0.16, dSh);
    float shAlpha = shCov * shadowVis * mix(0.11, 0.34, isDark) * (1.0 - clamp(hopY * 2.0, 0.0, 0.5));
    outCol = vec4(vec3(0.05, 0.07, 0.13), shAlpha);
  }

  // Apply hop + breathing squash-and-stretch + playful 2D tilt
  vec2 q = p - vec2(0.0, hopY);
  float sy = 1.0 + breath * 0.036;
  float sx = 1.0 - breath * 0.022;
  q.y = -0.68 + (q.y + 0.68) / sy;
  q.x /= sx;

  vec2 pivot = vec2(0.0, -0.14);
  q = rot2(tilt) * (q - pivot) + pivot;

  float dBody = 10.0;
  vec3 bodyCol = vec3(0.941, 0.439, 0.224);
  vec3 hiCol   = vec3(0.992, 0.608, 0.376);
  vec3 loCol   = vec3(0.804, 0.306, 0.141);
  bool luminousEyes = false;
  vec2 eyeBase = vec2(0.20, -0.06);
  vec2 eyeRad  = vec2(0.070, 0.102);
  float crownY = 0.41;

  // Primary silhouette-intrinsic inner accent (inner ear, dewdrop, gloss, crest, shimmer)
  float dAccent = 10.0;
  vec3 accentCol = vec3(1.0);
  float accentAlpha = 0.0;
  bool accentMaskBody = true;

  // Secondary micro-accent (soft belly/chest glow)
  float dAccent2 = 10.0;
  vec3 accent2Col = vec3(1.0);
  float accent2Alpha = 0.0;

  // Step 1: Select silhouette default palette first, then honor explicit palette override
  int defaultPal = 1;
  if (id == 1) defaultPal = 2;
  else if (id == 2) defaultPal = 3;
  else if (id == 3) defaultPal = 4;
  else if (id == 4) defaultPal = 5;
  else if (id == 5) defaultPal = 6;
  else if (id == 6) defaultPal = 7;
  else if (id == 7) defaultPal = 8;
  applyMascotPalette((palId >= 1 && palId <= 9) ? palId : defaultPal, bodyCol, hiCol, loCol, luminousEyes);
  vec3 eyeCol = luminousEyes ? vec3(0.996, 0.994, 0.985) : vec3(0.104, 0.114, 0.160);

  // Step 2: Evaluate silhouette SDF and silhouette-coordinated inner markings
  if (id == 0) {
    // 0: SPROUT / BUDDY — Plump rounded buddy with soft side ears
    eyeBase = vec2(0.205, -0.075);
    eyeRad  = vec2(0.070, 0.102);
    crownY  = 0.41;

    float head = sdEllipse2(q - vec2(0.0, -0.11), vec2(0.575, 0.535));
    float ears = length(vec2(abs(q.x) - 0.515, q.y - 0.015)) - 0.158;
    dBody = smin2(head, ears, 0.065);

    dAccent2 = sdEllipse2(q - vec2(0.0, -0.35), vec2(0.30, 0.17));
    accent2Col = mix(hiCol, vec3(1.0), 0.45);
    accent2Alpha = 0.20 * detailVis;
  } else if (id == 1) {
    // 1: FOX — Alert fox/cat silhouette with softly twitching ears
    eyeBase = vec2(0.200, -0.090);
    eyeRad  = vec2(0.068, 0.100);
    crownY  = 0.35;

    float head = sdEllipse2(q - vec2(0.0, -0.14), vec2(0.565, 0.505));
    float cheeks = sdEllipse2(vec2(abs(q.x) - 0.44, q.y + 0.19), vec2(0.17, 0.125));
    vec2 eq = vec2(abs(q.x), q.y);
    float earTwitch = (sin(time * (2.1 * energy) + 0.8) * (0.025 * energy) + hover * 0.05) * smoothstep(0.15, 0.65, eq.y);
    vec2 eqRot = rot2(-earTwitch) * (eq - vec2(0.32, 0.20)) + vec2(0.32, 0.20);
    float ear = sdTriangle(eqRot, vec2(0.155, 0.22), vec2(0.535, 0.06), vec2(0.495, 0.655)) - 0.052;
    dBody = smin2(smin2(head, cheeks, 0.095), ear, 0.065);

    dAccent = sdTriangle(eqRot, vec2(0.265, 0.25), vec2(0.445, 0.18), vec2(0.440, 0.495)) - 0.022;
    accentCol = mix(hiCol, vec3(1.0, 0.97, 0.90), 0.62);
    accentAlpha = 0.88;
    accentMaskBody = true;

    dAccent2 = sdEllipse2(q - vec2(0.0, -0.34), vec2(0.28, 0.15));
    accent2Col = mix(hiCol, vec3(1.0), 0.55);
    accent2Alpha = 0.22 * detailVis;
  } else if (id == 2) {
    // 2: CLOUD — Harmonious 5-lobe fluffy puff with tiny bobbing dew bud
    eyeBase = vec2(0.192, -0.070);
    eyeRad  = vec2(0.068, 0.098);
    crownY  = 0.48;

    float core  = length(q - vec2(0.0, -0.09)) - 0.44;
    float crown = length(q - vec2(0.0,  0.24)) - 0.34;
    float upS   = length(vec2(abs(q.x) - 0.33, q.y - 0.06)) - 0.295;
    float loS   = length(vec2(abs(q.x) - 0.33, q.y + 0.22)) - 0.290;
    float base  = length(q - vec2(0.0, -0.31)) - 0.34;
    dBody = smin2(smin2(core, crown, 0.10), smin2(upS, loS, 0.10), 0.11);
    dBody = smin2(dBody, base, 0.10);

    if (accId == 0) {
      vec2 dp = q - vec2(0.29, 0.43 + sin(time * (2.9 * energy) + 0.7) * 0.022);
      dp = rot2(-0.42 + sin(time * 2.5) * 0.07) * dp;
      dAccent = sdEllipse2(dp, vec2(0.085, 0.125));
      accentCol = mix(hiCol, vec3(1.0), 0.46);
      accentAlpha = 0.94;
      accentMaskBody = false;
    }

    dAccent2 = sdEllipse2(q - vec2(-0.10, 0.26), vec2(0.18, 0.10));
    accent2Col = mix(hiCol, vec3(1.0), 0.55);
    accent2Alpha = 0.24 * detailVis;
  } else if (id == 3) {
    // 3: DROPLET — Graceful water-droplet with luminous specular crescent
    eyeBase = vec2(0.188, -0.135);
    eyeRad  = vec2(0.068, 0.098);
    crownY  = 0.50;

    vec2 fq = q;
    fq.x -= sin(time * (2.5 * energy) + 1.1) * 0.032 * smoothstep(0.05, 0.65, q.y);
    float base = sdEllipse2(fq - vec2(0.0, -0.19), vec2(0.545, 0.505));
    float tip  = sdTriangle(fq, vec2(-0.39, -0.06), vec2(0.39, -0.06), vec2(0.0, 0.655)) - 0.085;
    dBody = smin2(base, tip, 0.15);

    vec2 gp = fq - vec2(-0.07, -0.12);
    float gArc = sdArc(gp, 0.365, 2.08, 0.76, 0.034);
    float gDot = length(fq - vec2(-0.425, -0.175)) - 0.033;
    dAccent = min(gArc, gDot);
    accentCol = mix(hiCol, vec3(1.0), 0.72);
    accentAlpha = mix(0.42, 0.68, detailVis);
    accentMaskBody = true;
  } else if (id == 4) {
    // 4: SHIELD — Sculpted stone shield guardian with forehead diamond crest
    eyeBase = vec2(0.185, -0.125);
    eyeRad  = vec2(0.070, 0.106);
    crownY  = 0.48;

    float stone = sdTriangle(q, vec2(-0.53, -0.45), vec2(0.53, -0.45), vec2(0.0, 0.50)) - 0.20;
    float baseCushion = sdEllipse2(q - vec2(0.0, -0.34), vec2(0.49, 0.26));
    dBody = smin2(stone, baseCushion, 0.085);

    vec2 cp = q - vec2(0.0, 0.245);
    dAccent = sdRoundedBox(rot2(0.78539816) * cp, vec2(0.068, 0.068), vec4(0.025));
    accentCol = mix(hiCol, vec3(1.0), 0.52);
    accentAlpha = mix(0.48, 0.72, detailVis);
    accentMaskBody = true;
  } else if (id == 5) {
    // 5: SPARK — Rounded squircle with twin bouncy tufts
    eyeBase = vec2(0.198, -0.075);
    eyeRad  = vec2(0.070, 0.106);
    crownY  = 0.38;

    float sq = sdRoundedBox(q - vec2(0.0, -0.12), vec2(0.555, 0.495), vec4(0.30));
    vec2 tq = vec2(abs(q.x) - 0.235, q.y - 0.365);
    tq = rot2(-0.24 + sin(time * (3.4 * energy) + 0.5) * (0.085 * energy)) * tq;
    float tufts = sdEllipse2(tq, vec2(0.115, 0.165));
    dBody = smin2(sq, tufts, 0.085);

    dAccent = sdEllipse2(q - vec2(0.0, 0.21), vec2(0.19, 0.075));
    accentCol = mix(hiCol, vec3(1.0), 0.52);
    accentAlpha = 0.28 * detailVis;
    accentMaskBody = true;

    dAccent2 = sdEllipse2(q - vec2(0.0, -0.36), vec2(0.28, 0.14));
    accent2Col = mix(hiCol, vec3(1.0), 0.38);
    accent2Alpha = 0.20 * detailVis;
  } else if (id == 6) {
    // 6: OWL — Wise round owl silhouette with twin angled feather ear-tufts & chest plumage
    eyeBase = vec2(0.205, -0.060);
    eyeRad  = vec2(0.076, 0.106);
    crownY  = 0.38;

    float body = sdEllipse2(q - vec2(0.0, -0.13), vec2(0.565, 0.545));
    vec2 oq = vec2(abs(q.x), q.y);
    float tuftSway = sin(time * (2.3 * energy) + 0.4) * 0.03;
    vec2 oqRot = rot2(-0.34 - tuftSway) * (oq - vec2(0.34, 0.34));
    float tuft = sdEllipse2(oqRot, vec2(0.105, 0.225));
    float wing = sdEllipse2(vec2(abs(q.x) - 0.50, q.y + 0.23), vec2(0.135, 0.225));
    dBody = smin2(smin2(body, tuft, 0.075), wing, 0.08);

    // Subtle owl chest plumage oval & gentle brow mask
    dAccent = sdEllipse2(q - vec2(0.0, -0.39), vec2(0.29, 0.19));
    accentCol = mix(hiCol, vec3(1.0), 0.55);
    accentAlpha = 0.36;
    accentMaskBody = true;

    dAccent2 = sdEllipse2(vec2(abs(q.x) - 0.205, q.y + 0.060), vec2(0.155, 0.145));
    accent2Col = mix(hiCol, vec3(1.0), 0.42);
    accent2Alpha = 0.26 * detailVis;
  } else {
    // 7: STAR — Plush rounded 5-point star buddy
    eyeBase = vec2(0.185, -0.085);
    eyeRad  = vec2(0.068, 0.098);
    crownY  = 0.46;

    vec2 sq = q - vec2(0.0, -0.07);
    float ang = atan(sq.y, sq.x) - 1.57079633;
    float sec = 1.25663706;  // 2*pi/5
    float a = mod(ang + sec * 0.5, sec) - sec * 0.5;
    vec2 sp = length(sq) * vec2(cos(a), abs(sin(a)));
    float lobe = sdEllipse2(sp - vec2(0.31, 0.0), vec2(0.28, 0.175));
    float core = length(sq) - 0.43;
    dBody = smin2(core, lobe, 0.115);

    dAccent2 = length(sq - vec2(0.0, 0.04)) - 0.30;
    accent2Col = mix(hiCol, vec3(1.0), 0.50);
    accent2Alpha = 0.24 * detailVis;
  }

  // Rich directional studio shading (warm sunlit upper-left, saturated deeper lower-right)
  float lightAxis = clamp((q.y * 0.78 - q.x * 0.42 + 0.62) * 0.72, 0.0, 1.0);
  vec3 shadedBody = mix(loCol, bodyCol, smoothstep(0.0, 0.52, lightAxis));
  shadedBody = mix(shadedBody, hiCol, smoothstep(0.45, 1.0, lightAxis) * 0.62);

  // Subtle top-left inner rim specular sheen (optical LOD)
  vec2 radial = normalize(q - vec2(0.0, -0.10) + vec2(1e-4));
  float rimDir = clamp(dot(radial, normalize(vec2(-0.52, 0.85))), 0.0, 1.0);
  float rimBand = smoothstep(-0.14, -0.028, dBody) * (1.0 - smoothstep(-0.028, 0.005, dBody));
  shadedBody = mix(shadedBody, mix(hiCol, vec3(1.0), 0.42), rimBand * rimDir * mix(0.22, 0.44, detailVis));

  // Crisp silhouette edge separation on both pure-white Light and deep-slate Dark canvases
  float edgeBand = smoothstep(-px * 2.2, -px * 0.25, dBody);
  vec3 edgeTarget = mix(loCol * 0.84, mix(loCol * 0.78, hiCol * 1.06, clamp(radial.y * 0.5 + 0.5, 0.0, 1.0)), isDark);
  shadedBody = mix(shadedBody, edgeTarget, edgeBand * mix(0.36, 0.28, isDark));

  // Gentle vibrancy lift on hover
  shadedBody = mix(shadedBody, min(shadedBody * 1.07 + vec3(0.025), vec3(1.0)), hover);

  // Main silhouette body
  float bodyCov = 1.0 - smoothstep(-aa, aa, dBody);
  if (bodyCov > 0.001) {
    outCol = blendOver(outCol, vec4(shadedBody, bodyCov));
  }

  // Secondary soft body glow/patch (masked inside silhouette)
  if (accent2Alpha > 0.002 && dAccent2 < 5.0 && bodyCov > 0.001) {
    float a2Cov = (1.0 - smoothstep(-0.04, 0.08, dAccent2)) * bodyCov;
    if (a2Cov > 0.001) {
      outCol = blendOver(outCol, vec4(accent2Col, a2Cov * accent2Alpha));
    }
  }

  // Primary silhouette accent
  if (dAccent < 5.0 && accentAlpha > 0.002) {
    float aCov = 1.0 - smoothstep(-aa, aa, dAccent);
    float mask = accentMaskBody ? bodyCov : 1.0;
    if (aCov * mask > 0.001) {
      outCol = blendOver(outCol, vec4(accentCol, aCov * mask * accentAlpha));
    }
  }

  // Expressive animated eyes (2D cursor gaze + blink + mood + happy squint)
  vec2 gaze = vec2(clamp(lookX, -1.0, 1.0) * 0.072, -clamp(lookY, -1.0, 1.0) * 0.048);
  if (mood == 1) {
    gaze += vec2(sin(time * 1.9) * 0.052, 0.045);
  } else if (mood == 2) {
    gaze += vec2(sin(time * 3.6) * 0.042, 0.0);
  }

  vec2 eL = q - (vec2(-eyeBase.x, eyeBase.y) + gaze);
  vec2 eR = q - (vec2( eyeBase.x, eyeBase.y) + gaze);

  float dEye = 10.0;
  if (happy > 0.30) {
    float arcR = eyeRad.x * 1.15;
    float arcThick = max(0.025, px * 1.12);
    float aL = sdArc(eL - vec2(0.0, -0.025), arcR, 0.35, 2.44, arcThick);
    float aR = sdArc(eR - vec2(0.0, -0.025), arcR, 0.35, 2.44, arcThick);
    dEye = min(aL, aR);
  } else {
    float openH = mix(eyeRad.y, max(0.017, px * 0.72), blink);
    float openW = mix(eyeRad.x, eyeRad.x * 1.18, blink);
    float dL = sdEllipse2(eL, vec2(openW, openH));
    float dR = sdEllipse2(eR, vec2(openW, openH));
    if (mood == 3) {
      float browL = (eL.y + eL.x * 0.11) - (openH * 0.56);
      float browR = (eR.y - eR.x * 0.11) - (openH * 0.56);
      dL = max(dL, browL);
      dR = max(dR, browR);
    }
    dEye = min(dL, dR);
  }

  float eyeCov = (1.0 - smoothstep(-aa, aa, dEye)) * bodyCov;
  if (eyeCov > 0.001) {
    outCol = blendOver(outCol, vec4(eyeCol, eyeCov));
  }

  // Crisp optical-LOD eye catchlights (dual glint on dark eyes; subtle tint shimmer on luminous eyes)
  if (happy <= 0.30 && blink < 0.35 && detailVis > 0.05) {
    float openFactor = (1.0 - blink * 2.6) * detailVis;
    if (!luminousEyes) {
      vec2 g1 = vec2(-0.021, 0.033);
      float dG1 = min(length(eL - g1), length(eR - g1)) - 0.022;
      float g1Cov = (1.0 - smoothstep(-aa, aa, dG1)) * eyeCov * openFactor;
      if (g1Cov > 0.001) {
        outCol = blendOver(outCol, vec4(vec3(1.0), g1Cov * 0.90));
      }
      if (heroVis > 0.05) {
        vec2 g2 = vec2(0.020, -0.032);
        float dG2 = min(length(eL - g2), length(eR - g2)) - 0.011;
        float g2Cov = (1.0 - smoothstep(-aa, aa, dG2)) * eyeCov * openFactor * heroVis;
        if (g2Cov > 0.001) {
          outCol = blendOver(outCol, vec4(vec3(1.0), g2Cov * 0.58));
        }
      }
    } else if (heroVis > 0.05) {
      vec2 gSub = vec2(0.012, -0.028);
      float dGs = min(length(eL - gSub), length(eR - gSub)) - 0.024;
      float gsCov = (1.0 - smoothstep(-0.01, 0.03, dGs)) * eyeCov * openFactor * heroVis;
      if (gsCov > 0.001) {
        outCol = blendOver(outCol, vec4(hiCol, gsCov * 0.32));
      }
    }
  }

  // Minimalist restrained mouth expression on larger portraits (>= 40px)
  if (heroVis > 0.05 && bodyCov > 0.001) {
    vec2 mp = q - (vec2(0.0, eyeBase.y - 0.135) + gaze * 0.45);
    float mThick = max(0.016, px * 0.85);
    float dMouth = 10.0;
    if (happy > 0.25) {
      dMouth = sdArc(mp - vec2(0.0, 0.02), 0.072, -2.52, 1.90, mThick);
    } else if (mood == 1) {
      dMouth = abs(sdEllipse2(mp - vec2(0.015, -0.01), vec2(0.026, 0.022))) - mThick * 0.7;
    } else if (mood == 3) {
      dMouth = sdSegment(mp, vec2(-0.042, -0.01), vec2(0.042, -0.01)) - mThick * 0.85;
    } else {
      dMouth = sdArc(mp - vec2(0.0, 0.038), 0.068, -2.28, 1.42, mThick * 0.85);
    }
    float mCov = (1.0 - smoothstep(-aa, aa, dMouth)) * bodyCov * heroVis;
    if (mCov > 0.001) {
      outCol = blendOver(outCol, vec4(eyeCol, mCov * mix(0.62, 0.82, happy)));
    }
  }

  // Warm soft rosy cheeks (whisper-subtle at rest on hero portraits, blooming on hover/celebration)
  float cheekAmt = max(max(hover * 0.50, happy * 0.72), heroVis * 0.20);
  if (cheekAmt > 0.02 && detailVis > 0.05) {
    vec2 cPos = vec2(eyeBase.x + 0.135, eyeBase.y - 0.125) + gaze * 0.28;
    float dC = min(sdEllipse2(q - vec2(-cPos.x, cPos.y), vec2(0.088, 0.050)),
                   sdEllipse2(q - vec2( cPos.x, cPos.y), vec2(0.088, 0.050)));
    float cCov = (1.0 - smoothstep(-0.025, 0.055, dC)) * bodyCov * detailVis;
    if (cCov > 0.001) {
      vec3 blush = luminousEyes ? vec3(1.00, 0.78, 0.74) : vec3(1.00, 0.56, 0.58);
      outCol = blendOver(outCol, vec4(blush, cCov * cheekAmt * 0.48));
    }
  }

  // Step 3: Combinatorial Analytical-SDF Accessory / Headgear Layer (accId 1..7)
  if (accId == 1) {
    // 1: SPROUT — Swaying twin emerald sprout perched on crown
    float topY = min(crownY, 0.46);
    if (bodyCov > 0.001) {
      float dSock = sdEllipse2(q - vec2(0.0, topY - 0.015), vec2(0.115, 0.042));
      float sockCov = (1.0 - smoothstep(-0.02, 0.05, dSock)) * bodyCov;
      if (sockCov > 0.001) {
        outCol = blendOver(outCol, vec4(loCol * 0.78, sockCov * 0.40));
      }
    }
    vec2 sp = q - vec2(0.0, topY);
    sp = rot2(sin(time * (2.6 * energy) + 0.4) * (0.085 * energy) + tilt * 0.42) * sp;
    float stem = sdSegment(sp, vec2(0.0, -0.04), vec2(0.0, 0.185)) - 0.042;
    vec2 l1 = rot2(-0.56) * (sp - vec2(-0.15, 0.225));
    vec2 l2 = rot2( 0.50) * (sp - vec2( 0.15, 0.240));
    float leaf1 = sdEllipse2(l1, vec2(0.170, 0.080));
    float leaf2 = sdEllipse2(l2, vec2(0.160, 0.076));
    float dSp = smin2(stem, min(leaf1, leaf2), 0.032);
    float spCov = 1.0 - smoothstep(-aa, aa, dSp);
    if (spCov > 0.001) {
      float leafGrad = clamp((sp.y - 0.04) * 3.0, 0.0, 1.0);
      vec3 spCol = mix(vec3(0.184, 0.624, 0.392), vec3(0.365, 0.824, 0.545), leafGrad);
      outCol = blendOver(outCol, vec4(spCol, spCov));
    }
  } else if (accId == 2) {
    // 2: GLASSES — Studio round spectacles with bridge and subtle lens glint
    vec2 gCenter = vec2(0.0, eyeBase.y) + gaze * 0.65;
    vec2 gl = q - (gCenter + vec2(-eyeBase.x, 0.0));
    vec2 gr = q - (gCenter + vec2( eyeBase.x, 0.0));
    float lensR = 0.145;
    float frameHalf = max(0.022, px * 0.92);
    // Subtle translucent lens wash
    float dLens = min(length(gl) - (lensR - frameHalf), length(gr) - (lensR - frameHalf));
    float lensCov = (1.0 - smoothstep(-aa, aa, dLens)) * bodyCov;
    if (lensCov > 0.001) {
      float glint = smoothstep(0.03, 0.09, -gl.x + gl.y) + smoothstep(0.03, 0.09, -gr.x + gr.y);
      outCol = blendOver(outCol, vec4(vec3(0.95, 0.98, 1.0), lensCov * (0.14 + 0.16 * clamp(glint, 0.0, 1.0) * detailVis)));
    }
    float dRimL = abs(length(gl) - lensR) - frameHalf;
    float dRimR = abs(length(gr) - lensR) - frameHalf;
    float dBridge = sdSegment(q - gCenter, vec2(-eyeBase.x + lensR * 0.88, 0.015), vec2(eyeBase.x - lensR * 0.88, 0.015)) - frameHalf * 0.82;
    float dFrame = min(min(dRimL, dRimR), dBridge);
    float fCov = 1.0 - smoothstep(-aa, aa, dFrame);
    if (fCov > 0.001) {
      vec3 frameCol = luminousEyes ? vec3(0.96, 0.95, 0.94) : vec3(0.14, 0.15, 0.20);
      outCol = blendOver(outCol, vec4(frameCol, fCov * 0.94));
    }
  } else if (accId == 3) {
    // 3: VISOR — Sleek rounded studio visor band with translucent glass & diagonal highlight
    vec2 vp = q - (vec2(0.0, eyeBase.y + 0.01) + gaze * 0.55);
    float dVisor = sdRoundedBox(vp, vec2(0.38, 0.125), vec4(0.11));
    float vCov = (1.0 - smoothstep(-aa, aa, dVisor)) * bodyCov;
    if (vCov > 0.001) {
      vec3 glassBase = mix(vec3(0.11, 0.14, 0.22), vec3(0.18, 0.26, 0.40), smoothstep(-0.12, 0.12, vp.y));
      float sweepPos = sin(time * (1.2 * energy)) * 0.18;
      float streak = smoothstep(0.08, 0.0, abs((vp.x - vp.y * 0.85) - sweepPos));
      vec3 vCol = mix(glassBase, vec3(0.75, 0.92, 1.0), streak * 0.42 * detailVis);
      float topRim = smoothstep(-0.025, 0.0, dVisor) * smoothstep(0.0, 0.10, vp.y);
      vCol = mix(vCol, vec3(0.86, 0.95, 1.0), topRim * 0.55);
      outCol = blendOver(outCol, vec4(vCol, vCov * 0.62));
    }
    float dEdge = abs(dVisor) - max(0.016, px * 0.72);
    float eCov = (1.0 - smoothstep(-aa, aa, dEdge)) * bodyCov;
    if (eCov > 0.001) {
      outCol = blendOver(outCol, vec4(vec3(0.90, 0.96, 1.0), eCov * 0.72));
    }
  } else if (accId == 4) {
    // 4: HALO — Soft golden floating halo ring bobbing above crown
    float topY = min(crownY, 0.47) + 0.19 + sin(time * (2.2 * energy) + 0.5) * 0.025;
    vec2 hp = q - vec2(0.0, topY);
    hp = rot2(-tilt * 0.35) * hp;
    float dRing = abs(sdEllipse2(hp, vec2(0.31, 0.078))) - max(0.030, px * 1.15);
    float glowCov = 1.0 - smoothstep(-0.02, 0.12, dRing);
    if (glowCov > 0.001) {
      outCol = blendOver(outCol, vec4(vec3(1.0, 0.88, 0.45), glowCov * mix(0.22, 0.34, isDark)));
    }
    float rCov = 1.0 - smoothstep(-aa, aa, dRing);
    if (rCov > 0.001) {
      vec3 haloCol = mix(vec3(0.96, 0.76, 0.24), vec3(1.0, 0.94, 0.68), smoothstep(-0.06, 0.06, hp.y));
      outCol = blendOver(outCol, vec4(haloCol, rCov));
    }
  } else if (accId == 5) {
    // 5: ANTENNA — Bouncy swaying spring antenna with glowing beacon orb
    float topY = min(crownY, 0.46);
    vec2 ap = q - vec2(0.0, topY);
    float sway = sin(time * (3.2 * energy) + 0.3) * (0.14 * energy) + tilt * 0.55;
    ap = rot2(sway) * ap;
    float dStem = sdSegment(ap, vec2(0.0, -0.02), vec2(0.0, 0.22)) - max(0.024, px * 0.90);
    float dTip = length(ap - vec2(0.0, 0.265)) - 0.075;
    float stemCov = 1.0 - smoothstep(-aa, aa, dStem);
    if (stemCov > 0.001) {
      vec3 stemCol = luminousEyes ? vec3(0.86, 0.88, 0.94) : vec3(0.24, 0.27, 0.34);
      outCol = blendOver(outCol, vec4(stemCol, stemCov));
    }
    float pulse = 0.5 + 0.5 * sin(time * (4.0 * energy));
    float tipGlow = 1.0 - smoothstep(0.0, 0.14, dTip);
    if (tipGlow > 0.001) {
      outCol = blendOver(outCol, vec4(mix(hiCol, vec3(1.0, 0.95, 0.65), 0.55), tipGlow * (0.28 + 0.22 * pulse)));
    }
    float tipCov = 1.0 - smoothstep(-aa, aa, dTip);
    if (tipCov > 0.001) {
      vec3 tipCol = mix(vec3(1.0, 0.86, 0.35), vec3(1.0, 0.98, 0.82), smoothstep(-0.06, 0.06, ap.y - 0.265));
      outCol = blendOver(outCol, vec4(tipCol, tipCov));
    }
  } else if (accId == 6) {
    // 6: CROWN — Minimalist 3-point warm honey-gold geometric micro-crown
    float topY = min(crownY, 0.45) + 0.02;
    vec2 cp = q - vec2(0.0, topY);
    cp = rot2(tilt * 0.20) * cp;
    float cBase = sdRoundedBox(cp - vec2(0.0, 0.055), vec2(0.215, 0.065), vec4(0.025));
    float pMid = sdTriangle(cp, vec2(-0.095, 0.06), vec2(0.095, 0.06), vec2(0.0, 0.245)) - 0.016;
    vec2 sp = vec2(abs(cp.x), cp.y);
    float pSide = sdTriangle(sp, vec2(0.065, 0.05), vec2(0.235, 0.05), vec2(0.205, 0.205)) - 0.014;
    float dCrown = smin2(cBase, min(pMid, pSide), 0.018);
    float crCov = 1.0 - smoothstep(-aa, aa, dCrown);
    if (crCov > 0.001) {
      vec3 crCol = mix(vec3(0.88, 0.64, 0.14), vec3(1.0, 0.87, 0.40), clamp((cp.y + 0.02) * 3.8, 0.0, 1.0));
      outCol = blendOver(outCol, vec4(crCol, crCov));
    }
  } else if (accId == 7) {
    // 7: STAR_PIN — Crisp 4-point warm gold sparkle pin at upper-right temple
    vec2 sp = q - vec2(0.35, min(crownY, 0.45) - 0.10);
    sp = rot2(0.22 + sin(time * (2.4 * energy)) * 0.09) * sp;
    vec2 ap = abs(sp);
    float rStar = 0.155;
    vec2 tip = (ap.x > ap.y) ? vec2(rStar, 0.0) : vec2(0.0, rStar);
    float raw = (ap.x <= rStar && ap.y <= rStar) ? (rStar - length(ap - vec2(rStar))) : length(ap - tip);
    float dStar = raw - 0.018;
    float stCov = 1.0 - smoothstep(-aa, aa, dStar);
    if (stCov > 0.001) {
      vec3 stCol = mix(vec3(0.98, 0.80, 0.30), vec3(1.0, 0.98, 0.86), clamp(1.0 - length(sp) * 4.5, 0.0, 1.0));
      outCol = blendOver(outCol, vec4(stCol, stCov));
    }
  }

  return outCol;
}

// ============================================================================
// Single-Pass Analytical SDF Vector Icons (kind == 10, 24x24 optical grid)
// ============================================================================

vec4 shadeIconSDF() {
  float minDim = max(min(vSize.x, vSize.y), 1.0);
  vec2 p = (vLocalUv - 0.5) * 24.0;
  bool isFilled = (vParams.y < 0.0);
  float halfS = (abs(vParams.y) / minDim) * 12.0;
  float aa = (24.0 / minDim) * 0.54;
  float dotR = max(halfS * 1.22, 1.10);
  int id = int(vParams.z + 0.5);
  float d = 1e5;

  switch (id) {
    case 0: {  // chat, rail_chats, thread
      float dBox = sdRoundedBox(p - vec2(0.0, -1.0), vec2(8.0, 6.0), vec4(3.4, 3.4, 3.4, 1.4));
      float dTail = sdTriangle(p, vec2(-6.9, 3.2), vec2(-2.2, 4.3), vec2(-7.2, 7.5)) - 0.72;
      d = abs(smin2(dBox, dTail, 0.95)) - halfS;
      break;
    }
    case 1: {  // memory, rail_memory, book
      float dPage = abs(sdRoundedBox(p, vec2(6.6, 8.0), vec4(2.4))) - halfS;
      float l1 = sdSegment(p, vec2(-3.2, -3.2), vec2(3.2, -3.2));
      float l2 = sdSegment(p, vec2(-3.2, 0.0), vec2(3.2, 0.0));
      float l3 = sdSegment(p, vec2(-3.2, 3.2), vec2(1.0, 3.2));
      d = min(dPage, min(l1, min(l2, l3)) - halfS);
      break;
    }
    case 2: {  // bell
      float fl = smoothstep(-1.0, 4.4, p.y) * 1.6;
      float dBody = abs(sdRoundedBox(p - vec2(0.0, -0.8), vec2(4.9 + fl, 5.4), vec4(4.9, 4.9, 1.1, 1.1))) - halfS;
      float dClap = sdArc(p - vec2(0.0, 5.2), 2.1, 0.30, 2.54, halfS);
      d = min(dBody, dClap);
      break;
    }
    case 3: {  // sparkles (refined primary 4-point star + delicate upper-right companion star)
      vec2 p1 = abs(p - vec2(-1.4, 0.9));
      float r1 = 7.4;
      vec2 tip1 = (p1.x > p1.y) ? vec2(r1, 0.0) : vec2(0.0, r1);
      float raw1 = (p1.x <= r1 && p1.y <= r1) ? (r1 - length(p1 - vec2(r1))) : length(p1 - tip1);
      float dMain = raw1 - 0.55;
      vec2 p2 = abs(p - vec2(5.7, -5.5));
      float r2 = 2.65;
      vec2 tip2 = (p2.x > p2.y) ? vec2(r2, 0.0) : vec2(0.0, r2);
      float dMini = ((p2.x <= r2 && p2.y <= r2) ? (r2 - length(p2 - vec2(r2))) : length(p2 - tip2)) - 0.30;
      d = isFilled ? min(dMain - halfS * 0.35, dMini - 0.15)
                   : min(abs(dMain) - halfS, dMini);
      break;
    }
    case 4: {  // settings, rail_settings (6-lobe rounded cog)
      vec2 pp = p.yx;
      float sec = 1.04719755;
      float ang = atan(pp.y, pp.x);
      float a = ang - floor((ang + sec * 0.5) / sec) * sec;
      vec2 q = length(pp) * vec2(cos(a), abs(sin(a)));
      float dOuter = smin2(length(q) - 6.3, sdRoundedBox(q - vec2(6.5, 0.0), vec2(2.0, 1.75), vec4(1.05)), 1.05);
      d = min(abs(dOuter) - halfS, abs(length(p) - 2.8) - halfS);
      break;
    }
    case 5: {  // plus
      vec2 q = abs(p);
      d = min(sdSegment(q, vec2(0.0), vec2(6.4, 0.0)), sdSegment(q, vec2(0.0), vec2(0.0, 6.4))) - halfS;
      break;
    }
    case 6:    // send, arrow_up
    case 7: {  // arrow_down
      vec2 q = vec2(abs(p.x), (id == 7) ? -p.y : p.y);
      d = min(sdSegment(q, vec2(0.0, 6.6), vec2(0.0, -6.4)), sdSegment(q, vec2(0.0, -6.4), vec2(5.2, -1.2))) - halfS;
      break;
    }
    case 8: {  // stop (filled soft squircle)
      d = sdRoundedBox(p, vec2(5.4, 5.4), vec4(2.0));
      break;
    }
    case 9: {  // sun
      float a = mod(atan(p.y, p.x) + 0.39269908, 0.78539816) - 0.39269908;
      vec2 q = length(p) * vec2(cos(a), sin(a));
      d = min(abs(length(p) - 3.2) - halfS, sdSegment(q, vec2(6.7, 0.0), vec2(8.6, 0.0)) - halfS);
      break;
    }
    case 10: {  // moon
      vec2 mp = p - vec2(0.3, 0.0);
      float dShape = smax2(length(mp) - 7.6, -(length(mp - vec2(3.6, -2.5)) - 6.4), 0.75);
      d = abs(dShape) - halfS;
      break;
    }
    case 11: {  // check
      d = min(sdSegment(p, vec2(-6.2, 0.4), vec2(-1.6, 5.0)), sdSegment(p, vec2(-1.6, 5.0), vec2(6.4, -4.4))) - halfS;
      break;
    }
    case 12: {  // trash
      float dLid = sdSegment(p, vec2(-7.6, -4.6), vec2(7.6, -4.6)) - halfS;
      float dHandle = max(abs(sdRoundedBox(p - vec2(0.0, -5.6), vec2(2.5, 2.0), vec4(1.3, 1.3, 0.0, 0.0))) - halfS,
                          p.y + 4.6);
      float taper = clamp((p.y + 4.6) / 12.2, 0.0, 1.0) * 1.1;
      float dBin = max(abs(sdRoundedBox(p - vec2(0.0, 1.5), vec2(6.4 - taper, 6.1), vec4(0.0, 0.0, 2.2, 2.2))) - halfS,
                       -(p.y + 4.6));
      float dLines = sdSegment(vec2(abs(p.x), p.y), vec2(2.25, -1.2), vec2(2.25, 4.2)) - halfS;
      d = min(min(dLid, dHandle), min(dBin, dLines));
      break;
    }
    case 13: {  // shield
      float dL = length(p - vec2(4.8, -2.5)) - 11.8;
      float dR = length(p - vec2(-4.8, -2.5)) - 11.8;
      float dTop = length(p - vec2(0.0, 4.2)) - 12.0;
      d = abs(smax2(smax2(dL, dR, 1.4), dTop, 1.4)) - halfS;
      break;
    }
    case 14: {  // rail_tasks, split_tasks (rounded square + centered check)
      float dBox = abs(sdRoundedBox(p, vec2(7.6, 7.6), vec4(3.4))) - halfS;
      float dChk = min(sdSegment(p, vec2(-3.4, 0.3), vec2(-0.8, 2.9)),
                       sdSegment(p, vec2(-0.8, 2.9), vec2(3.8, -2.5))) - halfS;
      d = min(dBox, dChk);
      break;
    }
    case 15: {  // folder, rail_files (continuous smooth folder, zero cut seam)
      float dFull = sdRoundedBox(p, vec2(8.3, 7.2), vec4(2.4));
      float dCut = sdRoundedBox(p - vec2(4.6, -7.8), vec2(5.4, 3.4), vec4(2.0, 0.0, 0.0, 2.0));
      d = abs(smax2(dFull, -dCut, 1.4)) - halfS;
      break;
    }
    case 16: {  // rail_agents, users (balanced head + C1-continuous rounded shoulder arch)
      float dHead = abs(length(p - vec2(0.0, -3.8)) - 3.5) - halfS;
      float dTop = sdSegment(p, vec2(-3.0, 2.4), vec2(3.0, 2.4));
      float dCorner = sdArc(vec2(abs(p.x) - 3.0, p.y - 6.2), 3.8, -1.5707963, 1.5707963, 0.0);
      float dFoot = sdSegment(vec2(abs(p.x), p.y), vec2(6.8, 6.2), vec2(6.8, 7.2));
      float dShld = min(min(dTop, dCorner), dFoot) - halfS;
      d = min(dHead, dShld);
      break;
    }
    case 17: {  // rail_usage (3 sleek rounded bars + clean baseline)
      float b0 = sdSegment(p, vec2(-4.8, 6.8), vec2(-4.8, -1.0));
      float b1 = sdSegment(p, vec2(0.0, 6.8), vec2(0.0, -6.8));
      float b2 = sdSegment(p, vec2(4.8, 6.8), vec2(4.8, 1.6));
      float base = sdSegment(p, vec2(-7.6, 6.8), vec2(7.6, 6.8));
      d = min(min(b0, b1), min(b2, base)) - halfS;
      break;
    }
    case 18: {  // calendar, rail_routines
      float dBox = abs(sdRoundedBox(p - vec2(0.0, 1.0), vec2(7.6, 6.6), vec4(2.5))) - halfS;
      float dBar = sdSegment(p, vec2(-7.4, -1.2), vec2(7.4, -1.2)) - halfS;
      float dPins = sdSegment(vec2(abs(p.x), p.y), vec2(3.6, -7.8), vec2(3.6, -4.8)) - halfS;
      float dDots = length(vec2(abs(p.x) - 2.8, p.y - 3.2)) - dotR;
      d = min(min(dBox, dBar), min(dPins, dDots));
      break;
    }
    case 19: {  // search
      float dGlass = abs(length(p - vec2(-1.5, -1.5)) - 5.2) - halfS;
      float dHandle = sdSegment(p, vec2(2.2, 2.2), vec2(7.3, 7.3)) - halfS;
      d = min(dGlass, dHandle);
      break;
    }
    case 20: {  // sidebar_right
      float dBox = abs(sdRoundedBox(p, vec2(8.5, 7.5), vec4(2.8))) - halfS;
      float dDiv = sdSegment(p, vec2(3.0, -7.4), vec2(3.0, 7.4)) - halfS;
      d = min(dBox, dDiv);
      break;
    }
    case 21: {  // close
      d = sdSegment(abs(p), vec2(0.0), vec2(5.4, 5.4)) - halfS;
      break;
    }
    case 22: {  // edit (rounded diagonal pencil)
      vec2 q = rot2(-0.78539816) * p;
      float dBarrel = sdRoundedBox(q - vec2(1.4, 0.0), vec2(6.7, 2.95), vec4(0.0, 2.0, 2.0, 0.0));
      float dTip = sdTriangle(q, vec2(-5.3, -2.60), vec2(-5.3, 2.60), vec2(-8.9, 0.0)) - 0.35;
      float dCollar = sdSegment(q, vec2(3.8, -2.8), vec2(3.8, 2.8)) - halfS;
      d = min(abs(min(dBarrel, dTip)) - halfS, dCollar);
      break;
    }
    case 23: {  // copy
      float dFrontFill = sdRoundedBox(p - vec2(2.1, 2.1), vec2(5.4, 5.8), vec4(2.0));
      float dBackFill = sdRoundedBox(p - vec2(-2.1, -2.1), vec2(5.4, 5.8), vec4(2.0));
      float dBack = max(abs(dBackFill) - halfS, -(dFrontFill - halfS - 0.55));
      d = min(abs(dFrontFill) - halfS, dBack);
      break;
    }
    case 24: {  // reply
      float dHead = sdSegment(vec2(p.x, abs(p.y + 1.6)), vec2(-6.8, 0.0), vec2(-2.6, 4.2)) - halfS;
      float dShaft = sdSegment(p, vec2(-6.4, -1.6), vec2(2.4, -1.6)) - halfS;
      float dCurve = sdArc(p - vec2(2.4, 3.4), 5.0, -1.5707963, 1.5707963, halfS);
      float dTail = sdSegment(p, vec2(7.4, 3.4), vec2(7.4, 6.2)) - halfS;
      d = min(min(dHead, dShaft), min(dCurve, dTail));
      break;
    }
    case 25: {  // smile
      float dRing = abs(length(p) - 8.2) - halfS;
      float dEyes = length(vec2(abs(p.x) - 2.9, p.y + 1.8)) - dotR;
      float dMouth = sdArc(p - vec2(0.0, 0.2), 4.2, 0.55, 2.04, halfS);
      d = min(dRing, min(dEyes, dMouth));
      break;
    }
    case 26: {  // more_horiz
      float rDot = max(halfS * 1.4, 1.4);
      d = min(length(vec2(abs(p.x) - 5.8, p.y)), length(p)) - rDot;
      break;
    }
    case 27:    // chevron_down
    case 28:    // chevron_right
    case 29:    // chevron_up
    case 30: {  // chevron_left
      vec2 q = (id == 27) ? p
             : (id == 28) ? vec2(p.y, p.x)
             : (id == 29) ? vec2(p.x, -p.y)
                          : vec2(p.y, -p.x);
      d = sdSegment(vec2(abs(q.x), q.y), vec2(0.0, 2.8), vec2(5.2, -2.4)) - halfS;
      break;
    }
    case 31: {  // paperclip
      vec2 q = rot2(-0.78539816) * p;
      float l1 = sdSegment(q, vec2(-4.2, -3.8), vec2(4.8, -3.8)) - halfS;
      float a1 = sdArc(q - vec2(4.8, 0.0), 3.8, -1.5707963, 3.14159265, halfS);
      float l2 = sdSegment(q, vec2(4.8, 3.8), vec2(-5.2, 3.8)) - halfS;
      float a2 = sdArc(q - vec2(-5.2, 1.4), 2.4, 1.5707963, 3.14159265, halfS);
      float l3 = sdSegment(q, vec2(-5.2, -1.0), vec2(3.4, -1.0)) - halfS;
      d = min(min(min(l1, a1), min(l2, a2)), l3);
      break;
    }
    case 32: {  // refresh
      d = min(sdRefreshHalf(p, halfS), sdRefreshHalf(-p, halfS));
      break;
    }
    case 33: {  // git_branch
      float c0 = length(p - vec2(-4.4, -5.6)) - 2.2;
      float c1 = length(p - vec2(-4.4, 5.6)) - 2.2;
      float c2 = length(p - vec2(4.4, -3.4)) - 2.2;
      float dNodes = min(min(c0, c1), c2);
      float dStem = sdSegment(p, vec2(-4.4, -3.4), vec2(-4.4, 3.4)) - halfS;
      float dArcB = sdArc(p - vec2(-0.2, -1.2), 4.6, 0.0, 1.5707963, halfS);
      float dJoin = sdSegment(p, vec2(-0.2, 3.4), vec2(-4.4, 3.4)) - halfS;
      float dLines = max(min(dStem, min(dArcB, dJoin)), -dNodes);
      d = min(abs(dNodes) - halfS, dLines);
      break;
    }
    case 34: {  // clock
      float dRing = abs(length(p) - 8.2) - halfS;
      float dHands = min(sdSegment(p, vec2(0.0, -4.4), vec2(0.0, 0.0)),
                         sdSegment(p, vec2(0.0, 0.0), vec2(3.6, 2.0))) - halfS;
      d = min(dRing, dHands);
      break;
    }
    case 35: {  // terminal
      float dBox = abs(sdRoundedBox(p, vec2(8.2, 7.0), vec4(2.6))) - halfS;
      float dPrompt = sdSegment(vec2(p.x, abs(p.y + 0.2)), vec2(-1.4, 0.0), vec2(-4.4, 2.8)) - halfS;
      float dCur = sdSegment(p, vec2(0.4, 2.8), vec2(4.6, 2.8)) - halfS;
      d = min(dBox, min(dPrompt, dCur));
      break;
    }
    case 36: {  // file_code
      float dPage = abs(sdRoundedBox(p, vec2(7.6, 8.2), vec4(2.4))) - halfS;
      float dCode = sdSegment(abs(p), vec2(4.7, 0.0), vec2(2.1, 2.5)) - halfS * 0.88;
      d = min(dPage, dCode);
      break;
    }
    case 37: {  // filter
      float dTop = sdTriangle(p, vec2(-7.8, -6.0), vec2(7.8, -6.0), vec2(0.0, 2.8)) - 0.7;
      float dSpout = sdRoundedBox(p - vec2(0.0, 3.6), vec2(2.0, 3.8), vec4(0.6, 0.6, 1.0, 1.0));
      d = abs(smin2(dTop, dSpout, 1.0)) - halfS;
      break;
    }
    case 38: {  // external_link
      float dBox = abs(sdRoundedBox(p - vec2(-0.6, 0.6), vec2(6.8, 6.8), vec4(2.2))) - halfS;
      dBox = max(dBox, -sdRoundedBox(p - vec2(4.6, -4.6), vec2(4.4, 4.4), vec4(1.0)));
      float dShaft = sdSegment(p, vec2(-0.6, 0.6), vec2(7.4, -7.4));
      float dHead = min(sdSegment(p, vec2(2.6, -7.4), vec2(7.4, -7.4)),
                        sdSegment(p, vec2(7.4, -7.4), vec2(7.4, -2.6)));
      d = min(dBox, min(dShaft, dHead) - halfS);
      break;
    }
    case 39: {  // sliders
      float k0 = length(p - vec2(-3.0, -6.0)) - 2.05;
      float k1 = length(p - vec2(3.2, 0.0)) - 2.05;
      float k2 = length(p - vec2(-1.4, 6.0)) - 2.05;
      float t0 = max(sdSegment(p, vec2(-7.8, -6.0), vec2(7.8, -6.0)) - halfS, -k0);
      float t1 = max(sdSegment(p, vec2(-7.8, 0.0), vec2(7.8, 0.0)) - halfS, -k1);
      float t2 = max(sdSegment(p, vec2(-7.8, 6.0), vec2(7.8, 6.0)) - halfS, -k2);
      d = min(min(min(t0, t1), t2), abs(min(min(k0, k1), k2)) - halfS);
      break;
    }
    case 40: {  // heart (balanced plump silhouette with crisp outline & filled variants)
      float sc = 13.0;
      vec2 hq = vec2(p.x * 0.95, 7.15 - p.y) / sc;
      float dh = sdHeart2(hq) * sc - 0.48;
      d = isFilled ? (dh - halfS * 0.45) : (abs(dh) - halfS);
      break;
    }
    case 41: {  // thumbs_up (Lucide-grade clean contour + single cuff seam; sculptural split fill when active)
      float taper = clamp((p.y + 1.1) / 8.3, 0.0, 1.0) * 1.15;
      float dPalm = sdRoundedBox(p - vec2(1.65 - taper * 0.5, 3.05),
                                 vec2(5.95 - taper * 0.5, 4.15),
                                 vec4(0.35, 2.25, 2.55, 0.35));
      float dBridge = sdSegment(p, vec2(-4.0, -0.3), vec2(-1.4, -3.7)) - 1.38;
      float dThumb = sdSegment(p, vec2(-1.4, -3.7), vec2(-0.55, -6.25)) - 1.62;
      float dHand = smin2(dPalm, min(dBridge, dThumb), 1.05);
      if (isFilled) {
        float dCuffSolid = sdRoundedBox(p - vec2(-6.75, 3.15), vec2(1.55, 4.05), vec4(1.35, 0.75, 0.75, 1.35));
        float dPalmSolid = max(dHand, -(p.x + 3.85));
        d = min(dCuffSolid, dPalmSolid) - halfS * 0.25;
      } else {
        float dCuffBox = sdRoundedBox(p - vec2(-6.35, 3.15), vec2(2.05, 4.05), vec4(1.5, 0.3, 0.3, 1.5));
        float dOuter = abs(min(dCuffBox, dHand)) - halfS;
        float dSeam = sdSegment(p, vec2(-4.3, -0.9), vec2(-4.3, 7.2)) - halfS * 0.90;
        d = min(dOuter, dSeam);
      }
      break;
    }
    case 42: {  // hash
      float v1 = sdSegment(p, vec2(-2.2, -7.2), vec2(-3.6, 7.2));
      float v2 = sdSegment(p, vec2(3.6, -7.2), vec2(2.2, 7.2));
      float h1 = sdSegment(p, vec2(-7.2, -2.8), vec2(7.2, -2.8));
      float h2 = sdSegment(p, vec2(-7.2, 2.8), vec2(7.2, 2.8));
      d = min(min(v1, v2), min(h1, h2)) - halfS;
      break;
    }
    case 43: {  // check_circle
      float dRing = abs(length(p) - 8.2) - halfS;
      float dChk = min(sdSegment(p, vec2(-3.6, 0.3), vec2(-0.9, 3.0)),
                       sdSegment(p, vec2(-0.9, 3.0), vec2(3.9, -2.6))) - halfS;
      d = min(dRing, dChk);
      break;
    }
    case 44: {  // alert_circle
      float dRing = abs(length(p) - 8.2) - halfS;
      float dBar = sdSegment(p, vec2(0.0, -4.2), vec2(0.0, 0.8)) - halfS;
      float dDot = length(p - vec2(0.0, 4.0)) - dotR;
      d = min(dRing, min(dBar, dDot));
      break;
    }
    case 45: {  // play (filled rounded triangle)
      d = sdTriangle(p, vec2(-4.2, -5.8), vec2(5.8, 0.0), vec2(-4.2, 5.8)) - 1.5;
      break;
    }
    case 46: {  // pause (filled rounded pills)
      d = sdRoundedBox(vec2(abs(p.x) - 3.6, p.y), vec2(1.9, 6.4), vec4(1.4));
      break;
    }
    case 47: {  // window_min (centered rounded horizontal dash)
      d = sdSegment(p, vec2(-5.5, 0.5), vec2(5.5, 0.5)) - halfS;
      break;
    }
    case 48: {  // window_max (rounded hollow square)
      d = abs(sdRoundedBox(p, vec2(5.25, 5.25), vec4(2.0))) - halfS;
      break;
    }
    case 49: {  // window_restore (layered dual rounded squares)
      float dFrontFill = sdRoundedBox(p - vec2(-1.7, 1.7), vec2(4.5, 4.5), vec4(1.8));
      float dBackFill = sdRoundedBox(p - vec2(1.7, -1.7), vec2(4.5, 4.5), vec4(1.8));
      float dBack = max(abs(dBackFill) - halfS, -dFrontFill);
      d = min(abs(dFrontFill) - halfS, dBack);
      break;
    }
    case 50: {  // command (rounded ⌘ looped square)
      vec2 q = abs(p);
      float dCenter = abs(sdRoundedBox(p, vec2(2.8, 2.8), vec4(0.0))) - halfS;
      float dLoop = abs(sdRoundedBox(q - vec2(5.6, 5.6), vec2(2.8, 2.8), vec4(0.0, 2.8, 2.8, 2.8))) - halfS;
      d = min(dCenter, dLoop);
      break;
    }
    case 51: {  // sidebar_left (exact mirror of sidebar_right)
      float dBox = abs(sdRoundedBox(p, vec2(8.5, 7.5), vec4(2.8))) - halfS;
      float dDiv = sdSegment(p, vec2(-3.0, -7.4), vec2(-3.0, 7.4)) - halfS;
      d = min(dBox, dDiv);
      break;
    }
    case 52: {  // new_chat (rounded open square + diagonal compose pen)
      float dBox = abs(sdRoundedBox(p - vec2(-0.8, 0.8), vec2(6.8, 6.8), vec4(2.4))) - halfS;
      dBox = max(dBox, -sdRoundedBox(p - vec2(4.2, -4.2), vec2(4.3, 4.3), vec4(1.0)));
      vec2 q = rot2(-0.78539816) * (p - vec2(2.6, -2.6));
      float dBarrel = sdRoundedBox(q - vec2(0.9, 0.0), vec2(4.2, 1.6), vec4(0.0, 1.15, 1.15, 0.0));
      float dTip = sdTriangle(q, vec2(-3.3, -1.5), vec2(-3.3, 1.5), vec2(-5.9, 0.0)) - 0.25;
      float dPen = abs(min(dBarrel, dTip)) - halfS;
      d = min(dBox, dPen);
      break;
    }
    case 53: {  // pin (angled pushpin, outline or filled when pinned)
      vec2 q = rot2(-0.78539816) * p;
      float dCollar = sdRoundedBox(q - vec2(-1.4, 0.0), vec2(1.15, 4.2), vec4(1.0));
      float dNeck = sdRoundedBox(q - vec2(1.6, 0.0), vec2(2.5, 2.2), vec4(0.55));
      float dCap = sdRoundedBox(q - vec2(4.7, 0.0), vec2(1.15, 3.5), vec4(1.0));
      float dHead = smin2(min(dCollar, dCap), dNeck, 0.65);
      float dNeedle = sdSegment(q, vec2(-7.8, 0.0), vec2(-2.1, 0.0)) - halfS;
      d = isFilled ? min(dHead - halfS * 0.2, dNeedle) : min(abs(dHead) - halfS, dNeedle);
      break;
    }
    case 54: {  // bookmark (ribbon bookmark, outline or filled)
      float dBody = sdRoundedBox(p - vec2(0.0, -0.4), vec2(5.6, 7.6), vec4(2.2, 2.2, 0.4, 0.4));
      float dNotch = sdTriangle(p, vec2(-5.4, 7.8), vec2(5.4, 7.8), vec2(0.0, 2.6)) - 0.55;
      float dShape = smax2(dBody, -dNotch, 0.45);
      d = isFilled ? (dShape - halfS * 0.25) : (abs(dShape) - halfS);
      break;
    }
    case 55: {  // rotate_ccw (single counter-clockwise retry arrow)
      float dArc = sdArc(p, 6.8, -2.3561945, 4.95, halfS);
      vec2 tip = vec2(-4.81, -4.81);
      float w1 = sdSegment(p, tip, vec2(-4.81, -8.35)) - halfS;
      float w2 = sdSegment(p, tip, vec2(-1.27, -4.81)) - halfS;
      d = min(dArc, min(w1, w2));
      break;
    }
    default:
      discard;
  }

  float alpha = 1.0 - smoothstep(-aa, aa, d);
  if (alpha <= 0.001) {
    discard;
  }
  return vec4(vColor.rgb, vColor.a * alpha);
}

// ============================================================================
// Streaming Glyph Reveal Sampling (Zero-Padded Tight UV Box)
// ============================================================================

float sampleGlyphZeroPad(vec2 uv, vec4 tightUv, vec2 texel) {
  vec2 halfTexel = texel * 0.5;
  vec2 wl = clamp((uv - (tightUv.xy - halfTexel)) / texel, 0.0, 1.0);
  vec2 wr = clamp(((tightUv.zw + halfTexel) - uv) / texel, 0.0, 1.0);
  vec2 w = wl * wr;
  float mask = w.x * w.y;
  if (mask <= 0.0001) {
    return 0.0;
  }
  vec2 minUv = tightUv.xy + halfTexel;
  vec2 maxUv = tightUv.zw - halfTexel;
  vec2 safeUv = clamp(uv, min(minUv, maxUv), max(minUv, maxUv));
  return texture(uGlyphAtlas, safeUv).r * mask;
}

float sampleGlyphBlur(vec2 localPos, vec2 quadSize, vec4 tightUv, float blurPx, float padPx) {
  vec2 texel = 1.0 / vec2(textureSize(uGlyphAtlas, 0));
  vec2 origPos = localPos - vec2(padPx);
  vec2 origSize = max(quadSize - vec2(2.0 * padPx), vec2(1.0));
  vec2 baseUv = mix(tightUv.xy, tightUv.zw, origPos / origSize);

  float r = max(blurPx, 0.001);
  vec2 dInner = vec2(r * 0.75) * texel;
  vec2 dAxial = vec2(r * 1.40) * texel;
  vec2 dOuter = vec2(r * 1.55) * texel;

  float sum = sampleGlyphZeroPad(baseUv, tightUv, texel) * 1.00;
  sum += sampleGlyphZeroPad(baseUv + vec2(-dInner.x, -dInner.y), tightUv, texel) * 0.57;
  sum += sampleGlyphZeroPad(baseUv + vec2( dInner.x, -dInner.y), tightUv, texel) * 0.57;
  sum += sampleGlyphZeroPad(baseUv + vec2(-dInner.x,  dInner.y), tightUv, texel) * 0.57;
  sum += sampleGlyphZeroPad(baseUv + vec2( dInner.x,  dInner.y), tightUv, texel) * 0.57;

  sum += sampleGlyphZeroPad(baseUv + vec2(-dAxial.x, 0.0), tightUv, texel) * 0.375;
  sum += sampleGlyphZeroPad(baseUv + vec2( dAxial.x, 0.0), tightUv, texel) * 0.375;
  sum += sampleGlyphZeroPad(baseUv + vec2(0.0, -dAxial.y), tightUv, texel) * 0.375;
  sum += sampleGlyphZeroPad(baseUv + vec2(0.0,  dAxial.y), tightUv, texel) * 0.375;

  sum += sampleGlyphZeroPad(baseUv + vec2(-dOuter.x, -dOuter.y), tightUv, texel) * 0.09;
  sum += sampleGlyphZeroPad(baseUv + vec2( dOuter.x, -dOuter.y), tightUv, texel) * 0.09;
  sum += sampleGlyphZeroPad(baseUv + vec2(-dOuter.x,  dOuter.y), tightUv, texel) * 0.09;
  sum += sampleGlyphZeroPad(baseUv + vec2( dOuter.x,  dOuter.y), tightUv, texel) * 0.09;

  return sum * (1.0 / 5.14);
}

float sampleGlyphPixel(vec2 localPos, vec2 quadSize, vec4 tightUv, float cellPx, float padPx) {
  vec2 texel = 1.0 / vec2(textureSize(uGlyphAtlas, 0));
  vec2 origPos = localPos - vec2(padPx);
  vec2 origSize = max(quadSize - vec2(2.0 * padPx), vec2(1.0));
  vec2 invOrig = 1.0 / origSize;
  vec2 baseUv = mix(tightUv.xy, tightUv.zw, origPos * invOrig);

  float cell = max(cellPx, 1.0);
  vec2 center = origSize * 0.5;
  vec2 cellCenter = floor((origPos - center) / cell + 0.5) * cell + center;
  vec2 q = vec2(cell * 0.18);

  float c0 = sampleGlyphZeroPad(mix(tightUv.xy, tightUv.zw, (cellCenter + vec2(-q.x, -q.y)) * invOrig), tightUv, texel);
  float c1 = sampleGlyphZeroPad(mix(tightUv.xy, tightUv.zw, (cellCenter + vec2( q.x, -q.y)) * invOrig), tightUv, texel);
  float c2 = sampleGlyphZeroPad(mix(tightUv.xy, tightUv.zw, (cellCenter + vec2(-q.x,  q.y)) * invOrig), tightUv, texel);
  float c3 = sampleGlyphZeroPad(mix(tightUv.xy, tightUv.zw, (cellCenter + vec2( q.x,  q.y)) * invOrig), tightUv, texel);
  float avg4 = (c0 + c1 + c2 + c3) * 0.25;
  float max4 = max(max(c0, c1), max(c2, c3));
  float covBox = mix(avg4, max4, 0.20);

  float dpr = max(pc.viewport.w, 0.5);
  float pxBlend = smoothstep(1.0, 1.40, cell / dpr);
  if (pxBlend >= 0.999) {
    return covBox;
  }
  float covSharp = sampleGlyphZeroPad(baseUv, tightUv, texel);
  return mix(covSharp, covBox, pxBlend);
}

// ============================================================================
// Main Fragment Entry Point
// ============================================================================

void main() {
  int kind = int(vParams.x + 0.5);
  if (kind == 11) {
    // Full-window analytical SDF corner mask (never discards so corner pixels cleanly attenuate to alpha 0).
    vec2 halfSize = vSize * 0.5;
    vec2 p = gl_FragCoord.xy - halfSize;
    float d = sdRoundedBox(p, halfSize, vRadii);
    float mask = 1.0 - smoothstep(-0.5, 0.5, d);
    outColor = vec4(0.0, 0.0, 0.0, mask);
    return;
  }

  if (gl_FragCoord.x < vClip.x || gl_FragCoord.y < vClip.y ||
      gl_FragCoord.x > vClip.x + vClip.z || gl_FragCoord.y > vClip.y + vClip.w) {
    discard;
  }

  vec4 col = vec4(0.0);

  if (kind == 0 || kind == 3) {
    vec2 halfSize = vSize * 0.5;
    vec2 p = vLocalPos - halfSize;
    float d = sdRoundedBox(p, halfSize, vRadii);
    float outerAlpha = 1.0 - smoothstep(-0.5, 0.5, d);
    if (outerAlpha <= 0.001) {
      discard;
    }

    vec4 fillCol = vColor;
    if (kind == 3) {
      float gradMode = vUv.x;
      float t = (gradMode > 1.5) ? clamp((vLocalUv.x + vLocalUv.y) * 0.5, 0.0, 1.0)
              : (gradMode > 0.5) ? clamp(vLocalUv.x, 0.0, 1.0)
                                 : clamp(vLocalUv.y, 0.0, 1.0);
      fillCol = mix(vColor, vColor2, t);
    }

    float borderW = vParams.y;
    if (kind == 0 && borderW > 0.001 && vColor2.a > 0.001) {
      float innerD = d + borderW;
      float borderFactor = smoothstep(-0.5, 0.5, innerD);
      float bordA = vColor2.a * borderFactor;
      float outA = bordA + fillCol.a * (1.0 - bordA);
      vec3 rgb = (outA > 0.0001)
          ? (vColor2.rgb * bordA + fillCol.rgb * fillCol.a * (1.0 - bordA)) / outA
          : vColor2.rgb;
      col = vec4(rgb, outA * outerAlpha);
    } else {
      col = vec4(fillCol.rgb, fillCol.a * outerAlpha);
    }
  } else if (kind == 1) {
    float gamma = (vParams.z > 0.01) ? vParams.z : 0.86;
    int glyphMode = int(vParams.y + 0.5);
    float cov = 0.0;
    if (glyphMode == 0) {
      vec2 uv = mix(vUv.xy, vUv.zw, vLocalUv);
      cov = texture(uGlyphAtlas, uv).r;
    } else if (glyphMode == 1) {
      cov = sampleGlyphBlur(vLocalPos, vSize, vUv, vRadii.x, vRadii.y);
    } else {
      cov = sampleGlyphPixel(vLocalPos, vSize, vUv, vRadii.x, vRadii.y);
    }
    if (cov <= 0.002) {
      discard;
    }
    cov = pow(cov, gamma);
    col = vec4(vColor.rgb, vColor.a * cov);
  } else if (kind == 2) {
    float blur = max(vParams.z, 1.0);
    vec2 halfSize = max(vSize * 0.5 - vec2(blur), vec2(1.0));
    vec2 p = vLocalPos - vSize * 0.5;
    float d = sdRoundedBox(p, halfSize, vRadii);
    float t = clamp(1.0 - smoothstep(-blur * 0.35, blur, d), 0.0, 1.0);
    float alpha = t * t * t * vColor.a;
    if (alpha <= 0.001) {
      discard;
    }
    col = vec4(vColor.rgb, alpha);
  } else if (kind == 4) {
    vec2 p0 = vRadii.xy * vSize;
    vec2 p1 = vRadii.zw * vSize;
    vec2 p2 = vColor2.xy * vSize;
    float roundR = vParams.z;
    float d = sdTriangle(vLocalPos, p0, p1, p2) - roundR;
    float a = 1.0 - smoothstep(-0.5, 0.5, d);
    if (a <= 0.001) {
      discard;
    }
    col = vec4(vColor.rgb, vColor.a * a);
  } else if (kind == 5) {
    vec2 p0 = vRadii.xy * vSize;
    vec2 p1 = vRadii.zw * vSize;
    float halfW = max(vParams.y * 0.5, 0.5);
    float d = sdSegment(vLocalPos, p0, p1) - halfW;
    float a = 1.0 - smoothstep(-0.5, 0.5, d);
    if (a <= 0.001) {
      discard;
    }
    col = vec4(vColor.rgb, vColor.a * a);
  } else if (kind == 6) {
    vec2 p = vLocalPos - vSize * 0.5;
    float radius = vParams.z;
    float halfThick = max(vParams.y * 0.5, 0.5);
    float d = sdArc(p, radius, vUv.x, vUv.y, halfThick);
    float a = 1.0 - smoothstep(-0.5, 0.5, d);
    if (a <= 0.001) {
      discard;
    }
    col = vec4(vColor.rgb, vColor.a * a);
  } else if (kind == 7) {
    col = shadeMascot2D();
  } else if (kind == 8) {
    // Diagonal hatched rounded rect for stacked chart series and thread status bars.
    vec2 halfSize = vSize * 0.5;
    vec2 p = vLocalPos - halfSize;
    float d = sdRoundedBox(p, halfSize, vRadii);
    float outerAlpha = 1.0 - smoothstep(-0.5, 0.5, d);
    if (outerAlpha <= 0.001) {
      discard;
    }
    float period = max(vUv.x, 2.0);
    float duty = clamp(vUv.y, 0.05, 0.95);
    float ang = vUv.z;
    vec2 dir = vec2(cos(ang), sin(ang));
    float coord = dot(gl_FragCoord.xy, dir);
    float cell = mod(coord, period);
    float stripeW = duty * period;
    float d1 = abs(cell - stripeW * 0.5) - stripeW * 0.5;
    float d2 = abs(cell - period - stripeW * 0.5) - stripeW * 0.5;
    float d3 = abs(cell + period - stripeW * 0.5) - stripeW * 0.5;
    float dStripe = min(d1, min(d2, d3));
    float stripeCov = 1.0 - smoothstep(-0.5, 0.5, dStripe);

    float sA = vColor2.a * stripeCov;
    float outA = sA + vColor.a * (1.0 - sA);
    vec3 rgb = (outA > 0.0001)
        ? (vColor2.rgb * sA + vColor.rgb * vColor.a * (1.0 - sA)) / outA
        : vColor.rgb;
    col = vec4(rgb, outA * outerAlpha);
  } else if (kind == 9) {
    // Smooth anti-aliased dashed / dotted line with true semicircular caps
    vec2 p0 = vRadii.xy * vSize;
    vec2 p1 = vRadii.zw * vSize;
    vec2 ba = p1 - p0;
    float segLen = max(length(ba), 1e-5);
    vec2 dir = ba / segLen;
    vec2 pa = vLocalPos - p0;
    float proj = dot(pa, dir);
    float halfW = max(vParams.y * 0.5, 0.5);
    float dashLen = max(vUv.x, 0.0);
    float gapLen = max(vUv.y, 1.0);
    float period = dashLen + gapLen;
    float phase = vUv.z;
    float idx = floor((proj + phase + gapLen * 0.5) / period);
    float dStart = max(idx * period - phase, 0.0);
    float dEnd = min(idx * period + dashLen - phase, segLen);
    float d = 1e5;
    if (dEnd >= dStart) {
      float clamped = clamp(proj, dStart, dEnd);
      vec2 nearest = p0 + dir * clamped;
      d = length(vLocalPos - nearest) - halfW;
    }
    float a = 1.0 - smoothstep(-0.5, 0.5, d);
    if (a <= 0.001) {
      discard;
    }
    col = vec4(vColor.rgb, vColor.a * a);
  } else if (kind == 10) {
    col = shadeIconSDF();
  } else {
    discard;
  }

  col.a *= vParams.w;
  if (col.a <= 0.002) {
    discard;
  }

  if (pc.viewport.z > 0.5) {
    col.rgb = srgbToLinear(col.rgb);
  }
  outColor = col;
}
