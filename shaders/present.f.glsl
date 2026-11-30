/* SPDX-License-Identifier: GPL-2.0-or-later */
/* v14 final presentation. The separable four-tap kernel uses a = -1.
 * Phase is frac(uv * size); there is no half-texel subtraction. */
uniform sampler2D tex;
uniform int scaling;
in vec2 tex_coord;
out vec4 frag_color;

vec4 cubic_weights(float t)
{
    float m = t - 1.0;
    float q = t * t - t - 1.0;
    return vec4(-t * m * m, m * q, -t * q, m * t * t);
}

void main()
{
    if (scaling != 1) {
        frag_color = vec4(texture(tex, tex_coord).rgb, 1.0);
        return;
    }
    ivec2 size = textureSize(tex, 0);
    vec2 position = tex_coord * vec2(size);
    vec2 fraction = fract(position);
    ivec2 base = ivec2(floor(position));
    vec4 wx = cubic_weights(fraction.x);
    vec4 wy = cubic_weights(fraction.y);
    vec4 color = vec4(0.0);
    for (int y = 0; y < 4; y++) {
        for (int x = 0; x < 4; x++) {
            ivec2 pixel = clamp(base + ivec2(x - 1, y - 1),
                                ivec2(0), size - ivec2(1));
            color += texelFetch(tex, pixel, 0) * wx[x] * wy[y];
        }
    }
    frag_color = color;
}
