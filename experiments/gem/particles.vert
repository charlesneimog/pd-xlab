#version 120

uniform sampler2D image;

uniform float depth;
uniform float spread;
uniform float time;
uniform float motion;
uniform float speed;
uniform float turbulence;
uniform float wave;
uniform float swirl;
uniform float drift;

varying vec3 rgb;

float rand(vec2 co)
{
    return fract(sin(dot(co, vec2(12.9898, 78.233)))
        * 43758.5453);
}

vec2 gradient(vec2 p)
{
    float angle = rand(p) * 6.283185;
    return vec2(cos(angle), sin(angle));
}

float perlin(vec2 p)
{
    vec2 i = floor(p);
    vec2 f = fract(p);

    vec2 u = f * f * f * (f * (f * 6.0 - 15.0) + 10.0);

    float a = dot(gradient(i), f);
    float b = dot(gradient(i + vec2(1.0, 0.0)), f - vec2(1.0, 0.0));
    float c = dot(gradient(i + vec2(0.0, 1.0)), f - vec2(0.0, 1.0));
    float d = dot(gradient(i + vec2(1.0, 1.0)), f - vec2(1.0, 1.0));

    return mix(mix(a, b, u.x), mix(c, d, u.x), u.y);
}

void main()
{
    vec2 uv = gl_MultiTexCoord0.st;
    rgb = texture2D(image, uv).rgb;

    float brightness = dot(rgb, vec3(0.299, 0.587, 0.114));
    float t = time * speed;

    vec4 pos = gl_Vertex;
    pos.z += (brightness - 0.5) * depth;

    // Static particle distribution
    vec3 offset = vec3(
        rand(uv + 1.23),
        rand(uv + 4.56),
        rand(uv + 7.89)
    ) - 0.5;
    pos.xyz += offset * spread;

    // Independent particle movement
    vec3 phase = vec3(
        rand(uv + 12.34),
        rand(uv + 23.45),
        rand(uv + 34.56)
    ) * 6.283185;

    vec3 rate = vec3(
        rand(uv + 45.67),
        rand(uv + 56.78),
        rand(uv + 67.89)
    ) + 0.2;
    pos.xyz += sin(t * rate + phase) * motion;

    // Coherent turbulence
    vec3 flow = vec3(
        sin(uv.y * 8.0 + t),
        cos(uv.x * 6.0 - t * 0.7),
        sin((uv.x + uv.y) * 6.0 + t * 0.5)
    );
    pos.xyz += flow * turbulence;

    // Propagating radial waves
    float radius = length(uv - vec2(0.5));
    pos.z += sin(radius * 20.0 - t * 3.0) * wave;

    // Rotational deformation
    float angle = swirl * sin(radius * 6.0 - t);
    float s = sin(angle);
    float c = cos(angle);

    pos.xy = mat2(c, s, -s, c) * pos.xy;

// Continuous organic micro-movement
float dt = time * 0.5;

vec3 noise = vec3(
    perlin(vec2(phase.x * 10.0, dt)),
    perlin(vec2(phase.y * 10.0, dt + 32.0)),
    perlin(vec2(phase.z * 10.0, dt + 64.0))
);

pos.xyz += noise * drift;

    gl_Position = gl_ModelViewProjectionMatrix * pos;
}
