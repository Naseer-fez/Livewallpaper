// Armored Sentinel — animated, interactive HLSL benchmark for LiveWallpaper.
// Controls: move the pointer to steer the visor and flight path; hold left mouse
// to charge the core and intensify the cursor field and energy pulses.
// Shader model 4.0 / D3D11. All geometry is procedural; no external assets.

cbuffer ShaderUniforms : register(b0) {
    float i_time;
    float3 i_resolution; // width, height, aspect
    float4 i_mouse;      // pixel x, pixel y, left button, padding
    float4 i_audio;
    float i_depth;
    int i_frame;
};

struct VS_OUTPUT { float4 Pos : SV_POSITION; float2 UV : TEXCOORD0; };
struct Hit { float d; float m; };

float sdSphere(float3 p, float r) { return length(p) - r; }
float sdEllipsoid(float3 p, float3 r) {
    float k0 = length(p / r);
    float k1 = length(p / (r * r));
    return k0 * (k0 - 1.0) / max(k1, 0.0001);
}
float sdCapsule(float3 p, float3 a, float3 b, float r) {
    float3 pa = p - a, ba = b - a;
    float h = saturate(dot(pa, ba) / max(dot(ba, ba), 0.0001));
    return length(pa - ba * h) - r;
}
float sdRoundBox(float3 p, float3 b, float r) {
    float3 q = abs(p) - b;
    return length(max(q, 0.0)) + min(max(q.x, max(q.y, q.z)), 0.0) - r;
}
float smoothMin(float a, float b, float k) {
    float h = saturate(0.5 + 0.5 * (b - a) / k);
    return lerp(b, a, h) - k * h * (1.0 - h);
}
Hit addPart(Hit h, float d, float material) {
    if (d < h.d) { h.d = d; h.m = material; }
    return h;
}

