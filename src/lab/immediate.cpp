#include "lab/immediate.hpp"

#include <array>
#include <cmath>
#include <cstddef>
#include <vector>

#include <GLES2/gl2.h>

namespace sg::lab::im {

namespace {

using Matrix = std::array<float, 16>;

struct Vertex {
    float x;
    float y;
    float z;
    float u;
    float v;
    float red;
    float green;
    float blue;
    float alpha;
    float distance;
};

constexpr const char *kVertexShader = R"(
attribute vec3 a_position;
attribute vec2 a_tex_coord;
attribute vec4 a_color;
attribute float a_distance;
uniform mat4 u_projection;
uniform mat4 u_model;
varying vec2 v_tex_coord;
varying vec4 v_color;
varying float v_distance;
void main() {
    v_tex_coord = a_tex_coord;
    v_color = a_color;
    v_distance = a_distance;
    gl_Position = u_projection * u_model * vec4(a_position, 1.0);
}
)";

constexpr const char *kFragmentShader = R"(
precision mediump float;
uniform sampler2D u_texture;
uniform int u_textured;
uniform int u_bgra;
uniform int u_dashed;
varying vec2 v_tex_coord;
varying vec4 v_color;
varying float v_distance;
void main() {
    if (u_dashed == 1 && mod(v_distance, 8.0) >= 4.0) {
        discard;
    }
    vec4 color = v_color;
    if (u_textured == 1) {
        vec4 texel = texture2D(u_texture, v_tex_coord);
        if (u_bgra == 1) {
            texel = texel.bgra;
        }
        color *= texel;
    }
    gl_FragColor = color;
}
)";

struct State {
    GLuint program = 0;
    GLuint buffer = 0;
    GLint position = -1;
    GLint tex_coord = -1;
    GLint color = -1;
    GLint distance = -1;
    GLint projection_uniform = -1;
    GLint model_uniform = -1;
    GLint texture_uniform = -1;
    GLint textured_uniform = -1;
    GLint bgra_uniform = -1;
    GLint dashed_uniform = -1;
    Matrix projection {};
    Matrix model {};
    std::vector<Matrix> stack;
    Primitive primitive = Primitive::Lines;
    std::vector<Vertex> vertices;
    std::array<float, 4> current_color {{1.0f, 1.0f, 1.0f, 1.0f}};
    std::array<float, 2> current_tex_coord {{0.0f, 0.0f}};
    bool textured = false;
    bool bgra = false;
    bool dashed = false;
};

State &state() {
    static State value;
    return value;
}

Matrix identity() {
    Matrix out {};
    out[0] = 1.0f;
    out[5] = 1.0f;
    out[10] = 1.0f;
    out[15] = 1.0f;
    return out;
}

Matrix multiply(const Matrix &left, const Matrix &right) {
    Matrix out {};
    for (int column = 0; column < 4; ++column) {
        for (int row = 0; row < 4; ++row) {
            float sum = 0.0f;
            for (int k = 0; k < 4; ++k) {
                sum += left[k * 4 + row] * right[column * 4 + k];
            }
            out[column * 4 + row] = sum;
        }
    }
    return out;
}

GLuint compile(GLenum kind, const char *source, std::string &error) {
    const GLuint shader = glCreateShader(kind);
    glShaderSource(shader, 1, &source, nullptr);
    glCompileShader(shader);
    GLint compiled = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if (compiled == GL_TRUE) {
        return shader;
    }
    std::array<char, 1024> log {};
    glGetShaderInfoLog(shader, static_cast<GLsizei>(log.size()), nullptr, log.data());
    error = log.data();
    glDeleteShader(shader);
    return 0;
}

void append_triangles(std::vector<Vertex> &out, const std::vector<Vertex> &quads) {
    for (size_t index = 0; index + 3 < quads.size(); index += 4) {
        out.push_back(quads[index]);
        out.push_back(quads[index + 1]);
        out.push_back(quads[index + 2]);
        out.push_back(quads[index]);
        out.push_back(quads[index + 2]);
        out.push_back(quads[index + 3]);
    }
}

void measure_lines(std::vector<Vertex> &vertices, bool strip) {
    float travelled = 0.0f;
    for (size_t index = 0; index < vertices.size(); ++index) {
        const bool starts = strip ? index == 0 : index % 2 == 0;
        if (starts) {
            if (!strip) {
                travelled = 0.0f;
            }
            vertices[index].distance = travelled;
            continue;
        }
        const auto &previous = vertices[index - 1];
        auto &current = vertices[index];
        travelled += std::hypot(current.x - previous.x,
                                current.y - previous.y,
                                current.z - previous.z);
        current.distance = travelled;
    }
}

} // namespace

