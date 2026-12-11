out vec4 FragColor;

in vec4 ourColor;
in vec2 fragUV;
in vec2 fragSize;

// The ellipse inscribed in the box (a circle when the box is square).
// Vertex shader: triangle.vs, which passes the box UV and size.
void main()
{
    // Fragment position from the box center, and the half extents, in the box's units
    vec2 halfSize = max(fragSize * 0.5, vec2(0.0001));
    vec2 p = (fragUV - 0.5) * fragSize;

    // Approximate signed distance to the ellipse: (|q| - 1) / |grad|q||, with q = p / halfSize,
    // that is (k0 - 1) * k0 / k1. k0 / k1 always lies between the smallest and the largest half
    // extent, so the clamp only fixes the center, where it is 0 / 0.
    // q / halfSize rather than p / (halfSize * halfSize): the square overflows mediump (GLES).
    vec2 q = p / halfSize;
    float k0 = length(q);
    float k1 = max(length(q / halfSize), 0.0001);
    float scale = clamp(k0 / k1, min(halfSize.x, halfSize.y), max(halfSize.x, halfSize.y));
    float sdf = (k0 - 1.0) * scale;

    // Smooth the edge over ~1.5 units for anti-aliasing, inside the ellipse: the ellipse touches
    // the box edges, so a fade outside it would be cut by the quad and flatten the sides
    float alpha = 1.0 - smoothstep(-1.5, 0.0, sdf);

    vec4 color = ourColor / 255.0;
    FragColor = vec4(color.rgb, color.a * alpha);
}
