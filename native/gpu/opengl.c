/*
 * Veyra OpenGL/GLES compatibility shim.
 *
 * Supported native profiles:
 *   - Desktop GL 4.1 core (macOS CGL implementation in this file).
 *   - GLES 3.1 when an EGL/SDL/other host makes a context current and the
 *     caller uses vglContextAdopt.  No EGL or window-system dependency is
 *     linked here.
 *
 * The command layer is a bounded CPU replay buffer: recording performs no GL
 * work, submit replays in order.  This is the documented compatibility cost of
 * GL and the only place the shim allocates besides object creation.
 */
#define GL_SILENCE_DEPRECATION 1

#include "opengl.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>

#if defined(__APPLE__)
#include <OpenGL/OpenGL.h>
#include <OpenGL/CGLTypes.h>
#include <dlfcn.h>
#elif defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <dlfcn.h>
#endif

/* ------------------------------------------------------------------------- */
/* Minimal GL types and constants                                            */
/* ------------------------------------------------------------------------- */

typedef unsigned int GLenum;
typedef unsigned char GLboolean;
typedef unsigned char GLubyte;
typedef unsigned int GLbitfield;
typedef void GLvoid;
typedef int GLint;
typedef unsigned int GLuint;
typedef int GLsizei;
typedef float GLfloat;
typedef double GLdouble;
typedef char GLchar;
typedef ptrdiff_t GLintptr;
typedef ptrdiff_t GLsizeiptr;
typedef int64_t GLint64;
typedef uint64_t GLuint64;

#define GL_FALSE 0
#define GL_TRUE 1
#define GL_NONE 0
#define GL_NO_ERROR 0

#define GL_INVALID_ENUM 0x0500
#define GL_INVALID_VALUE 0x0501
#define GL_INVALID_OPERATION 0x0502
#define GL_OUT_OF_MEMORY 0x0505
#define GL_INVALID_FRAMEBUFFER_OPERATION 0x0506

#define GL_VENDOR 0x1F00
#define GL_RENDERER 0x1F01
#define GL_VERSION 0x1F02
#define GL_EXTENSIONS 0x1F03
#define GL_SHADING_LANGUAGE_VERSION 0x8B8C
#define GL_MAJOR_VERSION 0x821B
#define GL_MINOR_VERSION 0x821C
#define GL_NUM_EXTENSIONS 0x821D
#define GL_CONTEXT_PROFILE_MASK 0x9126
#define GL_CONTEXT_CORE_PROFILE_BIT 0x00000001

#define GL_DEPTH_BUFFER_BIT 0x00000100
#define GL_STENCIL_BUFFER_BIT 0x00000400
#define GL_COLOR_BUFFER_BIT 0x00004000

#define GL_POINTS 0x0000
#define GL_LINES 0x0001
#define GL_LINE_STRIP 0x0003
#define GL_TRIANGLES 0x0004
#define GL_TRIANGLE_STRIP 0x0005

#define GL_NEVER 0x0200
#define GL_LESS 0x0201
#define GL_EQUAL 0x0202
#define GL_LEQUAL 0x0203
#define GL_GREATER 0x0204
#define GL_NOTEQUAL 0x0205
#define GL_GEQUAL 0x0206
#define GL_ALWAYS 0x0207

#define GL_ZERO 0
#define GL_ONE 1
#define GL_SRC_COLOR 0x0300
#define GL_ONE_MINUS_SRC_COLOR 0x0301
#define GL_SRC_ALPHA 0x0302
#define GL_ONE_MINUS_SRC_ALPHA 0x0303
#define GL_DST_ALPHA 0x0304
#define GL_ONE_MINUS_DST_ALPHA 0x0305
#define GL_DST_COLOR 0x0306
#define GL_ONE_MINUS_DST_COLOR 0x0307
#define GL_FUNC_ADD 0x8006
#define GL_MIN 0x8007
#define GL_MAX 0x8008

#define GL_FRONT 0x0404
#define GL_BACK 0x0405
#define GL_FRONT_AND_BACK 0x0408
#define GL_CW 0x0900
#define GL_CCW 0x0901

#define GL_DEPTH_TEST 0x0B71
#define GL_CULL_FACE 0x0B44
#define GL_BLEND 0x0BE2
#define GL_SCISSOR_TEST 0x0C11
#define GL_SAMPLE_ALPHA_TO_COVERAGE 0x809E

#define GL_PACK_ALIGNMENT 0x0D05
#define GL_UNPACK_ALIGNMENT 0x0CF5
#define GL_PACK_ROW_LENGTH 0x0D02
#define GL_UNPACK_ROW_LENGTH 0x0CF2
#define GL_PACK_SKIP_ROWS 0x0D03
#define GL_PACK_SKIP_PIXELS 0x0D04
#define GL_UNPACK_SKIP_ROWS 0x0CF3
#define GL_UNPACK_SKIP_PIXELS 0x0CF4
#define GL_PACK_IMAGE_HEIGHT 0x806D
#define GL_UNPACK_IMAGE_HEIGHT 0x806E
#define GL_PACK_SKIP_IMAGES 0x806B
#define GL_UNPACK_SKIP_IMAGES 0x806C

#define GL_TEXTURE_2D 0x0DE1
#define GL_TEXTURE_3D 0x806F
#define GL_TEXTURE_2D_ARRAY 0x8C1A
#define GL_TEXTURE_2D_MULTISAMPLE 0x9100
#define GL_TEXTURE_2D_MULTISAMPLE_ARRAY 0x9102
#define GL_TEXTURE_CUBE_MAP 0x8513
#define GL_TEXTURE_CUBE_MAP_POSITIVE_X 0x8515

#define GL_TEXTURE_MIN_FILTER 0x2801
#define GL_TEXTURE_MAG_FILTER 0x2800
#define GL_TEXTURE_WRAP_S 0x2802
#define GL_TEXTURE_WRAP_T 0x2803
#define GL_TEXTURE_WRAP_R 0x8072
#define GL_TEXTURE_MIN_LOD 0x813A
#define GL_TEXTURE_MAX_LOD 0x813B
#define GL_TEXTURE_BASE_LEVEL 0x813C
#define GL_TEXTURE_MAX_LEVEL 0x813D
#define GL_TEXTURE_COMPARE_MODE 0x884C
#define GL_TEXTURE_COMPARE_FUNC 0x884D
#define GL_TEXTURE_MAX_ANISOTROPY 0x84FE

#define GL_NEAREST 0x2600
#define GL_LINEAR 0x2601
#define GL_NEAREST_MIPMAP_NEAREST 0x2700
#define GL_LINEAR_MIPMAP_NEAREST 0x2701
#define GL_NEAREST_MIPMAP_LINEAR 0x2702
#define GL_LINEAR_MIPMAP_LINEAR 0x2703

#define GL_REPEAT 0x2901
#define GL_CLAMP_TO_EDGE 0x812F
#define GL_MIRRORED_REPEAT 0x8370
#define GL_CLAMP_TO_BORDER 0x812D

#define GL_RED 0x1903
#define GL_RG 0x8227
#define GL_RGB 0x1907
#define GL_RGBA 0x1908
#define GL_BGRA 0x80E1
#define GL_RED_INTEGER 0x8D94
#define GL_RGBA_INTEGER 0x8D99
#define GL_DEPTH_COMPONENT 0x1902
#define GL_DEPTH_STENCIL 0x84F9

#define GL_UNSIGNED_BYTE 0x1401
#define GL_BYTE 0x1400
#define GL_UNSIGNED_SHORT 0x1403
#define GL_SHORT 0x1402
#define GL_UNSIGNED_INT 0x1405
#define GL_INT 0x1404
#define GL_FLOAT 0x1406
#define GL_HALF_FLOAT 0x140B
#define GL_UNSIGNED_INT_24_8 0x84FA

#define GL_R8 0x8229
#define GL_RG8 0x822B
#define GL_RGB8 0x8051
#define GL_RGBA8 0x8058
#define GL_SRGB8_ALPHA8 0x8C43
#define GL_R8_SNORM 0x8F94
#define GL_RG8_SNORM 0x8F95
#define GL_RGBA8_SNORM 0x8F97
#define GL_R16F 0x822D
#define GL_RG16F 0x822F
#define GL_RGB16F 0x881B
#define GL_RGBA16F 0x881A
#define GL_R32F 0x822E
#define GL_RG32F 0x8230
#define GL_RGB32F 0x8815
#define GL_RGBA32F 0x8814
#define GL_R16 0x822A
#define GL_RG16 0x822C
#define GL_RGB16 0x8054
#define GL_RGBA16 0x805B
#define GL_R8UI 0x8232
#define GL_R32UI 0x8236
#define GL_R32I 0x8235
#define GL_DEPTH_COMPONENT16 0x81A5
#define GL_DEPTH_COMPONENT24 0x81A6
#define GL_DEPTH_COMPONENT32F 0x8CAC
#define GL_DEPTH24_STENCIL8 0x88F0
#define GL_DEPTH32F_STENCIL8 0x8CAD

#define GL_ARRAY_BUFFER 0x8892
#define GL_ELEMENT_ARRAY_BUFFER 0x8893
#define GL_UNIFORM_BUFFER 0x8A11
#define GL_SHADER_STORAGE_BUFFER 0x90D2
#define GL_SHADER_STORAGE_BLOCK 0x92E6
#define GL_PIXEL_PACK_BUFFER 0x88EB
#define GL_PIXEL_UNPACK_BUFFER 0x88EC
#define GL_DRAW_INDIRECT_BUFFER 0x8F3F
#define GL_COPY_READ_BUFFER 0x8F36
#define GL_COPY_WRITE_BUFFER 0x8F37

#define GL_STATIC_DRAW 0x88E4
#define GL_DYNAMIC_DRAW 0x88E8
#define GL_STREAM_DRAW 0x88E0

#define GL_MAP_READ_BIT 0x0001
#define GL_MAP_WRITE_BIT 0x0002
#define GL_MAP_INVALIDATE_RANGE_BIT 0x0004
#define GL_MAP_INVALIDATE_BUFFER_BIT 0x0008
#define GL_MAP_FLUSH_EXPLICIT_BIT 0x0010
#define GL_MAP_UNSYNCHRONIZED_BIT 0x0020

#define GL_FRAMEBUFFER 0x8D40
#define GL_READ_FRAMEBUFFER 0x8CA8
#define GL_DRAW_FRAMEBUFFER 0x8CA9
#define GL_RENDERBUFFER 0x8D41
#define GL_COLOR_ATTACHMENT0 0x8CE0
#define GL_DEPTH_ATTACHMENT 0x8D00
#define GL_STENCIL_ATTACHMENT 0x8D20
#define GL_DEPTH_STENCIL_ATTACHMENT 0x821A
#define GL_FRAMEBUFFER_COMPLETE 0x8CD5
#define GL_FRAMEBUFFER_BINDING 0x8CA6
#define GL_READ_FRAMEBUFFER_BINDING 0x8CAA
#define GL_DRAW_FRAMEBUFFER_BINDING 0x8CA6
#define GL_DRAW_BUFFERS 0x8824
#define GL_READ_BUFFERS 0x8C01
#define GL_SCISSOR_BOX 0x0C10
#define GL_VIEWPORT 0x0BA2

#define GL_VERTEX_SHADER 0x8B31
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_COMPUTE_SHADER 0x91B9
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_INFO_LOG_LENGTH 0x8B84

#define GL_TEXTURE0 0x84C0
#define GL_TEXTURE1 0x84C1
#define GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS 0x8B4D

#define GL_MAX_TEXTURE_SIZE 0x0D33
#define GL_MAX_3D_TEXTURE_SIZE 0x8073
#define GL_MAX_ARRAY_TEXTURE_LAYERS 0x88FF
#define GL_MAX_CUBE_MAP_TEXTURE_SIZE 0x851C
#define GL_MAX_SAMPLES 0x8D57
#define GL_MAX_COLOR_ATTACHMENTS 0x8CDF
#define GL_MAX_VERTEX_ATTRIBS 0x8869
#define GL_MAX_TEXTURE_IMAGE_UNITS 0x8872
#define GL_MAX_UNIFORM_BLOCK_SIZE 0x8A30
#define GL_MAX_SHADER_STORAGE_BLOCK_SIZE 0x90DE
#define GL_MAX_UNIFORM_BUFFER_BINDINGS 0x8A2F
#define GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS 0x90DD
#define GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT 0x8A34
#define GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT 0x90DF
#define GL_MAX_DRAW_BUFFERS 0x8824
#define GL_MAX_FRAMEBUFFER_WIDTH 0x9315
#define GL_MAX_FRAMEBUFFER_HEIGHT 0x9316

#define GL_TIME_ELAPSED 0x88BF
#define GL_TIMESTAMP 0x8E28
#define GL_QUERY_RESULT 0x8866
#define GL_QUERY_RESULT_AVAILABLE 0x8867
#define GL_SAMPLES_PASSED 0x8914
#define GL_ANY_SAMPLES_PASSED 0x8C2F

#define GL_SYNC_GPU_COMMANDS_COMPLETE 0x9117
#define GL_SYNC_FLUSH_COMMANDS_BIT 0x00000001
#define GL_ALREADY_SIGNALED 0x911A
#define GL_TIMEOUT_EXPIRED 0x911B
#define GL_CONDITION_SATISFIED 0x911C
#define GL_WAIT_FAILED 0x911D

#define GL_DEBUG_OUTPUT 0x92E0
#define GL_DEBUG_OUTPUT_SYNCHRONOUS 0x8242
#define GL_DEBUG_SOURCE_API 0x8246
#define GL_DEBUG_SOURCE_WINDOW_SYSTEM 0x8247
#define GL_DEBUG_SOURCE_SHADER_COMPILER 0x8248
#define GL_DEBUG_SOURCE_THIRD_PARTY 0x8249
#define GL_DEBUG_SOURCE_APPLICATION 0x824A
#define GL_DEBUG_SOURCE_OTHER 0x824B
#define GL_DEBUG_TYPE_ERROR 0x824C
#define GL_DEBUG_TYPE_DEPRECATED_BEHAVIOR 0x824D
#define GL_DEBUG_TYPE_UNDEFINED_BEHAVIOR 0x824E
#define GL_DEBUG_TYPE_PORTABILITY 0x824F
#define GL_DEBUG_TYPE_PERFORMANCE 0x8250
#define GL_DEBUG_TYPE_OTHER 0x8251
#define GL_DEBUG_SEVERITY_HIGH 0x9146
#define GL_DEBUG_SEVERITY_MEDIUM 0x9147
#define GL_DEBUG_SEVERITY_LOW 0x9148
#define GL_DEBUG_SEVERITY_NOTIFICATION 0x826B
#define GL_DONT_CARE 0x1100

#define GL_TEXTURE_FETCH_BARRIER_BIT 0x00000008
#define GL_UNIFORM_BARRIER_BIT 0x00000004
#define GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT 0x00000001
#define GL_ELEMENT_ARRAY_BARRIER_BIT 0x00000002
#define GL_COMMAND_BARRIER_BIT 0x00000040
#define GL_SHADER_IMAGE_ACCESS_BARRIER_BIT 0x00000020
#define GL_FRAMEBUFFER_BARRIER_BIT 0x00000400
#define GL_SHADER_STORAGE_BARRIER_BIT 0x00002000
#define GL_ALL_BARRIER_BITS 0xFFFFFFFFu

#define GL_READ_ONLY 0x88B8
#define GL_WRITE_ONLY 0x88B9
#define GL_READ_WRITE 0x88BA

#define GL_SRC1_COLOR 0x88F9
#define GL_ONE_MINUS_SRC1_COLOR 0x88FA
#define GL_SRC1_ALPHA 0x8589
#define GL_ONE_MINUS_SRC1_ALPHA 0x88FB

/* ------------------------------------------------------------------------- */
/* GL entry points                                                           */
/* ------------------------------------------------------------------------- */

typedef const GLubyte* (VGL_CALL* PFN_C_GETSTRING)(GLenum);
typedef const GLubyte* (VGL_CALL* PFN_C_GETSTRINGI)(GLenum, GLuint);
typedef void (VGL_CALL* PFN_V_GETINTEGERV)(GLenum, GLint*);
typedef void (VGL_CALL* PFN_V_GETINTEGERI_V)(GLenum, GLuint, GLint*);
typedef void (VGL_CALL* PFN_V_GETFLOATV)(GLenum, GLfloat*);
typedef GLenum (VGL_CALL* PFN_GETERROR)(void);
typedef void (VGL_CALL* PFN_V_ENABLE)(GLenum);
typedef void (VGL_CALL* PFN_V_DISABLE)(GLenum);
typedef GLboolean (VGL_CALL* PFN_ISENABLED)(GLenum);
typedef void (VGL_CALL* PFN_V_VIEWPORT)(GLint, GLint, GLsizei, GLsizei);
typedef void (VGL_CALL* PFN_V_SCISSOR)(GLint, GLint, GLsizei, GLsizei);
typedef void (VGL_CALL* PFN_V_CULLFACE)(GLenum);
typedef void (VGL_CALL* PFN_V_FRONTFACE)(GLenum);
typedef void (VGL_CALL* PFN_V_DEPTHMASK)(GLboolean);
typedef void (VGL_CALL* PFN_V_DEPTHFUNC)(GLenum);
typedef void (VGL_CALL* PFN_V_COLORMASK)(GLboolean, GLboolean, GLboolean, GLboolean);
typedef void (VGL_CALL* PFN_V_BLENDFUNCSEPARATE)(GLenum, GLenum, GLenum, GLenum);
typedef void (VGL_CALL* PFN_V_BLENDEQUATIONSEPARATE)(GLenum, GLenum);
typedef void (VGL_CALL* PFN_V_CLEARCOLOR)(GLfloat, GLfloat, GLfloat, GLfloat);
typedef void (VGL_CALL* PFN_V_CLEARDEPTH)(GLdouble);
typedef void (VGL_CALL* PFN_V_CLEARDEPTHF)(GLfloat);
typedef void (VGL_CALL* PFN_V_CLEAR)(GLbitfield);
typedef void (VGL_CALL* PFN_V_CLEARBUFFERFV)(GLenum, GLint, const GLfloat*);
typedef void (VGL_CALL* PFN_V_CLEARBUFFERFI)(GLenum, GLint, GLfloat, GLint);
typedef void (VGL_CALL* PFN_V_DRAWBUFFERS)(GLsizei, const GLenum*);
typedef void (VGL_CALL* PFN_V_READBUFFER)(GLenum);

typedef void (VGL_CALL* PFN_V_GENBUFFERS)(GLsizei, GLuint*);
typedef void (VGL_CALL* PFN_V_DELETEBUFFERS)(GLsizei, const GLuint*);
typedef void (VGL_CALL* PFN_V_BINDBUFFER)(GLenum, GLuint);
typedef void (VGL_CALL* PFN_V_BUFFERDATA)(GLenum, GLsizeiptr, const void*, GLenum);
typedef void (VGL_CALL* PFN_V_BUFFERSUBDATA)(GLenum, GLintptr, GLsizeiptr, const void*);
typedef void (VGL_CALL* PFN_V_BUFFERSTORAGE)(GLenum, GLsizeiptr, const void*, GLbitfield);
typedef void* (VGL_CALL* PFN_MAPBUFFERRANGE)(GLenum, GLintptr, GLsizeiptr, GLbitfield);
typedef GLboolean (VGL_CALL* PFN_UNMAPBUFFER)(GLenum);
typedef void (VGL_CALL* PFN_V_FLUSHMAPPEDBUFFERRANGE)(GLenum, GLintptr, GLsizeiptr);
typedef void (VGL_CALL* PFN_V_GETBUFFERSUBDATA)(GLenum, GLintptr, GLsizeiptr, void*);
typedef void (VGL_CALL* PFN_V_COPYBUFFERSUBDATA)(GLenum, GLenum, GLintptr, GLintptr, GLsizeiptr);
typedef void (VGL_CALL* PFN_V_BINDBUFFERBASE)(GLenum, GLuint, GLuint);
typedef void (VGL_CALL* PFN_V_BINDBUFFERRANGE)(GLenum, GLuint, GLuint, GLintptr, GLsizeiptr);

typedef void (VGL_CALL* PFN_V_GENVERTEXARRAYS)(GLsizei, GLuint*);
typedef void (VGL_CALL* PFN_V_DELETEVERTEXARRAYS)(GLsizei, const GLuint*);
typedef void (VGL_CALL* PFN_V_BINDVERTEXARRAY)(GLuint);
typedef void (VGL_CALL* PFN_V_ENABLEVERTEXATTRIBARRAY)(GLuint);
typedef void (VGL_CALL* PFN_V_DISABLEVERTEXATTRIBARRAY)(GLuint);
typedef void (VGL_CALL* PFN_V_VERTEXATTRIBPOINTER)(GLuint, GLint, GLenum, GLboolean, GLsizei, const void*);
typedef void (VGL_CALL* PFN_V_VERTEXATTRIBIPOINTER)(GLuint, GLint, GLenum, GLsizei, const void*);
typedef void (VGL_CALL* PFN_V_VERTEXATTRIBDIVISOR)(GLuint, GLuint);

typedef GLuint (VGL_CALL* PFN_CREATESHADER)(GLenum);
typedef void (VGL_CALL* PFN_V_DELETESHADER)(GLuint);
typedef void (VGL_CALL* PFN_V_SHADERSOURCE)(GLuint, GLsizei, const GLchar* const*, const GLint*);
typedef void (VGL_CALL* PFN_V_COMPILESHADER)(GLuint);
typedef void (VGL_CALL* PFN_V_GETSHADERIV)(GLuint, GLenum, GLint*);
typedef void (VGL_CALL* PFN_V_GETSHADERINFOLOG)(GLuint, GLsizei, GLsizei*, GLchar*);
typedef GLuint (VGL_CALL* PFN_CREATEPROGRAM)(void);
typedef void (VGL_CALL* PFN_V_DELETEPROGRAM)(GLuint);
typedef void (VGL_CALL* PFN_V_ATTACHSHADER)(GLuint, GLuint);
typedef void (VGL_CALL* PFN_V_LINKPROGRAM)(GLuint);
typedef void (VGL_CALL* PFN_V_GETPROGRAMIV)(GLuint, GLenum, GLint*);
typedef void (VGL_CALL* PFN_V_GETPROGRAMINFOLOG)(GLuint, GLsizei, GLsizei*, GLchar*);
typedef void (VGL_CALL* PFN_V_USEPROGRAM)(GLuint);
typedef GLint (VGL_CALL* PFN_GETUNIFORMLOCATION)(GLuint, const GLchar*);
typedef GLuint (VGL_CALL* PFN_GETUNIFORMBLOCKINDEX)(GLuint, const GLchar*);
typedef GLuint (VGL_CALL* PFN_GETPROGRAMRESOURCEINDEX)(GLuint, GLenum, const GLchar*);
typedef void (VGL_CALL* PFN_V_UNIFORMBLOCKBINDING)(GLuint, GLuint, GLuint);
typedef void (VGL_CALL* PFN_V_UNIFORM1I)(GLint, GLint);

typedef void (VGL_CALL* PFN_V_GENTEXTURES)(GLsizei, GLuint*);
typedef void (VGL_CALL* PFN_V_DELETETEXTURES)(GLsizei, const GLuint*);
typedef void (VGL_CALL* PFN_V_BINDTEXTURE)(GLenum, GLuint);
typedef void (VGL_CALL* PFN_V_TEXIMAGE2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*);
typedef void (VGL_CALL* PFN_V_TEXIMAGE3D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*);
typedef void (VGL_CALL* PFN_V_TEXSUBIMAGE2D)(GLenum, GLint, GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, const void*);
typedef void (VGL_CALL* PFN_V_TEXSUBIMAGE3D)(GLenum, GLint, GLint, GLint, GLint, GLsizei, GLsizei, GLsizei, GLenum, GLenum, const void*);
typedef void (VGL_CALL* PFN_V_TEXIMAGE2DMULTISAMPLE)(GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLboolean);
typedef void (VGL_CALL* PFN_V_TEXIMAGE3DMULTISAMPLE)(GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLsizei, GLboolean);
typedef void (VGL_CALL* PFN_V_TEXSTORAGE2D)(GLenum, GLsizei, GLenum, GLsizei, GLsizei);
typedef void (VGL_CALL* PFN_V_TEXSTORAGE3D)(GLenum, GLsizei, GLenum, GLsizei, GLsizei, GLsizei);
typedef void (VGL_CALL* PFN_V_TEXPARAMETERI)(GLenum, GLenum, GLint);
typedef void (VGL_CALL* PFN_V_TEXPARAMETERF)(GLenum, GLenum, GLfloat);
typedef void (VGL_CALL* PFN_V_ACTIVETEXTURE)(GLenum);
typedef void (VGL_CALL* PFN_V_GENERATEMIPMAP)(GLenum);
typedef void (VGL_CALL* PFN_V_PIXELSTOREI)(GLenum, GLint);
typedef void (VGL_CALL* PFN_V_GETTEXIMAGE)(GLenum, GLint, GLenum, GLenum, void*);
typedef void (VGL_CALL* PFN_V_GETTEXLEVELPARAMETERIV)(GLenum, GLint, GLenum, GLint*);

