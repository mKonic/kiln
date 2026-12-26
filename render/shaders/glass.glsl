// Glass: rounded pieces that merge where they come close, bending and tinting the blurred image of
// what is behind them (uAtlas). Rows of uFilters from vParams.x (see DrawScope::DrawGlassPieces):
//   0: piece count, merge distance, rim width, alpha; lens depth, bend, dispersion, saturation;
//      darkest, lightest, rim light, edge shade; light x, light y, shadow alpha, shadow radius;
//      shadow offset, solidity, the material's row (-1: none), corner smoothing; solid colour
//      (straight), the material's fill count + shadow count / 64
//   one per piece: rect (left, top, right, bottom); radii (tl, tr, br, bl); tint (straight);
//      press x, press y, glow, glow radius; presence
// Lengths are local. vPaint: the local to device matrix's linear part. vPaint2: the image's
// device origin, then uv per device pixel; vUvMax: the image's last texel centre.

// A corner that starts to turn (1 + s) r before its end: a p-norm fitted to the usual design
// tools' construction for s of 0 to 1, and less smooth where the piece is too small for it.
const float kSmoothN[11] = float[](2.0, 2.2739, 2.5440, 2.8070, 3.0590, 3.3005, 3.5321, 3.7545, 3.9687, 4.1762, 4.3511);
float smoothCorner(vec2 a, vec2 h, float r, float smoothing) {
    float shorter = min(h.x, h.y);
    float s = clamp(min(smoothing, shorter / max(r, 1e-3) - 1.0), 0.0, 1.0);
    float extent = min((1.0 + s) * r, shorter);
    int i = min(int(s * 10.0), 9);
    float n = mix(kSmoothN[i], kSmoothN[i + 1], s * 10.0 - float(i));
    vec2 q = a - h + extent, m = max(q, vec2(0.0));
    float len = n == 2.0 || m.x * m.y == 0.0 ? length(m) : pow(pow(m.x, n) + pow(m.y, n), 1.0 / n);
    return len + min(max(q.x, q.y), 0.0) - extent;
}

float glassPiece(vec2 p, vec4 rect, vec4 radii, float smoothing, out vec2 normal) {
    vec2 h = (rect.zw - rect.xy) * 0.5;
    vec2 c = p - (rect.xy + rect.zw) * 0.5;
    vec2 side = c.x < 0.0 ? radii.xw : radii.yz;
    float shorter = min(h.x, h.y);
    float r = min(c.y < 0.0 ? side.x : side.y, shorter);
    vec2 a = abs(c), s = vec2(c.x < 0.0 ? -1.0 : 1.0, c.y < 0.0 ? -1.0 : 1.0);
    vec2 q = a - h + r;
    // The lens turns its corner over a wider arc than the outline, so its image has no crease.
    vec2 g = a - h + min(max(r * 1.5, shorter * 0.35), shorter);
    normal = s * (max(g.x, g.y) > 0.0 ? normalize(max(g, vec2(0.0)) + 1e-5) : g.x > g.y ? vec2(1.0, 0.0) : vec2(0.0, 1.0));
    if (smoothing > 0.0 && r > 0.0) return smoothCorner(a, h, r, smoothing);
    return min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - r;
}

vec3 glassImage(vec2 device) {
    vec4 t = texture(uAtlas, clamp((device - vPaint2.xy) * vPaint2.zw, vec2(0.0), vUvMax));
    return t.rgb + (1.0 - t.a) * 0.5;
}

// The outline of all pieces together at `p`.
float glassOutline(vec2 p, int row, int count, float merge, float smoothing) {
    float d = 1e6;
    vec2 unused;
    for (int i = 0; i < 16; i++) {
        if (i >= count) break;
        float pd = glassPiece(p, texelFetch(uFilters, ivec2(0, row + 1 + i), 0), texelFetch(uFilters, ivec2(1, row + 1 + i), 0), smoothing, unused);
        float w = i == 0 ? 1.0 : merge > 0.0 ? clamp(0.5 + 0.5 * (d - pd) / merge, 0.0, 1.0) : step(pd, d);
        d = i == 0 ? pd : mix(d, pd, w) - merge * w * (1.0 - w);
    }
    return d;
}

