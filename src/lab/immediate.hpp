#pragma once

#include <string>

namespace sg::lab::im {

enum class Primitive {
    Lines,
    LineStrip,
    LineLoop,
    TriangleFan,
    Quads,
};

enum class TextureOrder {
    Rgba,
    Bgra,
};

bool initialize(std::string &error);
void shutdown();

void ortho(float left, float right, float bottom, float top, float near, float far);
void perspective(float fovy_degrees, float aspect, float near, float far);
void look_at(float eye_x, float eye_y, float eye_z,
             float center_x, float center_y, float center_z,
             float up_x, float up_y, float up_z);
void reset_model();
void push();
void pop();
void translate(float x, float y, float z);
void rotate(float degrees, float x, float y, float z);

void use_texture(unsigned int texture, TextureOrder order);
void clear_texture();
void set_dashed(bool dashed);

void begin(Primitive primitive);
void color(float red, float green, float blue, float alpha);
void tex_coord(float u, float v);
void vertex(float x, float y, float z = 0.0f);
void vertex(const float *point);
void end();

} // namespace sg::lab::im