bool initialize(std::string &error) {
    auto &s = state();
    const GLuint vertex_shader = compile(GL_VERTEX_SHADER, kVertexShader, error);
    if (vertex_shader == 0) {
        return false;
    }
    const GLuint fragment_shader = compile(GL_FRAGMENT_SHADER, kFragmentShader, error);
    if (fragment_shader == 0) {
        glDeleteShader(vertex_shader);
        return false;
    }
    s.program = glCreateProgram();
    glAttachShader(s.program, vertex_shader);
    glAttachShader(s.program, fragment_shader);
    glLinkProgram(s.program);
    glDeleteShader(vertex_shader);
    glDeleteShader(fragment_shader);
    GLint linked = GL_FALSE;
    glGetProgramiv(s.program, GL_LINK_STATUS, &linked);
    if (linked != GL_TRUE) {
        std::array<char, 1024> log {};
        glGetProgramInfoLog(s.program, static_cast<GLsizei>(log.size()), nullptr, log.data());
        error = log.data();
        glDeleteProgram(s.program);
        s.program = 0;
        return false;
    }
    s.position = glGetAttribLocation(s.program, "a_position");
    s.tex_coord = glGetAttribLocation(s.program, "a_tex_coord");
    s.color = glGetAttribLocation(s.program, "a_color");
    s.distance = glGetAttribLocation(s.program, "a_distance");
    s.projection_uniform = glGetUniformLocation(s.program, "u_projection");
    s.model_uniform = glGetUniformLocation(s.program, "u_model");
    s.texture_uniform = glGetUniformLocation(s.program, "u_texture");
    s.textured_uniform = glGetUniformLocation(s.program, "u_textured");
    s.bgra_uniform = glGetUniformLocation(s.program, "u_bgra");
    s.dashed_uniform = glGetUniformLocation(s.program, "u_dashed");
    glGenBuffers(1, &s.buffer);
    s.projection = identity();
    s.model = identity();
    return true;
}

void shutdown() {
    auto &s = state();
    if (s.buffer != 0) {
        glDeleteBuffers(1, &s.buffer);
        s.buffer = 0;
    }
    if (s.program != 0) {
        glDeleteProgram(s.program);
        s.program = 0;
    }
}

void ortho(float left, float right, float bottom, float top, float near, float far) {
    Matrix out = identity();
    out[0] = 2.0f / (right - left);
    out[5] = 2.0f / (top - bottom);
    out[10] = -2.0f / (far - near);
    out[12] = -(right + left) / (right - left);
    out[13] = -(top + bottom) / (top - bottom);
    out[14] = -(far + near) / (far - near);
    state().projection = out;
    reset_model();
}

void perspective(float fovy_degrees, float aspect, float near, float far) {
    const float radians = fovy_degrees * static_cast<float>(M_PI) / 180.0f;
    const float focal = 1.0f / std::tan(radians * 0.5f);
    Matrix out {};
    out[0] = focal / aspect;
    out[5] = focal;
    out[10] = (far + near) / (near - far);
    out[11] = -1.0f;
    out[14] = 2.0f * far * near / (near - far);
    state().projection = out;
    reset_model();
}

void look_at(float eye_x, float eye_y, float eye_z,
             float center_x, float center_y, float center_z,
             float up_x, float up_y, float up_z) {
    float fx = center_x - eye_x;
    float fy = center_y - eye_y;
    float fz = center_z - eye_z;
    const float forward_length = std::sqrt(fx * fx + fy * fy + fz * fz);
    fx /= forward_length;
    fy /= forward_length;
    fz /= forward_length;
    float sx = fy * up_z - fz * up_y;
    float sy = fz * up_x - fx * up_z;
    float sz = fx * up_y - fy * up_x;
    const float side_length = std::sqrt(sx * sx + sy * sy + sz * sz);
    sx /= side_length;
    sy /= side_length;
    sz /= side_length;
    const float ux = sy * fz - sz * fy;
    const float uy = sz * fx - sx * fz;
    const float uz = sx * fy - sy * fx;
    Matrix view = identity();
    view[0] = sx;
    view[4] = sy;
    view[8] = sz;
    view[1] = ux;
    view[5] = uy;
    view[9] = uz;
    view[2] = -fx;
    view[6] = -fy;
    view[10] = -fz;
    auto &s = state();
    s.model = multiply(s.model, view);
    translate(-eye_x, -eye_y, -eye_z);
}

void reset_model() {
    auto &s = state();
    s.model = identity();
    s.stack.clear();
}

void push() {
    auto &s = state();
    s.stack.push_back(s.model);
}

void pop() {
    auto &s = state();
    if (s.stack.empty()) {
        return;
    }
    s.model = s.stack.back();
    s.stack.pop_back();
}

void translate(float x, float y, float z) {
    Matrix step = identity();
    step[12] = x;
    step[13] = y;
    step[14] = z;
    auto &s = state();
    s.model = multiply(s.model, step);
}

