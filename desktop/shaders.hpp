#pragma once

#include <glad/glad.h>

namespace astro_ui {

GLuint compile_shader(GLenum type, const char* src);
GLuint create_program();
GLuint create_cloud_program();
GLuint create_sky_scatter_program();
GLuint create_cubemap_blit_program();
GLuint create_terrain_program();

}  // namespace astro_ui