// Articulated body: independent shoulder, elbow, hip and knee motion keeps the
// silhouette alive even when the pointer is still.
Hit heroMap(float3 p, float t, float2 aim) {
    Hit h; h.d = 100.0; h.m = 0.0;
    float bob = sin(t * 2.1) * 0.09 + sin(t * 4.3) * 0.025;
    p.y -= bob;
    float sway = sin(t * 0.73) * 0.14 + aim.x * 0.13;
    float tilt = sin(t * 1.15) * 0.055 - aim.x * 0.10;
    float c = cos(tilt), s = sin(tilt);
    p.xy = float2(c * p.x - s * p.y, s * p.x + c * p.y);
    p.x -= sway;

    // Dark undersuit and overlapping chest / abdomen armor.
    h = addPart(h, sdEllipsoid(p - float3(0, 0.18, 0), float3(0.62, 0.73, 0.34)), 1);
    h = addPart(h, sdEllipsoid(p - float3(0, 0.54, 0.025), float3(0.67, 0.37, 0.37)), 2);
    h = addPart(h, sdRoundBox(p - float3(0, 0.12, 0.12), float3(0.43, 0.31, 0.24), 0.16), 2);
    h = addPart(h, sdEllipsoid(p - float3(0, -0.46, 0), float3(0.40, 0.30, 0.29)), 3);
    h = addPart(h, sdEllipsoid(p - float3(0, 0.91, 0), float3(0.20, 0.18, 0.21)), 1);

    // Helmet, cheek guards and a wide luminous face shield.
    h = addPart(h, sdEllipsoid(p - float3(0, 1.30, 0.025), float3(0.34, 0.42, 0.31)), 4);
    h = addPart(h, sdEllipsoid(p - float3(-0.255, 1.08, 0.075), float3(0.105, 0.20, 0.22)), 2);
    h = addPart(h, sdEllipsoid(p - float3( 0.255, 1.08, 0.075), float3(0.105, 0.20, 0.22)), 2);

    // Shoulder pauldrons, segmented biceps and forearms. Their swing follows
    // time and pointer aim, with asymmetry for a more natural flight pose.
    [unroll] for (int side = -1; side <= 1; side += 2) {
        float x = (float)side;
        float phase = t * 2.15 + x * 0.72;
        float shoulderY = 0.59 + sin(phase) * 0.075 + aim.y * 0.10;
        float elbowY = 0.17 + sin(phase + 1.0) * 0.13;
        float wristY = -0.12 + sin(phase + 1.65) * 0.16;
        float shoulderX = x * 0.61;
        float elbowX = x * (0.87 + sin(phase) * 0.055) + aim.x * 0.08;
        float wristX = x * (1.04 + cos(phase) * 0.08) + aim.x * 0.15;
        float3 shoulder = float3(shoulderX, shoulderY, 0.015);
        float3 elbow = float3(elbowX, elbowY, 0.035);
        float3 wrist = float3(wristX, wristY, 0.09);
        h = addPart(h, sdEllipsoid(p - (shoulder + float3(0, 0.02, 0)), float3(0.28, 0.25, 0.30)), 2);
        h = addPart(h, sdCapsule(p, shoulder, elbow, 0.175), 1);
        h = addPart(h, sdEllipsoid(p - (shoulder * 0.63 + elbow * 0.37), float3(0.18, 0.18, 0.23)), 2);
        h = addPart(h, sdCapsule(p, elbow, wrist, 0.16), 2);
        h = addPart(h, sdEllipsoid(p - (elbow * 0.50 + wrist * 0.50), float3(0.17, 0.19, 0.22)), 2);
        h = addPart(h, sdRoundBox(p - (wrist + float3(0, -0.12, 0.08)), float3(0.125, 0.17, 0.15), 0.075), 1);
        // Twin back thrusters and articulated legs.
        h = addPart(h, sdRoundBox(p - float3(x * 0.43, 0.38, -0.36), float3(0.15, 0.36, 0.24), 0.12), 3);
        float stride = sin(t * 2.15 + x * 1.1);
        float3 hip = float3(x * 0.25, -0.56, 0.015);
        float3 knee = float3(x * (0.32 + stride * 0.13), -1.13 + abs(stride) * 0.11, -0.01);
        float3 ankle = float3(x * (0.34 + stride * 0.11), -1.65, 0.04);
        h = addPart(h, sdCapsule(p, hip, knee, 0.205), 1);
        h = addPart(h, sdEllipsoid(p - knee, float3(0.22, 0.19, 0.22)), 2);
        h = addPart(h, sdCapsule(p, knee, ankle, 0.165), 2);
        h = addPart(h, sdRoundBox(p - (ankle + float3(0, -0.13, 0.13)), float3(0.20, 0.18, 0.31), 0.09), 3);
        // Visible turbine apertures behind the calves.
        h = addPart(h, sdEllipsoid(p - float3(x * 0.44, -1.28, -0.20), float3(0.10, 0.16, 0.10)), 5);
    }
    return h;
}

Hit sceneMap(float3 p, float t, float2 aim) {
    Hit h = heroMap(p, t, aim);
    // Floating debris / armor fragments pass through the foreground.
    [unroll] for (int k = 0; k < 4; ++k) {
        float fk = (float)k;
        float z = fmod(t * (1.4 + fk * 0.23) + fk * 2.7, 8.0) - 4.0;
        float x = sin(t * (0.7 + fk * 0.19) + fk * 8.1) * (1.3 + fk * 0.13);
        float y = cos(t * 0.9 + fk * 4.0) * 1.0;
        float d = sdRoundBox(p - float3(x, y, z), float3(0.07, 0.11, 0.16), 0.035);
        h = addPart(h, d, 6);
    }
    return h;
}

float3 calcNormal(float3 p, float t, float2 aim) {
    float2 e = float2(0.0025, 0.0);
    return normalize(float3(
        sceneMap(p + e.xyy, t, aim).d - sceneMap(p - e.xyy, t, aim).d,
        sceneMap(p + e.yxy, t, aim).d - sceneMap(p - e.yxy, t, aim).d,
        sceneMap(p + e.yyx, t, aim).d - sceneMap(p - e.yyx, t, aim).d));
}