typedef void (VGL_CALL* PFN_V_GENFRAMEBUFFERS)(GLsizei, GLuint*);
typedef void (VGL_CALL* PFN_V_BINDFRAMEBUFFER)(GLenum, GLuint);
typedef void (VGL_CALL* PFN_V_FRAMEBUFFERTEXTURE2D)(GLenum, GLenum, GLenum, GLuint, GLint);
typedef void (VGL_CALL* PFN_V_FRAMEBUFFERTEXTURELAYER)(GLenum, GLenum, GLuint, GLint, GLint);
typedef void (VGL_CALL* PFN_V_FRAMEBUFFERRENDERBUFFER)(GLenum, GLenum, GLenum, GLuint);
typedef GLenum (VGL_CALL* PFN_CHECKFRAMEBUFFERSTATUS)(GLenum);
typedef void (VGL_CALL* PFN_V_DELETEFRAMEBUFFERS)(GLsizei, const GLuint*);
typedef void (VGL_CALL* PFN_V_GENRENDERBUFFERS)(GLsizei, GLuint*);
typedef void (VGL_CALL* PFN_V_BINDRENDERBUFFER)(GLenum, GLuint);
typedef void (VGL_CALL* PFN_V_RENDERBUFFERSTORAGE)(GLenum, GLenum, GLsizei, GLsizei);
typedef void (VGL_CALL* PFN_V_RENDERBUFFERSTORAGEMULTISAMPLE)(GLenum, GLsizei, GLenum, GLsizei, GLsizei);
typedef void (VGL_CALL* PFN_V_DELETERENDERBUFFERS)(GLsizei, const GLuint*);
typedef void (VGL_CALL* PFN_V_BLITFRAMEBUFFER)(GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLint, GLbitfield, GLenum);
typedef void (VGL_CALL* PFN_V_READPIXELS)(GLint, GLint, GLsizei, GLsizei, GLenum, GLenum, void*);
typedef void (VGL_CALL* PFN_V_INVALIDATEFRAMEBUFFER)(GLenum, GLsizei, const GLenum*);

typedef void (VGL_CALL* PFN_V_DRAWARRAYS)(GLenum, GLint, GLsizei);
typedef void (VGL_CALL* PFN_V_DRAWELEMENTS)(GLenum, GLsizei, GLenum, const void*);
typedef void (VGL_CALL* PFN_V_DRAWARRAYSINSTANCED)(GLenum, GLint, GLsizei, GLsizei);
typedef void (VGL_CALL* PFN_V_DRAWELEMENTSINSTANCED)(GLenum, GLsizei, GLenum, const void*, GLsizei);
typedef void (VGL_CALL* PFN_V_DRAWARRAYSINSTANCEDBASEINSTANCE)(GLenum, GLint, GLsizei, GLsizei, GLuint);
typedef void (VGL_CALL* PFN_V_DRAWELEMENTSINSTANCEDBASEVERTEX)(GLenum, GLsizei, GLenum, const void*, GLsizei, GLint);
typedef void (VGL_CALL* PFN_V_DRAWELEMENTSINSTANCEDBASEVERTEXBASEINSTANCE)(GLenum, GLsizei, GLenum, const void*, GLsizei, GLint, GLuint);
typedef void (VGL_CALL* PFN_V_DRAWARRAYSINDIRECT)(GLenum, const void*);
typedef void (VGL_CALL* PFN_V_DRAWELEMENTSINDIRECT)(GLenum, GLenum, const void*);
typedef void (VGL_CALL* PFN_V_MULTIDRAWELEMENTSINDIRECT)(GLenum, GLenum, const void*, GLsizei, GLsizei);

typedef void (VGL_CALL* PFN_V_DISPATCHCOMPUTE)(GLuint, GLuint, GLuint);
typedef void (VGL_CALL* PFN_V_DISPATCHCOMPUTEINDIRECT)(GLintptr);
typedef void (VGL_CALL* PFN_V_MEMORYBARRIER)(GLbitfield);
typedef void (VGL_CALL* PFN_V_SHADERSTORAGEBLOCKBINDING)(GLuint, GLuint, GLuint);
typedef void (VGL_CALL* PFN_V_BINDIMAGETEXTURE)(GLuint, GLuint, GLint, GLboolean, GLint, GLenum, GLenum);

typedef void (VGL_CALL* PFN_V_GENSAMPLERS)(GLsizei, GLuint*);
typedef void (VGL_CALL* PFN_V_DELETESAMPLERS)(GLsizei, const GLuint*);
typedef void (VGL_CALL* PFN_V_BINDSAMPLER)(GLuint, GLuint);
typedef void (VGL_CALL* PFN_V_SAMPLERPARAMETERI)(GLuint, GLenum, GLint);
typedef void (VGL_CALL* PFN_V_SAMPLERPARAMETERF)(GLuint, GLenum, GLfloat);

typedef void (VGL_CALL* PFN_V_GENQUERIES)(GLsizei, GLuint*);
typedef void (VGL_CALL* PFN_V_DELETEQUERIES)(GLsizei, const GLuint*);
typedef void (VGL_CALL* PFN_V_BEGINQUERY)(GLenum, GLuint);
typedef void (VGL_CALL* PFN_V_ENDQUERY)(GLenum);
typedef void (VGL_CALL* PFN_V_QUERYCOUNTER)(GLuint, GLenum);
typedef void (VGL_CALL* PFN_V_GETQUERYOBJECTIV)(GLuint, GLenum, GLint*);
typedef void (VGL_CALL* PFN_V_GETQUERYOBJECTUIV)(GLuint, GLenum, GLuint*);
typedef void (VGL_CALL* PFN_V_GETQUERYOBJECTUI64V)(GLuint, GLenum, GLuint64*);
typedef void (VGL_CALL* PFN_V_GETQUERYIV)(GLenum, GLenum, GLint*);

typedef void* (VGL_CALL* PFN_FENCESYNC)(GLenum, GLbitfield);
typedef GLenum (VGL_CALL* PFN_CLIENTWAITSYNC)(void*, GLbitfield, GLuint64);
typedef void (VGL_CALL* PFN_V_DELETESYNC)(void*);
typedef GLboolean (VGL_CALL* PFN_ISSYNC)(void*);

typedef void (VGL_CALL* PFN_V_PUSHDEBUGGROUP)(GLenum, GLuint, GLsizei, const GLchar*);
typedef void (VGL_CALL* PFN_V_POPDEBUGGROUP)(void);
typedef void (VGL_CALL* PFN_V_DEBUGMESSAGECALLBACK)(void (VGL_CALL*)(GLenum, GLenum, GLuint, GLenum, GLsizei, const GLchar*, const void*), const void*);
typedef void (VGL_CALL* PFN_V_DEBUGMESSAGECONTROL)(GLenum, GLenum, GLenum, GLsizei, const GLuint*, GLboolean);
typedef void (VGL_CALL* PFN_V_OBJECTLABEL)(GLenum, GLuint, GLsizei, const GLchar*);
typedef void (VGL_CALL* PFN_V_FLUSH)(void);
typedef void (VGL_CALL* PFN_V_FINISH)(void);
typedef GLenum (VGL_CALL* PFN_GETGRAPHICSRESETSTATUS)(void);

typedef struct VglFunctions {
    PFN_C_GETSTRING GetString;
    PFN_C_GETSTRINGI GetStringi;
    PFN_V_GETINTEGERV GetIntegerv;
    PFN_V_GETINTEGERI_V GetIntegeri_v;
    PFN_V_GETFLOATV GetFloatv;
    PFN_GETERROR GetError;
    PFN_V_ENABLE Enable;
    PFN_V_DISABLE Disable;
    PFN_ISENABLED IsEnabled;
    PFN_V_VIEWPORT Viewport;
    PFN_V_SCISSOR Scissor;
    PFN_V_CULLFACE CullFace;
    PFN_V_FRONTFACE FrontFace;
    PFN_V_DEPTHMASK DepthMask;
    PFN_V_DEPTHFUNC DepthFunc;
    PFN_V_COLORMASK ColorMask;
    PFN_V_BLENDFUNCSEPARATE BlendFuncSeparate;
    PFN_V_BLENDEQUATIONSEPARATE BlendEquationSeparate;
    PFN_V_CLEARCOLOR ClearColor;
    PFN_V_CLEARDEPTH ClearDepth;
    PFN_V_CLEARDEPTHF ClearDepthf;
    PFN_V_CLEAR Clear;
    PFN_V_CLEARBUFFERFV ClearBufferfv;
    PFN_V_CLEARBUFFERFI ClearBufferfi;
    PFN_V_DRAWBUFFERS DrawBuffers;
    PFN_V_READBUFFER ReadBuffer;
    PFN_V_GENBUFFERS GenBuffers;
    PFN_V_DELETEBUFFERS DeleteBuffers;
    PFN_V_BINDBUFFER BindBuffer;
    PFN_V_BUFFERDATA BufferData;
    PFN_V_BUFFERSUBDATA BufferSubData;
    PFN_V_BUFFERSTORAGE BufferStorage;
    PFN_MAPBUFFERRANGE MapBufferRange;
    PFN_UNMAPBUFFER UnmapBuffer;
    PFN_V_FLUSHMAPPEDBUFFERRANGE FlushMappedBufferRange;
    PFN_V_GETBUFFERSUBDATA GetBufferSubData;
    PFN_V_COPYBUFFERSUBDATA CopyBufferSubData;
    PFN_V_BINDBUFFERBASE BindBufferBase;
    PFN_V_BINDBUFFERRANGE BindBufferRange;
    PFN_V_GENVERTEXARRAYS GenVertexArrays;
    PFN_V_DELETEVERTEXARRAYS DeleteVertexArrays;
    PFN_V_BINDVERTEXARRAY BindVertexArray;
    PFN_V_ENABLEVERTEXATTRIBARRAY EnableVertexAttribArray;
    PFN_V_DISABLEVERTEXATTRIBARRAY DisableVertexAttribArray;
    PFN_V_VERTEXATTRIBPOINTER VertexAttribPointer;
    PFN_V_VERTEXATTRIBIPOINTER VertexAttribIPointer;
    PFN_V_VERTEXATTRIBDIVISOR VertexAttribDivisor;
    PFN_CREATESHADER CreateShader;
    PFN_V_DELETESHADER DeleteShader;
    PFN_V_SHADERSOURCE ShaderSource;
    PFN_V_COMPILESHADER CompileShader;
    PFN_V_GETSHADERIV GetShaderiv;
    PFN_V_GETSHADERINFOLOG GetShaderInfoLog;
    PFN_CREATEPROGRAM CreateProgram;
    PFN_V_DELETEPROGRAM DeleteProgram;
    PFN_V_ATTACHSHADER AttachShader;
    PFN_V_LINKPROGRAM LinkProgram;
    PFN_V_GETPROGRAMIV GetProgramiv;
    PFN_V_GETPROGRAMINFOLOG GetProgramInfoLog;
    PFN_V_USEPROGRAM UseProgram;
    PFN_GETUNIFORMLOCATION GetUniformLocation;
    PFN_GETUNIFORMBLOCKINDEX GetUniformBlockIndex;
    PFN_GETPROGRAMRESOURCEINDEX GetProgramResourceIndex;
    PFN_V_UNIFORMBLOCKBINDING UniformBlockBinding;
    PFN_V_UNIFORM1I Uniform1i;
    PFN_V_GENTEXTURES GenTextures;
    PFN_V_DELETETEXTURES DeleteTextures;
    PFN_V_BINDTEXTURE BindTexture;
    PFN_V_TEXIMAGE2D TexImage2D;
    PFN_V_TEXIMAGE3D TexImage3D;
    PFN_V_TEXSUBIMAGE2D TexSubImage2D;
    PFN_V_TEXSUBIMAGE3D TexSubImage3D;
    PFN_V_TEXIMAGE2DMULTISAMPLE TexImage2DMultisample;
    PFN_V_TEXIMAGE3DMULTISAMPLE TexImage3DMultisample;
    PFN_V_TEXSTORAGE2D TexStorage2D;
    PFN_V_TEXSTORAGE3D TexStorage3D;
    PFN_V_TEXPARAMETERI TexParameteri;
    PFN_V_TEXPARAMETERF TexParameterf;
    PFN_V_ACTIVETEXTURE ActiveTexture;
    PFN_V_GENERATEMIPMAP GenerateMipmap;
    PFN_V_PIXELSTOREI PixelStorei;
    PFN_V_GETTEXIMAGE GetTexImage;
    PFN_V_GETTEXLEVELPARAMETERIV GetTexLevelParameteriv;
    PFN_V_GENFRAMEBUFFERS GenFramebuffers;
    PFN_V_BINDFRAMEBUFFER BindFramebuffer;
    PFN_V_FRAMEBUFFERTEXTURE2D FramebufferTexture2D;
    PFN_V_FRAMEBUFFERTEXTURELAYER FramebufferTextureLayer;
    PFN_V_FRAMEBUFFERRENDERBUFFER FramebufferRenderbuffer;
    PFN_CHECKFRAMEBUFFERSTATUS CheckFramebufferStatus;
    PFN_V_DELETEFRAMEBUFFERS DeleteFramebuffers;
    PFN_V_GENRENDERBUFFERS GenRenderbuffers;
    PFN_V_BINDRENDERBUFFER BindRenderbuffer;
    PFN_V_RENDERBUFFERSTORAGE RenderbufferStorage;
    PFN_V_RENDERBUFFERSTORAGEMULTISAMPLE RenderbufferStorageMultisample;
    PFN_V_DELETERENDERBUFFERS DeleteRenderbuffers;
    PFN_V_BLITFRAMEBUFFER BlitFramebuffer;
    PFN_V_READPIXELS ReadPixels;
    PFN_V_INVALIDATEFRAMEBUFFER InvalidateFramebuffer;
    PFN_V_DRAWARRAYS DrawArrays;
    PFN_V_DRAWELEMENTS DrawElements;
    PFN_V_DRAWARRAYSINSTANCED DrawArraysInstanced;
    PFN_V_DRAWELEMENTSINSTANCED DrawElementsInstanced;
    PFN_V_DRAWARRAYSINSTANCEDBASEINSTANCE DrawArraysInstancedBaseInstance;
    PFN_V_DRAWELEMENTSINSTANCEDBASEVERTEX DrawElementsInstancedBaseVertex;
    PFN_V_DRAWELEMENTSINSTANCEDBASEVERTEXBASEINSTANCE DrawElementsInstancedBaseVertexBaseInstance;
    PFN_V_DRAWARRAYSINDIRECT DrawArraysIndirect;
    PFN_V_DRAWELEMENTSINDIRECT DrawElementsIndirect;
    PFN_V_MULTIDRAWELEMENTSINDIRECT MultiDrawElementsIndirect;
    PFN_V_DISPATCHCOMPUTE DispatchCompute;
    PFN_V_DISPATCHCOMPUTEINDIRECT DispatchComputeIndirect;
    PFN_V_MEMORYBARRIER MemoryBarrier;
    PFN_V_SHADERSTORAGEBLOCKBINDING ShaderStorageBlockBinding;
    PFN_V_BINDIMAGETEXTURE BindImageTexture;
    PFN_V_GENSAMPLERS GenSamplers;
    PFN_V_DELETESAMPLERS DeleteSamplers;
    PFN_V_BINDSAMPLER BindSampler;
    PFN_V_SAMPLERPARAMETERI SamplerParameteri;
    PFN_V_SAMPLERPARAMETERF SamplerParameterf;
    PFN_V_GENQUERIES GenQueries;
    PFN_V_DELETEQUERIES DeleteQueries;
    PFN_V_BEGINQUERY BeginQuery;
    PFN_V_ENDQUERY EndQuery;
    PFN_V_QUERYCOUNTER QueryCounter;
    PFN_V_GETQUERYOBJECTIV GetQueryObjectiv;
    PFN_V_GETQUERYOBJECTUIV GetQueryObjectuiv;
    PFN_V_GETQUERYOBJECTUI64V GetQueryObjectui64v;
    PFN_V_GETQUERYIV GetQueryiv;
    PFN_FENCESYNC FenceSync;
    PFN_CLIENTWAITSYNC ClientWaitSync;
    PFN_V_DELETESYNC DeleteSync;
    PFN_ISSYNC IsSync;
    PFN_V_PUSHDEBUGGROUP PushDebugGroup;
    PFN_V_POPDEBUGGROUP PopDebugGroup;
    PFN_V_DEBUGMESSAGECALLBACK DebugMessageCallback;
    PFN_V_DEBUGMESSAGECONTROL DebugMessageControl;
    PFN_V_OBJECTLABEL ObjectLabel;
    PFN_V_FLUSH Flush;
    PFN_V_FINISH Finish;
    PFN_GETGRAPHICSRESETSTATUS GetGraphicsResetStatus;
} VglFunctions;

/* ------------------------------------------------------------------------- */
/* Platform loader                                                           */
/* ------------------------------------------------------------------------- */

static void* vgl_platform_get_proc(const char* name) {
#if defined(__APPLE__)
    static void* image;
    static int tried;
    if (!tried) {
        tried = 1;
        image = dlopen("/System/Library/Frameworks/OpenGL.framework/OpenGL", RTLD_LAZY | RTLD_LOCAL);
    }
    if (image) {
        void* p = dlsym(image, name);
        if (p) return p;
    }
    return dlsym(RTLD_DEFAULT, name);
#elif defined(_WIN32)
    static HMODULE module;
    static int tried;
    if (!tried) {
        tried = 1;
        module = LoadLibraryA("opengl32.dll");
    }
    if (module) {
        PROC p = GetProcAddress(module, name);
        if (p) {
            void* out = NULL;
            memcpy(&out, &p, sizeof(out));
            return out;
        }
    }
    {
        typedef void* (VGL_CALL* PFN_WGLGETPROCADDRESS)(const char*);
        static PFN_WGLGETPROCADDRESS get_proc;
        if (!get_proc) {
            HMODULE m = GetModuleHandleA("opengl32.dll");
            if (m) {
                PROC p = GetProcAddress(m, "wglGetProcAddress");
                if (p) memcpy(&get_proc, &p, sizeof(get_proc));
            }
        }
        if (get_proc) return get_proc(name);
    }
    return NULL;
#else
    static void* image;
    static int tried;
    if (!tried) {
        tried = 1;
        image = dlopen("libGL.so.1", RTLD_LAZY | RTLD_LOCAL);
        if (!image) image = dlopen("libGL.so", RTLD_LAZY | RTLD_LOCAL);
        if (!image) image = dlopen("libGLESv2.so.2", RTLD_LAZY | RTLD_LOCAL);
        if (!image) image = dlopen("libGLESv2.so", RTLD_LAZY | RTLD_LOCAL);
    }
    if (image) {
        void* p = dlsym(image, name);
        if (p) return p;
    }
    {
        typedef void* (*PFN_GETPROCADDR)(const char*);
        static PFN_GETPROCADDR egl_get;
        static PFN_GETPROCADDR glx_get;
        if (!egl_get) {
            void* egl = dlopen("libEGL.so.1", RTLD_LAZY | RTLD_LOCAL);
            if (egl) memcpy(&egl_get, (void*)&(void*){dlsym(egl, "eglGetProcAddress")}, sizeof(egl_get));
        }
        if (!glx_get) {
            void* gl = dlopen("libGL.so.1", RTLD_LAZY | RTLD_LOCAL);
            if (gl) memcpy(&glx_get, (void*)&(void*){dlsym(gl, "glXGetProcAddressARB")}, sizeof(glx_get));
        }
        if (egl_get) {
            void* p = egl_get(name);
            if (p) return p;
        }
        if (glx_get) {
            void* p = glx_get(name);
            if (p) return p;
        }
    }
    return NULL;
#endif
}

static int vgl_load(VglFunctions* f) {
    memset(f, 0, sizeof(*f));
#define VGL_LOAD(field, name) do { \
        void* raw = vgl_platform_get_proc(name); \
        if (raw) memcpy(&f->field, &raw, sizeof(raw)); \
    } while (0)
    VGL_LOAD(GetString, "glGetString");
    VGL_LOAD(GetStringi, "glGetStringi");
    VGL_LOAD(GetIntegerv, "glGetIntegerv");
    VGL_LOAD(GetIntegeri_v, "glGetIntegeri_v");
    VGL_LOAD(GetFloatv, "glGetFloatv");
    VGL_LOAD(GetError, "glGetError");
    VGL_LOAD(Enable, "glEnable");
    VGL_LOAD(Disable, "glDisable");
    VGL_LOAD(IsEnabled, "glIsEnabled");
    VGL_LOAD(Viewport, "glViewport");
    VGL_LOAD(Scissor, "glScissor");
    VGL_LOAD(CullFace, "glCullFace");
    VGL_LOAD(FrontFace, "glFrontFace");
    VGL_LOAD(DepthMask, "glDepthMask");
    VGL_LOAD(DepthFunc, "glDepthFunc");
    VGL_LOAD(ColorMask, "glColorMask");
    VGL_LOAD(BlendFuncSeparate, "glBlendFuncSeparate");
    VGL_LOAD(BlendEquationSeparate, "glBlendEquationSeparate");
    VGL_LOAD(ClearColor, "glClearColor");
    VGL_LOAD(ClearDepth, "glClearDepth");
    VGL_LOAD(ClearDepthf, "glClearDepthf");
    VGL_LOAD(Clear, "glClear");
    VGL_LOAD(ClearBufferfv, "glClearBufferfv");
    VGL_LOAD(ClearBufferfi, "glClearBufferfi");
    VGL_LOAD(DrawBuffers, "glDrawBuffers");
    VGL_LOAD(ReadBuffer, "glReadBuffer");
    VGL_LOAD(GenBuffers, "glGenBuffers");
    VGL_LOAD(DeleteBuffers, "glDeleteBuffers");
    VGL_LOAD(BindBuffer, "glBindBuffer");
    VGL_LOAD(BufferData, "glBufferData");
    VGL_LOAD(BufferSubData, "glBufferSubData");
    VGL_LOAD(BufferStorage, "glBufferStorage");
    VGL_LOAD(MapBufferRange, "glMapBufferRange");
    VGL_LOAD(UnmapBuffer, "glUnmapBuffer");
    VGL_LOAD(FlushMappedBufferRange, "glFlushMappedBufferRange");
    VGL_LOAD(GetBufferSubData, "glGetBufferSubData");
    VGL_LOAD(CopyBufferSubData, "glCopyBufferSubData");
    VGL_LOAD(BindBufferBase, "glBindBufferBase");
    VGL_LOAD(BindBufferRange, "glBindBufferRange");
    VGL_LOAD(GenVertexArrays, "glGenVertexArrays");
    VGL_LOAD(DeleteVertexArrays, "glDeleteVertexArrays");
    VGL_LOAD(BindVertexArray, "glBindVertexArray");
    VGL_LOAD(EnableVertexAttribArray, "glEnableVertexAttribArray");
    VGL_LOAD(DisableVertexAttribArray, "glDisableVertexAttribArray");
    VGL_LOAD(VertexAttribPointer, "glVertexAttribPointer");
    VGL_LOAD(VertexAttribIPointer, "glVertexAttribIPointer");
    VGL_LOAD(VertexAttribDivisor, "glVertexAttribDivisor");
    VGL_LOAD(CreateShader, "glCreateShader");
    VGL_LOAD(DeleteShader, "glDeleteShader");
    VGL_LOAD(ShaderSource, "glShaderSource");
    VGL_LOAD(CompileShader, "glCompileShader");
    VGL_LOAD(GetShaderiv, "glGetShaderiv");
    VGL_LOAD(GetShaderInfoLog, "glGetShaderInfoLog");
    VGL_LOAD(CreateProgram, "glCreateProgram");
    VGL_LOAD(DeleteProgram, "glDeleteProgram");
    VGL_LOAD(AttachShader, "glAttachShader");
    VGL_LOAD(LinkProgram, "glLinkProgram");
    VGL_LOAD(GetProgramiv, "glGetProgramiv");
    VGL_LOAD(GetProgramInfoLog, "glGetProgramInfoLog");
    VGL_LOAD(UseProgram, "glUseProgram");
    VGL_LOAD(GetUniformLocation, "glGetUniformLocation");
    VGL_LOAD(GetUniformBlockIndex, "glGetUniformBlockIndex");
    VGL_LOAD(GetProgramResourceIndex, "glGetProgramResourceIndex");
    VGL_LOAD(UniformBlockBinding, "glUniformBlockBinding");
    VGL_LOAD(Uniform1i, "glUniform1i");
    VGL_LOAD(GenTextures, "glGenTextures");
    VGL_LOAD(DeleteTextures, "glDeleteTextures");
    VGL_LOAD(BindTexture, "glBindTexture");
    VGL_LOAD(TexImage2D, "glTexImage2D");
    VGL_LOAD(TexImage3D, "glTexImage3D");
    VGL_LOAD(TexSubImage2D, "glTexSubImage2D");
    VGL_LOAD(TexSubImage3D, "glTexSubImage3D");
    VGL_LOAD(TexImage2DMultisample, "glTexImage2DMultisample");
    VGL_LOAD(TexImage3DMultisample, "glTexImage3DMultisample");
    VGL_LOAD(TexStorage2D, "glTexStorage2D");
    VGL_LOAD(TexStorage3D, "glTexStorage3D");
    VGL_LOAD(TexParameteri, "glTexParameteri");
    VGL_LOAD(TexParameterf, "glTexParameterf");
    VGL_LOAD(ActiveTexture, "glActiveTexture");
    VGL_LOAD(GenerateMipmap, "glGenerateMipmap");
    VGL_LOAD(PixelStorei, "glPixelStorei");
    VGL_LOAD(GetTexImage, "glGetTexImage");
    VGL_LOAD(GetTexLevelParameteriv, "glGetTexLevelParameteriv");
    VGL_LOAD(GenFramebuffers, "glGenFramebuffers");
    VGL_LOAD(BindFramebuffer, "glBindFramebuffer");
    VGL_LOAD(FramebufferTexture2D, "glFramebufferTexture2D");
    VGL_LOAD(FramebufferTextureLayer, "glFramebufferTextureLayer");
    VGL_LOAD(FramebufferRenderbuffer, "glFramebufferRenderbuffer");
    VGL_LOAD(CheckFramebufferStatus, "glCheckFramebufferStatus");
    VGL_LOAD(DeleteFramebuffers, "glDeleteFramebuffers");
    VGL_LOAD(GenRenderbuffers, "glGenRenderbuffers");
    VGL_LOAD(BindRenderbuffer, "glBindRenderbuffer");
    VGL_LOAD(RenderbufferStorage, "glRenderbufferStorage");
    VGL_LOAD(RenderbufferStorageMultisample, "glRenderbufferStorageMultisample");
    VGL_LOAD(DeleteRenderbuffers, "glDeleteRenderbuffers");
    VGL_LOAD(BlitFramebuffer, "glBlitFramebuffer");
    VGL_LOAD(ReadPixels, "glReadPixels");
    VGL_LOAD(InvalidateFramebuffer, "glInvalidateFramebuffer");
    VGL_LOAD(DrawArrays, "glDrawArrays");
    VGL_LOAD(DrawElements, "glDrawElements");
    VGL_LOAD(DrawArraysInstanced, "glDrawArraysInstanced");
    VGL_LOAD(DrawElementsInstanced, "glDrawElementsInstanced");
    VGL_LOAD(DrawArraysInstancedBaseInstance, "glDrawArraysInstancedBaseInstance");
    VGL_LOAD(DrawElementsInstancedBaseVertex, "glDrawElementsInstancedBaseVertex");
    VGL_LOAD(DrawElementsInstancedBaseVertexBaseInstance, "glDrawElementsInstancedBaseVertexBaseInstance");
    VGL_LOAD(DrawArraysIndirect, "glDrawArraysIndirect");
    VGL_LOAD(DrawElementsIndirect, "glDrawElementsIndirect");
    VGL_LOAD(MultiDrawElementsIndirect, "glMultiDrawElementsIndirect");
    VGL_LOAD(DispatchCompute, "glDispatchCompute");
    VGL_LOAD(DispatchComputeIndirect, "glDispatchComputeIndirect");
    VGL_LOAD(MemoryBarrier, "glMemoryBarrier");
    VGL_LOAD(ShaderStorageBlockBinding, "glShaderStorageBlockBinding");
    VGL_LOAD(BindImageTexture, "glBindImageTexture");
    VGL_LOAD(GenSamplers, "glGenSamplers");
    VGL_LOAD(DeleteSamplers, "glDeleteSamplers");
    VGL_LOAD(BindSampler, "glBindSampler");
    VGL_LOAD(SamplerParameteri, "glSamplerParameteri");
    VGL_LOAD(SamplerParameterf, "glSamplerParameterf");
    VGL_LOAD(GenQueries, "glGenQueries");
    VGL_LOAD(DeleteQueries, "glDeleteQueries");
    VGL_LOAD(BeginQuery, "glBeginQuery");
    VGL_LOAD(EndQuery, "glEndQuery");
    VGL_LOAD(QueryCounter, "glQueryCounter");
    VGL_LOAD(GetQueryObjectiv, "glGetQueryObjectiv");
    VGL_LOAD(GetQueryObjectuiv, "glGetQueryObjectuiv");
    VGL_LOAD(GetQueryObjectui64v, "glGetQueryObjectui64v");
    VGL_LOAD(GetQueryiv, "glGetQueryiv");
    VGL_LOAD(FenceSync, "glFenceSync");
    VGL_LOAD(ClientWaitSync, "glClientWaitSync");
    VGL_LOAD(DeleteSync, "glDeleteSync");
    VGL_LOAD(IsSync, "glIsSync");
    VGL_LOAD(PushDebugGroup, "glPushDebugGroup");
    VGL_LOAD(PopDebugGroup, "glPopDebugGroup");
    VGL_LOAD(DebugMessageCallback, "glDebugMessageCallback");
    if (!f->DebugMessageCallback) VGL_LOAD(DebugMessageCallback, "glDebugMessageCallbackARB");
    VGL_LOAD(DebugMessageControl, "glDebugMessageControl");
    if (!f->DebugMessageControl) VGL_LOAD(DebugMessageControl, "glDebugMessageControlARB");
    VGL_LOAD(ObjectLabel, "glObjectLabel");
    VGL_LOAD(Flush, "glFlush");
    VGL_LOAD(Finish, "glFinish");
    VGL_LOAD(GetGraphicsResetStatus, "glGetGraphicsResetStatus");
    if (!f->GetGraphicsResetStatus) VGL_LOAD(GetGraphicsResetStatus, "glGetGraphicsResetStatusARB");
    if (!f->GetGraphicsResetStatus) VGL_LOAD(GetGraphicsResetStatus, "glGetGraphicsResetStatusKHR");
