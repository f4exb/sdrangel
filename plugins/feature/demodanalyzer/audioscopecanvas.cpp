///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Donald Chitester                                            //
//                                                                               //
// This program is free software; you can redistribute it and/or modify          //
// it under the terms of the GNU General Public License as published by          //
// the Free Software Foundation as version 3 of the License, or                  //
// (at your option) any later version.                                           //
///////////////////////////////////////////////////////////////////////////////////

#include <QByteArray>
#include <QNativeGestureEvent>
#include <QOpenGLContext>
#include <QOpenGLShaderProgram>
#include <QSurfaceFormat>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include <vector>

#include "audioscopecanvas.h"

// Not in the OpenGL ES 2 headers Qt may be built with (it is in ES 3, which the scope requires)
#ifndef GL_RGBA8
#define GL_RGBA8 0x8058
#endif

// The shaders' GLSL version: 3.30 on desktop OpenGL, ES 3.00 on OpenGL ES (e.g. Qt built for GLES on Linux aarch64)
static QByteArray shaderSource(const char *body)
{
    const QOpenGLContext *ctx = QOpenGLContext::currentContext();
    QByteArray src = (ctx && ctx->isOpenGLES()) ? "#version 300 es\nprecision highp float;\n" : "#version 330 core\n";
    return src + body;
}

static const char* kLineVertexShader =
    "layout(location=0) in vec2 aPos;\n"
    "void main() { gl_Position = vec4(aPos, 0.0, 1.0); }\n";

static const char* kLineFragmentShader =
    "uniform vec4 uColor;\n"
    "out vec4 fColor;\n"
    "void main() { fColor = uColor; }\n";

static const char* kTexVertexShader =
    "layout(location=0) in vec2 aPos;\n"
    "out vec2 vUv;\n"
    "void main() { vUv = aPos * 0.5 + 0.5; gl_Position = vec4(aPos, 0.0, 1.0); }\n";

static const char* kTexFragmentShader =
    "uniform sampler2D uTex;\n"
    "in vec2 vUv;\n"
    "out vec4 fColor;\n"
    "void main() { fColor = vec4(texture(uTex, vUv).rgb, 1.0); }\n";

AudioScopeCanvas::AudioScopeCanvas(QWidget *parent) :
    QOpenGLWidget(parent),
    m_lineProg(nullptr),
    m_texProg(nullptr),
    m_fbo(0),
    m_fboTex(0),
    m_quadVao(0),
    m_quadVbo(0),
    m_traceVao(0),
    m_traceVbo(0),
    m_gridVao(0),
    m_gridVbo(0),
    m_gridCount(0),
    m_gridDirty(true),
    m_fbW(0),
    m_fbH(0),
    m_clearRequested(true),
    m_zoom(2.0),
    m_mode(0),
    m_decayRate(50),
    m_smooth(true),
    m_lastPaintNs(-1)
{
    setObjectName("audioScopeCanvas");
    setWindowTitle(tr("Scope"));
    setMinimumSize(64, 64);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setFocusPolicy(Qt::StrongFocus);

    // The scope needs ES 3.0 context
    if (QOpenGLContext::openGLModuleType() == QOpenGLContext::LibGLES)
    {
        QSurfaceFormat fmt = format();
        fmt.setVersion(3, 0);
        setFormat(fmt);
    }

    m_paintClock.start();
}

QSize AudioScopeCanvas::sizeHint() const
{
    return QSize(420, 300);
}

QSize AudioScopeCanvas::minimumSizeHint() const
{
    return QSize(64, 64);
}

AudioScopeCanvas::~AudioScopeCanvas()
{
    if (context()) {
        makeCurrent();
        cleanup();
        doneCurrent();
    }
}

