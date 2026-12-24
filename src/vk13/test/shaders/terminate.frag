#version 460
#extension GL_EXT_terminate_invocation : require
layout(location = 0) in vec4 color;
layout(location = 0) out vec4 o;
void main()
{
	if (gl_FragCoord.x < 32.0)
		terminateInvocation;
	o = color;
}
