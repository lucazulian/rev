// The one place that includes OpenGL headers. Rev targets OpenGL 3.3 core,
// the newest version available everywhere (macOS stops at 4.1).
#ifndef REV_GL_H
#define REV_GL_H

#ifdef __APPLE__
#include <OpenGL/gl3.h>
#else
#define GL_GLEXT_PROTOTYPES 1
#include <GL/gl.h>
#include <GL/glext.h>
#endif

#endif