void AudioScopeCanvas::cleanup()
{
    if (m_fbo) glDeleteFramebuffers(1, &m_fbo);
    if (m_fboTex) glDeleteTextures(1, &m_fboTex);
    if (m_quadVbo) glDeleteBuffers(1, &m_quadVbo);
    if (m_quadVao) glDeleteVertexArrays(1, &m_quadVao);
    if (m_traceVbo) glDeleteBuffers(1, &m_traceVbo);
    if (m_traceVao) glDeleteVertexArrays(1, &m_traceVao);
    if (m_gridVbo) glDeleteBuffers(1, &m_gridVbo);
    if (m_gridVao) glDeleteVertexArrays(1, &m_gridVao);
    delete m_lineProg;
    delete m_texProg;
    m_lineProg = nullptr;
    m_texProg = nullptr;
}

void AudioScopeCanvas::initializeGL()
{
    // Check the context the scope got: OpenGL 3.3 or OpenGL ES 3.0. Without the shader programs, paintGL() only clears
    const QSurfaceFormat fmt = context()->format();
    const bool supported = context()->isOpenGLES() ? (fmt.majorVersion() >= 3) : (fmt.version() >= qMakePair(3, 3));

    if (!supported)
    {
        qWarning("AudioScope: needs OpenGL 3.3 or OpenGL ES 3.0, but got OpenGL%s %d.%d: the scope is disabled",
            context()->isOpenGLES() ? " ES" : "", fmt.majorVersion(), fmt.minorVersion());
        return;
    }

    initializeOpenGLFunctions();

    m_lineProg = new QOpenGLShaderProgram(this);
    if (!m_lineProg->addShaderFromSourceCode(QOpenGLShader::Vertex, shaderSource(kLineVertexShader))) {
        qWarning() << "AudioScope: line vertex shader: " << m_lineProg->log();
    }
    if (!m_lineProg->addShaderFromSourceCode(QOpenGLShader::Fragment, shaderSource(kLineFragmentShader))) {
        qWarning() << "AudioScope: line fragment shader: " << m_lineProg->log();
    }
    if (!m_lineProg->link()) {
        qWarning() << "AudioScope: line shader link: " << m_lineProg->log();
    }

    m_texProg = new QOpenGLShaderProgram(this);
    if (!m_texProg->addShaderFromSourceCode(QOpenGLShader::Vertex, shaderSource(kTexVertexShader))) {
        qWarning() << "AudioScope: texture vertex shader: " << m_texProg->log();
    }
    if (!m_texProg->addShaderFromSourceCode(QOpenGLShader::Fragment, shaderSource(kTexFragmentShader))) {
        qWarning() << "AudioScope: texture fragment shader: " << m_texProg->log();
    }
    if (!m_texProg->link()) {
        qWarning() << "AudioScope: texture shader link: " << m_texProg->log();
    }

    const float quad[] = {
        -1.0f, -1.0f,  1.0f, -1.0f, -1.0f,  1.0f,
        -1.0f,  1.0f,  1.0f, -1.0f,  1.0f,  1.0f
    };
    glGenVertexArrays(1, &m_quadVao);
    glGenBuffers(1, &m_quadVbo);
    glBindVertexArray(m_quadVao);
    glBindBuffer(GL_ARRAY_BUFFER, m_quadVbo);
    glBufferData(GL_ARRAY_BUFFER, sizeof(quad), quad, GL_STATIC_DRAW);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    glBindVertexArray(0);

    glGenVertexArrays(1, &m_traceVao);
    glGenBuffers(1, &m_traceVbo);
    glBindVertexArray(m_traceVao);
    glBindBuffer(GL_ARRAY_BUFFER, m_traceVbo);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    glBindVertexArray(0);

    glGenVertexArrays(1, &m_gridVao);
    glGenBuffers(1, &m_gridVbo);
    glBindVertexArray(m_gridVao);
    glBindBuffer(GL_ARRAY_BUFFER, m_gridVbo);
    glEnableVertexAttribArray(0);
    glVertexAttribPointer(0, 2, GL_FLOAT, GL_FALSE, 0, nullptr);
    glBindVertexArray(0);

    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);
}