#undef VGL_LOAD
    return f->GetString && f->GetError && f->GetIntegerv && f->GenBuffers &&
           f->GenTextures && f->GenFramebuffers && f->CreateShader && f->DrawArrays;
}

/* ------------------------------------------------------------------------- */
/* Objects                                                                   */
/* ------------------------------------------------------------------------- */

enum {
    VGL_MAX_DEBUG_MESSAGES = 256,
    VGL_DEBUG_MESSAGE_BYTES = 1024,
    VGL_MAX_ATTRIBUTES = 32,
    VGL_MAX_SAMPLERS = 32,
    VGL_MAX_UNIFORM_BLOCKS = 16,
    VGL_MAX_COLOR_ATTACHMENTS = 8,
    VGL_MAX_VERTEX_SLOTS = 16,
    VGL_MAX_UNITS = 32,
    VGL_MAX_BINDINGS = 16
};

typedef struct VglDebugMessage {
    uint32_t source;
    uint32_t type;
    uint32_t severity;
    char text[VGL_DEBUG_MESSAGE_BYTES];
} VglDebugMessage;

struct VglContext {
    VglFunctions gl;
    int32_t api;
    int32_t major;
    int32_t minor;
    int32_t core;
    int32_t owned;
#if defined(__APPLE__)
    CGLContextObj cgl;
    CGLContextObj previous_cgl;
    CGLPixelFormatObj pixel_format;
#endif
    int32_t debug_installed;
    int32_t status;
    char error[1024];
    VglDebugMessage debug[VGL_MAX_DEBUG_MESSAGES];
    int32_t debug_count;
    int32_t debug_next;
    GLuint scratch_read_fbo;
    GLuint scratch_draw_fbo;
    int32_t caps_compute;
    int32_t caps_storage_buffers;
    int32_t caps_storage_textures;
    int32_t caps_indirect_draw;
    int32_t caps_indirect_dispatch;
    int32_t caps_timestamp;
    int32_t caps_occlusion;
    int32_t max_texture_2d;
    int32_t max_texture_3d;
    int32_t max_array_layers;
    int32_t max_samples;
    int32_t max_color_attachments;
    int32_t max_vertex_attributes;
    int32_t max_uniform_buffer_bytes;
    int32_t max_storage_buffer_bytes;
    int32_t max_uniform_buffer_bindings;
    int32_t max_storage_buffer_bindings;
    int32_t max_texture_units;
    int32_t uniform_buffer_alignment;
    int32_t storage_buffer_alignment;
    int32_t has_khr_debug;
    int32_t has_debug_output;
};

struct VglBuffer {
    VglContext* context;
    GLuint id;
    uint64_t size;
    uint32_t usage;
};

struct VglTexture {
    VglContext* context;
    GLuint id;
    GLenum target;
    int32_t format;
    int32_t width;
    int32_t height;
    int32_t depth;
    int32_t mip_levels;
    int32_t array_layers;
    int32_t sample_count;
    uint32_t usage;
};

struct VglTextureView {
    VglTexture* texture;
    int32_t base_mip;
    int32_t mip_count;
    int32_t base_layer;
    int32_t layer_count;
};

struct VglSampler {
    VglContext* context;
    GLuint id;
};

struct VglShader {
    VglContext* context;
    GLuint program;
    int32_t valid;
    char* log;
};

typedef struct VglAttribute {
    int32_t location;
    int32_t buffer_slot;
    int32_t format;
    int32_t offset;
    int32_t stride;
    int32_t divisor;
} VglAttribute;

typedef struct VglSamplerBinding {
    int32_t unit;
    int32_t location;
} VglSamplerBinding;

typedef struct VglBlockBinding {
    int32_t binding;
    int32_t block_index;
} VglBlockBinding;

struct VglPipeline {
    VglContext* context;
    VglShader* shader;
    VglPipelineDesc desc;
    GLuint vao;
    VglAttribute attributes[VGL_MAX_ATTRIBUTES];
    int32_t attribute_count;
    VglSamplerBinding samplers[VGL_MAX_SAMPLERS];
    int32_t sampler_count;
    VglBlockBinding blocks[VGL_MAX_UNIFORM_BLOCKS];
    int32_t block_count;
};

struct VglRenderPass {
    VglContext* context;
    GLuint framebuffer;
    int32_t width;
    int32_t height;
    int32_t external;
    VglTextureView* colors[VGL_MAX_COLOR_ATTACHMENTS];
    int32_t color_count;
    VglTextureView* depth;
    int32_t finalized;
};

struct VglSurface {
    VglContext* context;
    int32_t width;
    int32_t height;
    int32_t format;
    int32_t depth_format;
    int32_t image_count;
    int32_t default_framebuffer;
    int32_t current;
    int32_t in_frame;
    VglTexture** colors;
    VglTexture* depth;
    VglRenderPass** passes;
    VglRenderPass* default_pass;
    void** fences;
};

typedef struct VglVertexBinding {
    VglBuffer* buffer;
    uint64_t offset;
    int32_t valid;
} VglVertexBinding;

typedef struct VglTextureBinding {
    VglTextureView* view;
    VglSampler* sampler;
    int32_t access;
} VglTextureBinding;

typedef struct VglUniformBinding {
    VglBuffer* buffer;
    uint64_t offset;
    uint64_t size;
} VglUniformBinding;

typedef struct VglStorageBinding {
    VglBuffer* buffer;
    uint64_t offset;
    uint64_t size;
} VglStorageBinding;

enum VglCommandKind {
    VGL_CMD_BEGIN_PASS = 1,
    VGL_CMD_END_PASS,
    VGL_CMD_BIND_PIPELINE,
    VGL_CMD_VIEWPORT,
    VGL_CMD_SCISSOR,
    VGL_CMD_VERTEX_BUFFER,
    VGL_CMD_INDEX_BUFFER,
    VGL_CMD_UNIFORM,
    VGL_CMD_STORAGE,
    VGL_CMD_TEXTURE,
    VGL_CMD_STORAGE_TEXTURE,
    VGL_CMD_DRAW,
    VGL_CMD_DRAW_INDEXED,
    VGL_CMD_DRAW_INDIRECT,
    VGL_CMD_DRAW_INDEXED_INDIRECT,
    VGL_CMD_DISPATCH,
    VGL_CMD_DISPATCH_INDIRECT,
    VGL_CMD_COPY_BUFFER,
    VGL_CMD_COPY_BUFFER_TO_TEXTURE,
    VGL_CMD_COPY_TEXTURE_TO_BUFFER,
    VGL_CMD_COPY_TEXTURE,
    VGL_CMD_BLIT_TEXTURE,
    VGL_CMD_BARRIER,
    VGL_CMD_DEBUG_LABEL,
    VGL_CMD_WRITE_TIMESTAMP,
    VGL_CMD_BEGIN_QUERY,
    VGL_CMD_END_QUERY
};

typedef struct VglBeginPassCommand {
    VglRenderPass* pass;
    uint32_t clear_mask;
    float color[4];
    float depth;
    uint32_t stencil;
} VglBeginPassCommand;
typedef struct VglBindPipelineCommand { VglPipeline* pipeline; } VglBindPipelineCommand;
typedef struct VglRectCommand { int32_t x, y, width, height; } VglRectCommand;
typedef struct VglVertexCommand { int32_t slot; VglBuffer* buffer; uint64_t offset; } VglVertexCommand;
typedef struct VglIndexCommand { VglBuffer* buffer; uint64_t offset; int32_t type; } VglIndexCommand;
typedef struct VglUniformCommand { int32_t binding; VglBuffer* buffer; uint64_t offset, size; } VglUniformCommand;
typedef struct VglStorageCommand {
    int32_t binding; VglBuffer* buffer; uint64_t offset, size; int32_t access;
} VglStorageCommand;
typedef struct VglTextureCommand { int32_t unit; VglTextureView* view; VglSampler* sampler; } VglTextureCommand;
typedef struct VglStorageTextureCommand {
    int32_t unit; VglTextureView* view; int32_t access;
} VglStorageTextureCommand;
typedef struct VglDrawCommand { uint32_t a, b, c, d; } VglDrawCommand;
typedef struct VglDrawIndexedCommand {
    uint32_t a, b, c; int32_t base; uint32_t instance;
} VglDrawIndexedCommand;
typedef struct VglIndirectCommand {
    VglBuffer* buffer; uint64_t offset; uint32_t count, stride; int32_t indexed;
} VglIndirectCommand;
typedef struct VglDispatchCommand { uint32_t x, y, z; } VglDispatchCommand;
typedef struct VglDispatchIndirectCommand { VglBuffer* buffer; uint64_t offset; } VglDispatchIndirectCommand;
typedef struct VglCopyBufferCommand {
    VglBuffer* source; uint64_t source_offset; VglBuffer* destination;
    uint64_t destination_offset, size;
} VglCopyBufferCommand;
typedef struct VglCopyBufferTextureCommand {
    VglBuffer* buffer; uint64_t offset; uint32_t row_pixels, image_rows;
    VglTexture* texture; int32_t mip, layer, x, y, z, width, height, depth;
} VglCopyBufferTextureCommand;
typedef struct VglCopyTextureBufferCommand {
    VglTexture* texture; int32_t mip, layer, x, y, z, width, height, depth;
    VglBuffer* buffer; uint64_t offset; uint32_t row_pixels, image_rows;
} VglCopyTextureBufferCommand;
typedef struct VglCopyTextureCommand {
    VglTexture* source; int32_t source_mip, source_layer, source_x, source_y, source_z;
    int32_t width, height, depth;
    VglTexture* destination; int32_t destination_mip, destination_layer,
        destination_x, destination_y, destination_z;
} VglCopyTextureCommand;
typedef struct VglBlitCommand {
    VglTexture* source; int32_t source_mip, source_layer, source_x, source_y,
        source_width, source_height;
    VglTexture* destination; int32_t destination_mip, destination_layer,
        destination_x, destination_y, destination_width, destination_height;
    int32_t filter;
} VglBlitCommand;
typedef struct VglBarrierCommand { uint32_t bits; } VglBarrierCommand;
typedef struct VglLabelCommand { char* text; } VglLabelCommand;
typedef struct VglQueryCommand { VglQuerySet* queries; uint32_t index; } VglQueryCommand;

typedef union VglCommandData {
    VglBeginPassCommand begin_pass;
    VglBindPipelineCommand bind_pipeline;
    VglRectCommand rect;
    VglVertexCommand vertex;
    VglIndexCommand index;
    VglUniformCommand uniform;
    VglStorageCommand storage;
    VglTextureCommand texture;
    VglStorageTextureCommand storage_texture;
    VglDrawCommand draw;
    VglDrawIndexedCommand draw_indexed;
    VglIndirectCommand indirect;
    VglDispatchCommand dispatch;
    VglDispatchIndirectCommand dispatch_indirect;
    VglCopyBufferCommand copy_buffer;
    VglCopyBufferTextureCommand copy_buffer_texture;
    VglCopyTextureBufferCommand copy_texture_buffer;
    VglCopyTextureCommand copy_texture;
    VglBlitCommand blit;
    VglBarrierCommand barrier;
    VglLabelCommand label;
    VglQueryCommand query;
} VglCommandData;

typedef struct VglCommand {
    uint32_t kind;
    VglCommandData as;
} VglCommand;

struct VglCommandBuffer {
    VglContext* context;
    VglCommand* commands;
    uint32_t capacity;
    uint32_t count;
    int32_t recording;
    int32_t ended;
};

enum VglFenceKind { VGL_FENCE_SYNC = 1 };

struct VglFence {
    VglContext* context;
    void* sync;
};

struct VglQuerySet {
    VglContext* context;
    int32_t kind;
    uint32_t count;
    GLuint* ids;
};

/* ------------------------------------------------------------------------- */
/* Helpers                                                                   */
/* ------------------------------------------------------------------------- */

static int64_t vgl_now_ns(void) {
    struct timespec ts;
#if defined(CLOCK_MONOTONIC)
    clock_gettime(CLOCK_MONOTONIC, &ts);
#else
    ts.tv_sec = time(NULL);
    ts.tv_nsec = 0;
#endif
    return (int64_t)ts.tv_sec * 1000000000LL + (int64_t)ts.tv_nsec;
}

static void vgl_set_error(VglContext* context, int32_t status, const char* format, ...) {
    if (!context) return;
    context->status = status;
    va_list args;
    va_start(args, format);
    vsnprintf(context->error, sizeof(context->error), format, args);
    va_end(args);
}

static void vgl_clear_error(VglContext* context) {
    if (!context) return;
    context->status = VGL_OK;
    context->error[0] = '\0';
}

static int32_t vgl_status_for_gl(GLenum error) {
    switch (error) {
        case GL_NO_ERROR: return VGL_OK;
        case GL_OUT_OF_MEMORY: return VGL_OUT_OF_MEMORY;
        case GL_INVALID_FRAMEBUFFER_OPERATION: return VGL_INVALID_STATE;
        case GL_INVALID_OPERATION: return VGL_INVALID_STATE;
        case GL_INVALID_VALUE:
        case GL_INVALID_ENUM: return VGL_INVALID_ARGUMENT;
        default: return VGL_INTERNAL;
    }
}

static int32_t vgl_check(VglContext* context, int32_t fallback) {
    if (!context) return VGL_INVALID_ARGUMENT;
    if (!context->gl.GetError) return fallback;
    GLenum error = context->gl.GetError();
    if (error == GL_NO_ERROR) return fallback;
    int32_t status = vgl_status_for_gl(error);
    if (context->gl.GetGraphicsResetStatus) {
        GLenum reset = context->gl.GetGraphicsResetStatus();
        if (reset != GL_NO_ERROR) status = VGL_DEVICE_LOST;
    }
    vgl_set_error(context, status, "OpenGL error 0x%04x", (unsigned)error);
    return status;
}

static int vgl_has_extension(VglContext* context, const char* name) {
    if (!context || !context->gl.GetString) return 0;
    if (context->major >= 3 && context->gl.GetStringi && context->gl.GetIntegerv) {
        GLint count = 0;
        context->gl.GetIntegerv(GL_NUM_EXTENSIONS, &count);
        for (GLint i = 0; i < count; i += 1) {
            const char* ext = (const char*)context->gl.GetStringi(GL_EXTENSIONS, (GLuint)i);
            if (ext && strstr(ext, name)) return 1;
        }
        return 0;
    }
    const char* extensions = (const char*)context->gl.GetString(GL_EXTENSIONS);
    return extensions && strstr(extensions, name) ? 1 : 0;
}

static void vgl_debug_callback(GLenum source, GLenum type, GLuint id, GLenum severity,
    GLsizei length, const GLchar* message, const void* user) {
    (void)id;
    VglContext* context = (VglContext*)user;
    if (!context || !message) return;
    int32_t index = context->debug_next;
    VglDebugMessage* entry = &context->debug[index];
    entry->source = (uint32_t)source;
    entry->type = (uint32_t)type;
    entry->severity = (uint32_t)severity;
    int32_t copy = length;
    if (copy < 0) copy = (int32_t)strlen(message);
    if (copy > VGL_DEBUG_MESSAGE_BYTES - 1) copy = VGL_DEBUG_MESSAGE_BYTES - 1;
    memcpy(entry->text, message, (size_t)copy);
    entry->text[copy] = '\0';
    context->debug_next = (context->debug_next + 1) % VGL_MAX_DEBUG_MESSAGES;
    if (context->debug_count < VGL_MAX_DEBUG_MESSAGES) context->debug_count += 1;
}

static void vgl_parse_version(VglContext* context, const char* version) {
    context->api = VGL_API_DESKTOP;
    context->major = 0;
    context->minor = 0;
    if (!version) return;
    if (strstr(version, "OpenGL ES")) context->api = VGL_API_GLES;
    const char* number = version;
    while (*number && (*number < '0' || *number > '9')) number += 1;
    int major = 0, minor = 0;
    if (sscanf(number, "%d.%d", &major, &minor) == 2) {
        context->major = major;
        context->minor = minor;
    }
}

static GLint vgl_get_int(VglContext* context, GLenum value) {
    GLint out = 0;
    if (context->gl.GetIntegerv) context->gl.GetIntegerv(value, &out);
    return out;
}

static void vgl_query_caps(VglContext* context) {
    context->max_texture_2d = vgl_get_int(context, GL_MAX_TEXTURE_SIZE);
    context->max_texture_3d = vgl_get_int(context, GL_MAX_3D_TEXTURE_SIZE);
    context->max_array_layers = vgl_get_int(context, GL_MAX_ARRAY_TEXTURE_LAYERS);
    context->max_samples = vgl_get_int(context, GL_MAX_SAMPLES);
    context->max_color_attachments = vgl_get_int(context, GL_MAX_COLOR_ATTACHMENTS);
    context->max_vertex_attributes = vgl_get_int(context, GL_MAX_VERTEX_ATTRIBS);
    context->max_texture_units = vgl_get_int(context, GL_MAX_COMBINED_TEXTURE_IMAGE_UNITS);
    context->max_uniform_buffer_bytes = vgl_get_int(context, GL_MAX_UNIFORM_BLOCK_SIZE);
    context->uniform_buffer_alignment = vgl_get_int(context, GL_UNIFORM_BUFFER_OFFSET_ALIGNMENT);
    if (context->api == VGL_API_DESKTOP) {
        context->caps_compute = context->major > 4 || (context->major == 4 && context->minor >= 3);
        context->caps_storage_buffers = context->caps_compute;
        context->caps_storage_textures = context->caps_compute;
        context->caps_indirect_draw = context->major >= 4;
        context->caps_indirect_dispatch = context->caps_compute;
        context->caps_timestamp = context->major > 3 || (context->major == 3 && context->minor >= 3);
        context->caps_occlusion = context->major >= 3;
    } else {
        context->caps_compute = context->major > 3 || (context->major == 3 && context->minor >= 1);
        context->caps_storage_buffers = context->caps_compute;
        context->caps_storage_textures = context->caps_compute;
        context->caps_indirect_draw = context->caps_compute;
        context->caps_indirect_dispatch = context->caps_compute;
        context->caps_timestamp = vgl_has_extension(context, "GL_EXT_disjoint_timer_query") ||
                                  (context->major > 3 || (context->major == 3 && context->minor >= 1));
        context->caps_occlusion = 1;
    }
    if (context->max_texture_3d <= 0) context->max_texture_3d = context->max_texture_2d;
    if (context->max_array_layers <= 0) context->max_array_layers = 1;
    if (context->max_color_attachments <= 0) context->max_color_attachments = 1;
    if (context->max_vertex_attributes <= 0) context->max_vertex_attributes = 16;
    if (context->max_texture_units <= 0) context->max_texture_units = 16;
    if (context->max_uniform_buffer_bytes <= 0) context->max_uniform_buffer_bytes = 16384;
    if (context->uniform_buffer_alignment <= 0) context->uniform_buffer_alignment = 256;
    context->max_storage_buffer_bytes = vgl_get_int(context, GL_MAX_SHADER_STORAGE_BLOCK_SIZE);
    context->max_uniform_buffer_bindings = vgl_get_int(context, GL_MAX_UNIFORM_BUFFER_BINDINGS);
    context->max_storage_buffer_bindings = vgl_get_int(context, GL_MAX_SHADER_STORAGE_BUFFER_BINDINGS);
    context->storage_buffer_alignment = vgl_get_int(context, GL_SHADER_STORAGE_BUFFER_OFFSET_ALIGNMENT);
    if (context->max_storage_buffer_bytes <= 0) context->max_storage_buffer_bytes = 0;
    if (context->max_uniform_buffer_bindings <= 0) context->max_uniform_buffer_bindings = 0;
    if (context->max_storage_buffer_bindings <= 0) context->max_storage_buffer_bindings = 0;
    if (context->storage_buffer_alignment <= 0) context->storage_buffer_alignment = 256;
    context->has_khr_debug = vgl_has_extension(context, "GL_KHR_debug");
    context->has_debug_output = vgl_has_extension(context, "GL_ARB_debug_output");
    int32_t core_debug = context->major > 4 || (context->major == 4 && context->minor >= 3);
    if (context->gl.DebugMessageCallback && context->gl.DebugMessageControl &&
        (context->has_khr_debug || context->has_debug_output || core_debug)) {
        context->gl.DebugMessageCallback(vgl_debug_callback, context);
        context->gl.DebugMessageControl(GL_DONT_CARE, GL_DONT_CARE, GL_DONT_CARE, 0, NULL, GL_TRUE);
        context->gl.Enable(GL_DEBUG_OUTPUT);
        context->gl.Enable(GL_DEBUG_OUTPUT_SYNCHRONOUS);
        context->debug_installed = 1;
    }
}