vec4 materialTexel(int row, int i) { return texelFetch(uFilters, ivec2(i % 6, row + i / 6), 0); }

// GlassLayers::Blend of a grey onto `b`.
vec3 materialBlend(int mode, vec3 b, float s) {
    if (mode == 1) return min(b, vec3(s));
    if (mode == 2) return b * s;
    if (mode == 3) return max(b, vec3(s));
    if (mode == 4) return b + s - b * s;
    if (mode == 5) {
        vec3 c = b + (s - dot(b, vec3(0.3, 0.59, 0.11)));
        float l = s, n = min(min(c.r, c.g), c.b), x = max(max(c.r, c.g), c.b);
        if (n < 0.0) c = l + (c - l) * l / max(l - n, 1e-5);
        if (x > 1.0) c = l + (c - l) * (1.0 - l) / max(x - l, 1e-5);
        return c;
    }
    if (mode == 6) return max(b + s - 1.0, vec3(0.0));
    if (mode == 7) return min(b + s, vec3(1.0));
    return vec3(s);
}

// How much of a straight edge `d` away, blurred by `sigma`, covers here.
float softEdge(float d, float sigma, float px) {
    if (sigma < 0.25 * px) return clamp(0.5 - d / px, 0.0, 1.0);
    float x = abs(d) * 0.70710678 / sigma;
    float t = 1.0 + (0.278393 + (0.230389 + 0.078108 * x * x) * x) * x;
    t *= t;
    float e = 0.5 / (t * t);
    return d > 0.0 ? e : 1.0 - e;
}

