/* leon360: the GL types CubeEvil4's renderer headers name (gx_gl.h), for the Xbox 360 build, which has no GLES and
 * draws through Vulkan (vulkan4xenon) alone. Types only: no GL function exists here. */
#ifndef LEON360_GLES3_GL3_H
#define LEON360_GLES3_GL3_H
#include <stdint.h>
#include <stddef.h>
typedef unsigned int GLenum;
typedef unsigned int GLuint;
typedef int GLint;
typedef int GLsizei;
typedef unsigned char GLboolean;
typedef unsigned int GLbitfield;
typedef float GLfloat;
typedef signed char GLbyte;
typedef unsigned char GLubyte;
typedef short GLshort;
typedef unsigned short GLushort;
typedef intptr_t GLintptr;
typedef ptrdiff_t GLsizeiptr;
typedef struct __GLsync* GLsync;
#endif
