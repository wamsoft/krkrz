#version 450
// GPU 口の試験用: 深度付きの三角形 (位置 xyz は NDC、色は premultiplied)
layout(location = 0) in vec3 a_pos;
layout(location = 1) in vec4 a_color;
layout(location = 0) out vec4 v_color;
layout(set = 1, binding = 0, std140) uniform VSParams {
	vec4 u_offset;   // xy を位置に足す
};
void main()
{
	v_color = a_color;
	gl_Position = vec4(a_pos.xy + u_offset.xy, a_pos.z, 1.0);
}
