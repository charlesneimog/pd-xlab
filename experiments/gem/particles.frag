#version 120

varying vec3 rgb;

void main()
{
    gl_FragColor = vec4(rgb, 1.0);
}
