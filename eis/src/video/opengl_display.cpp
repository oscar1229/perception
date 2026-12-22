// SPDX-License-Identifier: GPL-3.0-or-later
// Render stabilized video from decoder DMA-BUFs or uploaded YUV planes.
#include "video/opengl_display.hpp"
#include "mapping/rolling_shutter.hpp"
#include "video/drm_layout.hpp"
#include "pipeline/timing.hpp"
#include "input/config.hpp"

#include <SDL.h>
#include <EGL/egl.h>
#include <EGL/eglext.h>
#include <GLES3/gl3.h>
#include <GLES2/gl2ext.h>

extern "C" {
#include <libavutil/frame.h>
#ifdef __linux__
#include <libavutil/hwcontext_drm.h>
#endif
}

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstring>
#include <iostream>
#include <map>
#include <optional>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#ifdef __linux__
#include "video/mapped_drm_frame.hpp"
#include <sys/stat.h>
#endif

namespace eis {
namespace {

using Clock = std::chrono::steady_clock;

const char *vertex_shader = R"GLSL(
#version 300 es
void main() {
    vec2 p = vec2(float((gl_VertexID << 1) & 2), float(gl_VertexID & 2));
    gl_Position = vec4(p * 2.0 - 1.0, 0.0, 1.0);
}
)GLSL";

const char *external_vertex_shader = R"GLSL(
#version 100
attribute vec2 aPosition;
void main() {
    gl_Position = vec4(aPosition, 0.0, 1.0);
}
)GLSL";

// PowerVR supports the external sampler with ESSL 1.00. Both variants use the same geometry.
const char *fragment_shader = R"GLSL(
#if __VERSION__ == 100
#extension GL_OES_EGL_image_external : require
#endif
precision highp float;
precision highp int;

uniform sampler2D uRotations;
uniform ivec2 uInputSize;
uniform ivec2 uSurfaceSize;
uniform vec2 uOutputSize;
uniform float uVirtualHeight;
uniform float uFov;
uniform vec4 uLens;
uniform vec4 uDistortion;
uniform float uFieldLimit;
uniform int uRowCount;
#if __VERSION__ == 100
uniform samplerExternalOES uExternal;
#define OUTPUT_COLOR gl_FragColor

vec3 matrixRow(int row, int axis) {
    return texture2D(uRotations, vec2((float(axis) + 0.5) / 3.0,
                    (float(row) + 0.5) / float(uInputSize.y))).xyz;
}
#else
uniform sampler2D uY;
uniform sampler2D uUV;
uniform sampler2D uU;
uniform sampler2D uV;
uniform int uFullRange;
uniform vec2 uKrKb;
uniform int uNv12;
out vec4 fragColor;
#define OUTPUT_COLOR fragColor

vec3 matrixRow(int row, int axis) {
    return texelFetch(uRotations, ivec2(axis, row), 0).xyz;
}
#endif

vec2 project(vec3 ray, int row) {
    vec3 v = vec3(dot(ray, matrixRow(row, 0)), dot(ray, matrixRow(row, 1)),
                dot(ray, matrixRow(row, 2)));
    float r = length(v.xy);
    if (r < 1e-10)
        return v.z > 0.0 ? uLens.zw : vec2(-99999.0);
    float theta = atan(r, v.z);
    if (theta > uFieldLimit)
        return vec2(-99999.0);
    float t2 = theta * theta;
    float td = theta * (1.0 + t2 * (uDistortion.x + t2 * (uDistortion.y +
                t2 * (uDistortion.z + t2 * uDistortion.w))));
    return uLens.zw + uLens.xy * (td / r) * v.xy;
}

float edgeWeight(float coordinate, float extent) {
    return clamp(min(coordinate + 1.0, extent - coordinate), 0.0, 1.0);
}

