///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Donald Chitester                                            //
//                                                                               //
// This program is free software; you can redistribute it and/or modify          //
// it under the terms of the GNU General Public License as published by          //
// the Free Software Foundation as version 3 of the License, or                  //
// (at your option) any later version.                                           //
///////////////////////////////////////////////////////////////////////////////////

#include <QComboBox>
#include <QDoubleSpinBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QNativeGestureEvent>
#include <QOpenGLContext>
#include <QOpenGLShaderProgram>
#include <QSignalBlocker>
#include <QSlider>
#include <QSpinBox>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <algorithm>
#include <cmath>
#include <vector>

#include "feature/featureuiset.h"

#include "bfmlissajous.h"
#include "bfmlissajousgui.h"

static const char* kLineVertexShader =
    "#version 330 core\n"
    "layout(location=0) in vec2 aPos;\n"
    "void main() { gl_Position = vec4(aPos, 0.0, 1.0); }\n";

static const char* kLineFragmentShader =
    "#version 330 core\n"
    "uniform vec4 uColor;\n"
    "out vec4 fColor;\n"
    "void main() { fColor = uColor; }\n";

static const char* kTexVertexShader =
    "#version 330 core\n"
    "layout(location=0) in vec2 aPos;\n"
    "out vec2 vUv;\n"
    "void main() { vUv = aPos * 0.5 + 0.5; gl_Position = vec4(aPos, 0.0, 1.0); }\n";

static const char* kTexFragmentShader =
    "#version 330 core\n"
    "uniform sampler2D uTex;\n"
    "in vec2 vUv;\n"
    "out vec4 fColor;\n"
    "void main() { fColor = vec4(texture(uTex, vUv).rgb, 1.0); }\n";

LissajousCanvas::LissajousCanvas(QWidget *parent) :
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
    m_lastPaintNs(-1)
{
    setObjectName("lissajousCanvas");
    setWindowTitle(tr("Scope"));
    setMinimumSize(64, 64);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setFocusPolicy(Qt::StrongFocus);
    m_paintClock.start();
}

QSize LissajousCanvas::sizeHint() const
{
    return QSize(420, 300);
}

QSize LissajousCanvas::minimumSizeHint() const
{
    return QSize(64, 64);
}

LissajousCanvas::~LissajousCanvas()
{
    if (context()) {
        makeCurrent();
        cleanup();
        doneCurrent();
    }
}

void LissajousCanvas::cleanup()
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

void LissajousCanvas::initializeGL()
{
    initializeOpenGLFunctions();

    m_lineProg = new QOpenGLShaderProgram(this);
    if (!m_lineProg->addShaderFromSourceCode(QOpenGLShader::Vertex, kLineVertexShader)) {
        qWarning() << "BFMLissajous: line vertex shader: " << m_lineProg->log();
    }
    if (!m_lineProg->addShaderFromSourceCode(QOpenGLShader::Fragment, kLineFragmentShader)) {
        qWarning() << "BFMLissajous: line fragment shader: " << m_lineProg->log();
    }
    if (!m_lineProg->link()) {
        qWarning() << "BFMLissajous: line shader link: " << m_lineProg->log();
    }

    m_texProg = new QOpenGLShaderProgram(this);
    if (!m_texProg->addShaderFromSourceCode(QOpenGLShader::Vertex, kTexVertexShader)) {
        qWarning() << "BFMLissajous: texture vertex shader: " << m_texProg->log();
    }
    if (!m_texProg->addShaderFromSourceCode(QOpenGLShader::Fragment, kTexFragmentShader)) {
        qWarning() << "BFMLissajous: texture fragment shader: " << m_texProg->log();
    }
    if (!m_texProg->link()) {
        qWarning() << "BFMLissajous: texture shader link: " << m_texProg->log();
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

void LissajousCanvas::resizeGL(int w, int h)
{
    Q_UNUSED(w);
    Q_UNUSED(h);
    m_gridDirty = true;
}

void LissajousCanvas::ensureFbo()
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

void LissajousCanvas::buildGrid()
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

void LissajousCanvas::drawTraceIntoFbo()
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
        verts.reserve((size_t) segment.size() * 2);
        for (const QPointF& p : segment) {
            verts.push_back((float) p.x() * sx);
            verts.push_back((float) p.y() * sy);
        }
        glBindBuffer(GL_ARRAY_BUFFER, m_traceVbo);
        glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr) (verts.size() * sizeof(float)), verts.data(), GL_DYNAMIC_DRAW);
        glDrawArrays(GL_LINE_STRIP, 0, (GLsizei) segment.size());
    }
    glBindVertexArray(0);
    m_pendingSegments.clear();
}