vec4 glassColor(vec2 p) {
    int row = int(vParams.x + 0.5);
    vec4 head = texelFetch(uFilters, ivec2(0, row), 0);
    vec4 lens = texelFetch(uFilters, ivec2(1, row), 0);
    vec4 tone = texelFetch(uFilters, ivec2(2, row), 0);
    vec4 light = texelFetch(uFilters, ivec2(3, row), 0);
    vec4 extra = texelFetch(uFilters, ivec2(4, row), 0);
    vec4 solid = texelFetch(uFilters, ivec2(5, row), 0);

    int count = int(head.x + 0.5);
    float d = 1e6, glow = 0.0, presence = 0.0;
    vec2 n = vec2(0.0, 1.0);
    vec4 tint = vec4(0.0);
    for (int i = 0; i < 16; i++) {
        if (i >= count) break;
        int at = row + 1 + i;
        vec4 rect = texelFetch(uFilters, ivec2(0, at), 0), radii = texelFetch(uFilters, ivec2(1, at), 0);
        vec4 pt = texelFetch(uFilters, ivec2(2, at), 0), press = texelFetch(uFilters, ivec2(3, at), 0);
        vec4 rest = texelFetch(uFilters, ivec2(4, at), 0);
        vec2 pn;
        float pd = glassPiece(p, rect, radii, extra.w, pn);
        // Polynomial smooth minimum; its weights blend what belongs to each piece.
        float w = i == 0 ? 1.0 : head.y > 0.0 ? clamp(0.5 + 0.5 * (d - pd) / head.y, 0.0, 1.0) : step(pd, d);
        d = i == 0 ? pd : mix(d, pd, w) - head.y * w * (1.0 - w);
        n = mix(n, pn, w);
        tint = mix(tint, vec4(pt.rgb * pt.a, pt.a), w);
        presence = mix(presence, rest.x, w);
        if (press.z > 0.0) {
            vec2 to = (p - press.xy) / press.w;
            glow += press.z * exp(-dot(to, to));
        }
    }
    float nl = length(n);
    n = nl > 1e-4 ? n / nl : vec2(0.0);
    float edge = min(nl * 1.6, 1.0);   // where two pieces meet their edges face each other and cancel out

    int material = int(floor(extra.z + 0.5)), fills = int(solid.w), shadows = int(fract(solid.w) * 64.0 + 0.5);
    float px = max(length(fwidth(p)) * 0.70710678, 1e-5);
    float covered = aaCoverage(d, p);
    vec3 c = vec3(0.0);
    if (covered > 0.0) {
        // A rounded edge: rays bend inward, most at the rim, not at all past the lens's depth.
        float t = lens.x > 0.0 ? clamp(1.0 + d / lens.x, 0.0, 1.0) : 0.0;
        vec2 bend = -n * t * t * (material >= 0 ? 1.0 : t) * lens.y * edge;   // past a third of the depth it folds the image over at the rim
        vec2 to = mat2(vPaint.x, vPaint.y, vPaint.z, vPaint.w) * bend;
        vec2 at = fragDevice();
        c = glassImage(at + to);
        if (lens.z > 0.0 && t > 0.0) {
            c.r = glassImage(at + to * (1.0 + lens.z)).r;
            c.b = glassImage(at + to * (1.0 - lens.z)).b;
        }
        const vec3 luma = vec3(0.2126, 0.7152, 0.0722);
        c = clamp(mix(vec3(dot(c, luma)), c, lens.w), 0.0, 1.0);
        float l = dot(c, luma);
        // Evened out for what is read on it, less so towards the rim, which nothing is read on.
        float vivid = material >= 0 ? 0.0 : t * t * t * 0.7;
        if (material >= 0)
            for (int i = 0; i < fills; i++) {
                vec4 f = materialTexel(material, i);
                c = mix(c, materialBlend(int(f.z + 0.5), c, f.x), f.y);
            }
        float low = tone.x * (1.0 - vivid), high = mix(tone.y, 1.0, vivid);
        c = low + c * (high - low);
        if (tint.a > 0.0) c = mix(c, clamp(tint.rgb / tint.a * (0.88 + 0.2 * l), 0.0, 1.0), tint.a);
        c = mix(c, mix(solid.rgb, tint.a > 0.0 ? tint.rgb / tint.a : solid.rgb, tint.a), extra.y);
        c += (1.0 - c) * min(glow, 1.0) * 0.55;
        // Light along the rim, on the side that faces it and, fainter, on the far one.
        float facing = dot(n, light.xy);
        float rim = clamp(1.0 + d / head.z, 0.0, 1.0);
        float lit = 0.22 + 0.78 * pow(abs(facing), 2.0) * (facing > 0.0 ? 1.0 : 0.65);
        if (material >= 0)
            for (int i = 0; i < shadows; i++) {
                vec4 s = materialTexel(material, fills + 2 * i), at = materialTexel(material, fills + 2 * i + 1);
                // The hole it is cast through; nothing where that surely covers all.
                if (s.w < 0.5 || d + length(at.xy) + at.w < -3.0 * at.z - px) continue;
                float hole = softEdge(glassOutline(p - at.xy, row, count, head.y, extra.w) + at.w, at.z, px);
                c = mix(c, materialBlend(int(s.z + 0.5), c, s.x), (1.0 - hole) * s.y * (1.0 - extra.y));
            }
        float sheen = clamp(1.0 + d / (head.z * 5.0), 0.0, 1.0);
        c += (1.0 - c) * (rim * rim * lit + sheen * sheen * max(facing, 0.0) * 0.22) * tone.z * edge;
    }
    // Under the glass's edge: a thin dark line and a soft shadow.
    float below = max(d - extra.x * n.y, 0.0) / max(light.w, 1e-3);
    float shade = max(light.z * exp(-below * below * 3.0), tone.w * clamp(1.0 - max(d, 0.0) / (head.z * 0.6), 0.0, 1.0));
    if (material >= 0 && covered < 1.0)
        for (int i = 0; i < shadows; i++) {
            vec4 s = materialTexel(material, fills + 2 * i), at = materialTexel(material, fills + 2 * i + 1);
            if (s.w > 0.5) continue;
            // As a black that darkens white as much: what is under it is not at hand here.
            float dark = (1.0 - s.x) * s.y * softEdge(glassOutline(p - at.xy, row, count, head.y, extra.w) - at.w, at.z, px);
            shade = 1.0 - (1.0 - shade) * (1.0 - dark);
        }
    covered *= presence;
    return vec4(c * covered, covered + (1.0 - covered) * shade * presence) * head.w;
}
