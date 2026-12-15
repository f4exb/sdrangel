///////////////////////////////////////////////////////////////////////////////////
// Copyright (C) 2012 maintech GmbH, Otto-Hahn-Str. 15, 97204 Hoechberg, Germany //
// written by Christian Daniel                                                   //
// Copyright (C) 2015-2020, 2022 Edouard Griffiths, F4EXB <f4exb06@gmail.com>    //
// Copyright (C) 2022-2023 Jon Beniston, M7RCE <jon@beniston.com>                //
//                                                                               //
// This program is free software; you can redistribute it and/or modify          //
// it under the terms of the GNU General Public License as published by          //
// the Free Software Foundation as version 3 of the License, or                  //
// (at your option) any later version.                                           //
//                                                                               //
// This program is distributed in the hope that it will be useful,               //
// but WITHOUT ANY WARRANTY; without even the implied warranty of                //
// MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the                  //
// GNU General Public License V3 for more details.                               //
//                                                                               //
// You should have received a copy of the GNU General Public License             //
// along with this program. If not, see <http://www.gnu.org/licenses/>.          //
///////////////////////////////////////////////////////////////////////////////////

#ifndef INCLUDE_DEVICEGUI_H
#define INCLUDE_DEVICEGUI_H

#include <QMdiSubWindow>

#include <QtGlobal>
#include <QString>
#include <QColor>
#include <QByteArray>
#include <QWidget>
#include <QLabel>
#include <QPointer>

#include "gui/channeladddialog.h"
#include "gui/framelesswindowresizer.h"
#include "gui/workspacewindow.h"
#include "settings/serializableinterface.h"
#include "export.h"

class QCloseEvent;
class Message;
class MessageQueue;
class QPushButton;
class QVBoxLayout;
class QHBoxLayout;
class QSizeGrip;
class QAbstractScrollArea;
class QScreen;
class QShowEvent;
class QEvent;
class DeviceUISet;

class SDRGUI_API DeviceGUI : public WorkspaceWindow, public SerializableInterface {
    Q_OBJECT
public:
    enum DeviceType
    {
        DeviceRx,
        DeviceTx,
        DeviceMIMO
    };

    enum ContextMenuType
    {
        ContextMenuNone,
        ContextMenuDeviceSettings
    };

	explicit DeviceGUI(QWidget *parent = nullptr);
	~DeviceGUI() override;

	virtual void resetToDefaults() = 0;
    void setWorkspaceIndex(int index) override;
    int getWorkspaceIndex() const override { return m_workspaceIndex; }

	virtual MessageQueue* getInputMessageQueue() = 0;

    QWidget *getContents() { return m_contents; }
    void sizeToContents();
    //! Size the window to its contents, using scrollArea's contents to limit
    //! the maximum window height. scrollContents defaults to QScrollArea's
    //! widget() when scrollArea is a QScrollArea. Pass nullptr for both to
    //! stop limiting the height.
    //! See devicegui-sizing.md for a usage guide and examples.
    void sizeToContents(QAbstractScrollArea *scrollArea, QWidget *scrollContents = nullptr);
    void setDeviceType(DeviceType type);
    DeviceType getDeviceType() const { return m_deviceType; }
    QColor getDeviceTypeColor() const;
    void setTitle(const QString& title);
    QString getTitle() const override;
    void setDefaultTitle(const QString& title) { m_defaultTitle = title; }
    QString getDefaultTitle() const { return m_defaultTitle; }
    void setToolTip(const QString& tooltip);
    void setIndex(int index);
    int getIndex() const { return m_deviceSetIndex; }
    void setCurrentDeviceIndex(int index) { m_currentDeviceIndex = index; } //!< index in plugins list
    void setChannelNames(const QStringList& channelNames) { m_channelAddDialog.addChannelNames(channelNames); }
    DeviceUISet* getDeviceUISet() { return m_deviceUISet; }
    virtual void setReplayTime(float time) { (void) time; } //!< Not supported by all devices

protected:
    void closeEvent(QCloseEvent *event) override;
    void showEvent(QShowEvent *event) override;
    bool eventFilter(QObject *obj, QEvent *event) override;
    void leaveEvent(QEvent *event) override;
    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void resetContextMenuType() { m_contextMenuType = ContextMenuNone; }
    int getAdditionalHeight() const { return 22 + 22; }
    void setStatus(const QString &status) { m_statusLabel->setText(status); }
    void updateMaximumHeight();
    void scheduleSizeUpdate();
    void updateWorkspaceConnection();
    void updateScreenGeometryConnection();

    DeviceUISet* m_deviceUISet;
    DeviceType m_deviceType;
    QString m_defaultTitle;
    int m_deviceSetIndex;
    int m_workspaceIndex;
    QString m_helpURL;
    QWidget *m_contents;
    ContextMenuType m_contextMenuType;
    FramelessWindowResizer m_resizer;

protected slots:
    void shrinkWindow();
    void maximizeWindow();

private:
    bool isOnMovingPad();
    QString getDeviceTypeTag();

    QLabel *m_indexLabel;
    QPushButton *m_settingsButton;
    QPushButton *m_changeDeviceButton;
    QPushButton *m_reloadDeviceButton;
    QPushButton *m_addChannelsButton;
    QPushButton *m_deviceSetPresetsButton;
    QLabel *m_titleLabel;
    QPushButton *m_helpButton;
    QPushButton *m_moveButton;
    QPushButton *m_shrinkButton;
    QPushButton *m_maximizeButton;
    QPushButton *m_hideButton;
    QPushButton *m_closeButton;
    QPushButton *m_showSpectrumButton;
    QPushButton *m_showAllChannelsButton;
    QLabel *m_statusLabel;
    QVBoxLayout *m_layouts;
    QHBoxLayout *m_topLayout;
    QVBoxLayout *m_centerLayout;
    QHBoxLayout *m_bottomLayout;
    QSizeGrip *m_sizeGripBottomRight;
    QPointer<QAbstractScrollArea> m_scrollArea;
    QPointer<QWidget> m_scrollContents;
    QPointer<QWidget> m_workspaceWidget;
    QPointer<QScreen> m_screen;
    QMetaObject::Connection m_screenChangedConnection;
    QMetaObject::Connection m_screenGeometryConnection;
    QMetaObject::Connection m_screenOrientationConnection;
    bool m_sizeUpdatePending;
    bool m_drag;
    QPoint m_DragPosition;
    int m_currentDeviceIndex; //!< Index in device plugins registrations
    ChannelAddDialog m_channelAddDialog;

private slots:
    void activateSettingsDialog();
    void openChangeDeviceDialog();
    void openAddChannelsDialog();
    void deviceReload();
    void showHelp();
    void openMoveToWorkspaceDialog();
    void showSpectrumHandler();
    void showAllChannelsHandler();
    void deviceSetPresetsDialog();

signals:
    void closing();
    void moveToWorkspace(int workspaceIndex);
    void forceShrink();
    void deviceAdd(int deviceType, int deviceIndex);
    void deviceChange(int newDeviceIndex);
    void showSpectrum(int deviceSetIndex);
    void showAllChannels(int deviceSetIndex);
    void addChannelEmitted(int channelPluginIndex);
    void deviceSetPresetsDialogRequested(QPoint, DeviceGUI*);
};

#endif // INCLUDE_DEVICEGUI_H