#if __VERSION__ == 100
vec3 sampleVideo(vec2 source) {
    vec2 weight = vec2(edgeWeight(source.x, float(uInputSize.x)),
                        edgeWeight(source.y, float(uInputSize.y)));
    return texture2D(uExternal, (source + 0.5) / vec2(uInputSize)).rgb * weight.x * weight.y;
}
#else
vec3 sampleVideo(vec2 source) {
    vec2 inputSize = vec2(uInputSize);
    vec2 yWeight = vec2(edgeWeight(source.x, inputSize.x), edgeWeight(source.y, inputSize.y));
    vec2 chromaPos = source * 0.5;
    vec2 chromaSize = ceil(inputSize * 0.5);
    vec2 chromaWeight = vec2(edgeWeight(chromaPos.x, chromaSize.x),
                            edgeWeight(chromaPos.y, chromaSize.y));
    float yCode = texture(uY, (source + 0.5) / inputSize).r * 255.0;
    vec2 chroma;
    if (uNv12 != 0)
        chroma = texture(uUV, (chromaPos + 0.5) / chromaSize).rg;
    else
        chroma = vec2(texture(uU, (chromaPos + 0.5) / chromaSize).r,
                        texture(uV, (chromaPos + 0.5) / chromaSize).r);
    chroma = (chroma * 255.0 - 128.0) * chromaWeight.x * chromaWeight.y;
    float y = uFullRange != 0 ? yCode / 255.0 : (yCode - 16.0) / 219.0;
    y *= yWeight.x * yWeight.y;
    if (uFullRange != 0)
        chroma /= 255.0;
    else
        chroma /= 224.0;
    float kr = uKrKb.x;
    float kb = uKrKb.y;
    float kg = 1.0 - kr - kb;
    float red = y + (2.0 - 2.0 * kr) * chroma.y;
    float blue = y + (2.0 - 2.0 * kb) * chroma.x;
    float green = y - kb * (2.0 - 2.0 * kb) / kg * chroma.x -
                    kr * (2.0 - 2.0 * kr) / kg * chroma.y;
    return vec3(red, green, blue);
}
#endif

void main() {
    float scale = min(float(uSurfaceSize.x) / uOutputSize.x,
                        float(uSurfaceSize.y) / uOutputSize.y);
    vec2 origin = 0.5 * (vec2(uSurfaceSize) - scale * uOutputSize);
    vec2 topLeftCenter = vec2(gl_FragCoord.x, float(uSurfaceSize.y) - gl_FragCoord.y);
    vec2 outPixel = (topLeftCenter - origin) / scale - 0.5;
    if (any(lessThan(outPixel, vec2(-0.5))) || any(greaterThanEqual(outPixel, uOutputSize - 0.5))) {
        OUTPUT_COLOR = vec4(0.0, 0.0, 0.0, 1.0);
        return;
    }

    vec2 sensor = vec2(float(uInputSize.x), uVirtualHeight);
    vec3 ray = vec3((outPixel / uOutputSize - 0.5) * sensor * uFov / uLens.xy, 1.0);
    vec2 middle = project(ray, uRowCount / 2);
    int row = int(clamp(floor(middle.y + 0.5), 0.0, float(uRowCount - 1)));
    vec2 source = project(ray, row);
    OUTPUT_COLOR = vec4(sampleVideo(source), 1.0);
}
)GLSL";

bool has_extension(const char *extensions, const char *name) {
    if (!extensions || !name || !*name)
        return false;
    const std::string list(extensions);
    const std::string needle(name);
    size_t position = 0;
    while ((position = list.find(needle, position)) != std::string::npos) {
        const bool left = position == 0 || list[position - 1] == ' ';
        const size_t end = position + needle.size();
        const bool right = end == list.size() || list[end] == ' ';
        if (left && right)
            return true;
        position = end;
    }
    return false;
}

GLuint compile_shader(GLenum type, const std::string &source) {
    GLuint shader = glCreateShader(type);
    const char *text = source.c_str();
    glShaderSource(shader, 1, &text, nullptr);
    glCompileShader(shader);
    GLint ok = GL_FALSE;
    glGetShaderiv(shader, GL_COMPILE_STATUS, &ok);
    if (ok == GL_FALSE) {
        GLint size = 0;
        glGetShaderiv(shader, GL_INFO_LOG_LENGTH, &size);
        std::string message(size > 1 ? size : 1, '\0');
        glGetShaderInfoLog(shader, size, nullptr, message.data());
        glDeleteShader(shader);
        throw std::runtime_error("Compile OpenGL shader: " + message);
    }
    return shader;
}

GLuint make_program(bool external) {
    GLuint vertex = compile_shader(GL_VERTEX_SHADER, external ? external_vertex_shader : vertex_shader);
    GLuint pixel;
    try {
        const std::string version = external ? "#version 100\n" : "#version 300 es\n";
        pixel = compile_shader(GL_FRAGMENT_SHADER, version + fragment_shader);
    } catch (...) {
        glDeleteShader(vertex);
        throw;
    }
    GLuint program = glCreateProgram();
    glAttachShader(program, vertex);
    glAttachShader(program, pixel);
    glLinkProgram(program);
    glDeleteShader(vertex);
    glDeleteShader(pixel);
    GLint ok = GL_FALSE;
    glGetProgramiv(program, GL_LINK_STATUS, &ok);
    if (ok == GL_FALSE) {
        GLint size = 0;
        glGetProgramiv(program, GL_INFO_LOG_LENGTH, &size);
        std::string message(size > 1 ? size : 1, '\0');
        glGetProgramInfoLog(program, size, nullptr, message.data());
        glDeleteProgram(program);
        throw std::runtime_error("Link OpenGL program: " + message);
    }
    return program;
}

