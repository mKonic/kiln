// Glass: rounded pieces that merge where they come close, bending and tinting the blurred image of
// what is behind them (uAtlas). Rows of uFilters from vParams.x (see DrawScope::DrawGlassPieces):
//   0: piece count, merge distance, rim width, alpha; lens depth, bend, dispersion, saturation;
//      darkest, lightest, rim light, edge shade; light x, light y, shadow alpha, shadow radius;
//      shadow offset, solidity, 0, 0; solid colour (straight)
//   one per piece: rect (left, top, right, bottom); radii (tl, tr, br, bl); tint (straight);
//      press x, press y, glow, glow radius; presence
// Lengths are local. vPaint: the local to device matrix's linear part. vPaint2: the image's
// device origin, then uv per device pixel; vUvMax: the image's last texel centre.

float glassPiece(vec2 p, vec4 rect, vec4 radii, out vec2 normal) {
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
    return min(max(q.x, q.y), 0.0) + length(max(q, 0.0)) - r;
}

vec3 glassImage(vec2 device) {
    vec4 t = texture(uAtlas, clamp((device - vPaint2.xy) * vPaint2.zw, vec2(0.0), vUvMax));
    return t.rgb + (1.0 - t.a) * 0.5;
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
        float pd = glassPiece(p, rect, radii, pn);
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

    float covered = aaCoverage(d, p);
    vec3 c = vec3(0.0);
    if (covered > 0.0) {
        // A rounded edge: rays bend inward, most at the rim, not at all past the lens's depth.
        float t = lens.x > 0.0 ? clamp(1.0 + d / lens.x, 0.0, 1.0) : 0.0;
        vec2 bend = -n * t * t * t * lens.y * edge;   // past a third of the depth it folds the image over at the rim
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
        float vivid = t * t * t * 0.7;
        float low = tone.x * (1.0 - vivid), high = mix(tone.y, 1.0, vivid);
        c = low + c * (high - low);
        if (tint.a > 0.0) c = mix(c, clamp(tint.rgb / tint.a * (0.88 + 0.2 * l), 0.0, 1.0), tint.a);
        c = mix(c, mix(solid.rgb, tint.a > 0.0 ? tint.rgb / tint.a : solid.rgb, tint.a), extra.y);
        c += (1.0 - c) * min(glow, 1.0) * 0.55;
        // Light along the rim, on the side that faces it and, fainter, on the far one.
        float facing = dot(n, light.xy);
        float rim = clamp(1.0 + d / head.z, 0.0, 1.0);
        float lit = 0.22 + 0.78 * pow(abs(facing), 2.0) * (facing > 0.0 ? 1.0 : 0.65);
        float sheen = clamp(1.0 + d / (head.z * 5.0), 0.0, 1.0);
        c += (1.0 - c) * (rim * rim * lit + sheen * sheen * max(facing, 0.0) * 0.22) * tone.z * edge;
    }
    // Under the glass's edge: a thin dark line and a soft shadow.
    float below = max(d - extra.x * n.y, 0.0) / max(light.w, 1e-3);
    float shade = max(light.z * exp(-below * below * 3.0), tone.w * clamp(1.0 - max(d, 0.0) / (head.z * 0.6), 0.0, 1.0));
    covered *= presence;
    return vec4(c * covered, covered + (1.0 - covered) * shade * presence) * head.w;
}