void AudioScopeCanvas::resizeGL(int w, int h)
{
    Q_UNUSED(w);
    Q_UNUSED(h);
    m_gridDirty = true;
}

void AudioScopeCanvas::ensureFbo()
{
    const double dpr = devicePixelRatioF();
    const int nw = std::max(1, (int) std::lround(width() * dpr));
    const int nh = std::max(1, (int) std::lround(height() * dpr));
    if ((m_fbo != 0) && (nw == m_fbW) && (nh == m_fbH)) {
        return;
    }
    if (m_fbo) glDeleteFramebuffers(1, &m_fbo);
    if (m_fboTex) glDeleteTextures(1, &m_fboTex);
    m_fbo = 0;
    m_fboTex = 0;
    m_fbW = nw;
    m_fbH = nh;
    glGenTextures(1, &m_fboTex);
    glBindTexture(GL_TEXTURE_2D, m_fboTex);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA8, m_fbW, m_fbH, 0, GL_RGBA, GL_UNSIGNED_BYTE, nullptr);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    glBindTexture(GL_TEXTURE_2D, 0);
    glGenFramebuffers(1, &m_fbo);
    glBindFramebuffer(GL_FRAMEBUFFER, m_fbo);
    glFramebufferTexture2D(GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, m_fboTex, 0);
    glViewport(0, 0, m_fbW, m_fbH);
    glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);
    glBindFramebuffer(GL_FRAMEBUFFER, defaultFramebufferObject());
    m_gridDirty = true;
}

void AudioScopeCanvas::buildGrid()
{
    const float aspect = (m_fbH > 0) ? (float) m_fbW / (float) m_fbH : 1.0f;
    const float rx = (aspect >= 1.0f) ? (0.88f / aspect) : 0.88f;
    const float ry = (aspect >= 1.0f) ? 0.88f : (0.88f * aspect);
    std::vector<float> verts;
    verts.push_back(-rx * 1.05f); verts.push_back(0.0f);
    verts.push_back( rx * 1.05f); verts.push_back(0.0f);
    verts.push_back(0.0f); verts.push_back(-ry * 1.05f);
    verts.push_back(0.0f); verts.push_back( ry * 1.05f);
    const int segs = 96;
    for (float f : {0.25f, 0.5f, 0.75f, 1.0f}) {
        for (int i = 0; i < segs; i++) {
            const double a0 = 2.0 * 3.14159265358979323846 * i / segs;
            const double a1 = 2.0 * 3.14159265358979323846 * (i + 1) / segs;
            verts.push_back((float) (std::cos(a0) * rx * f));
            verts.push_back((float) (std::sin(a0) * ry * f));
            verts.push_back((float) (std::cos(a1) * rx * f));
            verts.push_back((float) (std::sin(a1) * ry * f));
        }
    }
    m_gridCount = (int) (verts.size() / 2);
    glBindBuffer(GL_ARRAY_BUFFER, m_gridVbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr) (verts.size() * sizeof(float)), verts.data(), GL_DYNAMIC_DRAW);
    m_gridDirty = false;
}