void set_texture_parameters(GLenum target) {
    glTexParameteri(target, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(target, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(target, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(target, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
}

void upload_plane(GLuint &texture, GLint sampler, int unit, int width, int height, int channels,
                    const uint8_t *data, int stride, std::vector<uint8_t> &scratch) {
    const GLenum format = channels == 2 ? GL_RG : GL_RED;
    const size_t row_bytes = size_t(width) * channels;
    if (!data || std::abs(int64_t(stride)) < int64_t(row_bytes))
        throw std::runtime_error("Invalid OpenGL input plane or pitch");

    // Plane dimensions and format are fixed for each texture throughout playback.
    glActiveTexture(GL_TEXTURE0 + unit);
    if (!texture) {
        glGenTextures(1, &texture);
        glBindTexture(GL_TEXTURE_2D, texture);
        set_texture_parameters(GL_TEXTURE_2D);
        glTexStorage2D(GL_TEXTURE_2D, 1, channels == 2 ? GL_RG8 : GL_R8, width, height);
        glUniform1i(sampler, unit);
    } else {
        glBindTexture(GL_TEXTURE_2D, texture);
    }
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    if (stride >= 0 && stride % channels == 0) {
        glPixelStorei(GL_UNPACK_ROW_LENGTH, stride / channels);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, format, GL_UNSIGNED_BYTE, data);
        glPixelStorei(GL_UNPACK_ROW_LENGTH, 0);
    } else {
        scratch.resize(row_bytes * height);
        for (int y = 0; y < height; ++y)
            std::memcpy(scratch.data() + size_t(y) * row_bytes, data + ptrdiff_t(y) * stride, row_bytes);
        glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, width, height, format, GL_UNSIGNED_BYTE, scratch.data());
    }
}

struct Uniforms {
    GLint rotations = -1;
    GLint y = -1;
    GLint uv = -1;
    GLint u = -1;
    GLint v = -1;
    GLint external = -1;
    GLint input_size = -1;
    GLint surface_size = -1;
    GLint output_size = -1;
    GLint virtual_height = -1;
    GLint fov = -1;
    GLint lens = -1;
    GLint distortion = -1;
    GLint field_limit = -1;
    GLint row_count = -1;
    GLint full_range = -1;
    GLint kr_kb = -1;
    GLint nv12 = -1;
};

Uniforms uniforms_for(GLuint program) {
    Uniforms u;
    u.rotations = glGetUniformLocation(program, "uRotations");
    u.y = glGetUniformLocation(program, "uY");
    u.uv = glGetUniformLocation(program, "uUV");
    u.u = glGetUniformLocation(program, "uU");
    u.v = glGetUniformLocation(program, "uV");
    u.external = glGetUniformLocation(program, "uExternal");
    u.input_size = glGetUniformLocation(program, "uInputSize");
    u.surface_size = glGetUniformLocation(program, "uSurfaceSize");
    u.output_size = glGetUniformLocation(program, "uOutputSize");
    u.virtual_height = glGetUniformLocation(program, "uVirtualHeight");
    u.fov = glGetUniformLocation(program, "uFov");
    u.lens = glGetUniformLocation(program, "uLens");
    u.distortion = glGetUniformLocation(program, "uDistortion");
    u.field_limit = glGetUniformLocation(program, "uFieldLimit");
    u.row_count = glGetUniformLocation(program, "uRowCount");
    u.full_range = glGetUniformLocation(program, "uFullRange");
    u.kr_kb = glGetUniformLocation(program, "uKrKb");
    u.nv12 = glGetUniformLocation(program, "uNv12");
    return u;
}

} // namespace

struct OpenGLDisplay::Impl {
    struct FrameDeleter {
        void operator()(AVFrame *frame) const { av_frame_free(&frame); }
    };

    VideoSubsystem video;
    SDL_Window *window = nullptr;
    SDL_GLContext context = nullptr;
    EGLDisplay egl_display = EGL_NO_DISPLAY;
    PFNEGLCREATEIMAGEKHRPROC create_image = nullptr;
    PFNEGLDESTROYIMAGEKHRPROC destroy_image = nullptr;
    PFNGLEGLIMAGETARGETTEXTURE2DOESPROC image_to_texture = nullptr;
    std::unique_ptr<AVFrame, FrameDeleter> in_flight_frame;
    bool gpu_in_flight = false;
    GLuint cpu_program = 0;
    GLuint external_program = 0;
    GLuint vertex_array = 0;
    GLuint vertex_buffer = 0;
    GLuint rotation_texture = 0;
    GLuint y_texture = 0;
    GLuint uv_texture = 0;
    GLuint u_texture = 0;
    GLuint v_texture = 0;
    Uniforms cpu_uniforms;
    Uniforms external_uniforms;
    std::vector<float> rotations;
    std::vector<uint8_t> scratch;
    int input_width = 0;
    int input_height = 0;
    int output_width = 0;
    int output_height = 0;
    float lens[4]{};
    float distortion[4]{};
    float virtual_height = 0;
    float field_limit = 0;
    bool modifier_capable = false;
    bool yuv_surface_capable = false;
    bool import_reported = false;
    bool fallback_reported = false;
    std::optional<Clock::time_point> playback_start;
    bool pace_playback = true;

    // Dimensions are fixed by the calibration and valid_nv12 requires linear storage.
    struct CachedImport {
        uint64_t object_size = 0;
        ptrdiff_t y_offset = 0;
        ptrdiff_t y_pitch = 0;
        ptrdiff_t uv_offset = 0;
        ptrdiff_t uv_pitch = 0;
        int color_range = 0;
        int color_space = 0;
        EGLImageKHR image = EGL_NO_IMAGE_KHR;
        GLuint texture = 0;
        uint64_t last_used = 0;
    };
    std::map<std::pair<uint64_t, uint64_t>, CachedImport> imported_frames;
    uint64_t import_serial = 0;
    uint64_t import_cache_hits = 0;
    uint64_t import_cache_misses = 0;
    uint64_t import_cache_evictions = 0;
    GLuint active_external_texture = 0;
    static constexpr size_t import_cache_capacity = 16;

    explicit Impl(const Config &config, bool pace = true) {
        pace_playback = pace;
        input_width = config.input_width;
        input_height = config.input_height;
        output_width = config.output_width;
        output_height = config.output_height;
        lens[0] = float(config.fx);
        lens[1] = float(config.fy);
        lens[2] = float(config.cx);
        lens[3] = float(config.cy);
        std::copy(config.distortion.begin(), config.distortion.end(), distortion);
        virtual_height = float(eis::virtual_height(config));
        field_limit = float(config.field_limit);
        try {
            init();
        } catch (...) {
            cleanup();
            throw;
        }
    }

    ~Impl() { cleanup(); }

    void cleanup() {
        if (context) {
            SDL_GL_MakeCurrent(window, context);
            glFinish();
            in_flight_frame.reset();
            gpu_in_flight = false;
            clear_import_cache();
            if (external_program) glDeleteProgram(external_program);
            if (cpu_program) glDeleteProgram(cpu_program);
            if (vertex_array) glDeleteVertexArrays(1, &vertex_array);
            if (vertex_buffer) glDeleteBuffers(1, &vertex_buffer);
            const GLuint textures[]{rotation_texture, y_texture, uv_texture, u_texture, v_texture};
            glDeleteTextures(5, textures);
            SDL_GL_DeleteContext(context);
            context = nullptr;
        }
        if (window) {
            SDL_DestroyWindow(window);
            window = nullptr;
        }
    }

    void init();
    void set_common_uniforms(GLuint program, const Uniforms &uniforms, int surface_width, int surface_height,
                            const AVFrame &frame, const std::vector<Eigen::Matrix3d> &rows, double fov);
    bool import_frame(const AVFrame &frame);
    void clear_import_cache();
    void destroy_import(CachedImport &entry);
    bool draw(const AVFrame &frame, const std::vector<Eigen::Matrix3d> &rows, double fov, double pts_ms,
                StageTimes *times);
};

void OpenGLDisplay::Impl::init() {
    if (SDL_GL_SetAttribute(SDL_GL_CONTEXT_PROFILE_MASK, SDL_GL_CONTEXT_PROFILE_ES) != 0 ||
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MAJOR_VERSION, 3) != 0 ||
        SDL_GL_SetAttribute(SDL_GL_CONTEXT_MINOR_VERSION, 0) != 0 ||
        SDL_GL_SetAttribute(SDL_GL_DOUBLEBUFFER, 1) != 0)
        throw std::runtime_error(std::string("Set OpenGL ES attributes: ") + SDL_GetError());
    window = SDL_CreateWindow("Gyroflow - OpenGL ES", SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED,
                                output_width, output_height, SDL_WINDOW_OPENGL | SDL_WINDOW_RESIZABLE |
                                SDL_WINDOW_ALLOW_HIGHDPI);
    if (!window)
        throw std::runtime_error(std::string("Create OpenGL window: ") + SDL_GetError());
    context = SDL_GL_CreateContext(window);
    if (!context)
        throw std::runtime_error(std::string("Create OpenGL ES context: ") + SDL_GetError());
    if (SDL_GL_MakeCurrent(window, context) != 0)
        throw std::runtime_error(std::string("Make OpenGL context current: ") + SDL_GetError());
    SDL_GL_SetSwapInterval(0);
    SDL_RaiseWindow(window);

    const auto *renderer = reinterpret_cast<const char *>(glGetString(GL_RENDERER));
    const auto *version = reinterpret_cast<const char *>(glGetString(GL_VERSION));
    if (!renderer || !version)
        throw std::runtime_error("OpenGL ES context returned no renderer or version");
    std::cerr << "OpenGL ES renderer: " << renderer << " (" << version << ")\n";

    bool dma_capable = false;
    egl_display = eglGetCurrentDisplay();
    if (egl_display != EGL_NO_DISPLAY) {
        const char *egl_extensions = eglQueryString(egl_display, EGL_EXTENSIONS);
        const char *gl_extensions = reinterpret_cast<const char *>(glGetString(GL_EXTENSIONS));
        modifier_capable = has_extension(egl_extensions, "EGL_EXT_image_dma_buf_import_modifiers");
        yuv_surface_capable = has_extension(egl_extensions, "EGL_EXT_yuv_surface");
        dma_capable = has_extension(egl_extensions, "EGL_EXT_image_dma_buf_import") &&
                        has_extension(gl_extensions, "GL_OES_EGL_image_external");
        create_image = reinterpret_cast<PFNEGLCREATEIMAGEKHRPROC>(eglGetProcAddress("eglCreateImageKHR"));
        destroy_image = reinterpret_cast<PFNEGLDESTROYIMAGEKHRPROC>(eglGetProcAddress("eglDestroyImageKHR"));
        image_to_texture = reinterpret_cast<PFNGLEGLIMAGETARGETTEXTURE2DOESPROC>(
            SDL_GL_GetProcAddress("glEGLImageTargetTexture2DOES"));
        dma_capable = dma_capable && create_image && destroy_image && image_to_texture;
    }

    cpu_program = make_program(false);
    cpu_uniforms = uniforms_for(cpu_program);
    if (dma_capable) {
        try {
            external_program = make_program(true);
            external_uniforms = uniforms_for(external_program);
        } catch (const std::exception &error) {
            std::cerr << "OpenGL DMA-BUF shader unavailable: " << error.what() << '\n';
        }
    }

    glGenVertexArrays(1, &vertex_array);
    glBindVertexArray(vertex_array);
    if (external_program) {
        const GLfloat triangle[]{-1.0f, -1.0f, 3.0f, -1.0f, -1.0f, 3.0f};
        glGenBuffers(1, &vertex_buffer);
        glBindBuffer(GL_ARRAY_BUFFER, vertex_buffer);
        glBufferData(GL_ARRAY_BUFFER, sizeof(triangle), triangle, GL_STATIC_DRAW);
        const GLint position = glGetAttribLocation(external_program, "aPosition");
        if (position >= 0) {
            glEnableVertexAttribArray(static_cast<GLuint>(position));
            glVertexAttribPointer(static_cast<GLuint>(position), 2, GL_FLOAT, GL_FALSE,
                                    2 * sizeof(GLfloat), nullptr);
        }
    }

    // RGBA32F row matrices must be complete even without float linear filtering.
    glGenTextures(1, &rotation_texture);
    glBindTexture(GL_TEXTURE_2D, rotation_texture);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA32F, 3, input_height, 0, GL_RGBA, GL_FLOAT, nullptr);
    std::cerr << "OpenGL DMA-BUF import: " << (external_program ? "available for NV12" : "unavailable") << '\n';
}