static VglContext* vgl_context_alloc(int32_t api) {
    VglContext* context = (VglContext*)calloc(1, sizeof(VglContext));
    if (!context) return NULL;
    context->api = api ? api : VGL_API_DESKTOP;
    context->status = VGL_OK;
    if (!vgl_load(&context->gl)) {
        vgl_set_error(context, VGL_UNSUPPORTED, "OpenGL entry points are unavailable");
        free(context);
        return NULL;
    }
    const char* version = (const char*)context->gl.GetString(GL_VERSION);
    vgl_parse_version(context, version);
    if (api && api != context->api) {
        vgl_set_error(context, VGL_UNSUPPORTED, "requested GL API is not current");
        free(context);
        return NULL;
    }
    if (context->api == VGL_API_DESKTOP) {
        if (context->major < 3 || (context->major == 3 && context->minor < 3)) {
            vgl_set_error(context, VGL_UNSUPPORTED, "OpenGL 3.3 or newer is required");
            free(context);
            return NULL;
        }
    } else if (context->major < 3) {
        vgl_set_error(context, VGL_UNSUPPORTED, "GLES 3.0 or newer is required");
        free(context);
        return NULL;
    }
    GLint profile = 0;
    context->gl.GetIntegerv(GL_CONTEXT_PROFILE_MASK, &profile);
    context->core = (profile & GL_CONTEXT_CORE_PROFILE_BIT) != 0;
    vgl_query_caps(context);
    if (context->gl.GetError) {
        while (context->gl.GetError() != GL_NO_ERROR) { }
    }
    vgl_clear_error(context);
    return context;
}

static int32_t vgl_validate_buffer(const VglBuffer* buffer) {
    if (!buffer || !buffer->context || buffer->id == 0 || buffer->size == 0) return VGL_INVALID_ARGUMENT;
    return VGL_OK;
}

static int32_t vgl_validate_texture(const VglTexture* texture) {
    if (!texture || !texture->context || texture->id == 0) return VGL_INVALID_ARGUMENT;
    return VGL_OK;
}

static int32_t vgl_validate_view(const VglTextureView* view) {
    if (!view || !view->texture) return VGL_INVALID_ARGUMENT;
    if (view->base_mip < 0 || view->mip_count <= 0 ||
        view->base_mip + view->mip_count > view->texture->mip_levels) return VGL_INVALID_ARGUMENT;
    if (view->base_layer < 0 || view->layer_count <= 0 ||
        view->base_layer + view->layer_count > view->texture->array_layers) return VGL_INVALID_ARGUMENT;
    return VGL_OK;
}

static int32_t vgl_validate_shader(const VglShader* shader) {
    if (!shader || !shader->context) return VGL_INVALID_ARGUMENT;
    return shader->valid && shader->program ? VGL_OK : VGL_SHADER_INVALID;
}

typedef struct VglFormatInfo {
    GLint internal_format;
    GLenum format;
    GLenum type;
    int32_t bytes;
    int32_t is_depth;
    int32_t is_integer;
} VglFormatInfo;

static int vgl_format_info(int32_t format, VglFormatInfo* out) {
    if (!out) return VGL_INVALID_ARGUMENT;
    VglFormatInfo info;
    memset(&info, 0, sizeof(info));
    switch (format) {
        case VGL_FORMAT_R8_UNORM: info = (VglFormatInfo){GL_R8, GL_RED, GL_UNSIGNED_BYTE, 1, 0, 0}; break;
        case VGL_FORMAT_R8G8_UNORM: info = (VglFormatInfo){GL_RG8, GL_RG, GL_UNSIGNED_BYTE, 2, 0, 0}; break;
        case VGL_FORMAT_R8G8B8A8_UNORM: info = (VglFormatInfo){GL_RGBA8, GL_RGBA, GL_UNSIGNED_BYTE, 4, 0, 0}; break;
        case VGL_FORMAT_R8G8B8A8_UNORM_SRGB: info = (VglFormatInfo){GL_SRGB8_ALPHA8, GL_RGBA, GL_UNSIGNED_BYTE, 4, 0, 0}; break;
        case VGL_FORMAT_B8G8R8A8_UNORM: info = (VglFormatInfo){GL_RGBA8, GL_BGRA, GL_UNSIGNED_BYTE, 4, 0, 0}; break;
        case VGL_FORMAT_B8G8R8A8_UNORM_SRGB: info = (VglFormatInfo){GL_SRGB8_ALPHA8, GL_BGRA, GL_UNSIGNED_BYTE, 4, 0, 0}; break;
        case VGL_FORMAT_R16G16B16A16_UNORM: info = (VglFormatInfo){GL_RGBA16, GL_RGBA, GL_UNSIGNED_SHORT, 8, 0, 0}; break;
        case VGL_FORMAT_R16G16B16A16_SFLOAT: info = (VglFormatInfo){GL_RGBA16F, GL_RGBA, GL_HALF_FLOAT, 8, 0, 0}; break;
        case VGL_FORMAT_R32G32B32A32_SFLOAT: info = (VglFormatInfo){GL_RGBA32F, GL_RGBA, GL_FLOAT, 16, 0, 0}; break;
        case VGL_FORMAT_R8_SNORM: info = (VglFormatInfo){GL_R8_SNORM, GL_RED, GL_BYTE, 1, 0, 0}; break;
        case VGL_FORMAT_R8G8_SNORM: info = (VglFormatInfo){GL_RG8_SNORM, GL_RG, GL_BYTE, 2, 0, 0}; break;
        case VGL_FORMAT_R8G8B8A8_SNORM: info = (VglFormatInfo){GL_RGBA8_SNORM, GL_RGBA, GL_BYTE, 4, 0, 0}; break;
        case VGL_FORMAT_R16_SFLOAT: info = (VglFormatInfo){GL_R16F, GL_RED, GL_HALF_FLOAT, 2, 0, 0}; break;
        case VGL_FORMAT_R16G16_SFLOAT: info = (VglFormatInfo){GL_RG16F, GL_RG, GL_HALF_FLOAT, 4, 0, 0}; break;
        case VGL_FORMAT_R32_SFLOAT: info = (VglFormatInfo){GL_R32F, GL_RED, GL_FLOAT, 4, 0, 0}; break;
        case VGL_FORMAT_R32G32_SFLOAT: info = (VglFormatInfo){GL_RG32F, GL_RG, GL_FLOAT, 8, 0, 0}; break;
        case VGL_FORMAT_D16_UNORM: info = (VglFormatInfo){GL_DEPTH_COMPONENT16, GL_DEPTH_COMPONENT, GL_UNSIGNED_SHORT, 2, 1, 0}; break;
        case VGL_FORMAT_D24_UNORM_S8_UINT: info = (VglFormatInfo){GL_DEPTH24_STENCIL8, GL_DEPTH_STENCIL, GL_UNSIGNED_INT_24_8, 4, 1, 0}; break;
        case VGL_FORMAT_D32_SFLOAT: info = (VglFormatInfo){GL_DEPTH_COMPONENT32F, GL_DEPTH_COMPONENT, GL_FLOAT, 4, 1, 0}; break;
        case VGL_FORMAT_D32_SFLOAT_S8_UINT: info = (VglFormatInfo){GL_DEPTH32F_STENCIL8, GL_DEPTH_STENCIL, GL_FLOAT, 8, 1, 0}; break;
        case VGL_FORMAT_R8_UINT: info = (VglFormatInfo){GL_R8UI, GL_RED_INTEGER, GL_UNSIGNED_BYTE, 1, 0, 1}; break;
        case VGL_FORMAT_R32_UINT: info = (VglFormatInfo){GL_R32UI, GL_RED_INTEGER, GL_UNSIGNED_INT, 4, 0, 1}; break;
        case VGL_FORMAT_R32_SINT: info = (VglFormatInfo){GL_R32I, GL_RED_INTEGER, GL_INT, 4, 0, 1}; break;
        default: return VGL_UNSUPPORTED;
    }
    *out = info;
    return VGL_OK;
}

static GLenum vgl_filter(int32_t filter, int32_t mip) {
    if (filter == VGL_FILTER_NEAREST) {
        return mip == VGL_MIPMAP_NEAREST ? GL_NEAREST_MIPMAP_NEAREST :
               mip == VGL_MIPMAP_LINEAR ? GL_NEAREST_MIPMAP_LINEAR : GL_NEAREST;
    }
    return mip == VGL_MIPMAP_NEAREST ? GL_LINEAR_MIPMAP_NEAREST :
           mip == VGL_MIPMAP_LINEAR ? GL_LINEAR_MIPMAP_LINEAR : GL_LINEAR;
}

static GLenum vgl_address(int32_t address) {
    switch (address) {
        case VGL_ADDRESS_REPEAT: return GL_REPEAT;
        case VGL_ADDRESS_MIRRORED_REPEAT: return GL_MIRRORED_REPEAT;
        case VGL_ADDRESS_CLAMP_TO_BORDER: return GL_CLAMP_TO_BORDER;
        default: return GL_CLAMP_TO_EDGE;
    }
}

static GLenum vgl_compare(int32_t compare) {
    switch (compare) {
        case VGL_COMPARE_NEVER: return GL_NEVER;
        case VGL_COMPARE_LESS: return GL_LESS;
        case VGL_COMPARE_EQUAL: return GL_EQUAL;
        case VGL_COMPARE_LEQUAL: return GL_LEQUAL;
        case VGL_COMPARE_GREATER: return GL_GREATER;
        case VGL_COMPARE_NOTEQUAL: return GL_NOTEQUAL;
        case VGL_COMPARE_GEQUAL: return GL_GEQUAL;
        default: return GL_ALWAYS;
    }
}

static GLenum vgl_blend_factor(int32_t factor) {
    switch (factor) {
        case VGL_BLEND_ZERO: return GL_ZERO;
        case VGL_BLEND_ONE: return GL_ONE;
        case VGL_BLEND_SRC_COLOR: return GL_SRC_COLOR;
        case VGL_BLEND_ONE_MINUS_SRC_COLOR: return GL_ONE_MINUS_SRC_COLOR;
        case VGL_BLEND_DST_COLOR: return GL_DST_COLOR;
        case VGL_BLEND_ONE_MINUS_DST_COLOR: return GL_ONE_MINUS_DST_COLOR;
        case VGL_BLEND_DST_ALPHA: return GL_DST_ALPHA;
        case VGL_BLEND_ONE_MINUS_DST_ALPHA: return GL_ONE_MINUS_DST_ALPHA;
        case VGL_BLEND_ONE_MINUS_SRC_ALPHA: return GL_ONE_MINUS_SRC_ALPHA;
        default: return GL_SRC_ALPHA;
    }
}

static GLenum vgl_blend_op(int32_t op) {
    switch (op) {
        case VGL_BLEND_OP_MIN: return GL_MIN;
        case VGL_BLEND_OP_MAX: return GL_MAX;
        default: return GL_FUNC_ADD;
    }
}

static GLenum vgl_topology(int32_t topology) {
    switch (topology) {
        case VGL_TOPOLOGY_POINTS: return GL_POINTS;
        case VGL_TOPOLOGY_LINES: return GL_LINES;
        case VGL_TOPOLOGY_LINE_STRIP: return GL_LINE_STRIP;
        case VGL_TOPOLOGY_TRIANGLE_STRIP: return GL_TRIANGLE_STRIP;
        default: return GL_TRIANGLES;
    }
}

static int32_t vgl_attach_view(VglContext* context, GLuint framebuffer, GLenum attachment,
    const VglTextureView* view, int32_t forced_layer) {
    if (vgl_validate_view(view) != VGL_OK) return VGL_INVALID_ARGUMENT;
    VglTexture* texture = view->texture;
    int32_t layer = view->base_layer + (forced_layer >= 0 ? forced_layer : 0);
    context->gl.BindFramebuffer(GL_FRAMEBUFFER, framebuffer);
    switch (texture->target) {
        case GL_TEXTURE_2D_ARRAY:
            context->gl.FramebufferTextureLayer(GL_FRAMEBUFFER, attachment, texture->id,
                view->base_mip, layer);
            break;
        case GL_TEXTURE_3D:
            context->gl.FramebufferTextureLayer(GL_FRAMEBUFFER, attachment, texture->id,
                view->base_mip, layer);
            break;
        case GL_TEXTURE_2D_MULTISAMPLE:
            context->gl.FramebufferTexture2D(GL_FRAMEBUFFER, attachment,
                GL_TEXTURE_2D_MULTISAMPLE, texture->id, 0);
            break;
        default:
            context->gl.FramebufferTexture2D(GL_FRAMEBUFFER, attachment, GL_TEXTURE_2D,
                texture->id, view->base_mip);
            break;
    }
    return vgl_check(context, VGL_OK);
}

static uint32_t vgl_format_bytes(int32_t format) {
    VglFormatInfo info;
    return vgl_format_info(format, &info) == VGL_OK ? (uint32_t)info.bytes : 0;
}

/* ------------------------------------------------------------------------- */
/* Context                                                                   */
/* ------------------------------------------------------------------------- */

VGL_API int32_t VGL_CALL vglVersion(void) {
    return 1;
}

VGL_API const char* VGL_CALL vglStatusName(int32_t status) {
    switch (status) {
        case VGL_OK: return "ok";
        case VGL_INVALID_ARGUMENT: return "invalid_argument";
        case VGL_INVALID_STATE: return "invalid_state";
        case VGL_UNSUPPORTED: return "unsupported";
        case VGL_LIMIT_EXCEEDED: return "limit_exceeded";
        case VGL_OUT_OF_MEMORY: return "out_of_memory";
        case VGL_DEVICE_LOST: return "device_lost";
        case VGL_SHADER_INVALID: return "shader_invalid";
        case VGL_INTERNAL: return "internal";
        case VGL_NOT_READY: return "not_ready";
        case VGL_TIMEOUT: return "timeout";
        case VGL_SURFACE_OUT_OF_DATE: return "surface_out_of_date";
        default: return "unknown";
    }
}

VGL_API VglContext* VGL_CALL vglContextCreate(int32_t api, int32_t debug_output) {
#if defined(__APPLE__)
    if (api == VGL_API_GLES) return NULL;
    CGLPixelFormatAttribute attributes_core[] = {
        kCGLPFAOpenGLProfile, (CGLPixelFormatAttribute)kCGLOGLPVersion_GL4_Core,
        kCGLPFAColorSize, (CGLPixelFormatAttribute)24,
        kCGLPFAAlphaSize, (CGLPixelFormatAttribute)8,
        kCGLPFADepthSize, (CGLPixelFormatAttribute)24,
        kCGLPFADoubleBuffer,
        kCGLPFAAllowOfflineRenderers,
        (CGLPixelFormatAttribute)0
    };
    CGLPixelFormatAttribute attributes_fallback[] = {
        kCGLPFAOpenGLProfile, (CGLPixelFormatAttribute)kCGLOGLPVersion_GL4_Core,
        kCGLPFAColorSize, (CGLPixelFormatAttribute)24,
        kCGLPFAAlphaSize, (CGLPixelFormatAttribute)8,
        kCGLPFADepthSize, (CGLPixelFormatAttribute)24,
        (CGLPixelFormatAttribute)0
    };
    CGLPixelFormatObj pixel_format = NULL;
    GLint count = 0;
    CGLError error = CGLChoosePixelFormat(attributes_core, &pixel_format, &count);
    if (error != kCGLNoError || !pixel_format) {
        error = CGLChoosePixelFormat(attributes_fallback, &pixel_format, &count);
    }
    if (error != kCGLNoError || !pixel_format) return NULL;
    CGLContextObj cgl = NULL;
    error = CGLCreateContext(pixel_format, NULL, &cgl);
    if (error != kCGLNoError || !cgl) {
        CGLDestroyPixelFormat(pixel_format);
        return NULL;
    }
    CGLContextObj previous_cgl = CGLGetCurrentContext();
    if (CGLSetCurrentContext(cgl) != kCGLNoError) {
        CGLDestroyContext(cgl);
        CGLDestroyPixelFormat(pixel_format);
        return NULL;
    }
    VglContext* context = vgl_context_alloc(VGL_API_DESKTOP);
    if (!context) {
        CGLSetCurrentContext(NULL);
        CGLDestroyContext(cgl);
        CGLDestroyPixelFormat(pixel_format);
        return NULL;
    }
    context->cgl = cgl;
    context->previous_cgl = previous_cgl;
    context->pixel_format = pixel_format;
    context->owned = 1;
    if (debug_output) context->debug_installed = context->debug_installed || 0;
    return context;
#else
    (void)api;
    (void)debug_output;
    return NULL;
#endif
}

VGL_API VglContext* VGL_CALL vglContextAdopt(int32_t api) {
    VglContext* context = vgl_context_alloc(api);
    if (!context) return NULL;
    context->owned = 0;
    return context;
}

VGL_API void VGL_CALL vglContextDestroy(VglContext* context) {
    if (!context) return;
    if (context->scratch_read_fbo) context->gl.DeleteFramebuffers(1, &context->scratch_read_fbo);
    if (context->scratch_draw_fbo) context->gl.DeleteFramebuffers(1, &context->scratch_draw_fbo);
#if defined(__APPLE__)
    if (context->owned) {
        if (context->cgl) {
            CGLSetCurrentContext(NULL);
            CGLDestroyContext(context->cgl);
        }
        if (context->pixel_format) CGLDestroyPixelFormat(context->pixel_format);
        if (context->previous_cgl) CGLSetCurrentContext(context->previous_cgl);
    }
#endif
    free(context);
}

VGL_API int32_t VGL_CALL vglContextMakeCurrent(VglContext* context) {
    if (!context) return VGL_INVALID_ARGUMENT;
#if defined(__APPLE__)
    if (context->owned && context->cgl) {
        if (CGLSetCurrentContext(context->cgl) != kCGLNoError) {
            vgl_set_error(context, VGL_DEVICE_LOST, "CGLSetCurrentContext failed");
            return VGL_DEVICE_LOST;
        }
    }
#endif
    return VGL_OK;
}

VGL_API int32_t VGL_CALL vglContextCheck(VglContext* context) {
    if (!context) return VGL_INVALID_ARGUMENT;
    return vgl_check(context, VGL_OK);
}

VGL_API int32_t VGL_CALL vglContextInfo(VglContext* context, VglInfo* out_info) {
    if (!context || !out_info) return VGL_INVALID_ARGUMENT;
    memset(out_info, 0, sizeof(*out_info));
    out_info->api = context->api;
    out_info->major = context->major;
    out_info->minor = context->minor;
    out_info->core_profile = context->core;
    out_info->compute = context->caps_compute;
    out_info->storage_buffers = context->caps_storage_buffers;
    out_info->storage_textures = context->caps_storage_textures;
    out_info->indirect_draw = context->caps_indirect_draw;
    out_info->indirect_dispatch = context->caps_indirect_dispatch;
    out_info->texture3d = 1;
    out_info->texture_arrays = 1;
    out_info->cube_maps = 1;
    out_info->timestamp_queries = context->caps_timestamp;
    out_info->occlusion_queries = context->caps_occlusion;
    out_info->debug_markers = context->gl.PushDebugGroup && context->gl.PopDebugGroup;
    out_info->debug_output = context->debug_installed;
    out_info->persistent_mapping = context->gl.BufferStorage != NULL;
    out_info->max_texture_2d = context->max_texture_2d;
    out_info->max_texture_3d = context->max_texture_3d;
    out_info->max_array_layers = context->max_array_layers;
    out_info->max_samples = context->max_samples;
    out_info->max_color_attachments = context->max_color_attachments;
    out_info->max_vertex_attributes = context->max_vertex_attributes;
    out_info->max_uniform_buffer_bytes = context->max_uniform_buffer_bytes;
    out_info->max_storage_buffer_bytes = context->max_storage_buffer_bytes;
    out_info->max_uniform_buffer_bindings = context->max_uniform_buffer_bindings;
    out_info->max_storage_buffer_bindings = context->max_storage_buffer_bindings;
    out_info->max_texture_units = context->max_texture_units;
    out_info->uniform_buffer_alignment = context->uniform_buffer_alignment;
    out_info->storage_buffer_alignment = context->storage_buffer_alignment;
    out_info->max_frames_in_flight = 3;
    out_info->timestamp_bits = 64;
    return VGL_OK;
}

VGL_API const char* VGL_CALL vglContextString(VglContext* context, int32_t which) {
    if (!context || !context->gl.GetString) return "";
    GLenum name = GL_VERSION;
    switch (which) {
        case VGL_STRING_VENDOR: name = GL_VENDOR; break;
        case VGL_STRING_RENDERER: name = GL_RENDERER; break;
        case VGL_STRING_GLSL: name = GL_SHADING_LANGUAGE_VERSION; break;
        default: name = GL_VERSION; break;
    }
    const char* value = (const char*)context->gl.GetString(name);
    return value ? value : "";
}

VGL_API const char* VGL_CALL vglContextLastError(VglContext* context) {
    return context ? context->error : "";
}

VGL_API int32_t VGL_CALL vglContextLastStatus(VglContext* context) {
    return context ? context->status : VGL_INVALID_ARGUMENT;
}

VGL_API int32_t VGL_CALL vglContextWaitIdle(VglContext* context) {
    if (!context) return VGL_INVALID_ARGUMENT;
    if (context->gl.Finish) context->gl.Finish();
    return vgl_check(context, VGL_OK);
}

VGL_API int32_t VGL_CALL vglDebugMessageCount(VglContext* context) {
    return context ? context->debug_count : 0;
}

VGL_API int32_t VGL_CALL vglDebugMessage(VglContext* context, int32_t index,
    char* buffer, uint32_t capacity) {
    if (!context || !buffer || capacity == 0 || index < 0 || index >= context->debug_count) {
        return VGL_INVALID_ARGUMENT;
    }
    int32_t oldest = context->debug_count == VGL_MAX_DEBUG_MESSAGES ? context->debug_next : 0;
    int32_t at = (oldest + index) % VGL_MAX_DEBUG_MESSAGES;
    const char* text = context->debug[at].text;
    uint32_t length = (uint32_t)strlen(text);
    if (length >= capacity) length = capacity - 1;
    memcpy(buffer, text, length);
    buffer[length] = '\0';
    return VGL_OK;
}

/* ------------------------------------------------------------------------- */
/* Buffers                                                                   */
/* ------------------------------------------------------------------------- */

VGL_API VglBuffer* VGL_CALL vglBufferCreate(VglContext* context, uint64_t size, uint32_t usage) {
    if (!context || size == 0 || size > (uint64_t)PTRDIFF_MAX) return NULL;
    VglBuffer* buffer = (VglBuffer*)calloc(1, sizeof(VglBuffer));
    if (!buffer) {
        vgl_set_error(context, VGL_OUT_OF_MEMORY, "buffer allocation failed");
        return NULL;
    }
    buffer->context = context;
    buffer->size = size;
    buffer->usage = usage;
    context->gl.GenBuffers(1, &buffer->id);
    context->gl.BindBuffer(GL_ARRAY_BUFFER, buffer->id);
    GLenum hint = (usage & VGL_BUFFER_MAP_WRITE) ? GL_DYNAMIC_DRAW :
                  (usage & VGL_BUFFER_MAP_READ) ? GL_STREAM_DRAW : GL_STATIC_DRAW;
    context->gl.BufferData(GL_ARRAY_BUFFER, (GLsizeiptr)size, NULL, hint);
    context->gl.BindBuffer(GL_ARRAY_BUFFER, 0);
    if (vgl_check(context, VGL_OK) != VGL_OK) {
        context->gl.DeleteBuffers(1, &buffer->id);
        free(buffer);
        return NULL;
    }
    return buffer;
}

VGL_API void VGL_CALL vglBufferDestroy(VglBuffer* buffer) {
    if (!buffer) return;
    if (buffer->context && buffer->id) buffer->context->gl.DeleteBuffers(1, &buffer->id);
    free(buffer);
}

VGL_API int32_t VGL_CALL vglBufferWrite(VglBuffer* buffer, uint64_t offset,
    const void* data, uint64_t size) {
    if (vgl_validate_buffer(buffer) != VGL_OK || (!data && size != 0)) return VGL_INVALID_ARGUMENT;
    if (offset > buffer->size || size > buffer->size - offset) return VGL_INVALID_ARGUMENT;
    if (size == 0) return VGL_OK;
    VglContext* context = buffer->context;
    context->gl.BindBuffer(GL_ARRAY_BUFFER, buffer->id);
    context->gl.BufferSubData(GL_ARRAY_BUFFER, (GLintptr)offset, (GLsizeiptr)size, data);
    context->gl.BindBuffer(GL_ARRAY_BUFFER, 0);
    return vgl_check(context, VGL_OK);
}

