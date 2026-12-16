#version 120

uniform sampler2D image;
uniform float depth;
uniform float spread;
uniform float time;
uniform float motion;
uniform float speed;

varying vec3 rgb;

float rand(vec2 co)
{
    return fract(sin(dot(co, vec2(12.9898, 78.233)))
        * 43758.5453);
}

void main()
{
    vec2 uv = gl_MultiTexCoord0.st;
    rgb = texture2D(image, uv).rgb;

    float brightness = dot(rgb, vec3(0.299, 0.587, 0.114));

    vec4 pos = gl_Vertex;

    // Depth
    pos.z += (brightness - 0.5) * depth;

    // Static random distribution
    vec3 offset = vec3(
        rand(uv + 1.23),
        rand(uv + 4.56),
        rand(uv + 7.89)
    ) - 0.5;

    pos.xyz += offset * spread;

    // Independent phase for each particle
    vec3 phase = vec3(
        rand(uv + 12.34),
        rand(uv + 23.45),
        rand(uv + 34.56)
    ) * 6.283185;

    // Independent movement speed
    vec3 rate = vec3(
        rand(uv + 45.67),
        rand(uv + 56.78),
        rand(uv + 67.89)
    ) + 0.2;

    // Continuous random-like movement
    pos.xyz += sin(time * speed * rate + phase) * motion;

    gl_Position = gl_ModelViewProjectionMatrix * pos;
}