float softShadow(float3 ro, float3 rd, float t, float2 aim) {
    float result = 1.0, travel = 0.035;
    [loop] for (int i = 0; i < 18; ++i) {
        float h = sceneMap(ro + rd * travel, t, aim).d;
        result = min(result, 12.0 * h / max(travel, 0.02));
        travel += clamp(h, 0.025, 0.24);
        if (result < 0.025 || travel > 4.0) break;
    }
    return saturate(result);
}

float hash21(float2 p) {
    p = frac(p * float2(123.34, 456.21)); p += dot(p, p + 45.32);
    return frac(p.x * p.y);
}
float noise21(float2 p) {
    float2 i = floor(p), f = frac(p); f *= f * (3.0 - 2.0 * f);
    float a = hash21(i), b = hash21(i + float2(1, 0));
    float c = hash21(i + float2(0, 1)), d = hash21(i + 1.0);
    return lerp(lerp(a, b, f.x), lerp(c, d, f.x), f.y);
}

float3 background(float2 uv, float t, float2 mouseUV, float click, float pulseAge) {
    float2 p = uv;
    float3 col = lerp(float3(0.008, 0.012, 0.035), float3(0.055, 0.016, 0.105), saturate(uv.y * 0.45 + 0.48));
    float nebula = noise21(p * 4.5 + float2(t * 0.08, -t * 0.035)) * noise21(p * 9.0 - t * 0.06);
    col += float3(0.12, 0.025, 0.19) * pow(nebula, 1.4);

    // Deep star field with twinkle and diagonal high-speed streaks.
    float2 starCell = floor((uv + float2(t * 0.025, t * 0.008)) * float2(92, 56));
    float star = hash21(starCell);
    float twinkle = 0.45 + 0.55 * sin(t * (2.0 + star * 7.0) + star * 60.0);
    col += step(0.988, star) * twinkle * float3(0.55, 0.78, 1.0);
    float streakField = abs(frac((uv.x + uv.y * 0.24) * 24.0 + t * 0.75) - 0.5);
    float streaks = exp(-streakField * 100.0) * step(0.90, hash21(floor(uv * float2(17, 9))));
    col += streaks * float3(0.10, 0.48, 0.85) * 0.32;

    // Distant layered megacity, window bands and a hot horizon.
    float skyline = -0.36 + 0.08 * sin(uv.x * 5.0) + 0.035 * sin(uv.x * 13.0 + t * 0.08);
    float buildingA = step(uv.y, skyline + step(0.72, hash21(floor(uv.x * 25.0))) * 0.36);
    float buildingB = step(uv.y, skyline - 0.10 + step(0.62, hash21(floor(uv.x * 42.0 + 7.0))) * 0.30);
    float floors = step(0.82, frac(uv.y * 34.0 + floor(uv.x * 27.0) * 0.47));
    float windows = step(0.89, hash21(floor(uv * float2(118, 56))));
    float city = max(buildingA, buildingB);
    col = lerp(col, float3(0.012, 0.024, 0.065), city * 0.83);
    col += city * floors * windows * float3(0.08, 0.42, 0.72) * (0.45 + 0.55 * sin(t * 1.7 + uv.x * 13.0));
    col += exp(-abs(uv.y + 0.37) * 12.0) * float3(0.04, 0.27, 0.55) * 0.55;

    // Cursor attracts the camera and paints a moving cyan field; click/release
    // drives an expanding annular shockwave that continues after mouse-up.
    float2 cursorUV = mouseUV * float2(i_resolution.z, 1.0);
    float2 cursorDelta = uv - cursorUV;
    float md = length(cursorDelta);
    col += float3(0.02, 0.20, 0.42) * exp(-md * 7.0) * (0.18 + click * 0.45);
    float ringRadius = frac(pulseAge * 0.72) * 1.85;
    float ring = exp(-abs(md - ringRadius) * 54.0) * exp(-pulseAge * 0.55);
    col += ring * float3(0.10, 0.80, 1.0) * 1.6;
    // Persistent, high-contrast targeting reticle makes pointer tracking easy
    // to see at a glance; holding the button contracts it and turns it amber.
    float reticleRadius = lerp(0.047, 0.029, click) + 0.003 * sin(t * 5.0);
    float reticleRing = exp(-abs(md - reticleRadius) * 500.0);
    float reticleGap = smoothstep(0.008, 0.014, abs(cursorDelta.x)) * smoothstep(0.008, 0.014, abs(cursorDelta.y));
    float crossX = exp(-abs(cursorDelta.y) * 550.0) * step(abs(cursorDelta.x), 0.065);
    float crossY = exp(-abs(cursorDelta.x) * 550.0) * step(abs(cursorDelta.y), 0.065);
    float3 reticleColor = lerp(float3(0.10, 0.82, 1.0), float3(1.0, 0.48, 0.12), click);
    col += reticleColor * (reticleRing * reticleGap * 1.55 + (crossX + crossY) * 0.72);
    // Thin orbital arcs around the hero, with independently moving dash phases.
    float orbitD = abs(length(uv * float2(i_resolution.z, 1.0)) - (0.66 + 0.035 * sin(t * 1.3)));
    float arcMask = step(0.16, frac(atan2(uv.y, uv.x) * 2.2 + t * 0.15));
    col += exp(-orbitD * 90.0) * arcMask * float3(0.05, 0.33, 0.62) * 0.32;
    return col;
}