VGL_API int32_t VGL_CALL vglBufferRead(VglBuffer* buffer, uint64_t offset,
    void* data, uint64_t size) {
    if (vgl_validate_buffer(buffer) != VGL_OK || (!data && size != 0)) return VGL_INVALID_ARGUMENT;
    if (offset > buffer->size || size > buffer->size - offset) return VGL_INVALID_ARGUMENT;
    if (size == 0) return VGL_OK;
    VglContext* context = buffer->context;
    context->gl.BindBuffer(GL_ARRAY_BUFFER, buffer->id);
    int32_t status = VGL_OK;
    if (context->gl.MapBufferRange) {
        void* mapped = context->gl.MapBufferRange(GL_ARRAY_BUFFER, (GLintptr)offset,
            (GLsizeiptr)size, GL_MAP_READ_BIT);
        if (!mapped) {
            status = VGL_INTERNAL;
        } else {
            memcpy(data, mapped, (size_t)size);
            context->gl.UnmapBuffer(GL_ARRAY_BUFFER);
        }
    } else if (context->gl.GetBufferSubData) {
        context->gl.GetBufferSubData(GL_ARRAY_BUFFER, (GLintptr)offset, (GLsizeiptr)size, data);
    } else {
        status = VGL_UNSUPPORTED;
    }
    context->gl.BindBuffer(GL_ARRAY_BUFFER, 0);
    if (status == VGL_OK) status = vgl_check(context, VGL_OK);
    if (status != VGL_OK) vgl_set_error(context, status, "buffer read failed");
    return status;
}

VGL_API uint64_t VGL_CALL vglBufferSize(const VglBuffer* buffer) {
    return buffer ? buffer->size : 0;
}

VGL_API uint32_t VGL_CALL vglBufferHandle(const VglBuffer* buffer) {
    return buffer ? buffer->id : 0;
}

/* ------------------------------------------------------------------------- */
/* Textures                                                                  */
/* ------------------------------------------------------------------------- */

VGL_API VglTexture* VGL_CALL vglTextureCreate(VglContext* context, int32_t format,
    int32_t width, int32_t height, int32_t depth, int32_t mip_levels,
    int32_t array_layers, int32_t sample_count, uint32_t usage) {
    if (!context || width <= 0 || height <= 0 || depth <= 0) return NULL;
    if (mip_levels <= 0) mip_levels = 1;
    if (array_layers <= 0) array_layers = 1;
    if (sample_count <= 0) sample_count = 1;
    if (width > context->max_texture_2d || height > context->max_texture_2d) return NULL;
    if (depth > context->max_texture_3d) return NULL;
    if (array_layers > context->max_array_layers) return NULL;
    if (sample_count > context->max_samples) return NULL;
    if ((usage & VGL_TEXTURE_STORAGE) && !context->caps_storage_textures) return NULL;
    VglFormatInfo info;
    if (vgl_format_info(format, &info) != VGL_OK) return NULL;
    if ((info.is_depth || info.is_integer) && (usage & VGL_TEXTURE_SAMPLED) == 0 &&
        (usage & VGL_TEXTURE_COLOR_ATTACHMENT) == 0 && (usage & VGL_TEXTURE_DEPTH_ATTACHMENT) == 0) {
        /* still allowed: copy-only resources */
    }
    VglTexture* texture = (VglTexture*)calloc(1, sizeof(VglTexture));
    if (!texture) {
        vgl_set_error(context, VGL_OUT_OF_MEMORY, "texture allocation failed");
        return NULL;
    }
    texture->context = context;
    texture->format = format;
    texture->width = width;
    texture->height = height;
    texture->depth = depth;
    texture->mip_levels = mip_levels;
    texture->array_layers = array_layers;
    texture->sample_count = sample_count;
    texture->usage = usage;
    if (sample_count > 1) {
        texture->target = array_layers > 1 ? GL_TEXTURE_2D_MULTISAMPLE_ARRAY : GL_TEXTURE_2D_MULTISAMPLE;
    } else if (array_layers > 1) {
        texture->target = GL_TEXTURE_2D_ARRAY;
    } else if (depth > 1) {
        texture->target = GL_TEXTURE_3D;
    } else {
        texture->target = GL_TEXTURE_2D;
    }
    context->gl.GenTextures(1, &texture->id);
    context->gl.BindTexture(texture->target, texture->id);
    context->gl.TexParameteri(texture->target, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    context->gl.TexParameteri(texture->target, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    context->gl.TexParameteri(texture->target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    context->gl.TexParameteri(texture->target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    context->gl.TexParameteri(texture->target, GL_TEXTURE_WRAP_R, GL_CLAMP_TO_EDGE);
    context->gl.TexParameteri(texture->target, GL_TEXTURE_BASE_LEVEL, 0);
    context->gl.TexParameteri(texture->target, GL_TEXTURE_MAX_LEVEL, mip_levels - 1);
    if (sample_count > 1) {
        if (!context->gl.TexImage2DMultisample && sample_count > 1) {
            context->gl.DeleteTextures(1, &texture->id);
            free(texture);
            return NULL;
        }
        if (texture->target == GL_TEXTURE_2D_MULTISAMPLE_ARRAY) {
            if (!context->gl.TexImage3DMultisample) {
                context->gl.DeleteTextures(1, &texture->id);
                free(texture);
                return NULL;
            }
            context->gl.TexImage3DMultisample(texture->target, sample_count,
                info.internal_format, width, height, array_layers, GL_TRUE);
        } else {
            context->gl.TexImage2DMultisample(texture->target, sample_count,
                info.internal_format, width, height, GL_TRUE);
        }
    } else {
        for (int32_t level = 0; level < mip_levels; level += 1) {
            int32_t level_width = width >> level;
            int32_t level_height = height >> level;
            int32_t level_depth = depth >> level;
            if (level_width < 1) level_width = 1;
            if (level_height < 1) level_height = 1;
            if (level_depth < 1) level_depth = 1;
            if (texture->target == GL_TEXTURE_2D_ARRAY) {
                context->gl.TexImage3D(texture->target, level, info.internal_format,
                    level_width, level_height, array_layers, 0, info.format, info.type, NULL);
            } else if (texture->target == GL_TEXTURE_3D) {
                context->gl.TexImage3D(texture->target, level, info.internal_format,
                    level_width, level_height, level_depth, 0, info.format, info.type, NULL);
            } else {
                context->gl.TexImage2D(texture->target, level, info.internal_format,
                    level_width, level_height, 0, info.format, info.type, NULL);
            }
        }
    }
    context->gl.BindTexture(texture->target, 0);
    if (vgl_check(context, VGL_OK) != VGL_OK) {
        context->gl.DeleteTextures(1, &texture->id);
        free(texture);
        return NULL;
    }
    return texture;
}

VGL_API void VGL_CALL vglTextureDestroy(VglTexture* texture) {
    if (!texture) return;
    if (texture->context && texture->id) texture->context->gl.DeleteTextures(1, &texture->id);
    free(texture);
}

static int32_t vgl_texture_extent(const VglTexture* texture, int32_t mip,
    int32_t* out_width, int32_t* out_height, int32_t* out_depth) {
    if (!texture || mip < 0 || mip >= texture->mip_levels) return VGL_INVALID_ARGUMENT;
    int32_t width = texture->width >> mip;
    int32_t height = texture->height >> mip;
    int32_t depth = texture->depth >> mip;
    if (width < 1) width = 1;
    if (height < 1) height = 1;
    if (depth < 1) depth = 1;
    if (out_width) *out_width = width;
    if (out_height) *out_height = height;
    if (out_depth) *out_depth = depth;
    return VGL_OK;
}

VGL_API int32_t VGL_CALL vglTextureUpload(VglTexture* texture, int32_t mip_level,
    int32_t layer, int32_t x, int32_t y, int32_t z, int32_t width, int32_t height,
    int32_t depth, uint32_t row_pixels, uint32_t image_rows, const void* data, uint64_t size) {
    if (vgl_validate_texture(texture) != VGL_OK) return VGL_INVALID_ARGUMENT;
    if (texture->sample_count > 1) return VGL_UNSUPPORTED;
    int32_t level_width, level_height, level_depth;
    int32_t status = vgl_texture_extent(texture, mip_level, &level_width, &level_height, &level_depth);
    if (status != VGL_OK) return status;
    if (width <= 0 || height <= 0 || depth <= 0 || x < 0 || y < 0 || z < 0) return VGL_INVALID_ARGUMENT;
    if (x + width > level_width || y + height > level_height || z + depth > level_depth) return VGL_INVALID_ARGUMENT;
    if (texture->target == GL_TEXTURE_2D_ARRAY && layer < 0) return VGL_INVALID_ARGUMENT;
    if (texture->target == GL_TEXTURE_2D_ARRAY && layer + depth > texture->array_layers) return VGL_INVALID_ARGUMENT;
    if (texture->target == GL_TEXTURE_2D && layer != 0) return VGL_INVALID_ARGUMENT;
    uint32_t bpp = vgl_format_bytes(texture->format);
    if (bpp == 0) return VGL_UNSUPPORTED;
    if (row_pixels == 0) row_pixels = (uint32_t)width;
    if (image_rows == 0) image_rows = (uint32_t)height;
    uint64_t required = (uint64_t)(depth - 1) * image_rows * row_pixels * bpp +
                        (uint64_t)(height - 1) * row_pixels * bpp + (uint64_t)width * bpp;
    if (data && size < required) return VGL_INVALID_ARGUMENT;
    VglContext* context = texture->context;
    context->gl.BindTexture(texture->target, texture->id);
    context->gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
    context->gl.PixelStorei(GL_UNPACK_ROW_LENGTH, (GLint)row_pixels);
    context->gl.PixelStorei(GL_UNPACK_IMAGE_HEIGHT, (GLint)image_rows);
    VglFormatInfo info;
    vgl_format_info(texture->format, &info);
    if (texture->target == GL_TEXTURE_2D_ARRAY) {
        context->gl.TexSubImage3D(texture->target, mip_level, x, y, layer,
            width, height, depth, info.format, info.type, data);
    } else if (texture->target == GL_TEXTURE_3D) {
        context->gl.TexSubImage3D(texture->target, mip_level, x, y, z,
            width, height, depth, info.format, info.type, data);
    } else {
        context->gl.TexSubImage2D(texture->target, mip_level, x, y,
            width, height, info.format, info.type, data);
    }
    context->gl.PixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    context->gl.PixelStorei(GL_UNPACK_IMAGE_HEIGHT, 0);
    context->gl.BindTexture(texture->target, 0);
    return vgl_check(context, VGL_OK);
}

static int32_t vgl_read_texture_fbo(VglTexture* texture, int32_t mip_level, int32_t layer,
    int32_t x, int32_t y, int32_t z, int32_t width, int32_t height, int32_t depth,
    uint32_t row_pixels, uint32_t image_rows, void* data, uint64_t size, int32_t allow_null) {
    VglContext* context = texture->context;
    if (!context->gl.ReadPixels || !context->gl.GenFramebuffers) return VGL_UNSUPPORTED;
    VglFormatInfo info;
    if (vgl_format_info(texture->format, &info) != VGL_OK) return VGL_UNSUPPORTED;
    if (info.is_depth) return VGL_UNSUPPORTED;
    if (info.is_integer) return VGL_UNSUPPORTED;
    if (texture->sample_count > 1) return VGL_UNSUPPORTED;
    uint32_t bpp = (uint32_t)info.bytes;
    if (row_pixels == 0) row_pixels = (uint32_t)width;
    if (image_rows == 0) image_rows = (uint32_t)height;
    uint64_t required = (uint64_t)(depth - 1) * image_rows * row_pixels * bpp +
                        (uint64_t)(height - 1) * row_pixels * bpp + (uint64_t)width * bpp;
    if ((!data && !allow_null) || size < required) return VGL_INVALID_ARGUMENT;
    GLint previous = 0;
    context->gl.GetIntegerv(GL_READ_FRAMEBUFFER_BINDING, &previous);
    if (!context->scratch_read_fbo) context->gl.GenFramebuffers(1, &context->scratch_read_fbo);
    context->gl.BindFramebuffer(GL_READ_FRAMEBUFFER, context->scratch_read_fbo);
    context->gl.ReadBuffer(GL_COLOR_ATTACHMENT0);
    context->gl.PixelStorei(GL_PACK_ALIGNMENT, 1);
    context->gl.PixelStorei(GL_PACK_ROW_LENGTH, (GLint)row_pixels);
    context->gl.PixelStorei(GL_PACK_IMAGE_HEIGHT, (GLint)image_rows);
    for (int32_t slice = 0; slice < depth; slice += 1) {
        uint8_t* destination = (uint8_t*)data + (uint64_t)slice * image_rows * row_pixels * bpp;
        int32_t at_layer = texture->target == GL_TEXTURE_3D ? z + slice : layer + slice;
        VglTextureView view = {texture, mip_level, 1, at_layer, 1};
        int32_t attach = vgl_attach_view(context, context->scratch_read_fbo,
            GL_COLOR_ATTACHMENT0, &view, 0);
        if (attach != VGL_OK) {
            context->gl.BindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)previous);
            return attach;
        }
        if (context->gl.CheckFramebufferStatus(GL_FRAMEBUFFER) != GL_FRAMEBUFFER_COMPLETE) {
            context->gl.BindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)previous);
            return VGL_INVALID_STATE;
        }
        context->gl.ReadPixels(x, y, width, height, info.format, info.type, destination);
    }
    context->gl.PixelStorei(GL_PACK_ROW_LENGTH, 0);
    context->gl.PixelStorei(GL_PACK_IMAGE_HEIGHT, 0);
    context->gl.BindFramebuffer(GL_READ_FRAMEBUFFER, (GLuint)previous);
    return vgl_check(context, VGL_OK);
}

VGL_API int32_t VGL_CALL vglTextureRead(VglTexture* texture, int32_t mip_level,
    int32_t layer, int32_t x, int32_t y, int32_t z, int32_t width, int32_t height,
    int32_t depth, uint32_t row_pixels, uint32_t image_rows, void* data, uint64_t size) {
    if (vgl_validate_texture(texture) != VGL_OK) return VGL_INVALID_ARGUMENT;
    int32_t level_width, level_height, level_depth;
    int32_t status = vgl_texture_extent(texture, mip_level, &level_width, &level_height, &level_depth);
    if (status != VGL_OK) return status;
    if (width <= 0 || height <= 0 || depth <= 0 || x < 0 || y < 0 || z < 0) return VGL_INVALID_ARGUMENT;
    if (x + width > level_width || y + height > level_height || z + depth > level_depth) return VGL_INVALID_ARGUMENT;
    if (texture->target == GL_TEXTURE_2D && layer != 0) return VGL_INVALID_ARGUMENT;
    if (row_pixels == 0) row_pixels = (uint32_t)width;
    if (image_rows == 0) image_rows = (uint32_t)height;
    return vgl_read_texture_fbo(texture, mip_level, layer, x, y, z, width, height,
        depth, row_pixels, image_rows, data, size, 0);
}

VGL_API int32_t VGL_CALL vglTextureSize(const VglTexture* texture, int32_t* width,
    int32_t* height, int32_t* depth, int32_t* mip_levels, int32_t* array_layers) {
    if (!texture) return VGL_INVALID_ARGUMENT;
    if (width) *width = texture->width;
    if (height) *height = texture->height;
    if (depth) *depth = texture->depth;
    if (mip_levels) *mip_levels = texture->mip_levels;
    if (array_layers) *array_layers = texture->array_layers;
    return VGL_OK;
}

VGL_API uint32_t VGL_CALL vglTextureHandle(const VglTexture* texture) {
    return texture ? texture->id : 0;
}

VGL_API VglTextureView* VGL_CALL vglTextureViewCreate(VglTexture* texture,
    int32_t base_mip, int32_t mip_count, int32_t base_layer, int32_t layer_count) {
    if (vgl_validate_texture(texture) != VGL_OK) return NULL;
    if (mip_count <= 0) mip_count = 1;
    if (layer_count <= 0) layer_count = 1;
    VglTextureView* view = (VglTextureView*)calloc(1, sizeof(VglTextureView));
    if (!view) return NULL;
    view->texture = texture;
    view->base_mip = base_mip;
    view->mip_count = mip_count;
    view->base_layer = base_layer;
    view->layer_count = layer_count;
    if (vgl_validate_view(view) != VGL_OK) {
        free(view);
        return NULL;
    }
    return view;
}

VGL_API void VGL_CALL vglTextureViewDestroy(VglTextureView* view) {
    free(view);
}

VGL_API VglTexture* VGL_CALL vglTextureViewTexture(const VglTextureView* view) {
    return view ? view->texture : NULL;
}

/* ------------------------------------------------------------------------- */
/* Samplers                                                                  */
/* ------------------------------------------------------------------------- */

VGL_API VglSampler* VGL_CALL vglSamplerCreate(VglContext* context,
    int32_t min_filter, int32_t mag_filter, int32_t mip_filter,
    int32_t address_u, int32_t address_v, int32_t address_w,
    int32_t compare, int32_t max_anisotropy, float lod_min, float lod_max) {
    if (!context || !context->gl.GenSamplers) return NULL;
    VglSampler* sampler = (VglSampler*)calloc(1, sizeof(VglSampler));
    if (!sampler) return NULL;
    sampler->context = context;
    context->gl.GenSamplers(1, &sampler->id);
    context->gl.SamplerParameteri(sampler->id, GL_TEXTURE_MIN_FILTER,
        (GLint)vgl_filter(min_filter, mip_filter));
    context->gl.SamplerParameteri(sampler->id, GL_TEXTURE_MAG_FILTER,
        (GLint)vgl_filter(mag_filter, 0));
    context->gl.SamplerParameteri(sampler->id, GL_TEXTURE_WRAP_S, (GLint)vgl_address(address_u));
    context->gl.SamplerParameteri(sampler->id, GL_TEXTURE_WRAP_T, (GLint)vgl_address(address_v));
    context->gl.SamplerParameteri(sampler->id, GL_TEXTURE_WRAP_R, (GLint)vgl_address(address_w));
    context->gl.SamplerParameterf(sampler->id, GL_TEXTURE_MIN_LOD, lod_min);
    context->gl.SamplerParameterf(sampler->id, GL_TEXTURE_MAX_LOD, lod_max);
    if (compare > 0) {
        context->gl.SamplerParameteri(sampler->id, GL_TEXTURE_COMPARE_MODE, 0x884E);
        context->gl.SamplerParameteri(sampler->id, GL_TEXTURE_COMPARE_FUNC, (GLint)vgl_compare(compare));
    }
    if (max_anisotropy > 1 && vgl_has_extension(context, "GL_EXT_texture_filter_anisotropic")) {
        context->gl.SamplerParameterf(sampler->id, GL_TEXTURE_MAX_ANISOTROPY, (float)max_anisotropy);
    }
    if (vgl_check(context, VGL_OK) != VGL_OK) {
        context->gl.DeleteSamplers(1, &sampler->id);
        free(sampler);
        return NULL;
    }
    return sampler;
}

VGL_API void VGL_CALL vglSamplerDestroy(VglSampler* sampler) {
    if (!sampler) return;
    if (sampler->context && sampler->id) sampler->context->gl.DeleteSamplers(1, &sampler->id);
    free(sampler);
}

/* ------------------------------------------------------------------------- */
/* Shaders and pipelines                                                     */
/* ------------------------------------------------------------------------- */

static int32_t vgl_compile_stage(VglContext* context, GLenum stage, const char* source,
    GLuint* out_shader, char* log, size_t log_size, const char* label) {
    GLuint shader = context->gl.CreateShader(stage);
    if (!shader) {
        snprintf(log, log_size, "%s: glCreateShader failed", label);
        return VGL_SHADER_INVALID;
    }
    const GLchar* text = source;
    context->gl.ShaderSource(shader, 1, &text, NULL);
    context->gl.CompileShader(shader);
    GLint compiled = 0;
    context->gl.GetShaderiv(shader, GL_COMPILE_STATUS, &compiled);
    if (!compiled) {
        GLint length = 0;
        context->gl.GetShaderiv(shader, GL_INFO_LOG_LENGTH, &length);
        if (length < 0) length = 0;
        if ((size_t)length + 1 > log_size) length = (GLint)log_size - 1;
        if (length > 0) context->gl.GetShaderInfoLog(shader, length, NULL, log);
        else snprintf(log, log_size, "%s: shader compilation failed", label);
        context->gl.DeleteShader(shader);
        return VGL_SHADER_INVALID;
    }
    *out_shader = shader;
    return VGL_OK;
}

VGL_API VglShader* VGL_CALL vglShaderCreate(VglContext* context,
    const char* vertex_source, const char* fragment_source, const char* compute_source) {
    if (!context) return NULL;
    VglShader* shader = (VglShader*)calloc(1, sizeof(VglShader));
    if (!shader) return NULL;
    shader->context = context;
    shader->log = (char*)calloc(1, 4096);
    if (!shader->log) {
        free(shader);
        return NULL;
    }
    int32_t has_vertex = vertex_source && vertex_source[0] != '\0';
    int32_t has_fragment = fragment_source && fragment_source[0] != '\0';
    int32_t has_compute = compute_source && compute_source[0] != '\0';
    if (has_vertex != has_fragment || (!has_vertex && !has_compute)) {
        snprintf(shader->log, 4096, "provide vertex+fragment or compute source");
        vgl_set_error(context, VGL_SHADER_INVALID, "%s", shader->log);
        return shader;
    }
    GLuint vertex = 0, fragment = 0, compute = 0;
    int32_t status = VGL_OK;
    if (has_vertex) {
        status = vgl_compile_stage(context, GL_VERTEX_SHADER, vertex_source,
            &vertex, shader->log, 4096, "vertex");
        if (status != VGL_OK) {
            vgl_set_error(context, VGL_SHADER_INVALID, "%s", shader->log);
            return shader;
        }
        status = vgl_compile_stage(context, GL_FRAGMENT_SHADER, fragment_source,
            &fragment, shader->log, 4096, "fragment");
        if (status != VGL_OK) {
            context->gl.DeleteShader(vertex);
            vgl_set_error(context, VGL_SHADER_INVALID, "%s", shader->log);
            return shader;
        }
    }
    if (has_compute) {
        if (!context->caps_compute) {
            if (vertex) context->gl.DeleteShader(vertex);
            if (fragment) context->gl.DeleteShader(fragment);
            snprintf(shader->log, 4096, "compute shaders are not supported by this GL profile");
            vgl_set_error(context, VGL_UNSUPPORTED, "%s", shader->log);
            return shader;
        }
        status = vgl_compile_stage(context, GL_COMPUTE_SHADER, compute_source,
            &compute, shader->log, 4096, "compute");
        if (status != VGL_OK) {
            if (vertex) context->gl.DeleteShader(vertex);
            if (fragment) context->gl.DeleteShader(fragment);
            vgl_set_error(context, VGL_SHADER_INVALID, "%s", shader->log);
            return shader;
        }
    }
    GLuint program = context->gl.CreateProgram();
    if (vertex) context->gl.AttachShader(program, vertex);
    if (fragment) context->gl.AttachShader(program, fragment);
    if (compute) context->gl.AttachShader(program, compute);
    context->gl.LinkProgram(program);
    GLint linked = 0;
    context->gl.GetProgramiv(program, GL_LINK_STATUS, &linked);
    if (!linked) {
        GLint length = 0;
        context->gl.GetProgramiv(program, GL_INFO_LOG_LENGTH, &length);
        if (length < 0) length = 0;
        if ((size_t)length + 1 > 4096) length = 4095;
        if (length > 0) context->gl.GetProgramInfoLog(program, length, NULL, shader->log);
        else snprintf(shader->log, 4096, "program link failed");
        context->gl.DeleteProgram(program);
        if (vertex) context->gl.DeleteShader(vertex);
        if (fragment) context->gl.DeleteShader(fragment);
        if (compute) context->gl.DeleteShader(compute);
        vgl_set_error(context, VGL_SHADER_INVALID, "%s", shader->log);
        return shader;
    }
    if (vertex) context->gl.DeleteShader(vertex);
    if (fragment) context->gl.DeleteShader(fragment);
    if (compute) context->gl.DeleteShader(compute);
    shader->program = program;
    shader->valid = 1;
    shader->log[0] = '\0';
    if (vgl_check(context, VGL_OK) != VGL_OK) {
        shader->valid = 0;
        return shader;
    }
    return shader;
}

VGL_API void VGL_CALL vglShaderDestroy(VglShader* shader) {
    if (!shader) return;
    if (shader->context && shader->program) shader->context->gl.DeleteProgram(shader->program);
    free(shader->log);
    free(shader);
}

VGL_API const char* VGL_CALL vglShaderLog(const VglShader* shader) {
    return shader && shader->log ? shader->log : "";
}

VGL_API uint32_t VGL_CALL vglShaderProgram(const VglShader* shader) {
    return shader ? shader->program : 0;
}