void AudioScopeCanvas::drawTraceIntoFbo()
{
    if (m_pendingSegments.isEmpty()) {
        return;
    }
    const float aspect = (m_fbH > 0) ? (float) m_fbW / (float) m_fbH : 1.0f;
    const float rx = (aspect >= 1.0f) ? (0.88f / aspect) : 0.88f;
    const float ry = (aspect >= 1.0f) ? 0.88f : (0.88f * aspect);
    const float sx = rx * (float) m_zoom;
    const float sy = ry * (float) m_zoom;
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    m_lineProg->bind();
    m_lineProg->setUniformValue("uColor", QVector4D(0.42f, 0.95f, 0.62f, 1.0f));
    glBindVertexArray(m_traceVao);
    std::vector<float> verts;
    for (const QVector<QPointF>& segment : m_pendingSegments) {
        if (segment.size() < 2) {
            continue;
        }
        verts.clear();
        if (m_smooth) {
            const int n = segment.size();
            const int subdiv = (n > 2048) ? 8 : 16;
            verts.reserve((size_t) (n - 1) * subdiv * 2 + 2);
            auto knot = [](double t, const QPointF& a, const QPointF& b) {
                const double d = std::hypot(b.x() - a.x(), b.y() - a.y());
                return t + std::sqrt(std::max(d, 1.0e-9));
            };
            for (int i = 0; i < n - 1; i++) {
                const QPointF& p0 = segment.at(i > 0 ? i - 1 : 0);
                const QPointF& p1 = segment.at(i);
                const QPointF& p2 = segment.at(i + 1);
                const QPointF& p3 = segment.at(i + 2 < n ? i + 2 : n - 1);
                const double t0 = 0.0;
                const double t1 = knot(t0, p0, p1);
                const double t2 = knot(t1, p1, p2);
                const double t3 = knot(t2, p2, p3);
                for (int k = 0; k < subdiv; k++) {
                    const double u = t1 + (t2 - t1) * (double) k / (double) subdiv;
                    // Centripetal Catmull-Rom (Barry-Goldman evaluation)
                    const double w10 = (t1 - u) / (t1 - t0);
                    const double w11 = (u - t0) / (t1 - t0);
                    const double w20 = (t2 - u) / (t2 - t1);
                    const double w21 = (u - t1) / (t2 - t1);
                    const double w30 = (t3 - u) / (t3 - t2);
                    const double w31 = (u - t2) / (t3 - t2);
                    const QPointF a1 = p0 * w10 + p1 * w11;
                    const QPointF a2 = p1 * w20 + p2 * w21;
                    const QPointF a3 = p2 * w30 + p3 * w31;
                    const double wb10 = (t2 - u) / (t2 - t0);
                    const double wb11 = (u - t0) / (t2 - t0);
                    const double wb20 = (t3 - u) / (t3 - t1);
                    const double wb21 = (u - t1) / (t3 - t1);
                    const QPointF b1 = a1 * wb10 + a2 * wb11;
                    const QPointF b2 = a2 * wb20 + a3 * wb21;
                    const double wc0 = (t2 - u) / (t2 - t1);
                    const double wc1 = (u - t1) / (t2 - t1);
                    const QPointF c = b1 * wc0 + b2 * wc1;
                    verts.push_back((float) c.x() * sx);
                    verts.push_back((float) c.y() * sy);
                }
            }
            const QPointF& last = segment.constLast();
            verts.push_back((float) last.x() * sx);
            verts.push_back((float) last.y() * sy);
        } else {
            verts.reserve((size_t) segment.size() * 2);
            for (const QPointF& p : segment) {
                verts.push_back((float) p.x() * sx);
                verts.push_back((float) p.y() * sy);
            }
        }
        glBindBuffer(GL_ARRAY_BUFFER, m_traceVbo);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr) (verts.size() * sizeof(float)), verts.data(), GL_DYNAMIC_DRAW);
        glDrawArrays(GL_LINE_STRIP, 0, (GLsizei) (verts.size() / 2));
    }
    glBindVertexArray(0);
    m_pendingSegments.clear();
}