void OpenGLDisplay::Impl::set_common_uniforms(GLuint program, const Uniforms &uniforms, int surface_width,
                                                int surface_height, const AVFrame &frame,
                                                const std::vector<Eigen::Matrix3d> &rows, double fov) {
    rotations.resize(size_t(rows.size()) * 12);
    for (size_t row = 0; row < rows.size(); ++row)
        for (int axis = 0; axis < 3; ++axis)
            for (int col = 0; col < 3; ++col)
                rotations[row * 12 + size_t(axis) * 4 + col] = float(rows[row](axis, col));
    glActiveTexture(GL_TEXTURE0);
    glBindTexture(GL_TEXTURE_2D, rotation_texture);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, 3, static_cast<GLsizei>(rows.size()), GL_RGBA, GL_FLOAT,
                    rotations.data());

    glUseProgram(program);
    glUniform1i(uniforms.rotations, 0);
    glUniform2i(uniforms.input_size, input_width, input_height);
    glUniform2i(uniforms.surface_size, surface_width, surface_height);
    glUniform2f(uniforms.output_size, float(output_width), float(output_height));
    glUniform1f(uniforms.virtual_height, virtual_height);
    glUniform1f(uniforms.fov, float(fov));
    glUniform4fv(uniforms.lens, 1, lens);
    glUniform4fv(uniforms.distortion, 1, distortion);
    glUniform1f(uniforms.field_limit, field_limit);
    glUniform1i(uniforms.row_count, static_cast<GLint>(rows.size()));
    // External textures already supply RGB. Only plane uploads need conversion uniforms.
    if (program == external_program)
        return;

    const bool full_range = frame.color_range == AVCOL_RANGE_JPEG || frame.format == AV_PIX_FMT_YUVJ420P;
    glUniform1i(uniforms.full_range, full_range ? 1 : 0);
    bool hd = frame.colorspace == AVCOL_SPC_BT709 ||
                (frame.colorspace == AVCOL_SPC_UNSPECIFIED && frame.height >= 720);
    float kr = hd ? 0.2126f : 0.299f;
    float kb = hd ? 0.0722f : 0.114f;
    if (frame.colorspace == AVCOL_SPC_BT2020_NCL) {
        kr = 0.2627f;
        kb = 0.0593f;
    }
    glUniform2f(uniforms.kr_kb, kr, kb);
    glUniform1i(uniforms.nv12, frame.format == AV_PIX_FMT_NV12 ? 1 : 0);
}