VGL_API VglPipeline* VGL_CALL vglPipelineCreate(VglContext* context,
    VglShader* shader, const VglPipelineDesc* desc) {
    if (!context || !desc) return NULL;
    if (vgl_validate_shader(shader) != VGL_OK) {
        vgl_set_error(context, VGL_SHADER_INVALID, "pipeline requires a linked shader");
        return NULL;
    }
    if (desc->sample_count > context->max_samples) return NULL;
    VglPipeline* pipeline = (VglPipeline*)calloc(1, sizeof(VglPipeline));
    if (!pipeline) return NULL;
    pipeline->context = context;
    pipeline->shader = shader;
    pipeline->desc = *desc;
    if (pipeline->desc.topology == 0) pipeline->desc.topology = VGL_TOPOLOGY_TRIANGLES;
    if (pipeline->desc.cull == 0) pipeline->desc.cull = VGL_CULL_NONE;
    if (pipeline->desc.front_face == 0) pipeline->desc.front_face = VGL_FRONT_CCW;
    if (pipeline->desc.depth_compare == 0) pipeline->desc.depth_compare = VGL_COMPARE_LESS;
    if (pipeline->desc.color_mask == 0) pipeline->desc.color_mask = 0xF;
    context->gl.GenVertexArrays(1, &pipeline->vao);
    context->gl.BindVertexArray(pipeline->vao);
    context->gl.UseProgram(shader->program);
    if (vgl_check(context, VGL_OK) != VGL_OK) {
        context->gl.DeleteVertexArrays(1, &pipeline->vao);
        free(pipeline);
        return NULL;
    }
    return pipeline;
}

VGL_API void VGL_CALL vglPipelineDestroy(VglPipeline* pipeline) {
    if (!pipeline) return;
    if (pipeline->context && pipeline->vao) {
        pipeline->context->gl.DeleteVertexArrays(1, &pipeline->vao);
    }
    free(pipeline);
}

VGL_API int32_t VGL_CALL vglPipelineAttribute(VglPipeline* pipeline,
    int32_t location, int32_t buffer_slot, int32_t format,
    int32_t offset, int32_t stride, int32_t divisor) {
    if (!pipeline || location < 0 || location >= VGL_MAX_ATTRIBUTES ||
        buffer_slot < 0 || buffer_slot >= VGL_MAX_VERTEX_SLOTS || offset < 0 ||
        stride < 0 || divisor < 0) return VGL_INVALID_ARGUMENT;
    if (format < VGL_VERTEX_F32 || format > VGL_VERTEX_U16X2) return VGL_INVALID_ARGUMENT;
    if (pipeline->attribute_count >= VGL_MAX_ATTRIBUTES) return VGL_LIMIT_EXCEEDED;
    pipeline->attributes[pipeline->attribute_count++] = (VglAttribute){
        location, buffer_slot, format, offset, stride, divisor};
    return VGL_OK;
}

VGL_API int32_t VGL_CALL vglPipelineSampler(VglPipeline* pipeline,
    int32_t unit, const char* uniform_name) {
    if (!pipeline || unit < 0 || unit >= VGL_MAX_SAMPLERS || !uniform_name) return VGL_INVALID_ARGUMENT;
    GLint location = pipeline->context->gl.GetUniformLocation(pipeline->shader->program, uniform_name);
    if (location < 0) return VGL_INVALID_ARGUMENT;
    if (pipeline->sampler_count >= VGL_MAX_SAMPLERS) return VGL_LIMIT_EXCEEDED;
    pipeline->samplers[pipeline->sampler_count++] = (VglSamplerBinding){unit, location};
    return VGL_OK;
}

VGL_API int32_t VGL_CALL vglPipelineUniformBlock(VglPipeline* pipeline,
    int32_t binding, const char* block_name) {
    if (!pipeline || binding < 0 || binding >= VGL_MAX_BINDINGS || !block_name) return VGL_INVALID_ARGUMENT;
    GLuint index = pipeline->context->gl.GetUniformBlockIndex(pipeline->shader->program, block_name);
    if (index == 0xFFFFFFFFu) return VGL_INVALID_ARGUMENT;
    pipeline->context->gl.UseProgram(pipeline->shader->program);
    pipeline->context->gl.UniformBlockBinding(pipeline->shader->program, index, (GLuint)binding);
    if (pipeline->block_count >= VGL_MAX_UNIFORM_BLOCKS) return VGL_LIMIT_EXCEEDED;
    pipeline->blocks[pipeline->block_count++] = (VglBlockBinding){binding, (int32_t)index};
    return vgl_check(pipeline->context, VGL_OK);
}

VGL_API int32_t VGL_CALL vglPipelineStorageBlock(VglPipeline* pipeline,
    int32_t binding, const char* block_name) {
    if (!pipeline || binding < 0 || binding >= VGL_MAX_BINDINGS || !block_name) return VGL_INVALID_ARGUMENT;
    if (!pipeline->context->gl.ShaderStorageBlockBinding ||
        !pipeline->context->gl.GetProgramResourceIndex) return VGL_UNSUPPORTED;
    GLuint index = pipeline->context->gl.GetProgramResourceIndex(
        pipeline->shader->program, GL_SHADER_STORAGE_BLOCK, block_name);
    if (index == 0xFFFFFFFFu) return VGL_INVALID_ARGUMENT;
    pipeline->context->gl.UseProgram(pipeline->shader->program);
    pipeline->context->gl.ShaderStorageBlockBinding(pipeline->shader->program, index, (GLuint)binding);
    return vgl_check(pipeline->context, VGL_OK);
}

/* ------------------------------------------------------------------------- */
/* Render passes and surfaces                                                */
/* ------------------------------------------------------------------------- */

VGL_API VglRenderPass* VGL_CALL vglRenderPassCreate(VglContext* context,
    int32_t width, int32_t height) {
    if (!context || width <= 0 || height <= 0) return NULL;
    VglRenderPass* pass = (VglRenderPass*)calloc(1, sizeof(VglRenderPass));
    if (!pass) return NULL;
    pass->context = context;
    pass->width = width;
    pass->height = height;
    context->gl.GenFramebuffers(1, &pass->framebuffer);
    return pass;
}

VGL_API int32_t VGL_CALL vglRenderPassColor(VglRenderPass* pass, int32_t slot,
    VglTextureView* view) {
    if (!pass || pass->external || pass->finalized) return VGL_INVALID_STATE;
    if (slot < 0 || slot >= VGL_MAX_COLOR_ATTACHMENTS) return VGL_INVALID_ARGUMENT;
    if (vgl_validate_view(view) != VGL_OK) return VGL_INVALID_ARGUMENT;
    pass->colors[slot] = view;
    if (slot + 1 > pass->color_count) pass->color_count = slot + 1;
    return vgl_attach_view(pass->context, pass->framebuffer,
        (GLenum)(GL_COLOR_ATTACHMENT0 + slot), view, -1);
}

VGL_API int32_t VGL_CALL vglRenderPassDepth(VglRenderPass* pass, VglTextureView* view) {
    if (!pass || pass->external || pass->finalized) return VGL_INVALID_STATE;
    if (vgl_validate_view(view) != VGL_OK) return VGL_INVALID_ARGUMENT;
    pass->depth = view;
    GLenum attachment = view->texture->format == VGL_FORMAT_D24_UNORM_S8_UINT ||
                        view->texture->format == VGL_FORMAT_D32_SFLOAT_S8_UINT ?
                        GL_DEPTH_STENCIL_ATTACHMENT : GL_DEPTH_ATTACHMENT;
    return vgl_attach_view(pass->context, pass->framebuffer, attachment, view, -1);
}

VGL_API int32_t VGL_CALL vglRenderPassFinalize(VglRenderPass* pass) {
    if (!pass || pass->external || pass->finalized) return VGL_INVALID_STATE;
    if (pass->color_count == 0 && !pass->depth) return VGL_INVALID_ARGUMENT;
    VglContext* context = pass->context;
    context->gl.BindFramebuffer(GL_FRAMEBUFFER, pass->framebuffer);
    GLenum buffers[VGL_MAX_COLOR_ATTACHMENTS];
    for (int32_t i = 0; i < pass->color_count; i += 1) {
        buffers[i] = (GLenum)(GL_COLOR_ATTACHMENT0 + i);
    }
    if (pass->color_count > 0) context->gl.DrawBuffers(pass->color_count, buffers);
    else {
        GLenum none = GL_NONE;
        context->gl.DrawBuffers(1, &none);
    }
    GLenum status = context->gl.CheckFramebufferStatus(GL_FRAMEBUFFER);
    context->gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    if (status != GL_FRAMEBUFFER_COMPLETE) {
        vgl_set_error(context, VGL_INVALID_STATE, "framebuffer incomplete: 0x%04x", (unsigned)status);
        return VGL_INVALID_STATE;
    }
    pass->finalized = 1;
    return vgl_check(context, VGL_OK);
}

VGL_API void VGL_CALL vglRenderPassDestroy(VglRenderPass* pass) {
    if (!pass) return;
    if (pass->context && pass->framebuffer) {
        pass->context->gl.DeleteFramebuffers(1, &pass->framebuffer);
    }
    free(pass);
}

VGL_API int32_t VGL_CALL vglRenderPassSize(const VglRenderPass* pass,
    int32_t* width, int32_t* height) {
    if (!pass) return VGL_INVALID_ARGUMENT;
    if (width) *width = pass->width;
    if (height) *height = pass->height;
    return VGL_OK;
}

VGL_API uint32_t VGL_CALL vglRenderPassFramebuffer(const VglRenderPass* pass) {
    return pass ? pass->framebuffer : 0;
}

static int32_t vgl_surface_build(VglSurface* surface) {
    VglContext* context = surface->context;
    surface->colors = (VglTexture**)calloc((size_t)surface->image_count, sizeof(VglTexture*));
    surface->passes = (VglRenderPass**)calloc((size_t)surface->image_count, sizeof(VglRenderPass*));
    surface->fences = (void**)calloc((size_t)surface->image_count, sizeof(void*));
    if (!surface->colors || !surface->passes || !surface->fences) return VGL_OUT_OF_MEMORY;
    if (surface->depth_format != VGL_FORMAT_UNKNOWN) {
        surface->depth = vglTextureCreate(context, surface->depth_format, surface->width,
            surface->height, 1, 1, 1, 1, VGL_TEXTURE_DEPTH_ATTACHMENT);
        if (!surface->depth) return VGL_INVALID_ARGUMENT;
    }
    for (int32_t i = 0; i < surface->image_count; i += 1) {
        VglTexture* color = vglTextureCreate(context, surface->format, surface->width,
            surface->height, 1, 1, 1, 1,
            VGL_TEXTURE_COLOR_ATTACHMENT | VGL_TEXTURE_SAMPLED | VGL_TEXTURE_COPY_SOURCE);
        if (!color) return VGL_INVALID_ARGUMENT;
        surface->colors[i] = color;
        VglRenderPass* pass = vglRenderPassCreate(context, surface->width, surface->height);
        if (!pass) return VGL_OUT_OF_MEMORY;
        surface->passes[i] = pass;
        VglTextureView* color_view = vglTextureViewCreate(color, 0, 1, 0, 1);
        if (!color_view) return VGL_OUT_OF_MEMORY;
        pass->colors[0] = color_view;
        pass->color_count = 1;
        int32_t status = vglRenderPassColor(pass, 0, color_view);
        if (status != VGL_OK) return status;
        if (surface->depth) {
            VglTextureView* depth_view = vglTextureViewCreate(surface->depth, 0, 1, 0, 1);
            if (!depth_view) return VGL_OUT_OF_MEMORY;
            pass->depth = depth_view;
            status = vglRenderPassDepth(pass, depth_view);
            if (status != VGL_OK) return status;
        }
        status = vglRenderPassFinalize(pass);
        if (status != VGL_OK) return status;
    }
    return VGL_OK;
}

static void vgl_surface_teardown(VglSurface* surface) {
    if (!surface) return;
    if (surface->passes) {
        for (int32_t i = 0; i < surface->image_count; i += 1) {
            if (surface->passes[i]) {
                VglRenderPass* pass = surface->passes[i];
                if (pass->colors[0]) vglTextureViewDestroy(pass->colors[0]);
                if (pass->depth) vglTextureViewDestroy(pass->depth);
                vglRenderPassDestroy(pass);
            }
        }
    }
    if (surface->colors) {
        for (int32_t i = 0; i < surface->image_count; i += 1) {
            if (surface->colors[i]) vglTextureDestroy(surface->colors[i]);
        }
    }
    if (surface->depth) {
        vglTextureDestroy(surface->depth);
        surface->depth = NULL;
    }
    if (surface->fences) {
        for (int32_t i = 0; i < surface->image_count; i += 1) {
            if (surface->fences[i] && surface->context && surface->context->gl.DeleteSync) {
                surface->context->gl.DeleteSync(surface->fences[i]);
            }
        }
    }
    free(surface->colors);
    free(surface->passes);
    free(surface->fences);
    surface->colors = NULL;
    surface->passes = NULL;
    surface->fences = NULL;
}

VGL_API VglSurface* VGL_CALL vglSurfaceCreate(VglContext* context,
    int32_t width, int32_t height, int32_t format, int32_t image_count,
    int32_t depth_format, int32_t default_framebuffer) {
    if (!context || width <= 0 || height <= 0) return NULL;
    if (image_count < 2) image_count = 2;
    if (image_count > 3) image_count = 3;
    VglSurface* surface = (VglSurface*)calloc(1, sizeof(VglSurface));
    if (!surface) return NULL;
    surface->context = context;
    surface->width = width;
    surface->height = height;
    surface->format = format;
    surface->depth_format = depth_format;
    surface->image_count = default_framebuffer ? 1 : image_count;
    surface->default_framebuffer = default_framebuffer ? 1 : 0;
    surface->current = -1;
    if (default_framebuffer) {
        surface->default_pass = (VglRenderPass*)calloc(1, sizeof(VglRenderPass));
        if (!surface->default_pass) {
            free(surface);
            return NULL;
        }
        surface->default_pass->context = context;
        surface->default_pass->framebuffer = 0;
        surface->default_pass->width = width;
        surface->default_pass->height = height;
        surface->default_pass->external = 1;
        surface->default_pass->finalized = 1;
        return surface;
    }
    int32_t status = vgl_surface_build(surface);
    if (status != VGL_OK) {
        vgl_surface_teardown(surface);
        free(surface);
        vgl_set_error(context, status, "surface creation failed");
        return NULL;
    }
    return surface;
}

VGL_API int32_t VGL_CALL vglSurfaceResize(VglSurface* surface, int32_t width, int32_t height) {
    if (!surface || width <= 0 || height <= 0) return VGL_INVALID_ARGUMENT;
    if (surface->in_frame) return VGL_INVALID_STATE;
    if (surface->default_framebuffer) {
        surface->width = width;
        surface->height = height;
        surface->default_pass->width = width;
        surface->default_pass->height = height;
        return VGL_OK;
    }
    vgl_surface_teardown(surface);
    surface->width = width;
    surface->height = height;
    surface->current = -1;
    int32_t status = vgl_surface_build(surface);
    if (status != VGL_OK) vgl_set_error(surface->context, status, "surface resize failed");
    return status;
}

VGL_API int32_t VGL_CALL vglSurfaceBeginFrame(VglSurface* surface, uint64_t timeout_ns,
    uint32_t* out_image_index, VglRenderPass** out_pass) {
    if (!surface || surface->in_frame) return VGL_INVALID_STATE;
    if (out_image_index) *out_image_index = 0;
    if (out_pass) *out_pass = NULL;
    if (!surface->default_framebuffer) {
        surface->current = (surface->current + 1) % surface->image_count;
        void* fence = surface->fences[surface->current];
        if (fence && surface->context->gl.ClientWaitSync) {
            GLenum wait = surface->context->gl.ClientWaitSync(fence, 0, timeout_ns);
            if (wait == GL_TIMEOUT_EXPIRED) return VGL_TIMEOUT;
            if (wait == GL_WAIT_FAILED) return VGL_DEVICE_LOST;
            surface->context->gl.DeleteSync(fence);
            surface->fences[surface->current] = NULL;
        }
    } else {
        surface->current = 0;
    }
    VglRenderPass* pass = vglSurfaceRenderPass(surface, (uint32_t)surface->current);
    if (!pass) return VGL_INVALID_STATE;
    surface->in_frame = 1;
    surface->context->gl.BindFramebuffer(GL_FRAMEBUFFER, pass->framebuffer);
    surface->context->gl.Viewport(0, 0, surface->width, surface->height);
    if (out_image_index) *out_image_index = (uint32_t)surface->current;
    if (out_pass) *out_pass = pass;
    return vgl_check(surface->context, VGL_OK);
}

VGL_API int32_t VGL_CALL vglSurfaceEndFrame(VglSurface* surface) {
    if (!surface || !surface->in_frame) return VGL_INVALID_STATE;
    VglContext* context = surface->context;
    context->gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    if (context->gl.Flush) context->gl.Flush();
    if (!surface->default_framebuffer && context->gl.FenceSync) {
        surface->fences[surface->current] = context->gl.FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    }
    surface->in_frame = 0;
    return vgl_check(context, VGL_OK);
}

VGL_API VglTexture* VGL_CALL vglSurfaceColorTexture(VglSurface* surface, uint32_t image_index) {
    if (!surface || surface->default_framebuffer || image_index >= (uint32_t)surface->image_count) return NULL;
    return surface->colors[image_index];
}

VGL_API VglRenderPass* VGL_CALL vglSurfaceRenderPass(VglSurface* surface, uint32_t image_index) {
    if (!surface) return NULL;
    if (surface->default_framebuffer) return surface->default_pass;
    if (image_index >= (uint32_t)surface->image_count) return NULL;
    return surface->passes[image_index];
}

VGL_API int32_t VGL_CALL vglSurfaceSize(const VglSurface* surface,
    int32_t* width, int32_t* height) {
    if (!surface) return VGL_INVALID_ARGUMENT;
    if (width) *width = surface->width;
    if (height) *height = surface->height;
    return VGL_OK;
}

VGL_API void VGL_CALL vglSurfaceDestroy(VglSurface* surface) {
    if (!surface) return;
    if (surface->in_frame) vglSurfaceEndFrame(surface);
    vgl_surface_teardown(surface);
    if (surface->default_pass) free(surface->default_pass);
    free(surface);
}

/* ------------------------------------------------------------------------- */
/* Command recording                                                         */
/* ------------------------------------------------------------------------- */

VGL_API VglCommandBuffer* VGL_CALL vglCommandBufferCreate(VglContext* context,
    uint32_t capacity) {
    if (!context || capacity == 0) return NULL;
    if (capacity > 1048576u) return NULL;
    VglCommandBuffer* commands = (VglCommandBuffer*)calloc(1, sizeof(VglCommandBuffer));
    if (!commands) return NULL;
    commands->context = context;
    commands->capacity = capacity;
    commands->commands = (VglCommand*)calloc(capacity, sizeof(VglCommand));
    if (!commands->commands) {
        free(commands);
        return NULL;
    }
    return commands;
}

VGL_API void VGL_CALL vglCommandBufferDestroy(VglCommandBuffer* commands) {
    if (!commands) return;
    for (uint32_t i = 0; i < commands->count; i += 1) {
        if (commands->commands[i].kind == VGL_CMD_DEBUG_LABEL) {
            free(commands->commands[i].as.label.text);
        }
    }
    free(commands->commands);
    free(commands);
}

VGL_API int32_t VGL_CALL vglCommandBufferReset(VglCommandBuffer* commands) {
    if (!commands || commands->recording) return VGL_INVALID_STATE;
    for (uint32_t i = 0; i < commands->count; i += 1) {
        if (commands->commands[i].kind == VGL_CMD_DEBUG_LABEL) {
            free(commands->commands[i].as.label.text);
        }
    }
    commands->count = 0;
    commands->ended = 0;
    return VGL_OK;
}

VGL_API int32_t VGL_CALL vglCommandBufferBegin(VglCommandBuffer* commands) {
    if (!commands || commands->recording) return VGL_INVALID_STATE;
    int32_t status = vglCommandBufferReset(commands);
    if (status != VGL_OK) return status;
    commands->recording = 1;
    return VGL_OK;
}

VGL_API int32_t VGL_CALL vglCommandBufferEnd(VglCommandBuffer* commands) {
    if (!commands || !commands->recording) return VGL_INVALID_STATE;
    commands->recording = 0;
    commands->ended = 1;
    return VGL_OK;
}

VGL_API uint32_t VGL_CALL vglCommandBufferCount(const VglCommandBuffer* commands) {
    return commands ? commands->count : 0;
}

static VglCommand* vgl_push_command(VglCommandBuffer* commands, uint32_t kind) {
    if (!commands || !commands->recording || commands->count >= commands->capacity) return NULL;
    VglCommand* command = &commands->commands[commands->count++];
    memset(command, 0, sizeof(*command));
    command->kind = kind;
    return command;
}

VGL_API int32_t VGL_CALL vglCmdBeginRenderPass(VglCommandBuffer* commands,
    VglRenderPass* pass, uint32_t clear_mask, float red, float green, float blue,
    float alpha, float depth, uint32_t stencil) {
    if (!pass || !pass->finalized) return VGL_INVALID_ARGUMENT;
    VglCommand* command = vgl_push_command(commands, VGL_CMD_BEGIN_PASS);
    if (!command) return commands && commands->count >= commands->capacity ? VGL_LIMIT_EXCEEDED : VGL_INVALID_STATE;
    command->as.begin_pass.pass = pass;
    command->as.begin_pass.clear_mask = clear_mask;
    command->as.begin_pass.color[0] = red;
    command->as.begin_pass.color[1] = green;
    command->as.begin_pass.color[2] = blue;
    command->as.begin_pass.color[3] = alpha;
    command->as.begin_pass.depth = depth;
    command->as.begin_pass.stencil = stencil;
    return VGL_OK;
}

VGL_API int32_t VGL_CALL vglCmdEndRenderPass(VglCommandBuffer* commands) {
    if (!vgl_push_command(commands, VGL_CMD_END_PASS)) return VGL_LIMIT_EXCEEDED;
    return VGL_OK;
}

VGL_API int32_t VGL_CALL vglCmdBindPipeline(VglCommandBuffer* commands, VglPipeline* pipeline) {
    if (!pipeline || !pipeline->shader || !pipeline->shader->valid) return VGL_INVALID_ARGUMENT;
    VglCommand* command = vgl_push_command(commands, VGL_CMD_BIND_PIPELINE);
    if (!command) return VGL_LIMIT_EXCEEDED;
    command->as.bind_pipeline.pipeline = pipeline;
    return VGL_OK;
}

VGL_API int32_t VGL_CALL vglCmdSetViewport(VglCommandBuffer* commands,
    int32_t x, int32_t y, int32_t width, int32_t height) {
    if (width <= 0 || height <= 0) return VGL_INVALID_ARGUMENT;
    VglCommand* command = vgl_push_command(commands, VGL_CMD_VIEWPORT);
    if (!command) return VGL_LIMIT_EXCEEDED;
    command->as.rect = (VglRectCommand){x, y, width, height};
    return VGL_OK;
}

VGL_API int32_t VGL_CALL vglCmdSetScissor(VglCommandBuffer* commands,
    int32_t x, int32_t y, int32_t width, int32_t height) {
    if (width < 0 || height < 0) return VGL_INVALID_ARGUMENT;
    VglCommand* command = vgl_push_command(commands, VGL_CMD_SCISSOR);
    if (!command) return VGL_LIMIT_EXCEEDED;
    command->as.rect = (VglRectCommand){x, y, width, height};
    return VGL_OK;
}

VGL_API int32_t VGL_CALL vglCmdBindVertexBuffer(VglCommandBuffer* commands,
    int32_t slot, VglBuffer* buffer, uint64_t offset) {
    if (!buffer || slot < 0 || slot >= VGL_MAX_VERTEX_SLOTS) return VGL_INVALID_ARGUMENT;
    if (offset > buffer->size) return VGL_INVALID_ARGUMENT;
    VglCommand* command = vgl_push_command(commands, VGL_CMD_VERTEX_BUFFER);
    if (!command) return VGL_LIMIT_EXCEEDED;
    command->as.vertex = (VglVertexCommand){slot, buffer, offset};
    return VGL_OK;
}

VGL_API int32_t VGL_CALL vglCmdBindIndexBuffer(VglCommandBuffer* commands,
    VglBuffer* buffer, uint64_t offset, int32_t index_type) {
    if (!buffer || (index_type != VGL_INDEX_U16 && index_type != VGL_INDEX_U32)) return VGL_INVALID_ARGUMENT;
    if (offset > buffer->size) return VGL_INVALID_ARGUMENT;
    VglCommand* command = vgl_push_command(commands, VGL_CMD_INDEX_BUFFER);
    if (!command) return VGL_LIMIT_EXCEEDED;
    command->as.index = (VglIndexCommand){buffer, offset, index_type};
    return VGL_OK;
}

VGL_API int32_t VGL_CALL vglCmdSetUniform(VglCommandBuffer* commands,
    int32_t binding, VglBuffer* buffer, uint64_t offset, uint64_t size) {
    if (!buffer || binding < 0 || binding >= VGL_MAX_BINDINGS || size == 0) return VGL_INVALID_ARGUMENT;
    if (offset > buffer->size || size > buffer->size - offset) return VGL_INVALID_ARGUMENT;
    VglCommand* command = vgl_push_command(commands, VGL_CMD_UNIFORM);
    if (!command) return VGL_LIMIT_EXCEEDED;
    command->as.uniform = (VglUniformCommand){binding, buffer, offset, size};
    return VGL_OK;
}

