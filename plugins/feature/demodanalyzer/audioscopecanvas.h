///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2026 Donald Chitester                                            //
//                                                                               //
// This program is free software; you can redistribute it and/or modify          //
// it under the terms of the GNU General Public License as published by          //
// the Free Software Foundation as version 3 of the License, or                  //
// (at your option) any later version.                                           //
///////////////////////////////////////////////////////////////////////////////////

#ifndef INCLUDE_FEATURE_DEMODANALYZER_AUDIOSCOPECANVAS_H_
#define INCLUDE_FEATURE_DEMODANALYZER_AUDIOSCOPECANVAS_H_

#include <QElapsedTimer>
#include <QOpenGLFunctions_3_3_Core>
#include <QOpenGLWidget>
#include <QPointF>
#include <QVector>

class QOpenGLShaderProgram;

class AudioScopeCanvas : public QOpenGLWidget, protected QOpenGLFunctions_3_3_Core
{
    Q_OBJECT
public:
    explicit AudioScopeCanvas(QWidget *parent = nullptr);
    ~AudioScopeCanvas() override;
    QSize sizeHint() const override;
    QSize minimumSizeHint() const override;
    void addSegments(const QVector<QVector<QPointF>>& segments);
    void clearTrace();
    void setView(double zoom, int mode, int decayRate, bool smooth);
signals:
    void zoomRequested(double zoom);
protected:
    void initializeGL() override;
    void resizeGL(int w, int h) override;
    void paintGL() override;
    void wheelEvent(QWheelEvent *event) override;
    bool event(QEvent *event) override;
private:
    void cleanup();
    void ensureFbo();
    void buildGrid();
    void drawTraceIntoFbo();
    QOpenGLShaderProgram *m_lineProg;
    QOpenGLShaderProgram *m_texProg;
    GLuint m_fbo;
    GLuint m_fboTex;
    GLuint m_quadVao;
    GLuint m_quadVbo;
    GLuint m_traceVao;
    GLuint m_traceVbo;
    GLuint m_gridVao;
    GLuint m_gridVbo;
    int m_gridCount;
    bool m_gridDirty;
    int m_fbW;
    int m_fbH;
    QVector<QVector<QPointF>> m_pendingSegments;
    bool m_clearRequested;
    double m_zoom;
    int m_mode;
    int m_decayRate;
    bool m_smooth;
    QElapsedTimer m_paintClock;
    qint64 m_lastPaintNs;
};

#endif // INCLUDE_FEATURE_DEMODANALYZER_AUDIOSCOPECANVAS_H_