void rotate(float degrees, float x, float y, float z) {
    const float length = std::sqrt(x * x + y * y + z * z);
    if (length <= 0.0f) {
        return;
    }
    x /= length;
    y /= length;
    z /= length;
    const float radians = degrees * static_cast<float>(M_PI) / 180.0f;
    const float c = std::cos(radians);
    const float s = std::sin(radians);
    const float t = 1.0f - c;
    Matrix step = identity();
    step[0] = x * x * t + c;
    step[1] = y * x * t + z * s;
    step[2] = x * z * t - y * s;
    step[4] = x * y * t - z * s;
    step[5] = y * y * t + c;
    step[6] = y * z * t + x * s;
    step[8] = x * z * t + y * s;
    step[9] = y * z * t - x * s;
    step[10] = z * z * t + c;
    auto &current = state();
    current.model = multiply(current.model, step);
}

void use_texture(unsigned int texture, TextureOrder order) {
    auto &s = state();
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, texture);
    s.textured = true;
    s.bgra = order == TextureOrder::Bgra;
}

void clear_texture() {
    state().textured = false;
}

void set_dashed(bool dashed) {
    state().dashed = dashed;
}

void begin(Primitive primitive) {
    auto &s = state();
    s.primitive = primitive;
    s.vertices.clear();
}

void color(float red, float green, float blue, float alpha) {
    state().current_color = {{red, green, blue, alpha}};
}

void tex_coord(float u, float v) {
    state().current_tex_coord = {{u, v}};
}

void vertex(float x, float y, float z) {
    auto &s = state();
    s.vertices.push_back({x, y, z,
                          s.current_tex_coord[0], s.current_tex_coord[1],
                          s.current_color[0], s.current_color[1],
                          s.current_color[2], s.current_color[3],
                          0.0f});
}

void vertex(const float *point) {
    vertex(point[0], point[1], point[2]);
}

void end() {
    auto &s = state();
    if (s.program == 0 || s.vertices.empty()) {
        s.vertices.clear();
        return;
    }
    std::vector<Vertex> triangles;
    const std::vector<Vertex> *draw = &s.vertices;
    GLenum mode = GL_LINES;
    switch (s.primitive) {
    case Primitive::Lines:
        measure_lines(s.vertices, false);
        mode = GL_LINES;
        break;
    case Primitive::LineStrip:
        measure_lines(s.vertices, true);
        mode = GL_LINE_STRIP;
        break;
    case Primitive::LineLoop:
        measure_lines(s.vertices, true);
        mode = GL_LINE_LOOP;
        break;
    case Primitive::TriangleFan:
        mode = GL_TRIANGLE_FAN;
        break;
    case Primitive::Quads:
        append_triangles(triangles, s.vertices);
        draw = &triangles;
        mode = GL_TRIANGLES;
        break;
    }
    if (draw->empty()) {
        s.vertices.clear();
        return;
    }
    glUseProgram(s.program);
    glUniformMatrix4fv(s.projection_uniform, 1, GL_FALSE, s.projection.data());
    glUniformMatrix4fv(s.model_uniform, 1, GL_FALSE, s.model.data());
    glUniform1i(s.texture_uniform, 0);
    glUniform1i(s.textured_uniform, s.textured ? 1 : 0);
    glUniform1i(s.bgra_uniform, s.bgra ? 1 : 0);
    const bool dashed = s.dashed && mode != GL_TRIANGLES && mode != GL_TRIANGLE_FAN;
    glUniform1i(s.dashed_uniform, dashed ? 1 : 0);
    glBindBuffer(GL_ARRAY_BUFFER, s.buffer);
    glBufferData(GL_ARRAY_BUFFER,
                 static_cast<GLsizeiptr>(draw->size() * sizeof(Vertex)),
                 draw->data(),
                 GL_STREAM_DRAW);
    const auto stride = static_cast<GLsizei>(sizeof(Vertex));
    const auto offset = [](size_t bytes) {
        return reinterpret_cast<const void *>(bytes);
    };
    glEnableVertexAttribArray(static_cast<GLuint>(s.position));
    glVertexAttribPointer(static_cast<GLuint>(s.position), 3, GL_FLOAT, GL_FALSE,
                          stride, offset(offsetof(Vertex, x)));
    if (s.tex_coord >= 0) {
        glEnableVertexAttribArray(static_cast<GLuint>(s.tex_coord));
        glVertexAttribPointer(static_cast<GLuint>(s.tex_coord), 2, GL_FLOAT, GL_FALSE,
                              stride, offset(offsetof(Vertex, u)));
    }
    glEnableVertexAttribArray(static_cast<GLuint>(s.color));
    glVertexAttribPointer(static_cast<GLuint>(s.color), 4, GL_FLOAT, GL_FALSE,
                          stride, offset(offsetof(Vertex, red)));
    if (s.distance >= 0) {
        glEnableVertexAttribArray(static_cast<GLuint>(s.distance));
        glVertexAttribPointer(static_cast<GLuint>(s.distance), 1, GL_FLOAT, GL_FALSE,
                              stride, offset(offsetof(Vertex, distance)));
    }
    glDrawArrays(mode, 0, static_cast<GLsizei>(draw->size()));
    s.vertices.clear();
}

} // namespace sg::lab::im