VGL_API int32_t VGL_CALL vglCmdSetStorage(VglCommandBuffer* commands,
    int32_t binding, VglBuffer* buffer, uint64_t offset, uint64_t size, int32_t access) {
    if (!buffer || binding < 0 || binding >= VGL_MAX_BINDINGS || size == 0 ||
        access < VGL_ACCESS_READ || access > VGL_ACCESS_READ_WRITE) return VGL_INVALID_ARGUMENT;
    if (offset > buffer->size || size > buffer->size - offset) return VGL_INVALID_ARGUMENT;
    VglCommand* command = vgl_push_command(commands, VGL_CMD_STORAGE);
    if (!command) return VGL_LIMIT_EXCEEDED;
    command->as.storage = (VglStorageCommand){binding, buffer, offset, size, access};
    return VGL_OK;
}

VGL_API int32_t VGL_CALL vglCmdSetTexture(VglCommandBuffer* commands,
    int32_t unit, VglTextureView* view, VglSampler* sampler) {
    if (unit < 0 || unit >= VGL_MAX_UNITS) return VGL_INVALID_ARGUMENT;
    if (vgl_validate_view(view) != VGL_OK) return VGL_INVALID_ARGUMENT;
    VglCommand* command = vgl_push_command(commands, VGL_CMD_TEXTURE);
    if (!command) return VGL_LIMIT_EXCEEDED;
    command->as.texture = (VglTextureCommand){unit, view, sampler};
    return VGL_OK;
}

VGL_API int32_t VGL_CALL vglCmdSetStorageTexture(VglCommandBuffer* commands,
    int32_t unit, VglTextureView* view, int32_t access) {
    if (unit < 0 || unit >= VGL_MAX_UNITS) return VGL_INVALID_ARGUMENT;
    if (vgl_validate_view(view) != VGL_OK) return VGL_INVALID_ARGUMENT;
    if (access < VGL_ACCESS_READ || access > VGL_ACCESS_READ_WRITE) return VGL_INVALID_ARGUMENT;
    VglCommand* command = vgl_push_command(commands, VGL_CMD_STORAGE_TEXTURE);
    if (!command) return VGL_LIMIT_EXCEEDED;
    command->as.storage_texture = (VglStorageTextureCommand){unit, view, access};
    return VGL_OK;
}

VGL_API int32_t VGL_CALL vglCmdDraw(VglCommandBuffer* commands, uint32_t vertex_count,
    uint32_t instance_count, uint32_t first_vertex, uint32_t first_instance) {
    if (vertex_count == 0) return VGL_INVALID_ARGUMENT;
    VglCommand* command = vgl_push_command(commands, VGL_CMD_DRAW);
    if (!command) return VGL_LIMIT_EXCEEDED;
    command->as.draw = (VglDrawCommand){vertex_count, instance_count ? instance_count : 1, first_vertex, first_instance};
    return VGL_OK;
}

VGL_API int32_t VGL_CALL vglCmdDrawIndexed(VglCommandBuffer* commands,
    uint32_t index_count, uint32_t instance_count, uint32_t first_index,
    int32_t base_vertex, uint32_t first_instance) {
    if (index_count == 0) return VGL_INVALID_ARGUMENT;
    VglCommand* command = vgl_push_command(commands, VGL_CMD_DRAW_INDEXED);
    if (!command) return VGL_LIMIT_EXCEEDED;
    command->as.draw_indexed = (VglDrawIndexedCommand){
        index_count, instance_count ? instance_count : 1, first_index, base_vertex, first_instance};
    return VGL_OK;
}

VGL_API int32_t VGL_CALL vglCmdDrawIndirect(VglCommandBuffer* commands,
    VglBuffer* arguments, uint64_t offset, uint32_t draw_count, uint32_t stride) {
    if (!arguments || offset >= arguments->size) return VGL_INVALID_ARGUMENT;
    VglCommand* command = vgl_push_command(commands, VGL_CMD_DRAW_INDIRECT);
    if (!command) return VGL_LIMIT_EXCEEDED;
    command->as.indirect = (VglIndirectCommand){
        arguments, offset, draw_count ? draw_count : 1, stride, 0};
    return VGL_OK;
}

VGL_API int32_t VGL_CALL vglCmdDrawIndexedIndirect(VglCommandBuffer* commands,
    VglBuffer* arguments, uint64_t offset, uint32_t draw_count, uint32_t stride) {
    if (!arguments || offset >= arguments->size) return VGL_INVALID_ARGUMENT;
    VglCommand* command = vgl_push_command(commands, VGL_CMD_DRAW_INDEXED_INDIRECT);
    if (!command) return VGL_LIMIT_EXCEEDED;
    command->as.indirect = (VglIndirectCommand){
        arguments, offset, draw_count ? draw_count : 1, stride ? stride : 20, 1};
    return VGL_OK;
}

VGL_API int32_t VGL_CALL vglCmdDispatch(VglCommandBuffer* commands,
    uint32_t x, uint32_t y, uint32_t z) {
    if (x == 0 || y == 0 || z == 0) return VGL_INVALID_ARGUMENT;
    if (!commands || !commands->context->caps_compute) return VGL_UNSUPPORTED;
    VglCommand* command = vgl_push_command(commands, VGL_CMD_DISPATCH);
    if (!command) return VGL_LIMIT_EXCEEDED;
    command->as.dispatch = (VglDispatchCommand){x, y, z};
    return VGL_OK;
}

VGL_API int32_t VGL_CALL vglCmdDispatchIndirect(VglCommandBuffer* commands,
    VglBuffer* arguments, uint64_t offset) {
    if (!arguments || offset >= arguments->size) return VGL_INVALID_ARGUMENT;
    if (!commands || !commands->context->caps_indirect_dispatch) return VGL_UNSUPPORTED;
    VglCommand* command = vgl_push_command(commands, VGL_CMD_DISPATCH_INDIRECT);
    if (!command) return VGL_LIMIT_EXCEEDED;
    command->as.dispatch_indirect = (VglDispatchIndirectCommand){arguments, offset};
    return VGL_OK;
}

VGL_API int32_t VGL_CALL vglCmdCopyBuffer(VglCommandBuffer* commands,
    VglBuffer* source, uint64_t source_offset, VglBuffer* destination,
    uint64_t destination_offset, uint64_t size) {
    if (!source || !destination || size == 0) return VGL_INVALID_ARGUMENT;
    if (source_offset > source->size || size > source->size - source_offset) return VGL_INVALID_ARGUMENT;
    if (destination_offset > destination->size || size > destination->size - destination_offset) return VGL_INVALID_ARGUMENT;
    VglCommand* command = vgl_push_command(commands, VGL_CMD_COPY_BUFFER);
    if (!command) return VGL_LIMIT_EXCEEDED;
    command->as.copy_buffer = (VglCopyBufferCommand){
        source, source_offset, destination, destination_offset, size};
    return VGL_OK;
}

VGL_API int32_t VGL_CALL vglCmdCopyBufferToTexture(VglCommandBuffer* commands,
    VglBuffer* source, uint64_t source_offset, uint32_t row_pixels, uint32_t image_rows,
    VglTexture* destination, int32_t mip_level, int32_t layer,
    int32_t x, int32_t y, int32_t z, int32_t width, int32_t height, int32_t depth) {
    if (!source || !destination || width <= 0 || height <= 0 || depth <= 0) return VGL_INVALID_ARGUMENT;
    if (source_offset >= source->size) return VGL_INVALID_ARGUMENT;
    VglCommand* command = vgl_push_command(commands, VGL_CMD_COPY_BUFFER_TO_TEXTURE);
    if (!command) return VGL_LIMIT_EXCEEDED;
    command->as.copy_buffer_texture = (VglCopyBufferTextureCommand){source, source_offset, row_pixels, image_rows, destination, mip_level, layer, x, y, z, width, height, depth};
    return VGL_OK;
}

VGL_API int32_t VGL_CALL vglCmdCopyTextureToBuffer(VglCommandBuffer* commands,
    VglTexture* source, int32_t mip_level, int32_t layer,
    int32_t x, int32_t y, int32_t z, int32_t width, int32_t height, int32_t depth,
    VglBuffer* destination, uint64_t destination_offset, uint32_t row_pixels,
    uint32_t image_rows) {
    if (!source || !destination || width <= 0 || height <= 0 || depth <= 0) return VGL_INVALID_ARGUMENT;
    if (destination_offset >= destination->size) return VGL_INVALID_ARGUMENT;
    VglCommand* command = vgl_push_command(commands, VGL_CMD_COPY_TEXTURE_TO_BUFFER);
    if (!command) return VGL_LIMIT_EXCEEDED;
    command->as.copy_texture_buffer = (VglCopyTextureBufferCommand){source, mip_level, layer, x, y, z, width, height, depth, destination, destination_offset, row_pixels, image_rows};
    return VGL_OK;
}

VGL_API int32_t VGL_CALL vglCmdCopyTexture(VglCommandBuffer* commands,
    VglTexture* source, int32_t source_mip, int32_t source_layer,
    int32_t source_x, int32_t source_y, int32_t source_z, int32_t width,
    int32_t height, int32_t depth, VglTexture* destination, int32_t destination_mip,
    int32_t destination_layer, int32_t destination_x, int32_t destination_y,
    int32_t destination_z) {
    if (!source || !destination || width <= 0 || height <= 0 || depth <= 0) return VGL_INVALID_ARGUMENT;
    VglCommand* command = vgl_push_command(commands, VGL_CMD_COPY_TEXTURE);
    if (!command) return VGL_LIMIT_EXCEEDED;
    command->as.copy_texture = (VglCopyTextureCommand){source, source_mip, source_layer, source_x, source_y, source_z, width, height, depth,
       destination, destination_mip, destination_layer, destination_x, destination_y, destination_z};
    return VGL_OK;
}

VGL_API int32_t VGL_CALL vglCmdBlitTexture(VglCommandBuffer* commands,
    VglTexture* source, int32_t source_mip, int32_t source_layer,
    int32_t source_x, int32_t source_y, int32_t source_width, int32_t source_height,
    VglTexture* destination, int32_t destination_mip, int32_t destination_layer,
    int32_t destination_x, int32_t destination_y, int32_t destination_width,
    int32_t destination_height, int32_t filter) {
    if (!source || !destination || source_width <= 0 || source_height <= 0 ||
        destination_width <= 0 || destination_height <= 0) return VGL_INVALID_ARGUMENT;
    VglCommand* command = vgl_push_command(commands, VGL_CMD_BLIT_TEXTURE);
    if (!command) return VGL_LIMIT_EXCEEDED;
    command->as.blit = (VglBlitCommand){source, source_mip, source_layer, source_x, source_y, source_width, source_height,
       destination, destination_mip, destination_layer, destination_x, destination_y, destination_width, destination_height, filter};
    return VGL_OK;
}

VGL_API int32_t VGL_CALL vglCmdBarrier(VglCommandBuffer* commands, uint32_t bits) {
    VglCommand* command = vgl_push_command(commands, VGL_CMD_BARRIER);
    if (!command) return VGL_LIMIT_EXCEEDED;
    command->as.barrier.bits = bits;
    return VGL_OK;
}

VGL_API int32_t VGL_CALL vglCmdDebugLabel(VglCommandBuffer* commands, const char* label) {
    if (!label) return VGL_INVALID_ARGUMENT;
    VglCommand* command = vgl_push_command(commands, VGL_CMD_DEBUG_LABEL);
    if (!command) return VGL_LIMIT_EXCEEDED;
    size_t length = strlen(label);
    if (length > 256) length = 256;
    char* copy = (char*)malloc(length + 1);
    if (!copy) return VGL_OUT_OF_MEMORY;
    memcpy(copy, label, length);
    copy[length] = '\0';
    command->as.label.text = copy;
    return VGL_OK;
}

VGL_API int32_t VGL_CALL vglCmdWriteTimestamp(VglCommandBuffer* commands,
    VglQuerySet* queries, uint32_t index) {
    if (!queries || queries->kind != VGL_QUERY_TIMESTAMP || index >= queries->count) return VGL_INVALID_ARGUMENT;
    if (!commands || !commands->context->caps_timestamp) return VGL_UNSUPPORTED;
    VglCommand* command = vgl_push_command(commands, VGL_CMD_WRITE_TIMESTAMP);
    if (!command) return VGL_LIMIT_EXCEEDED;
    command->as.query = (VglQueryCommand){queries, index};
    return VGL_OK;
}

VGL_API int32_t VGL_CALL vglCmdBeginQuery(VglCommandBuffer* commands,
    VglQuerySet* queries, uint32_t index) {
    if (!queries || queries->kind != VGL_QUERY_OCCLUSION || index >= queries->count) return VGL_INVALID_ARGUMENT;
    VglCommand* command = vgl_push_command(commands, VGL_CMD_BEGIN_QUERY);
    if (!command) return VGL_LIMIT_EXCEEDED;
    command->as.query = (VglQueryCommand){queries, index};
    return VGL_OK;
}

VGL_API int32_t VGL_CALL vglCmdEndQuery(VglCommandBuffer* commands,
    VglQuerySet* queries, uint32_t index) {
    if (!queries || queries->kind != VGL_QUERY_OCCLUSION || index >= queries->count) return VGL_INVALID_ARGUMENT;
    VglCommand* command = vgl_push_command(commands, VGL_CMD_END_QUERY);
    if (!command) return VGL_LIMIT_EXCEEDED;
    command->as.query = (VglQueryCommand){queries, index};
    return VGL_OK;
}

/* ------------------------------------------------------------------------- */
/* Replay                                                                    */
/* ------------------------------------------------------------------------- */

typedef struct VglReplayState {
    VglPipeline* pipeline;
    VglRenderPass* pass;
    int32_t in_pass;
    VglVertexBinding vertex[VGL_MAX_VERTEX_SLOTS];
    VglBuffer* index_buffer;
    uint64_t index_offset;
    int32_t index_type;
    VglUniformBinding uniforms[VGL_MAX_BINDINGS];
    VglStorageBinding storage[VGL_MAX_BINDINGS];
    VglTextureBinding textures[VGL_MAX_UNITS];
    VglTextureBinding storage_textures[VGL_MAX_UNITS];
} VglReplayState;

static void vgl_apply_pipeline(VglContext* context, VglPipeline* pipeline) {
    const VglPipelineDesc* desc = &pipeline->desc;
    context->gl.UseProgram(pipeline->shader->program);
    context->gl.BindVertexArray(pipeline->vao);
    if (desc->cull == VGL_CULL_NONE) context->gl.Disable(GL_CULL_FACE);
    else {
        context->gl.Enable(GL_CULL_FACE);
        context->gl.CullFace(desc->cull == VGL_CULL_FRONT ? GL_FRONT : GL_BACK);
    }
    context->gl.FrontFace(desc->front_face == VGL_FRONT_CW ? GL_CW : GL_CCW);
    if (desc->depth_test) context->gl.Enable(GL_DEPTH_TEST);
    else context->gl.Disable(GL_DEPTH_TEST);
    context->gl.DepthMask(desc->depth_write ? GL_TRUE : GL_FALSE);
    context->gl.DepthFunc(vgl_compare(desc->depth_compare));
    context->gl.ColorMask((desc->color_mask & 1) != 0, (desc->color_mask & 2) != 0,
        (desc->color_mask & 4) != 0, (desc->color_mask & 8) != 0);
    if (desc->blend_enable) {
        context->gl.Enable(GL_BLEND);
        context->gl.BlendFuncSeparate(vgl_blend_factor(desc->blend_src_color),
            vgl_blend_factor(desc->blend_dst_color),
            vgl_blend_factor(desc->blend_src_alpha),
            vgl_blend_factor(desc->blend_dst_alpha));
        context->gl.BlendEquationSeparate(vgl_blend_op(desc->blend_op_color),
            vgl_blend_op(desc->blend_op_alpha));
    } else {
        context->gl.Disable(GL_BLEND);
    }
    if (desc->alpha_to_coverage) context->gl.Enable(GL_SAMPLE_ALPHA_TO_COVERAGE);
    else context->gl.Disable(GL_SAMPLE_ALPHA_TO_COVERAGE);
    for (int32_t i = 0; i < pipeline->sampler_count; i += 1) {
        context->gl.Uniform1i(pipeline->samplers[i].location, pipeline->samplers[i].unit);
    }
}

static void vgl_apply_vertex_layout(VglReplayState* state) {
    VglPipeline* pipeline = state->pipeline;
    VglContext* context = pipeline->context;
    context->gl.BindVertexArray(pipeline->vao);
    for (int32_t i = 0; i < pipeline->attribute_count; i += 1) {
        const VglAttribute* attribute = &pipeline->attributes[i];
        const VglVertexBinding* binding = &state->vertex[attribute->buffer_slot];
        if (!binding->valid || !binding->buffer) {
            context->gl.DisableVertexAttribArray((GLuint)attribute->location);
            continue;
        }
        context->gl.BindBuffer(GL_ARRAY_BUFFER, binding->buffer->id);
        const void* pointer = (const void*)(uintptr_t)(binding->offset + (uint64_t)attribute->offset);
        switch (attribute->format) {
            case VGL_VERTEX_F32: context->gl.VertexAttribPointer((GLuint)attribute->location, 1, GL_FLOAT, GL_FALSE, attribute->stride, pointer); break;
            case VGL_VERTEX_F32X2: context->gl.VertexAttribPointer((GLuint)attribute->location, 2, GL_FLOAT, GL_FALSE, attribute->stride, pointer); break;
            case VGL_VERTEX_F32X3: context->gl.VertexAttribPointer((GLuint)attribute->location, 3, GL_FLOAT, GL_FALSE, attribute->stride, pointer); break;
            case VGL_VERTEX_F32X4: context->gl.VertexAttribPointer((GLuint)attribute->location, 4, GL_FLOAT, GL_FALSE, attribute->stride, pointer); break;
            case VGL_VERTEX_I32: context->gl.VertexAttribIPointer((GLuint)attribute->location, 1, GL_INT, attribute->stride, pointer); break;
            case VGL_VERTEX_I32X2: context->gl.VertexAttribIPointer((GLuint)attribute->location, 2, GL_INT, attribute->stride, pointer); break;
            case VGL_VERTEX_I32X3: context->gl.VertexAttribIPointer((GLuint)attribute->location, 3, GL_INT, attribute->stride, pointer); break;
            case VGL_VERTEX_I32X4: context->gl.VertexAttribIPointer((GLuint)attribute->location, 4, GL_INT, attribute->stride, pointer); break;
            case VGL_VERTEX_U32: context->gl.VertexAttribIPointer((GLuint)attribute->location, 1, GL_UNSIGNED_INT, attribute->stride, pointer); break;
            case VGL_VERTEX_U32X2: context->gl.VertexAttribIPointer((GLuint)attribute->location, 2, GL_UNSIGNED_INT, attribute->stride, pointer); break;
            case VGL_VERTEX_U32X3: context->gl.VertexAttribIPointer((GLuint)attribute->location, 3, GL_UNSIGNED_INT, attribute->stride, pointer); break;
            case VGL_VERTEX_U32X4: context->gl.VertexAttribIPointer((GLuint)attribute->location, 4, GL_UNSIGNED_INT, attribute->stride, pointer); break;
            case VGL_VERTEX_U8X4_NORM: context->gl.VertexAttribPointer((GLuint)attribute->location, 4, GL_UNSIGNED_BYTE, GL_TRUE, attribute->stride, pointer); break;
            case VGL_VERTEX_U8X4: context->gl.VertexAttribPointer((GLuint)attribute->location, 4, GL_UNSIGNED_BYTE, GL_FALSE, attribute->stride, pointer); break;
            case VGL_VERTEX_U16X2_NORM: context->gl.VertexAttribPointer((GLuint)attribute->location, 2, GL_UNSIGNED_SHORT, GL_TRUE, attribute->stride, pointer); break;
            case VGL_VERTEX_U16X2: context->gl.VertexAttribPointer((GLuint)attribute->location, 2, GL_UNSIGNED_SHORT, GL_FALSE, attribute->stride, pointer); break;
            default: break;
        }
        context->gl.EnableVertexAttribArray((GLuint)attribute->location);
        context->gl.VertexAttribDivisor((GLuint)attribute->location, (GLuint)attribute->divisor);
    }
    context->gl.BindVertexArray(0);
}

static GLenum vgl_index_type(int32_t type) {
    return type == VGL_INDEX_U16 ? GL_UNSIGNED_SHORT : GL_UNSIGNED_INT;
}

static int32_t vgl_replay_draw(VglContext* context, VglReplayState* state,
    const VglCommand* command, int32_t indexed) {
    if (!state->pass || !state->pipeline) return VGL_INVALID_STATE;
    vgl_apply_vertex_layout(state);
    VglPipeline* pipeline = state->pipeline;
    context->gl.BindVertexArray(pipeline->vao);
    for (int32_t i = 0; i < VGL_MAX_BINDINGS; i += 1) {
        if (state->uniforms[i].buffer) {
            context->gl.BindBufferRange(GL_UNIFORM_BUFFER, (GLuint)i,
                state->uniforms[i].buffer->id, (GLintptr)state->uniforms[i].offset,
                (GLsizeiptr)state->uniforms[i].size);
        }
        if (state->storage[i].buffer) {
            context->gl.BindBufferRange(GL_SHADER_STORAGE_BUFFER, (GLuint)i,
                state->storage[i].buffer->id, (GLintptr)state->storage[i].offset,
                (GLsizeiptr)state->storage[i].size);
        }
    }
    for (int32_t i = 0; i < VGL_MAX_UNITS; i += 1) {
        if (state->textures[i].view) {
            VglTexture* texture = state->textures[i].view->texture;
            context->gl.ActiveTexture((GLenum)(GL_TEXTURE0 + i));
            context->gl.BindTexture(texture->target, texture->id);
            if (context->gl.BindSampler) {
                context->gl.BindSampler((GLuint)i, state->textures[i].sampler ? state->textures[i].sampler->id : 0);
            }
            context->gl.TexParameteri(texture->target, GL_TEXTURE_BASE_LEVEL, state->textures[i].view->base_mip);
            context->gl.TexParameteri(texture->target, GL_TEXTURE_MAX_LEVEL,
                state->textures[i].view->base_mip + state->textures[i].view->mip_count - 1);
        }
        if (state->storage_textures[i].view && context->gl.BindImageTexture) {
            VglTexture* texture = state->storage_textures[i].view->texture;
            VglFormatInfo info;
            if (vgl_format_info(texture->format, &info) == VGL_OK) {
                int32_t access = state->storage_textures[i].access == VGL_ACCESS_READ ? GL_READ_ONLY :
                                 state->storage_textures[i].access == VGL_ACCESS_WRITE ? GL_WRITE_ONLY : GL_READ_WRITE;
                context->gl.BindImageTexture((GLuint)i, texture->id,
                    state->storage_textures[i].view->base_mip,
                    state->storage_textures[i].view->layer_count > 1 ? GL_TRUE : GL_FALSE,
                    state->storage_textures[i].view->base_layer, (GLenum)access, (GLenum)info.internal_format);
            }
        }
    }
    GLenum index_type = vgl_index_type(state->index_type);
    if (indexed) {
        context->gl.BindBuffer(GL_ELEMENT_ARRAY_BUFFER, state->index_buffer ? state->index_buffer->id : 0);
        uint32_t index_count = command->as.draw_indexed.a;
        uint32_t instance_count = command->as.draw_indexed.b;
        uint32_t first_index = command->as.draw_indexed.c;
        int32_t base_vertex = command->as.draw_indexed.base;
        uint32_t first_instance = command->as.draw_indexed.instance;
        const void* offset = (const void*)(uintptr_t)(state->index_offset + (uint64_t)first_index * (index_type == GL_UNSIGNED_SHORT ? 2 : 4));
        if (instance_count > 1 || first_instance != 0 || base_vertex != 0) {
            if (first_instance != 0) {
                if (!context->gl.DrawElementsInstancedBaseVertexBaseInstance) return VGL_UNSUPPORTED;
                context->gl.DrawElementsInstancedBaseVertexBaseInstance(vgl_topology(pipeline->desc.topology),
                    (GLsizei)index_count, index_type, offset, (GLsizei)instance_count, base_vertex, first_instance);
            } else if (context->gl.DrawElementsInstancedBaseVertex) {
                context->gl.DrawElementsInstancedBaseVertex(vgl_topology(pipeline->desc.topology),
                    (GLsizei)index_count, index_type, offset, (GLsizei)instance_count, base_vertex);
            } else {
                context->gl.DrawElementsInstanced(vgl_topology(pipeline->desc.topology),
                    (GLsizei)index_count, index_type, offset, (GLsizei)instance_count);
            }
        } else {
            context->gl.DrawElements(vgl_topology(pipeline->desc.topology),
                (GLsizei)index_count, index_type, offset);
        }
    } else {
        uint32_t vertex_count = command->as.draw.a;
        uint32_t instance_count = command->as.draw.b;
        uint32_t first_vertex = command->as.draw.c;
        uint32_t first_instance = command->as.draw.d;
        if (instance_count > 1 || first_instance != 0) {
            if (first_instance != 0) {
                if (!context->gl.DrawArraysInstancedBaseInstance) return VGL_UNSUPPORTED;
                context->gl.DrawArraysInstancedBaseInstance(vgl_topology(pipeline->desc.topology),
                    (GLint)first_vertex, (GLsizei)vertex_count, (GLsizei)instance_count, first_instance);
            } else {
                context->gl.DrawArraysInstanced(vgl_topology(pipeline->desc.topology),
                    (GLint)first_vertex, (GLsizei)vertex_count, (GLsizei)instance_count);
            }
        } else {
            context->gl.DrawArrays(vgl_topology(pipeline->desc.topology),
                (GLint)first_vertex, (GLsizei)vertex_count);
        }
    }
    return VGL_OK;
}