void LissajousCanvas::paintGL()
{
    if (!m_lineProg || !m_texProg) {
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

void LissajousCanvas::addSegments(const QVector<QVector<QPointF>>& segments)
{
    if (segments.isEmpty()) {
        return;
    }
    m_pendingSegments += segments;
    update();
}

void LissajousCanvas::clearTrace()
{
    m_pendingSegments.clear();
    m_clearRequested = true;
    update();
}

void LissajousCanvas::setView(double zoom, int mode, int decayRate)
{
    m_zoom = zoom;
    m_mode = mode;
    m_decayRate = std::max(1, decayRate);
    update();
}

void LissajousCanvas::wheelEvent(QWheelEvent *event)
{
    double delta = 0.0;
    if (event->angleDelta().y() != 0) {
        delta = event->angleDelta().y() / 120.0;
    } else if (event->pixelDelta().y() != 0) {
        delta = event->pixelDelta().y() / 30.0;
    }
    if (delta != 0.0) {
        const double zoom = qBound(0.25, m_zoom * std::pow(1.25, delta), 8.0);
        emit zoomRequested(zoom);
        event->accept();
    } else {
        QOpenGLWidget::wheelEvent(event);
    }
}

bool LissajousCanvas::event(QEvent *event)
{
    if (event->type() == QEvent::NativeGesture) {
        QNativeGestureEvent *gesture = static_cast<QNativeGestureEvent*>(event);
        if (gesture->gestureType() == Qt::ZoomNativeGesture) {
            const double zoom = qBound(0.25, m_zoom * (1.0 + gesture->value()), 8.0);
            emit zoomRequested(zoom);
            return true;
        }
    }
    return QOpenGLWidget::event(event);
}

BFMLissajousGUI* BFMLissajousGUI::create(PluginAPI* pluginAPI, FeatureUISet *featureUISet, Feature *feature)
{
    return new BFMLissajousGUI(pluginAPI, featureUISet, feature);
}

void BFMLissajousGUI::destroy()
{
    delete this;
}

BFMLissajousGUI::BFMLissajousGUI(PluginAPI* pluginAPI, FeatureUISet *featureUISet, Feature *feature, QWidget* parent) :
    FeatureGUI(parent),
    m_pluginAPI(pluginAPI),
    m_featureUISet(featureUISet),
    m_bfmLissajous(reinterpret_cast<BFMLissajous*>(feature)),
    m_doApplySettings(true),
    m_selectedChannel(nullptr),
    m_channels(nullptr),
    m_mode(nullptr),
    m_zoom(nullptr),
    m_decaySlider(nullptr),
    m_decayLabel(nullptr),
    m_segmentLength(nullptr),
    m_granularity(nullptr),
    m_canvas(nullptr),
    m_sampleRate(48000)
{
    m_feature = feature;
    setAttribute(Qt::WA_DeleteOnClose, true);
    setWindowTitle(m_settings.m_title);
    setTitle(m_settings.m_title);
    m_helpURL = "plugins/feature/bfmlissajous/readme.md";
    m_settings.setRollupState(&m_rollupState);
    m_bfmLissajous->setMessageQueueToGUI(&m_inputMessageQueue);

    connect(&m_inputMessageQueue, &MessageQueue::messageEnqueued, this, &BFMLissajousGUI::handleInputMessages);
    connect(m_bfmLissajous, &Feature::stateChanged, this, &BFMLissajousGUI::updateStatus);
    connect(&m_rollupContents, &RollupContents::widgetRolled, this, &BFMLissajousGUI::onWidgetRolled);
    connect(&m_timer, &QTimer::timeout, this, &BFMLissajousGUI::updatePlot);
    m_timer.setInterval(33);

    QWidget *settingsWidget = new QWidget(&m_rollupContents);
    settingsWidget->setObjectName("settingsWidget");
    settingsWidget->setWindowTitle(tr("Settings"));
    settingsWidget->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    QVBoxLayout *vl = new QVBoxLayout(settingsWidget);
    vl->setContentsMargins(2, 2, 2, 2);
    vl->setSpacing(3);

    QHBoxLayout *row1 = new QHBoxLayout();
    row1->setContentsMargins(0, 0, 0, 0);
    row1->setSpacing(4);
    row1->addWidget(new QLabel("BFM", settingsWidget));
    m_channels = new QComboBox(settingsWidget);
    m_channels->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    m_channels->setMinimumContentsLength(6);
    m_channels->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_channels->setToolTip("BFM demodulator channel to monitor");
    row1->addWidget(m_channels, 1);
    row1->addSpacing(4);
    row1->addWidget(new QLabel("Mode", settingsWidget));
    m_mode = new QComboBox(settingsWidget);
    m_mode->addItem("L / R");
    m_mode->addItem("90° Hilbert");
    m_mode->setToolTip("L/R: X=left, Y=right. 90°: X=mid (L+R)/2, Y=90° phase-shifted mid via a constant-phase Hilbert FIR over the audio band.");
    row1->addWidget(m_mode);
    vl->addLayout(row1);

    QHBoxLayout *row2 = new QHBoxLayout();
    row2->setContentsMargins(0, 0, 0, 0);
    row2->setSpacing(4);
    row2->addWidget(new QLabel("Zoom", settingsWidget));
    m_zoom = new QDoubleSpinBox(settingsWidget);
    m_zoom->setRange(0.25, 8.0);
    m_zoom->setSingleStep(0.25);
    m_zoom->setDecimals(2);
    m_zoom->setValue(2.0);
    m_zoom->setFixedWidth(64);
    m_zoom->setToolTip("Trace magnification (mouse wheel / two-finger drag on the scope also zooms)");
    row2->addWidget(m_zoom);
    row2->addSpacing(4);
    row2->addWidget(new QLabel("Decay", settingsWidget));
    m_decaySlider = new QSlider(Qt::Horizontal, settingsWidget);
    m_decaySlider->setRange(2, 98);
    m_decaySlider->setSingleStep(1);
    m_decaySlider->setPageStep(10);
    m_decaySlider->setValue(50);
    m_decaySlider->setMinimumWidth(60);
    m_decaySlider->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_decaySlider->setToolTip("Brightness decay rate in s^-1: segments fade exponentially to zero and are only gone when dark. 50 s^-1 = 20 ms time constant (human retinal persistence at laser-show scan rates).");
    row2->addWidget(m_decaySlider, 1);
    m_decayLabel = new QLabel("50 /s", settingsWidget);
    m_decayLabel->setMinimumWidth(44);
    m_decayLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    row2->addWidget(m_decayLabel);
    vl->addLayout(row2);

    QHBoxLayout *row3 = new QHBoxLayout();
    row3->setContentsMargins(0, 0, 0, 0);
    row3->setSpacing(4);
    row3->addWidget(new QLabel("Length", settingsWidget));
    m_segmentLength = new QSpinBox(settingsWidget);
    m_segmentLength->setRange(128, 4096);
    m_segmentLength->setSingleStep(128);
    m_segmentLength->setValue(1024);
    m_segmentLength->setSuffix(" smp");
    m_segmentLength->setFixedWidth(100);
    m_segmentLength->setToolTip("Trace segment length in audio samples (128..4096; 1024 = 21 ms at 48 kHz)");
    row3->addWidget(m_segmentLength);
    row3->addSpacing(4);
    row3->addWidget(new QLabel("Granularity", settingsWidget));
    m_granularity = new QSpinBox(settingsWidget);
    m_granularity->setRange(1, 32);
    m_granularity->setSingleStep(1);
    m_granularity->setValue(1);
    m_granularity->setSuffix(" smp");
    m_granularity->setFixedWidth(78);
    m_granularity->setToolTip("Draw one point every N audio samples: 1 = every sample (finest line segments), higher = coarser with fewer segments");
    row3->addWidget(m_granularity);
    row3->addStretch(1);
    vl->addLayout(row3);

    m_canvas = new LissajousCanvas(&m_rollupContents);
    m_rollupContents.arrangeRollups();
    sizeToContents();

    connect(m_channels, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &BFMLissajousGUI::onChannelChanged);
    connect(m_mode, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &BFMLissajousGUI::onModeChanged);
    connect(m_zoom, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, &BFMLissajousGUI::onZoomChanged);
    connect(m_decaySlider, &QSlider::valueChanged, this, &BFMLissajousGUI::onDecayChanged);
    connect(m_segmentLength, QOverload<int>::of(&QSpinBox::valueChanged), this, &BFMLissajousGUI::onSegmentLengthChanged);
    connect(m_granularity, QOverload<int>::of(&QSpinBox::valueChanged), this, &BFMLissajousGUI::onGranularityChanged);
    connect(m_canvas, &LissajousCanvas::zoomRequested, m_zoom, &QDoubleSpinBox::setValue);

    displaySettings();
    m_timer.start();
    m_bfmLissajous->getAvailableChannelsReport();
    updateStatus();
}

BFMLissajousGUI::~BFMLissajousGUI()
{
    m_timer.stop();
}

void BFMLissajousGUI::blockApplySettings(bool block)
{
    m_doApplySettings = !block;
}

void BFMLissajousGUI::setWorkspaceIndex(int index)
{
    m_settings.m_workspaceIndex = index;
    m_feature->setWorkspaceIndex(index);
}

void BFMLissajousGUI::displaySettings()
{
    if (m_mode) {
        const QSignalBlocker b(m_mode);
        m_mode->setCurrentIndex(qBound(0, m_settings.m_mode, 1));
    }
    if (m_zoom) {
        const QSignalBlocker b(m_zoom);
        m_zoom->setValue(qBound(0.25, m_settings.m_zoom, 8.0));
    }
    if (m_decaySlider) {
        const QSignalBlocker b(m_decaySlider);
        const int rate = qBound(2, m_settings.m_decayRate, 98);
        m_decaySlider->setValue(rate);
        if (m_decayLabel) m_decayLabel->setText(QString("%1 /s").arg(rate));
    }
    if (m_segmentLength) {
        const QSignalBlocker b(m_segmentLength);
        m_segmentLength->setValue(qBound(128, m_settings.m_segmentSamples, 4096));
    }
    if (m_granularity) {
        const QSignalBlocker b(m_granularity);
        m_granularity->setValue(qBound(1, m_settings.m_granularity, 32));
    }
    const QSignalBlocker bc(m_channels);
    for (int i = 0; i < m_availableChannels.size(); i++) {
        if (m_availableChannels[i].getLongId() == m_settings.m_selectedChannel) {
            m_channels->setCurrentIndex(i);
            break;
        }
    }
    if (m_canvas) {
        m_canvas->setView(m_settings.m_zoom, m_settings.m_mode, m_settings.m_decayRate);
    }
}

void BFMLissajousGUI::resetToDefaults()
{
    m_settings.resetToDefaults();
    displaySettings();
    if (m_canvas) m_canvas->clearTrace();
    applySettings(true);
    m_bfmLissajous->getAvailableChannelsReport();
}

QByteArray BFMLissajousGUI::serialize() const
{
    return m_settings.serialize();
}

bool BFMLissajousGUI::deserialize(const QByteArray& data)
{
    if (m_settings.deserialize(data)) {
        m_feature->setWorkspaceIndex(m_settings.m_workspaceIndex);
        const QSignalBlocker bc(m_channels);
        displaySettings();
        if (m_canvas) m_canvas->clearTrace();
        getRollupContents()->restoreState(m_rollupState);
        getRollupContents()->arrangeRollups();
        sizeToContents();
        applySettings(true);
        return true;
    } else {
        resetToDefaults();
        return false;
    }
}

bool BFMLissajousGUI::handleMessage(const Message& message)
{
    if (BFMLissajous::MsgConfigureBFMLissajous::match(message)) {
        const BFMLissajous::MsgConfigureBFMLissajous& cfg = static_cast<const BFMLissajous::MsgConfigureBFMLissajous&>(message);
        const int oldMode = m_settings.m_mode;
        const double oldZoom = m_settings.m_zoom;
        if (cfg.getForce()) {
            m_settings = cfg.getSettings();
            m_settings.setRollupState(&m_rollupState);
        } else {
            m_settings.applySettings(cfg.getSettingsKeys(), cfg.getSettings());
        }
        blockApplySettings(true);
        displaySettings();
        blockApplySettings(false);
        if ((m_canvas != nullptr) && ((m_settings.m_mode != oldMode) || (m_settings.m_zoom != oldZoom))) {
            m_canvas->clearTrace();
        }
        return true;
    } else if (BFMLissajous::MsgReportChannels::match(message)) {
        const BFMLissajous::MsgReportChannels& report = static_cast<const BFMLissajous::MsgReportChannels&>(message);
        m_availableChannels = const_cast<BFMLissajous::MsgReportChannels&>(report).getAvailableChannels();
        updateChannelList();
        return true;
    } else if (BFMLissajous::MsgReportSampleRate::match(message)) {
        const BFMLissajous::MsgReportSampleRate& report = static_cast<const BFMLissajous::MsgReportSampleRate&>(message);
        m_sampleRate = report.getSampleRate();
        updateStatus();
        return true;
    }
    return false;
}

void BFMLissajousGUI::handleInputMessages()
{
    Message *message;
    while ((message = m_inputMessageQueue.pop())) {
        if (!handleMessage(*message)) {
            qDebug("%s: unhandled message: %s", Q_FUNC_INFO, message->getIdentifier());
        }
        delete message;
    }
}

void BFMLissajousGUI::onWidgetRolled(QWidget*, bool)
{
    RollupContents *rollupContents = getRollupContents();
    rollupContents->saveState(m_rollupState);
}

void BFMLissajousGUI::applySettings(bool force)
{
    if (!m_doApplySettings) return;
    BFMLissajous::MsgConfigureBFMLissajous *msg =
        BFMLissajous::MsgConfigureBFMLissajous::create(m_settings, m_settingsKeys, force);
    m_bfmLissajous->getInputMessageQueue()->push(msg);
    m_settingsKeys.clear();
}

void BFMLissajousGUI::updateChannelList()
{
    const QSignalBlocker blocker(m_channels);
    m_channels->clear();
    int selected = -1;
    for (int i = 0; i < m_availableChannels.size(); i++) {
        m_channels->addItem(m_availableChannels[i].getLongId());
        if (m_availableChannels[i].getLongId() == m_settings.m_selectedChannel) {
            selected = i;
        }
    }
    if (m_availableChannels.size() > 0) {
        if (selected < 0) selected = 0;
        m_channels->setCurrentIndex(selected);
        onChannelChanged(selected);
    } else {
        m_selectedChannel = nullptr;
        if (m_canvas) m_canvas->clearTrace();
        updateStatus();
    }
}

void BFMLissajousGUI::onChannelChanged(int index)
{
    if ((index < 0) || (index >= m_availableChannels.size())) return;
    m_selectedChannel = m_availableChannels[index].m_object;
    if (m_canvas) m_canvas->clearTrace();
    const QString longId = m_availableChannels[index].getLongId();
    if (m_settings.m_selectedChannel != longId) {
        m_settings.m_selectedChannel = longId;
        m_settingsKeys.clear();
        m_settingsKeys.append("selectedChannel");
        applySettings();
    }
    if (m_doApplySettings) {
        BFMLissajous::MsgSelectChannel *msg = BFMLissajous::MsgSelectChannel::create(m_selectedChannel);
        m_bfmLissajous->getInputMessageQueue()->push(msg);
    }
    updateStatus();
}

void BFMLissajousGUI::onModeChanged(int index)
{
    if (!m_doApplySettings) return;
    m_settings.m_mode = (index == 1) ? BFMLissajousSettings::ModeQuad : BFMLissajousSettings::ModeLR;
    if (m_canvas) m_canvas->clearTrace();
    m_settingsKeys.clear();
    m_settingsKeys.append("mode");
    applySettings();
    updateStatus();
}

void BFMLissajousGUI::onZoomChanged(double value)
{
    if (!m_doApplySettings) return;
    m_settings.m_zoom = value;
    if (m_canvas) m_canvas->clearTrace();
    m_settingsKeys.clear();
    m_settingsKeys.append("zoom");
    applySettings();
}

void BFMLissajousGUI::onDecayChanged(int value)
{
    if (!m_doApplySettings) return;
    m_settings.m_decayRate = value;
    if (m_decayLabel) m_decayLabel->setText(QString("%1 /s").arg(value));
    m_settingsKeys.clear();
    m_settingsKeys.append("decayRate");
    applySettings();
}

void BFMLissajousGUI::onSegmentLengthChanged(int value)
{
    if (!m_doApplySettings) return;
    m_settings.m_segmentSamples = value;
    m_settingsKeys.clear();
    m_settingsKeys.append("segmentSamples");
    applySettings();
}

void BFMLissajousGUI::onGranularityChanged(int value)
{
    if (!m_doApplySettings) return;
    m_settings.m_granularity = value;
    m_settingsKeys.clear();
    m_settingsKeys.append("granularity");
    applySettings();
}

void BFMLissajousGUI::updateStatus()
{
    QString text;
    if (!m_selectedChannel) {
        text = tr("No BFM demodulator selected");
    } else {
        text = tr("%1 | %2 Hz | %3")
            .arg(m_bfmLissajous->getState() == Feature::StRunning ? tr("Running") : tr("Idle"))
            .arg(m_sampleRate)
            .arg(m_settings.m_mode == BFMLissajousSettings::ModeLR ? tr("L/R") : tr("90° Hilbert"));
    }
    setStatusText(text);
}

void BFMLissajousGUI::updatePlot()
{
    if (!m_canvas) return;
    m_bfmLissajous->advanceTrace();
    QVector<QVector<QPointF>> segments;
    m_bfmLissajous->takeSegments(segments);
    if (!segments.isEmpty()) {
        m_canvas->addSegments(segments);
    }
    m_canvas->setView(m_settings.m_zoom, m_settings.m_mode, m_settings.m_decayRate);
}
