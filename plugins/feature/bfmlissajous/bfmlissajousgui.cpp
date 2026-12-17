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
    m_hasPending(false),
    m_clearRequested(true),
    m_zoom(2.0),
    m_mode(0),
    m_persistenceMs(250)
{
    setObjectName("lissajousCanvas");
    setWindowTitle(tr("Scope"));
    setMinimumSize(64, 64);
    setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Expanding);
    setFocusPolicy(Qt::StrongFocus);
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
    if (!m_hasPending || (m_pendingPoints.size() < 2)) {
        m_hasPending = false;
        return;
    }
    const float aspect = (m_fbH > 0) ? (float) m_fbW / (float) m_fbH : 1.0f;
    const float rx = (aspect >= 1.0f) ? (0.88f / aspect) : 0.88f;
    const float ry = (aspect >= 1.0f) ? 0.88f : (0.88f * aspect);
    const float sx = rx * (float) m_zoom;
    const float sy = ry * (float) m_zoom;
    std::vector<float> verts;
    verts.reserve((size_t) m_pendingPoints.size() * 2);
    for (const QPointF& p : m_pendingPoints) {
        verts.push_back((float) p.x() * sx);
        verts.push_back((float) p.y() * sy);
    }
    glBindBuffer(GL_ARRAY_BUFFER, m_traceVbo);
    glBufferData(GL_ARRAY_BUFFER, (GLsizeiptr) (verts.size() * sizeof(float)), verts.data(), GL_DYNAMIC_DRAW);
    glEnable(GL_BLEND);
    glBlendFunc(GL_ONE, GL_ONE);
    m_lineProg->bind();
    m_lineProg->setUniformValue("uColor", QVector4D(0.42f, 0.95f, 0.62f, 1.0f));
    glBindVertexArray(m_traceVao);
    glDrawArrays(GL_LINE_STRIP, 0, (GLsizei) m_pendingPoints.size());
    glBindVertexArray(0);
    m_hasPending = false;
    m_pendingPoints.clear();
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

    if (m_clearRequested) {
        glClearColor(0.0f, 0.0f, 0.0f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        m_clearRequested = false;
    } else {
        // Fade the accumulation texture: dst *= fade.
        const float fade = qBound(0.0f, (float) std::exp(-33.0f / (float) std::max(1, m_persistenceMs)), 0.9995f);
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

void LissajousCanvas::setTrace(const QVector<QPointF>& points, double zoom, int mode)
{
    m_zoom = zoom;
    m_mode = mode;
    if (points.size() < 2) {
        m_pendingPoints.clear();
        m_hasPending = false;
        m_clearRequested = true;
    } else {
        m_pendingPoints = points;
        m_hasPending = true;
    }
    update();
}

void LissajousCanvas::setView(double zoom, int mode, int persistenceMs)
{
    m_zoom = zoom;
    m_mode = mode;
    m_persistenceMs = std::max(1, persistenceMs);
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
    m_persistence(nullptr),
    m_persistLabel(nullptr),
    m_canvas(nullptr),
    m_sampleRate(48000),
    m_lastRevision(-1)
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
    row2->addWidget(new QLabel("Persist", settingsWidget));
    m_persistence = new QSlider(Qt::Horizontal, settingsWidget);
    m_persistence->setRange(20, 500);
    m_persistence->setSingleStep(10);
    m_persistence->setPageStep(100);
    m_persistence->setValue(250);
    m_persistence->setMinimumWidth(60);
    m_persistence->setSizePolicy(QSizePolicy::Expanding, QSizePolicy::Fixed);
    m_persistence->setToolTip("Trace fade time in milliseconds (20..500)");
    row2->addWidget(m_persistence, 1);
    m_persistLabel = new QLabel("250 ms", settingsWidget);
    m_persistLabel->setMinimumWidth(44);
    m_persistLabel->setAlignment(Qt::AlignRight | Qt::AlignVCenter);
    row2->addWidget(m_persistLabel);
    vl->addLayout(row2);

    m_canvas = new LissajousCanvas(&m_rollupContents);
    m_rollupContents.arrangeRollups();
    sizeToContents();

    connect(m_channels, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &BFMLissajousGUI::onChannelChanged);
    connect(m_mode, QOverload<int>::of(&QComboBox::currentIndexChanged), this, &BFMLissajousGUI::onModeChanged);
    connect(m_zoom, QOverload<double>::of(&QDoubleSpinBox::valueChanged), this, &BFMLissajousGUI::onZoomChanged);
    connect(m_persistence, &QSlider::valueChanged, this, &BFMLissajousGUI::onPersistenceChanged);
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
    if (m_persistence) {
        const QSignalBlocker b(m_persistence);
        const int ms = qBound(20, m_settings.m_persistence, 500);
        m_persistence->setValue(ms);
        if (m_persistLabel) m_persistLabel->setText(QString("%1 ms").arg(ms));
    }
    const QSignalBlocker bc(m_channels);
    for (int i = 0; i < m_availableChannels.size(); i++) {
        if (m_availableChannels[i].getLongId() == m_settings.m_selectedChannel) {
            m_channels->setCurrentIndex(i);
            break;
        }
    }
    if (m_canvas) {
        m_canvas->setTrace(QVector<QPointF>(), m_settings.m_zoom, m_settings.m_mode);
        m_canvas->setView(m_settings.m_zoom, m_settings.m_mode, m_settings.m_persistence);
    }
}

void BFMLissajousGUI::resetToDefaults()
{
    m_settings.resetToDefaults();
    displaySettings();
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
        if (cfg.getForce()) {
            m_settings = cfg.getSettings();
            m_settings.setRollupState(&m_rollupState);
        } else {
            m_settings.applySettings(cfg.getSettingsKeys(), cfg.getSettings());
        }
        blockApplySettings(true);
        displaySettings();
        blockApplySettings(false);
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
        updateStatus();
    }
}

void BFMLissajousGUI::onChannelChanged(int index)
{
    if ((index < 0) || (index >= m_availableChannels.size())) return;
    m_selectedChannel = m_availableChannels[index].m_object;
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
    m_settingsKeys.clear();
    m_settingsKeys.append("mode");
    applySettings();
    updateStatus();
}

void BFMLissajousGUI::onZoomChanged(double value)
{
    if (!m_doApplySettings) return;
    m_settings.m_zoom = value;
    m_settingsKeys.clear();
    m_settingsKeys.append("zoom");
    applySettings();
}

void BFMLissajousGUI::onPersistenceChanged(int value)
{
    if (!m_doApplySettings) return;
    m_settings.m_persistence = value;
    if (m_persistLabel) m_persistLabel->setText(QString("%1 ms").arg(value));
    m_settingsKeys.clear();
    m_settingsKeys.append("persistence");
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
    m_canvas->setView(m_settings.m_zoom, m_settings.m_mode, m_settings.m_persistence);
    const int revision = m_bfmLissajous->traceRevision();
    if (revision != m_lastRevision) {
        m_lastRevision = revision;
        QVector<QPointF> points;
        m_bfmLissajous->copyTrace(points);
        m_canvas->setTrace(points, m_settings.m_zoom, m_settings.m_mode);
    }
}