static int32_t vgl_replay_copy_texture(VglContext* context, VglTexture* source,
    int32_t source_mip, int32_t source_layer, int32_t source_x, int32_t source_y,
    int32_t source_z, int32_t width, int32_t height, int32_t depth,
    VglTexture* destination, int32_t destination_mip, int32_t destination_layer,
    int32_t destination_x, int32_t destination_y, int32_t destination_z,
    int32_t source_x2, int32_t source_y2, int32_t destination_x2, int32_t destination_y2,
    int32_t filter) {
    if (!context->gl.BlitFramebuffer || !context->gl.GenFramebuffers) return VGL_UNSUPPORTED;
    if (!context->scratch_read_fbo) context->gl.GenFramebuffers(1, &context->scratch_read_fbo);
    if (!context->scratch_draw_fbo) context->gl.GenFramebuffers(1, &context->scratch_draw_fbo);
    VglTextureView source_view = {source, source_mip, 1, source_layer, 1};
    VglTextureView destination_view = {destination, destination_mip, 1, destination_layer, 1};
    if (vgl_attach_view(context, context->scratch_read_fbo, GL_COLOR_ATTACHMENT0, &source_view, source_z) != VGL_OK) return VGL_INVALID_ARGUMENT;
    if (vgl_attach_view(context, context->scratch_draw_fbo, GL_COLOR_ATTACHMENT0, &destination_view, destination_z) != VGL_OK) return VGL_INVALID_ARGUMENT;
    context->gl.BindFramebuffer(GL_READ_FRAMEBUFFER, context->scratch_read_fbo);
    context->gl.BindFramebuffer(GL_DRAW_FRAMEBUFFER, context->scratch_draw_fbo);
    context->gl.ReadBuffer(GL_COLOR_ATTACHMENT0);
    GLenum draw_buffer = GL_COLOR_ATTACHMENT0;
    context->gl.DrawBuffers(1, &draw_buffer);
    context->gl.BlitFramebuffer(source_x, source_y, source_x2, source_y2,
        destination_x, destination_y, destination_x2, destination_y2,
        GL_COLOR_BUFFER_BIT, filter == VGL_FILTER_NEAREST ? GL_NEAREST : GL_LINEAR);
    (void)width;
    (void)height;
    (void)depth;
    context->gl.BindFramebuffer(GL_FRAMEBUFFER, 0);
    return vgl_check(context, VGL_OK);
}

VGL_API int32_t VGL_CALL vglCommandBufferSubmit(VglCommandBuffer* commands) {
    if (!commands || commands->recording) return VGL_INVALID_STATE;
    VglContext* context = commands->context;
    VglReplayState state;
    memset(&state, 0, sizeof(state));
    int32_t status = VGL_OK;
    for (uint32_t i = 0; i < commands->count; i += 1) {
        VglCommand* command = &commands->commands[i];
        switch (command->kind) {
            case VGL_CMD_BEGIN_PASS: {
                VglRenderPass* pass = command->as.begin_pass.pass;
                state.pass = pass;
                state.in_pass = 1;
                context->gl.BindFramebuffer(GL_FRAMEBUFFER, pass->framebuffer);
                context->gl.Viewport(0, 0, pass->width, pass->height);
                if (command->as.begin_pass.clear_mask & VGL_CLEAR_COLOR) {
                    context->gl.ClearColor(command->as.begin_pass.color[0],
                        command->as.begin_pass.color[1], command->as.begin_pass.color[2],
                        command->as.begin_pass.color[3]);
                    context->gl.Clear(GL_COLOR_BUFFER_BIT);
                }
                if (command->as.begin_pass.clear_mask & (VGL_CLEAR_DEPTH | VGL_CLEAR_STENCIL)) {
                    if (context->gl.ClearDepthf) context->gl.ClearDepthf(command->as.begin_pass.depth);
                    else context->gl.ClearDepth(command->as.begin_pass.depth);
                    GLbitfield mask = 0;
                    if (command->as.begin_pass.clear_mask & VGL_CLEAR_DEPTH) mask |= GL_DEPTH_BUFFER_BIT;
                    if (command->as.begin_pass.clear_mask & VGL_CLEAR_STENCIL) mask |= GL_STENCIL_BUFFER_BIT;
                    context->gl.Clear(mask);
                }
                break;
            }
            case VGL_CMD_END_PASS:
                state.in_pass = 0;
                state.pass = NULL;
                break;
            case VGL_CMD_BIND_PIPELINE:
                state.pipeline = command->as.bind_pipeline.pipeline;
                vgl_apply_pipeline(context, state.pipeline);
                break;
            case VGL_CMD_VIEWPORT:
                context->gl.Viewport(command->as.rect.x, command->as.rect.y,
                    command->as.rect.width, command->as.rect.height);
                break;
            case VGL_CMD_SCISSOR:
                if (command->as.rect.width == 0 || command->as.rect.height == 0) {
                    context->gl.Disable(GL_SCISSOR_TEST);
                } else {
                    context->gl.Enable(GL_SCISSOR_TEST);
                    context->gl.Scissor(command->as.rect.x, command->as.rect.y,
                        command->as.rect.width, command->as.rect.height);
                }
                break;
            case VGL_CMD_VERTEX_BUFFER:
                state.vertex[command->as.vertex.slot].buffer = command->as.vertex.buffer;
                state.vertex[command->as.vertex.slot].offset = command->as.vertex.offset;
                state.vertex[command->as.vertex.slot].valid = 1;
                break;
            case VGL_CMD_INDEX_BUFFER:
                state.index_buffer = command->as.index.buffer;
                state.index_offset = command->as.index.offset;
                state.index_type = command->as.index.type;
                break;
            case VGL_CMD_UNIFORM:
                state.uniforms[command->as.uniform.binding].buffer = command->as.uniform.buffer;
                state.uniforms[command->as.uniform.binding].offset = command->as.uniform.offset;
                state.uniforms[command->as.uniform.binding].size = command->as.uniform.size;
                break;
            case VGL_CMD_STORAGE:
                state.storage[command->as.storage.binding].buffer = command->as.storage.buffer;
                state.storage[command->as.storage.binding].offset = command->as.storage.offset;
                state.storage[command->as.storage.binding].size = command->as.storage.size;
                break;
            case VGL_CMD_TEXTURE:
                state.textures[command->as.texture.unit].view = command->as.texture.view;
                state.textures[command->as.texture.unit].sampler = command->as.texture.sampler;
                break;
            case VGL_CMD_STORAGE_TEXTURE:
                state.storage_textures[command->as.storage_texture.unit].view = command->as.storage_texture.view;
                state.storage_textures[command->as.storage_texture.unit].access = command->as.storage_texture.access;
                break;
            case VGL_CMD_DRAW:
                status = vgl_replay_draw(context, &state, command, 0);
                break;
            case VGL_CMD_DRAW_INDEXED:
                status = vgl_replay_draw(context, &state, command, 1);
                break;
            case VGL_CMD_DRAW_INDIRECT:
            case VGL_CMD_DRAW_INDEXED_INDIRECT: {
                if (!state.pass || !state.pipeline) { status = VGL_INVALID_STATE; break; }
                VglBuffer* arguments = command->as.indirect.buffer;
                context->gl.BindBuffer(GL_DRAW_INDIRECT_BUFFER, arguments->id);
                if (command->as.indirect.indexed) {
                    if (command->as.indirect.count == 1) {
                        context->gl.DrawElementsIndirect(vgl_topology(state.pipeline->desc.topology),
                            vgl_index_type(state.index_type),
                            (const void*)(uintptr_t)command->as.indirect.offset);
                    } else if (context->gl.MultiDrawElementsIndirect) {
                        context->gl.MultiDrawElementsIndirect(vgl_topology(state.pipeline->desc.topology),
                            vgl_index_type(state.index_type),
                            (const void*)(uintptr_t)command->as.indirect.offset,
                            (GLsizei)command->as.indirect.count, (GLsizei)command->as.indirect.stride);
                    } else {
                        status = VGL_UNSUPPORTED;
                    }
                } else {
                    context->gl.DrawArraysIndirect(vgl_topology(state.pipeline->desc.topology),
                        (const void*)(uintptr_t)command->as.indirect.offset);
                }
                context->gl.BindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
                break;
            }
            case VGL_CMD_DISPATCH:
                context->gl.DispatchCompute(command->as.dispatch.x,
                    command->as.dispatch.y, command->as.dispatch.z);
                break;
            case VGL_CMD_DISPATCH_INDIRECT:
                context->gl.BindBuffer(GL_DRAW_INDIRECT_BUFFER, command->as.dispatch_indirect.buffer->id);
                context->gl.DispatchComputeIndirect((GLintptr)command->as.dispatch_indirect.offset);
                context->gl.BindBuffer(GL_DRAW_INDIRECT_BUFFER, 0);
                break;
            case VGL_CMD_COPY_BUFFER:
                context->gl.BindBuffer(GL_COPY_READ_BUFFER, command->as.copy_buffer.source->id);
                context->gl.BindBuffer(GL_COPY_WRITE_BUFFER, command->as.copy_buffer.destination->id);
                context->gl.CopyBufferSubData(GL_COPY_READ_BUFFER, GL_COPY_WRITE_BUFFER,
                    (GLintptr)command->as.copy_buffer.source_offset,
                    (GLintptr)command->as.copy_buffer.destination_offset,
                    (GLsizeiptr)command->as.copy_buffer.size);
                context->gl.BindBuffer(GL_COPY_READ_BUFFER, 0);
                context->gl.BindBuffer(GL_COPY_WRITE_BUFFER, 0);
                break;
            case VGL_CMD_COPY_BUFFER_TO_TEXTURE: {
                VglTexture* texture = command->as.copy_buffer_texture.texture;
                VglBuffer* buffer = command->as.copy_buffer_texture.buffer;
                VglFormatInfo info;
                if (vgl_format_info(texture->format, &info) != VGL_OK) { status = VGL_UNSUPPORTED; break; }
                context->gl.BindBuffer(GL_PIXEL_UNPACK_BUFFER, buffer->id);
                context->gl.PixelStorei(GL_UNPACK_ALIGNMENT, 1);
                context->gl.PixelStorei(GL_UNPACK_ROW_LENGTH, (GLint)command->as.copy_buffer_texture.row_pixels);
                context->gl.PixelStorei(GL_UNPACK_IMAGE_HEIGHT, (GLint)command->as.copy_buffer_texture.image_rows);
                context->gl.BindTexture(texture->target, texture->id);
                const void* offset = (const void*)(uintptr_t)command->as.copy_buffer_texture.offset;
                if (texture->target == GL_TEXTURE_2D_ARRAY) {
                    context->gl.TexSubImage3D(texture->target, command->as.copy_buffer_texture.mip,
                        command->as.copy_buffer_texture.x, command->as.copy_buffer_texture.y,
                        command->as.copy_buffer_texture.layer,
                        command->as.copy_buffer_texture.width, command->as.copy_buffer_texture.height,
                        command->as.copy_buffer_texture.depth, info.format, info.type, offset);
                } else if (texture->target == GL_TEXTURE_3D) {
                    context->gl.TexSubImage3D(texture->target, command->as.copy_buffer_texture.mip,
                        command->as.copy_buffer_texture.x, command->as.copy_buffer_texture.y,
                        command->as.copy_buffer_texture.z,
                        command->as.copy_buffer_texture.width, command->as.copy_buffer_texture.height,
                        command->as.copy_buffer_texture.depth, info.format, info.type, offset);
                } else {
                    context->gl.TexSubImage2D(texture->target, command->as.copy_buffer_texture.mip,
                        command->as.copy_buffer_texture.x, command->as.copy_buffer_texture.y,
                        command->as.copy_buffer_texture.width, command->as.copy_buffer_texture.height,
                        info.format, info.type, offset);
                }
                context->gl.BindTexture(texture->target, 0);
                context->gl.PixelStorei(GL_UNPACK_ROW_LENGTH, 0);
                context->gl.PixelStorei(GL_UNPACK_IMAGE_HEIGHT, 0);
                context->gl.BindBuffer(GL_PIXEL_UNPACK_BUFFER, 0);
                break;
            }
            case VGL_CMD_COPY_TEXTURE_TO_BUFFER: {
                VglTexture* texture = command->as.copy_texture_buffer.texture;
                VglBuffer* buffer = command->as.copy_texture_buffer.buffer;
                VglFormatInfo info;
                if (vgl_format_info(texture->format, &info) != VGL_OK) { status = VGL_UNSUPPORTED; break; }
                context->gl.BindBuffer(GL_PIXEL_PACK_BUFFER, buffer->id);
                context->gl.PixelStorei(GL_PACK_ALIGNMENT, 1);
                context->gl.PixelStorei(GL_PACK_ROW_LENGTH, (GLint)command->as.copy_texture_buffer.row_pixels);
                context->gl.PixelStorei(GL_PACK_IMAGE_HEIGHT, (GLint)command->as.copy_texture_buffer.image_rows);
                int32_t read_status = vgl_read_texture_fbo(texture,
                    command->as.copy_texture_buffer.mip, command->as.copy_texture_buffer.layer,
                    command->as.copy_texture_buffer.x, command->as.copy_texture_buffer.y,
                    command->as.copy_texture_buffer.z, command->as.copy_texture_buffer.width,
                    command->as.copy_texture_buffer.height, command->as.copy_texture_buffer.depth,
                    command->as.copy_texture_buffer.row_pixels, command->as.copy_texture_buffer.image_rows,
                    (void*)(uintptr_t)command->as.copy_texture_buffer.offset, buffer->size, 1);
                if (read_status != VGL_OK) status = read_status;
                context->gl.PixelStorei(GL_PACK_ROW_LENGTH, 0);
                context->gl.PixelStorei(GL_PACK_IMAGE_HEIGHT, 0);
                context->gl.BindBuffer(GL_PIXEL_PACK_BUFFER, 0);
                break;
            }
            case VGL_CMD_COPY_TEXTURE: {
                VglCommand* c = command;
                status = vgl_replay_copy_texture(context, c->as.copy_texture.source,
                    c->as.copy_texture.source_mip, c->as.copy_texture.source_layer,
                    c->as.copy_texture.source_x, c->as.copy_texture.source_y, c->as.copy_texture.source_z,
                    c->as.copy_texture.width, c->as.copy_texture.height, c->as.copy_texture.depth,
                    c->as.copy_texture.destination, c->as.copy_texture.destination_mip,
                    c->as.copy_texture.destination_layer, c->as.copy_texture.destination_x,
                    c->as.copy_texture.destination_y, c->as.copy_texture.destination_z,
                    c->as.copy_texture.source_x + c->as.copy_texture.width,
                    c->as.copy_texture.source_y + c->as.copy_texture.height,
                    c->as.copy_texture.destination_x + c->as.copy_texture.width,
                    c->as.copy_texture.destination_y + c->as.copy_texture.height,
                    VGL_FILTER_NEAREST);
                break;
            }
            case VGL_CMD_BLIT_TEXTURE: {
                VglCommand* c = command;
                status = vgl_replay_copy_texture(context, c->as.blit.source,
                    c->as.blit.source_mip, c->as.blit.source_layer,
                    c->as.blit.source_x, c->as.blit.source_y, 0,
                    c->as.blit.source_width, c->as.blit.source_height, 1,
                    c->as.blit.destination, c->as.blit.destination_mip,
                    c->as.blit.destination_layer, c->as.blit.destination_x,
                    c->as.blit.destination_y, 0,
                    c->as.blit.source_x + c->as.blit.source_width,
                    c->as.blit.source_y + c->as.blit.source_height,
                    c->as.blit.destination_x + c->as.blit.destination_width,
                    c->as.blit.destination_y + c->as.blit.destination_height,
                    c->as.blit.filter);
                break;
            }
            case VGL_CMD_BARRIER:
                if (context->gl.MemoryBarrier) {
                    GLbitfield bits = 0;
                    uint32_t requested = command->as.barrier.bits;
                    if (requested == VGL_BARRIER_ALL) bits = GL_ALL_BARRIER_BITS;
                    else {
                        if (requested & VGL_BARRIER_VERTEX) bits |= GL_VERTEX_ATTRIB_ARRAY_BARRIER_BIT;
                        if (requested & VGL_BARRIER_INDEX) bits |= GL_ELEMENT_ARRAY_BARRIER_BIT;
                        if (requested & VGL_BARRIER_UNIFORM) bits |= GL_UNIFORM_BARRIER_BIT;
                        if (requested & VGL_BARRIER_TEXTURE_FETCH) bits |= GL_TEXTURE_FETCH_BARRIER_BIT;
                        if (requested & VGL_BARRIER_STORAGE) bits |= GL_SHADER_STORAGE_BARRIER_BIT;
                        if (requested & VGL_BARRIER_IMAGE) bits |= GL_SHADER_IMAGE_ACCESS_BARRIER_BIT;
                        if (requested & VGL_BARRIER_INDIRECT) bits |= GL_COMMAND_BARRIER_BIT;
                        if (requested & VGL_BARRIER_FRAMEBUFFER) bits |= GL_FRAMEBUFFER_BARRIER_BIT;
                    }
                    if (bits) context->gl.MemoryBarrier(bits);
                }
                break;
            case VGL_CMD_DEBUG_LABEL:
                if (context->gl.PushDebugGroup && context->gl.PopDebugGroup) {
                    context->gl.PushDebugGroup(GL_DEBUG_SOURCE_APPLICATION, 0, -1, command->as.label.text);
                    context->gl.PopDebugGroup();
                }
                break;
            case VGL_CMD_WRITE_TIMESTAMP:
                context->gl.QueryCounter(command->as.query.queries->ids[command->as.query.index], GL_TIMESTAMP);
                break;
            case VGL_CMD_BEGIN_QUERY:
                context->gl.BeginQuery(GL_ANY_SAMPLES_PASSED, command->as.query.queries->ids[command->as.query.index]);
                break;
            case VGL_CMD_END_QUERY:
                context->gl.EndQuery(GL_ANY_SAMPLES_PASSED);
                break;
            default:
                status = VGL_INTERNAL;
                break;
        }
        if (status != VGL_OK) break;
    }
    if (status == VGL_OK) status = vgl_check(context, VGL_OK);
    if (status != VGL_OK && context->error[0] == '\0') {
        vgl_set_error(context, status, "replay failed at command %u", commands->count);
    }
    commands->ended = 0;
    return status;
}

/* ------------------------------------------------------------------------- */
/* Fences and queries                                                        */
/* ------------------------------------------------------------------------- */

VGL_API VglFence* VGL_CALL vglFenceCreate(VglContext* context) {
    if (!context || !context->gl.FenceSync) return NULL;
    VglFence* fence = (VglFence*)calloc(1, sizeof(VglFence));
    if (!fence) return NULL;
    fence->context = context;
    return fence;
}

VGL_API int32_t VGL_CALL vglFenceSignal(VglFence* fence) {
    if (!fence || !fence->context || !fence->context->gl.FenceSync) return VGL_INVALID_ARGUMENT;
    if (fence->sync) fence->context->gl.DeleteSync(fence->sync);
    fence->sync = fence->context->gl.FenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
    if (fence->context->gl.Flush) fence->context->gl.Flush();
    return fence->sync ? vgl_check(fence->context, VGL_OK) : VGL_DEVICE_LOST;
}

VGL_API int32_t VGL_CALL vglFenceWait(VglFence* fence, uint64_t timeout_ns) {
    if (!fence || !fence->context || !fence->sync) return VGL_INVALID_ARGUMENT;
    VglContext* context = fence->context;
    if (!context->gl.ClientWaitSync) return VGL_UNSUPPORTED;
    if (timeout_ns == 0) return VGL_TIMEOUT;
    int64_t deadline = timeout_ns == UINT64_MAX ? INT64_MAX : vgl_now_ns() + (int64_t)timeout_ns;
    for (;;) {
        uint64_t slice = 1000000000ull;
        if (deadline != INT64_MAX) {
            int64_t remaining = deadline - vgl_now_ns();
            if (remaining <= 0) return VGL_TIMEOUT;
            if ((uint64_t)remaining < slice) slice = (uint64_t)remaining;
        }
        GLenum wait = context->gl.ClientWaitSync(fence->sync, GL_SYNC_FLUSH_COMMANDS_BIT, slice);
        if (wait == GL_ALREADY_SIGNALED || wait == GL_CONDITION_SATISFIED) return VGL_OK;
        if (wait == GL_WAIT_FAILED) return VGL_DEVICE_LOST;
        if (wait != GL_TIMEOUT_EXPIRED) return VGL_INTERNAL;
        if (timeout_ns == UINT64_MAX) continue;
    }
}

VGL_API int32_t VGL_CALL vglFencePoll(VglFence* fence, int32_t* out_ready) {
    if (!fence || !out_ready) return VGL_INVALID_ARGUMENT;
    *out_ready = 0;
    if (!fence->sync) { *out_ready = 1; return VGL_OK; }
    if (!fence->context->gl.ClientWaitSync) return VGL_UNSUPPORTED;
    GLenum wait = fence->context->gl.ClientWaitSync(fence->sync, 0, 0);
    if (wait == GL_ALREADY_SIGNALED || wait == GL_CONDITION_SATISFIED) {
        *out_ready = 1;
        return VGL_OK;
    }
    if (wait == GL_TIMEOUT_EXPIRED) return VGL_OK;
    if (wait == GL_WAIT_FAILED) return VGL_DEVICE_LOST;
    return VGL_INTERNAL;
}

VGL_API void VGL_CALL vglFenceDestroy(VglFence* fence) {
    if (!fence) return;
    if (fence->sync && fence->context && fence->context->gl.DeleteSync) {
        fence->context->gl.DeleteSync(fence->sync);
    }
    free(fence);
}

VGL_API VglQuerySet* VGL_CALL vglQuerySetCreate(VglContext* context,
    int32_t kind, uint32_t count) {
    if (!context || count == 0 || count > 4096) return NULL;
    if (kind != VGL_QUERY_TIMESTAMP && kind != VGL_QUERY_OCCLUSION) return NULL;
    if (kind == VGL_QUERY_TIMESTAMP && !context->caps_timestamp) return NULL;
    if (!context->gl.GenQueries) return NULL;
    VglQuerySet* queries = (VglQuerySet*)calloc(1, sizeof(VglQuerySet));
    if (!queries) return NULL;
    queries->context = context;
    queries->kind = kind;
    queries->count = count;
    queries->ids = (GLuint*)calloc(count, sizeof(GLuint));
    if (!queries->ids) {
        free(queries);
        return NULL;
    }
    context->gl.GenQueries((GLsizei)count, queries->ids);
    if (vgl_check(context, VGL_OK) != VGL_OK) {
        free(queries->ids);
        free(queries);
        return NULL;
    }
    return queries;
}

VGL_API void VGL_CALL vglQuerySetDestroy(VglQuerySet* queries) {
    if (!queries) return;
    if (queries->context && queries->context->gl.DeleteQueries && queries->ids) {
        queries->context->gl.DeleteQueries((GLsizei)queries->count, queries->ids);
    }
    free(queries->ids);
    free(queries);
}

VGL_API int32_t VGL_CALL vglQueryRead(VglQuerySet* queries, uint32_t index, uint64_t* out_value) {
    if (!queries || !out_value || index >= queries->count) return VGL_INVALID_ARGUMENT;
    VglContext* context = queries->context;
    GLint available = 0;
    context->gl.GetQueryObjectiv(queries->ids[index], GL_QUERY_RESULT_AVAILABLE, &available);
    if (!available) return VGL_NOT_READY;
    if (queries->kind == VGL_QUERY_TIMESTAMP && context->gl.GetQueryObjectui64v) {
        GLuint64 value = 0;
        context->gl.GetQueryObjectui64v(queries->ids[index], GL_QUERY_RESULT, &value);
        *out_value = (uint64_t)value;
    } else {
        GLuint value = 0;
        context->gl.GetQueryObjectuiv(queries->ids[index], GL_QUERY_RESULT, &value);
        *out_value = (uint64_t)value;
    }
    return vgl_check(context, VGL_OK);
}

VGL_API int32_t VGL_CALL vglQueryWait(VglQuerySet* queries, uint32_t index,
    uint64_t timeout_ns, uint64_t* out_value) {
    if (!queries || !out_value || index >= queries->count) return VGL_INVALID_ARGUMENT;
    int64_t deadline = timeout_ns == UINT64_MAX ? INT64_MAX : vgl_now_ns() + (int64_t)timeout_ns;
    for (;;) {
        int32_t status = vglQueryRead(queries, index, out_value);
        if (status != VGL_NOT_READY) return status;
        if (timeout_ns == 0) return VGL_TIMEOUT;
        if (deadline != INT64_MAX && vgl_now_ns() >= deadline) return VGL_TIMEOUT;
    }
}