float4 main(VS_OUTPUT input) : SV_TARGET {
    float2 uv = input.UV - 0.5;
    // The fullscreen triangle's UV origin is top-left; ray space is y-up.
    // Match this conversion to the pixel-space mouse coordinates from Win32.
    uv.y = -uv.y;
    uv.x *= i_resolution.z;
    float2 mouseUV = (i_mouse.xy / max(i_resolution.xy, 1.0)) - 0.5;
    mouseUV.y = -mouseUV.y;
    float2 aim = float2(mouseUV.x / max(i_resolution.z, 0.1), mouseUV.y);
    float click = step(0.5, i_mouse.z);
    float t = i_time;
    float pulseAge = fmod(t, 2.55);

    // Gentle parallax camera tracking and animated camera shake at high speed.
    float2 cameraShift = mouseUV * float2(0.20, 0.12) + float2(sin(t * 0.55), cos(t * 0.73)) * 0.012;
    float3 ro = float3(cameraShift.x, 0.22 + cameraShift.y, -7.4);
    float3 target = float3(aim.x * 0.24, 0.02 + aim.y * 0.16, 0.0);
    float3 ww = normalize(target - ro);
    float3 uu = normalize(cross(float3(0, 1, 0), ww));
    float3 vv = cross(ww, uu);
    float3 rd = normalize(uu * uv.x + vv * uv.y + ww * 1.42);

    float3 color = background(uv, t, mouseUV, click, pulseAge);
    float travel = 0.0;
    float material = 0.0;
    bool hit = false;
    // Deliberately substantial primary ray budget for an engine stress scene.
    [loop] for (int stepIndex = 0; stepIndex < 76; ++stepIndex) {
        float3 pos = ro + rd * travel;
        Hit h = sceneMap(pos, t, aim);
        if (h.d < 0.0035) { material = h.m; hit = true; break; }
        travel += max(h.d * 0.82, 0.012);
        if (travel > 18.0) break;
    }

    if (hit) {
        float3 pos = ro + rd * travel;
        float3 n = calcNormal(pos, t, aim);
        float3 heroP = pos - float3(sin(t * 0.73) * 0.14 + aim.x * 0.13, sin(t * 2.1) * 0.09 + sin(t * 4.3) * 0.025, 0);
        float3 lightDir = normalize(float3(-0.55, 0.82, -0.52));
        float3 light2 = normalize(float3(0.62, 0.22, -0.75));
        float shadow = softShadow(pos + n * 0.012, lightDir, t, aim);
        float diff = saturate(dot(n, lightDir)) * shadow;
        float rim = pow(1.0 - saturate(dot(n, -rd)), 3.0);
        float spec = pow(saturate(dot(reflect(-lightDir, n), -rd)), 38.0) * shadow;
        float3 base = float3(0.045, 0.075, 0.13);
        if (material < 1.5) base = float3(0.025, 0.045, 0.075);              // carbon undersuit
        else if (material < 2.5) base = float3(0.40, 0.53, 0.68);           // titanium plates
        else if (material < 3.5) base = float3(0.075, 0.13, 0.22);          // deep blue armor
        else if (material < 4.5) base = float3(0.10, 0.18, 0.29);          // helmet shell
        else if (material < 5.5) base = float3(0.08, 0.52, 0.90);          // turbine glow
        else base = float3(0.23, 0.58, 0.70);                              // flying fragments

        // Brushed metal microtexture and fine panel seams catch the light.
        float brushed = 0.91 + 0.09 * sin(heroP.y * 180.0 + heroP.x * 24.0);
        float panel = smoothstep(0.025, 0.0, abs(frac(heroP.y * 5.0 + 0.5) - 0.5));
        base *= brushed * (1.0 - panel * 0.22);
        color = base * (0.17 + diff * 1.18) + spec * float3(0.70, 0.84, 1.0);
        color += rim * float3(0.04, 0.31, 0.70) * 1.55;
        color += saturate(dot(n, light2)) * float3(0.38, 0.08, 0.025) * 0.40;

        // Reactor lens, animated concentric rings and sharp arc-reactor flare.
    float chestD = length(heroP - float3(0, 0.51, -0.34));
        float reactor = exp(-chestD * 22.0) * (0.8 + 0.2 * sin(t * 8.0));
        float reactorRing = exp(-abs(chestD - 0.115) * 95.0);
        color += reactor * float3(0.08, 0.77, 1.0) * 3.4;
        color += reactorRing * float3(0.12, 0.55, 1.0) * 1.2;
        float visorD = length((heroP.xy - float2(0, 1.32)) * float2(1.0, 1.45));
        float visor = exp(-abs(heroP.y - 1.34 - abs(heroP.x) * 0.17) * 55.0) * step(abs(heroP.x), 0.245) * step(1.19, heroP.y) * step(heroP.y, 1.43);
        color += visor * float3(0.08, 0.58, 1.0) * (1.2 + click * 1.7);
        color += exp(-abs(heroP.z + 0.19) * 70.0) * step(0.15, abs(heroP.x)) * step(abs(heroP.x), 0.50) * step(-0.30, heroP.y) * step(heroP.y, 0.72) * float3(0.02, 0.38, 0.72) * 0.65;

        // Thruster plumes lengthen, flicker and pulse with the mouse button.
        float exhaust = exp(-abs(frac((pos.y + t * 3.2) * 7.0) - 0.5) * 8.0);
        float thrusterMask = exp(-length(pos.xz - float2(0.0, 0.35)) * 1.1) * step(pos.z, -0.27);
        color += thrusterMask * exhaust * float3(0.08, 0.42, 1.0) * (0.4 + 0.45 * sin(t * 27.0));
        color += click * reactor * float3(0.05, 0.60, 1.0) * 2.0;

        float fog = 1.0 - exp(-travel * 0.025);
        color = lerp(color, float3(0.025, 0.035, 0.10), fog * 0.52);
    }

    // Foreground speed particles, mouse-reactive lens flare and cinematic grade.
    float2 flowUV = uv + float2(mouseUV.x * 0.12, 0);
    float particles = step(0.994, hash21(floor((flowUV + float2(t * 0.16, -t * 0.42)) * float2(120, 75))));
    color += particles * float3(0.10, 0.50, 0.90) * (0.45 + click * 0.55);
    float vignette = saturate(1.0 - dot(uv * float2(0.78, 0.95), uv * float2(0.78, 0.95)) * 0.62);
    color *= vignette;
    color = color / (1.0 + color * 0.18); // soft highlight roll-off
    return float4(saturate(color), 1.0);
}