void OpenGLDisplay::Impl::destroy_import(CachedImport &entry) {
    if (entry.texture) {
        glDeleteTextures(1, &entry.texture);
        entry.texture = 0;
    }
    if (entry.image != EGL_NO_IMAGE_KHR) {
        destroy_image(egl_display, entry.image);
        entry.image = EGL_NO_IMAGE_KHR;
    }
}

void OpenGLDisplay::Impl::clear_import_cache() {
    if (import_reported) {
        std::cerr << "OpenGL DMA-BUF EGLImage cache: hits=" << import_cache_hits
                    << ", imports=" << import_cache_misses << ", evictions=" << import_cache_evictions << '\n';
    }
    for (auto &entry : imported_frames)
        destroy_import(entry.second);
    imported_frames.clear();
    active_external_texture = 0;
}

bool OpenGLDisplay::Impl::import_frame(const AVFrame &frame) {
#ifdef __linux__
    if (!external_program || frame.format != AV_PIX_FMT_DRM_PRIME || !frame.data[0])
        return false;
    const auto &descriptor = *reinterpret_cast<const AVDRMFrameDescriptor *>(frame.data[0]);
    if (!valid_nv12(descriptor, frame.width, frame.height))
        return false;
    const auto &object = descriptor.objects[0];
    struct stat info {};
    if (fstat(object.fd, &info) != 0 || info.st_size <= 0 || uint64_t(info.st_size) < object.size)
        return false;
    wait_for_producer(object.fd);

    const auto &layer = descriptor.layers[0];
    const auto &y = layer.planes[0];
    const auto &uv = layer.planes[1];
    const bool full_range = frame.color_range == AVCOL_RANGE_JPEG;
    EGLint color_space = EGL_ITU_REC601_EXT;
    if (frame.colorspace == AVCOL_SPC_BT2020_NCL || frame.colorspace == AVCOL_SPC_BT2020_CL)
        color_space = EGL_ITU_REC2020_EXT;
    else if (frame.colorspace == AVCOL_SPC_BT709 ||
            (frame.colorspace == AVCOL_SPC_UNSPECIFIED && frame.height >= 720))
        color_space = EGL_ITU_REC709_EXT;
    // An fd number may be recycled for a different decoder allocation.
    const std::pair<uint64_t, uint64_t> key{uint64_t(info.st_dev), uint64_t(info.st_ino)};
    auto cached = imported_frames.find(key);
    if (cached != imported_frames.end()) {
        const auto &entry = cached->second;
        const bool layout_matches = entry.object_size == object.size && entry.y_offset == y.offset &&
                                    entry.y_pitch == y.pitch && entry.uv_offset == uv.offset &&
                                    entry.uv_pitch == uv.pitch &&
                                    entry.color_range == frame.color_range && entry.color_space == frame.colorspace;
        if (layout_matches) {
            ++import_cache_hits;
            cached->second.last_used = ++import_serial;
            active_external_texture = cached->second.texture;
            return true;
        }
        destroy_import(cached->second);
        imported_frames.erase(cached);
    }

    std::vector<EGLint> attributes{
        EGL_WIDTH, frame.width,
        EGL_HEIGHT, frame.height,
        EGL_LINUX_DRM_FOURCC_EXT, static_cast<EGLint>(layer.format),
        EGL_DMA_BUF_PLANE0_FD_EXT, object.fd,
        EGL_DMA_BUF_PLANE0_OFFSET_EXT, static_cast<EGLint>(y.offset),
        EGL_DMA_BUF_PLANE0_PITCH_EXT, static_cast<EGLint>(y.pitch),
        EGL_DMA_BUF_PLANE1_FD_EXT, object.fd,
        EGL_DMA_BUF_PLANE1_OFFSET_EXT, static_cast<EGLint>(uv.offset),
        EGL_DMA_BUF_PLANE1_PITCH_EXT, static_cast<EGLint>(uv.pitch),
    };
    if (yuv_surface_capable) {
        attributes.insert(attributes.end(), {
            EGL_YUV_COLOR_SPACE_HINT_EXT, color_space,
            EGL_SAMPLE_RANGE_HINT_EXT, full_range ? EGL_YUV_FULL_RANGE_EXT : EGL_YUV_NARROW_RANGE_EXT});
    }
    if (modifier_capable) {
        attributes.insert(attributes.end(), {
            EGL_DMA_BUF_PLANE0_MODIFIER_LO_EXT, static_cast<EGLint>(object.format_modifier & 0xffffffffu),
            EGL_DMA_BUF_PLANE0_MODIFIER_HI_EXT, static_cast<EGLint>(object.format_modifier >> 32),
            EGL_DMA_BUF_PLANE1_MODIFIER_LO_EXT, static_cast<EGLint>(object.format_modifier & 0xffffffffu),
            EGL_DMA_BUF_PLANE1_MODIFIER_HI_EXT, static_cast<EGLint>(object.format_modifier >> 32)});
    }
    attributes.push_back(EGL_NONE);
    EGLImageKHR image = create_image(egl_display, EGL_NO_CONTEXT, EGL_LINUX_DMA_BUF_EXT, nullptr,
                                    attributes.data());
    if (image == EGL_NO_IMAGE_KHR)
        return false;
    GLuint texture = 0;
    glGenTextures(1, &texture);
    glBindTexture(GL_TEXTURE_EXTERNAL_OES, texture);
    set_texture_parameters(GL_TEXTURE_EXTERNAL_OES);
    image_to_texture(GL_TEXTURE_EXTERNAL_OES, image);
    const GLenum error = glGetError();
    if (error != GL_NO_ERROR) {
        glDeleteTextures(1, &texture);
        destroy_image(egl_display, image);
        return false;
    }
    if (imported_frames.size() >= import_cache_capacity) {
        auto oldest = std::min_element(imported_frames.begin(), imported_frames.end(), [](const auto &a, const auto &b) {
            return a.second.last_used < b.second.last_used;
        });
        destroy_import(oldest->second);
        imported_frames.erase(oldest);
        ++import_cache_evictions;
    }

    CachedImport entry;
    entry.object_size = object.size;
    entry.y_offset = y.offset;
    entry.y_pitch = y.pitch;
    entry.uv_offset = uv.offset;
    entry.uv_pitch = uv.pitch;
    entry.color_range = frame.color_range;
    entry.color_space = frame.colorspace;
    entry.image = image;
    entry.texture = texture;
    entry.last_used = ++import_serial;
    active_external_texture = texture;
    imported_frames.emplace(key, entry);
    ++import_cache_misses;
    if (!import_reported) {
        std::cerr << "OpenGL input: NV12 DMA-BUF zero-copy (EGLImage cache, max "
                    << import_cache_capacity << " buffers)\n";
        import_reported = true;
    }
    return true;
#else
    (void)frame;
    return false;
#endif
}