void AudioScopeCanvas::paintGL()
{
    if (!m_lineProg || !m_texProg)
    {
        // No usable context (see initializeGL()): just the background, with OpenGL ES 2.0's calls
        QOpenGLFunctions *f = context()->functions();
        f->glClearColor(0.039f, 0.055f, 0.071f, 1.0f);
        f->glClear(GL_COLOR_BUFFER_BIT);
        return;
    }
    ensureFbo();
    glBindFramebuffer(GL_FRAMEBUFFER, m_fbo);
    glViewport(0, 0, m_fbW, m_fbH);
    glDisable(GL_DEPTH_TEST);
    glDisable(GL_CULL_FACE);

    const qint64 nowNs = m_paintClock.nsecsElapsed();
    const double dt = (m_lastPaintNs >= 0) ? qBound(0.0, (nowNs - m_lastPaintNs) * 1e-9, 3600.0) : 0.0;
    m_lastPaintNs = nowNs;

    if (m_clearRequested) {
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        m_clearRequested = false;
    } else if (dt > 0.0) {
        // Decay brightness exponentially: dst *= exp(-decayRate * dt).
        // Pixels fade to zero and stay zero, so old segments disappear by decay only.
        const float fade = (float) std::exp(-(double) m_decayRate * dt);
        glEnable(GL_BLEND);
        glBlendFunc(GL_ZERO, GL_SRC_COLOR);
        m_lineProg->bind();
        m_lineProg->setUniformValue("uColor", QVector4D(fade, fade, fade, fade));
        glBindVertexArray(m_quadVao);
        glDrawArrays(GL_TRIANGLES, 0, 6);
        glBindVertexArray(0);
    }
    drawTraceIntoFbo();

    glBindFramebuffer(GL_FRAMEBUFFER, defaultFramebufferObject());
    glViewport(0, 0, m_fbW, m_fbH);
    glDisable(GL_BLEND);
    glClearColor(0.039f, 0.055f, 0.071f, 1.0f);
    glClear(GL_COLOR_BUFFER_BIT);

    if (m_gridDirty) {
        buildGrid();
    }
    if (m_gridCount > 0) {
        m_lineProg->bind();
        m_lineProg->setUniformValue("uColor", QVector4D(0.13f, 0.17f, 0.21f, 1.0f));
        glBindVertexArray(m_gridVao);
        glDrawArrays(GL_LINES, 0, m_gridCount);
        glBindVertexArray(0);
    }

    if (m_fboTex) {
        glEnable(GL_BLEND);
        glBlendFunc(GL_ONE, GL_ONE);
        m_texProg->bind();
        glActiveTexture(GL_TEXTURE0);
        glBindTexture(GL_TEXTURE_2D, m_fboTex);
        m_texProg->setUniformValue("uTex", 0);
        glBindVertexArray(m_quadVao);
        glDrawArrays(GL_TRIANGLES, 0, 6);
        glBindVertexArray(0);
        glBindTexture(GL_TEXTURE_2D, 0);
        glDisable(GL_BLEND);
    }
}

void AudioScopeCanvas::addSegments(const QVector<QVector<QPointF>>& segments)
{
    if (segments.isEmpty()) {
        return;
    }
    m_pendingSegments += segments;
    update();
}

void AudioScopeCanvas::clearTrace()
{
    m_pendingSegments.clear();
    m_clearRequested = true;
    update();
}

void AudioScopeCanvas::setView(double zoom, int mode, int decayRate, bool smooth)
{
    m_zoom = zoom;
    m_mode = mode;
    m_decayRate = std::max(1, decayRate);
    m_smooth = smooth;
    update();
}

void AudioScopeCanvas::wheelEvent(QWheelEvent *event)
{
    double delta = 0.0;
    if (event->angleDelta().y() != 0) {
        delta = event->angleDelta().y() / 120.0;
    } else if (event->pixelDelta().y() != 0) {
        delta = event->pixelDelta().y() / 30.0;
    }
    if (delta != 0.0) {
        const double zoom = qBound(0.25, m_zoom * std::pow(1.25, delta), 8.0);
        Q_EMIT zoomRequested(zoom);
        event->accept();
    } else {
        QOpenGLWidget::wheelEvent(event);
    }
}

bool AudioScopeCanvas::event(QEvent *event)
{
    if (event->type() == QEvent::NativeGesture) {
        QNativeGestureEvent *gesture = static_cast<QNativeGestureEvent*>(event);
        if (gesture->gestureType() == Qt::ZoomNativeGesture) {
            const double zoom = qBound(0.25, m_zoom * (1.0 + gesture->value()), 8.0);
            Q_EMIT zoomRequested(zoom);
            return true;
        }
    }
    return QOpenGLWidget::event(event);
}
