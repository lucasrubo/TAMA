#version 440

// Tamashi v2: gradiente "mesh" animado (5 cores que se movem e se misturam), recortado
// pela máscara (o alfa de `mask`). Usado pelo Logo (o fantasma).

layout(location = 0) in vec2 qt_TexCoord0;
layout(location = 0) out vec4 fragColor;

layout(std140, binding = 0) uniform buf {
    mat4 qt_Matrix;
    float qt_Opacity;
    float time;
    vec4 c0;
    vec4 c1;
    vec4 c2;
    vec4 c3;
    vec4 c4;
};

layout(binding = 1) uniform sampler2D mask;

vec2 blob(float i, float t) {
    return vec2(0.5) + 0.38 * vec2(sin(t * (0.6 + 0.13 * i) + i * 1.7),
                                   cos(t * (0.5 + 0.11 * i) * 1.3 + i * 2.3));
}

void main() {
    float t = time;
    vec2 uv = qt_TexCoord0;
    // Distorção suave, para as manchas não ficarem redondas.
    uv += 0.08 * vec2(sin(uv.y * 6.0 + t * 0.7), cos(uv.x * 5.0 - t * 0.6));

    vec3 cols[5] = vec3[5](c0.rgb, c1.rgb, c2.rgb, c3.rgb, c4.rgb);
    vec3 col = vec3(0.0);
    float wsum = 0.0;
    for (int i = 0; i < 5; ++i) {
        vec2 d = uv - blob(float(i), t);
        float w = exp(-dot(d, d) * 7.0);
        col += cols[i] * w;
        wsum += w;
    }
    col /= max(wsum, 1e-4);

    float a = texture(mask, qt_TexCoord0).a * qt_Opacity;
    fragColor = vec4(col * a, a);
}