bool OpenGLDisplay::Impl::draw(const AVFrame &frame, const std::vector<Eigen::Matrix3d> &rows, double fov,
                                double pts_ms, StageTimes *times) {
    if (frame.width != input_width || frame.height != input_height || rows.empty() ||
        rows.size() > size_t(input_height))
        throw std::runtime_error("Unsupported OpenGL input frame or row matrices");

    // Complete the previous frame before reusing its textures and decoder buffer.
    if (gpu_in_flight) {
        timed(times, Stage::GpuFence, [] { glFinish(); });
        in_flight_frame.reset();
        gpu_in_flight = false;
    }

    const bool external = import_frame(frame);
    const AVFrame *source = &frame;
#ifdef __linux__
    std::optional<MappedDrmFrame> mapped;
    if (!external && frame.format == AV_PIX_FMT_DRM_PRIME) {
        if (!fallback_reported) {
            std::cerr << "OpenGL input: DMA-BUF import unavailable for frame; using mapped upload\n";
            fallback_reported = true;
        }
        mapped.emplace(frame);
        source = &mapped->view();
    }
#endif
    if (!external && source->format != AV_PIX_FMT_NV12 && source->format != AV_PIX_FMT_YUV420P &&
        source->format != AV_PIX_FMT_YUVJ420P)
        throw std::runtime_error("Unsupported OpenGL input pixel format " + std::to_string(source->format));

    const auto offset = std::chrono::duration_cast<Clock::duration>(
        std::chrono::duration<double, std::milli>(pts_ms));
    if (!playback_start)
        playback_start = Clock::now() - offset;
    const auto due = *playback_start + offset;
    if (pace_playback && Clock::now() < due) {
        StageTimer timer(times, Stage::Pace);
        std::this_thread::sleep_until(due);
    }

    int surface_width = 0;
    int surface_height = 0;
    SDL_GL_GetDrawableSize(window, &surface_width, &surface_height);
    if (surface_width <= 0 || surface_height <= 0)
        return video.poll_events();
    glViewport(0, 0, surface_width, surface_height);
    glDisable(GL_BLEND);
    glDisable(GL_DEPTH_TEST);
    glBindVertexArray(vertex_array);

    {
        StageTimer timer(times, Stage::UploadRows);
        if (external) {
            const auto &u = external_uniforms;
            set_common_uniforms(external_program, u, surface_width, surface_height, *source, rows, fov);
            glActiveTexture(GL_TEXTURE5);
            glBindTexture(GL_TEXTURE_EXTERNAL_OES, active_external_texture);
            glUniform1i(u.external, 5);
        } else {
            set_common_uniforms(cpu_program, cpu_uniforms, surface_width, surface_height, *source, rows, fov);
        }
    }

    if (!external) {
        const int chroma_width = (input_width + 1) / 2;
        const int chroma_height = (input_height + 1) / 2;
        {
            StageTimer timer(times, Stage::UploadY);
            upload_plane(y_texture, cpu_uniforms.y, 1, input_width, input_height, 1,
                        source->data[0], source->linesize[0], scratch);
        }
        {
            StageTimer timer(times, Stage::UploadUV);
            if (source->format == AV_PIX_FMT_NV12) {
                upload_plane(uv_texture, cpu_uniforms.uv, 2, chroma_width, chroma_height, 2,
                            source->data[1], source->linesize[1], scratch);
            } else {
                upload_plane(u_texture, cpu_uniforms.u, 3, chroma_width, chroma_height, 1,
                            source->data[1], source->linesize[1], scratch);
                upload_plane(v_texture, cpu_uniforms.v, 4, chroma_width, chroma_height, 1,
                            source->data[2], source->linesize[2], scratch);
            }
        }
    }

    glDrawArrays(GL_TRIANGLES, 0, 3);

    const GLenum draw_error = glGetError();
    if (draw_error != GL_NO_ERROR)
        throw std::runtime_error("OpenGL draw failed with error " + std::to_string(draw_error));

    if (external) {
        in_flight_frame.reset(av_frame_clone(&frame));
        if (!in_flight_frame)
            throw std::bad_alloc();
    }
    gpu_in_flight = true;
    {
        StageTimer timer(times, Stage::Present);
        SDL_GL_SwapWindow(window);
    }
    return video.poll_events();
}

OpenGLDisplay::OpenGLDisplay(const Config &config, bool pace_playback)
    : impl(std::make_unique<Impl>(config, pace_playback)) {}

OpenGLDisplay::~OpenGLDisplay() = default;

bool OpenGLDisplay::supports_dma_buf() const { return impl->external_program != 0; }

bool OpenGLDisplay::is_open() { return impl->video.poll_events(); }

bool OpenGLDisplay::present(const AVFrame &source, const std::vector<Eigen::Matrix3d> &rows, double fov,
                            double pts_ms, StageTimes *times) {
    return impl->draw(source, rows, fov, pts_ms, times);
}

} // namespace eis
