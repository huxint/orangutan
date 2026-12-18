#version 450

layout(set = 0, binding = 1) uniform sampler2D uGlyphAtlas;

layout(push_constant) uniform PushConstants {
  vec4 viewport;     // xy = width, height; z = target_is_srgb; w = dpr
  vec4 windowShape;  // x = corner_radius_px; y = mask_pass (>0.5 for window corner mask)
} pc;

layout(location = 0) in vec2 vLocalPos;
layout(location = 1) in vec2 vLocalUv;
layout(location = 2) in vec2 vSize;
layout(location = 3) in vec4 vClip;
layout(location = 4) in vec4 vRadii;
layout(location = 5) in vec4 vColor;
layout(location = 6) in vec4 vColor2;
layout(location = 7) in vec4 vUv;
layout(location = 8) in vec4 vParams;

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
  float ang = atan(p.y, p.x);
  float rel = ang - startAngle;
  const float TWO_PI = 6.28318530718;
  float halfSweep = sweepAngle * 0.5;
  rel -= halfSweep;
  rel = mod(rel + 3.14159265359, TWO_PI) - 3.14159265359;
  if (abs(rel) <= halfSweep) {
    return abs(length(p) - radius) - halfThick;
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
// Studio-crafted geometric silhouettes with directional warmth, optical-LOD
// rim sheen & expressions, blinking eyes, cursor gaze tracking, and subtle
// organic idle/mood micro-motion — crisp from 18px badges to 128px portraits.
// ============================================================================

vec4 shadeMascot2D() {
  int id       = int(vColor.x + 0.5);
  float time   = vColor.y;
  int mood     = int(vColor.z + 0.5);
  float isDark = vColor.w;

  float lookX  = vRadii.x;
  float lookY  = vRadii.y;
  float hopY   = vRadii.z;
  float blink  = clamp(vRadii.w, 0.0, 1.0);

  float breath = vColor2.x;
  float tilt   = vColor2.y;
  float happy  = clamp(vColor2.z, 0.0, 1.0);
  float hover  = clamp(vColor2.w, 0.0, 1.0);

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
  vec3 bodyCol = vec3(0.94, 0.43, 0.22);
  vec3 hiCol = vec3(0.99, 0.60, 0.36);
  vec3 loCol = vec3(0.80, 0.31, 0.14);
  vec3 eyeCol = vec3(0.10, 0.11, 0.15);
  vec2 eyeBase = vec2(0.20, -0.06);
  vec2 eyeRad = vec2(0.070, 0.102);

  // Primary silhouette accent (sprout, inner ear, dewdrop, gloss crescent, crest)
  float dAccent = 10.0;
  vec3 accentCol = vec3(0.25, 0.72, 0.45);
  float accentAlpha = 1.0;
  bool accentMaskBody = false;

  // Secondary micro-accent (leaf tip sheen, sparkle dot, soft belly/cheek glow)
  float dAccent2 = 10.0;
  vec3 accent2Col = vec3(1.0);
  float accent2Alpha = 0.0;

  if (id == 0) {
    // 0: ORAN — Plump tangerine buddy with rounded ears & swaying twin emerald sprout
    bodyCol = vec3(0.941, 0.439, 0.224);  // #F07039
    hiCol   = vec3(0.992, 0.608, 0.376);  // warm sunlit apricot
    loCol   = vec3(0.804, 0.306, 0.141);  // rich tangerine-terracotta
    eyeCol  = vec3(0.110, 0.118, 0.165);
    eyeBase = vec2(0.205, -0.075);
    eyeRad  = vec2(0.070, 0.102);

    float head = sdEllipse2(q - vec2(0.0, -0.11), vec2(0.575, 0.535));
    float ears = length(vec2(abs(q.x) - 0.515, q.y - 0.015)) - 0.158;
    dBody = smin2(head, ears, 0.065);

    // Subtle warm belly glow at detail sizes
    dAccent2 = sdEllipse2(q - vec2(0.0, -0.35), vec2(0.30, 0.17));
    accent2Col = vec3(1.00, 0.78, 0.58);
    accent2Alpha = 0.18 * detailVis;

    // Swaying emerald twin sprout perched naturally on crown
    vec2 sp = q - vec2(0.0, 0.41);
    sp = rot2(sin(time * 2.6 + 0.4) * 0.085 + tilt * 0.42) * sp;
    float stem = sdSegment(sp, vec2(0.0, -0.04), vec2(0.0, 0.185)) - 0.042;
    vec2 l1 = rot2(-0.56) * (sp - vec2(-0.15, 0.225));
    vec2 l2 = rot2( 0.50) * (sp - vec2( 0.15, 0.240));
    float leaf1 = sdEllipse2(l1, vec2(0.170, 0.080));
    float leaf2 = sdEllipse2(l2, vec2(0.160, 0.076));
    dAccent = smin2(stem, min(leaf1, leaf2), 0.032);
    float leafGrad = clamp((sp.y - 0.04) * 3.0, 0.0, 1.0);
    accentCol = mix(vec3(0.184, 0.624, 0.392), vec3(0.365, 0.824, 0.545), leafGrad);
    accentAlpha = 1.0;
    accentMaskBody = false;
  } else if (id == 1) {
    // 1: SCOUT — Alert golden-amber fox/cat silhouette with softly twitching ears
    bodyCol = vec3(0.933, 0.690, 0.165);  // #EEB02A
    hiCol   = vec3(0.996, 0.835, 0.380);  // honey-gold highlight
    loCol   = vec3(0.792, 0.525, 0.094);  // warm amber-ochre
    eyeCol  = vec3(0.114, 0.120, 0.165);
    eyeBase = vec2(0.200, -0.090);
    eyeRad  = vec2(0.068, 0.100);

    float head = sdEllipse2(q - vec2(0.0, -0.14), vec2(0.565, 0.505));
    float cheeks = sdEllipse2(vec2(abs(q.x) - 0.44, q.y + 0.19), vec2(0.17, 0.125));
    vec2 eq = vec2(abs(q.x), q.y);
    float earTwitch = (sin(time * 2.1 + 0.8) * 0.025 + hover * 0.05) * smoothstep(0.15, 0.65, eq.y);
    vec2 eqRot = rot2(-earTwitch) * (eq - vec2(0.32, 0.20)) + vec2(0.32, 0.20);
    float ear = sdTriangle(eqRot, vec2(0.155, 0.22), vec2(0.535, 0.06), vec2(0.495, 0.655)) - 0.052;
    dBody = smin2(smin2(head, cheeks, 0.095), ear, 0.065);

    // Warm cream inner ears masked smoothly inside the fox silhouette
    dAccent = sdTriangle(eqRot, vec2(0.265, 0.25), vec2(0.445, 0.18), vec2(0.440, 0.495)) - 0.022;
    accentCol = vec3(1.00, 0.922, 0.686);
    accentAlpha = 0.92;
    accentMaskBody = true;

    // Soft pale-honey cheek/muzzle warmth
    dAccent2 = sdEllipse2(q - vec2(0.0, -0.34), vec2(0.28, 0.15));
    accent2Col = vec3(1.00, 0.94, 0.74);
    accent2Alpha = 0.22 * detailVis;
  } else if (id == 2) {
    // 2: MOSS — Harmonious 5-lobe fluffy emerald cloud puff with mint dewdrop bud
    bodyCol = vec3(0.255, 0.718, 0.510);  // #41B782
    hiCol   = vec3(0.443, 0.847, 0.651);  // luminous spring mint
    loCol   = vec3(0.165, 0.549, 0.388);  // deep forest moss
    eyeCol  = vec3(0.088, 0.122, 0.135);
    eyeBase = vec2(0.192, -0.070);
    eyeRad  = vec2(0.068, 0.098);

    float core  = length(q - vec2(0.0, -0.09)) - 0.44;
    float crown = length(q - vec2(0.0,  0.24)) - 0.34;
    float upS   = length(vec2(abs(q.x) - 0.33, q.y - 0.06)) - 0.295;
    float loS   = length(vec2(abs(q.x) - 0.33, q.y + 0.22)) - 0.290;
    float base  = length(q - vec2(0.0, -0.31)) - 0.34;
    dBody = smin2(smin2(core, crown, 0.10), smin2(upS, loS, 0.10), 0.11);
    dBody = smin2(dBody, base, 0.10);

    // Signature tiny bobbing pale-mint leaf-dew bud on the upper right crown
    vec2 dp = q - vec2(0.29, 0.43 + sin(time * 2.9 + 0.7) * 0.022);
    dp = rot2(-0.42 + sin(time * 2.5) * 0.07) * dp;
    dAccent = sdEllipse2(dp, vec2(0.085, 0.125));
    accentCol = vec3(0.686, 0.957, 0.816);
    accentAlpha = 0.96;
    accentMaskBody = false;

    // Soft pillowy mint crown highlight
    dAccent2 = sdEllipse2(q - vec2(-0.10, 0.26), vec2(0.18, 0.10));
    accent2Col = vec3(0.76, 0.98, 0.87);
    accent2Alpha = 0.24 * detailVis;
  } else if (id == 3) {
    // 3: FERN — Graceful sky-blue water-droplet with luminous specular crescent
    bodyCol = vec3(0.278, 0.569, 0.953);  // #4791F3
    hiCol   = vec3(0.490, 0.745, 0.996);  // airy azure highlight
    loCol   = vec3(0.184, 0.420, 0.812);  // rich cobalt depth
    eyeCol  = vec3(0.082, 0.112, 0.188);
    eyeBase = vec2(0.188, -0.135);
    eyeRad  = vec2(0.068, 0.098);

    vec2 fq = q;
    fq.x -= sin(time * 2.5 + 1.1) * 0.032 * smoothstep(0.05, 0.65, q.y);
    float base = sdEllipse2(fq - vec2(0.0, -0.19), vec2(0.545, 0.505));
    float tip  = sdTriangle(fq, vec2(-0.39, -0.06), vec2(0.39, -0.06), vec2(0.0, 0.655)) - 0.085;
    dBody = smin2(base, tip, 0.15);

    // Signature curved water-droplet gloss arc along upper-left contour
    vec2 gp = fq - vec2(-0.07, -0.12);
    float gArc = sdArc(gp, 0.365, 2.08, 0.76, 0.034);
    float gDot = length(fq - vec2(-0.425, -0.175)) - 0.033;
    dAccent = min(gArc, gDot);
    accentCol = vec3(0.84, 0.94, 1.00);
    accentAlpha = mix(0.42, 0.68, detailVis);
    accentMaskBody = true;
  } else if (id == 4) {
    // 4: PEBBLE — Sculpted warm coral-terracotta stone shield guardian with luminous eyes
    bodyCol = vec3(0.882, 0.333, 0.275);  // #E15546
    hiCol   = vec3(0.969, 0.490, 0.408);  // warm coral crest
    loCol   = vec3(0.718, 0.220, 0.188);  // grounded terracotta shadow
    eyeCol  = vec3(0.996, 0.992, 0.980);
    eyeBase = vec2(0.185, -0.125);
    eyeRad  = vec2(0.070, 0.106);

    float stone = sdTriangle(q, vec2(-0.53, -0.45), vec2(0.53, -0.45), vec2(0.0, 0.50)) - 0.20;
    float baseCushion = sdEllipse2(q - vec2(0.0, -0.34), vec2(0.49, 0.26));
    dBody = smin2(stone, baseCushion, 0.085);

    // Signature subtle shield-gem crest mark on upper forehead
    vec2 cp = q - vec2(0.0, 0.245);
    dAccent = sdRoundedBox(rot2(0.78539816) * cp, vec2(0.068, 0.068), vec4(0.025));
    accentCol = vec3(1.00, 0.745, 0.655);
    accentAlpha = mix(0.48, 0.72, detailVis);
    accentMaskBody = true;
  } else {
    // 5: PIP — Luminous lavender-violet melody squircle with twin bouncy tufts
    bodyCol = vec3(0.518, 0.388, 0.925);  // #8463EC
    hiCol   = vec3(0.678, 0.557, 0.988);  // airy lilac sheen
    loCol   = vec3(0.396, 0.271, 0.788);  // rich royal violet
    eyeCol  = vec3(0.996, 0.996, 1.000);
    eyeBase = vec2(0.198, -0.075);
    eyeRad  = vec2(0.070, 0.106);

    float sq = sdRoundedBox(q - vec2(0.0, -0.12), vec2(0.555, 0.495), vec4(0.30));
    vec2 tq = vec2(abs(q.x) - 0.235, q.y - 0.365);
    tq = rot2(-0.24 + sin(time * 3.4 + 0.5) * 0.085) * tq;
    float tufts = sdEllipse2(tq, vec2(0.115, 0.165));
    dBody = smin2(sq, tufts, 0.085);

    // Soft lilac forehead shimmer arc & subtle cozy belly patch
    dAccent = sdEllipse2(q - vec2(0.0, 0.21), vec2(0.19, 0.075));
    accentCol = vec3(0.84, 0.77, 1.00);
    accentAlpha = 0.28 * detailVis;
    accentMaskBody = true;

    dAccent2 = sdEllipse2(q - vec2(0.0, -0.36), vec2(0.28, 0.14));
    accent2Col = vec3(0.76, 0.68, 1.00);
    accent2Alpha = 0.20 * detailVis;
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

  // Subtle sprout stem socket contact shadow on Oran's crown
  if (id == 0 && bodyCov > 0.001) {
    float dSock = sdEllipse2(q - vec2(0.0, 0.395), vec2(0.115, 0.042));
    float sockCov = (1.0 - smoothstep(-0.02, 0.05, dSock)) * bodyCov;
    if (sockCov > 0.001) {
      outCol = blendOver(outCol, vec4(loCol * 0.78, sockCov * 0.40));
    }
  }

  // Secondary soft body glow/patch (masked inside silhouette)
  if (accent2Alpha > 0.002 && dAccent2 < 5.0 && bodyCov > 0.001) {
    float a2Cov = (1.0 - smoothstep(-0.04, 0.08, dAccent2)) * bodyCov;
    if (a2Cov > 0.001) {
      outCol = blendOver(outCol, vec4(accent2Col, a2Cov * accent2Alpha));
    }
  }

  // Primary signature accent (Oran sprout, Scout inner ear, Moss dewdrop, Fern gloss, Pebble crest, Pip shimmer)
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
    if (id <= 3) {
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
      vec3 blush = (id == 4) ? vec3(1.00, 0.78, 0.70) : vec3(1.00, 0.56, 0.58);
      outCol = blendOver(outCol, vec4(blush, cCov * cheekAmt * 0.48));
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
      vec4 b = vColor2;
      float fillA = fillCol.a * (1.0 - borderFactor);
      float bordA = b.a * borderFactor;
      float outA = fillA + bordA;
      vec3 rgb = (outA > 0.0001) ? (fillCol.rgb * fillA + b.rgb * bordA) / outA : b.rgb;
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
    // Diagonal hatched rounded rect (for Cumora stacked bar charts & T3 Code threads)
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
