# DeviceGUI scroll-area sizing

Device plugin GUIs derive from `DeviceGUI`. When a device has more controls than
fit on the screen, place those controls inside a scroll area and call
`sizeToContents()` with the scroll area. The window then gets a maximum height
based on the space needed to show all of its contents, so it scrolls instead of
growing beyond the desktop.

## API

`device/devicegui.h` provides two overloads:

```cpp
void sizeToContents();
void sizeToContents(QAbstractScrollArea *scrollArea, QWidget *scrollContents = nullptr);
```

- `sizeToContents()` sizes the window according to the plugin's UI widget
  (`getContents()`), using its size policy and minimum/maximum sizes. If a
  scroll area was configured previously, it also refreshes the content-based
  maximum height.
- `sizeToContents(scrollArea, scrollContents)` stores the scroll area and its
  content widget, installs an event filter on the content so later layout and
  resize changes are tracked, and then calls the no-argument overload.

When `scrollContents` is omitted and `scrollArea` is a `QScrollArea`,
`QScrollArea::widget()` is used as the content widget. For other
`QAbstractScrollArea` implementations, pass the content widget explicitly.

To stop limiting the height, pass `nullptr`:

```cpp
sizeToContents(nullptr);
```

This removes the event filters from the previous content widget and workspace
and restores the normal window sizing.

## UI setup

1. Add a `QScrollArea` to the plugin's `.ui` file and put the device controls
   inside a content widget within it.
2. Set `widgetResizable` to `true` on the scroll area and give its content
   widget a layout. The scroll area should expand vertically.
3. Configure the min/max width and size policy on the root UI widget passed to
   `ui->setupUi(getContents())`. For example, the SoapySDR GUIs use a fixed
   width of 360 px with a vertically expanding policy.

## Usage example

Call the overload after `ui->setupUi(getContents())` and after creating any
initial controls inside the scroll area:

```cpp
MyDeviceGui::MyDeviceGui(DeviceUISet *deviceUISet, QWidget *parent) :
    DeviceGUI(parent),
    ui(new Ui::MyDeviceGui)
{
    m_deviceUISet = deviceUISet;
    ui->setupUi(getContents());

    // Create the initial controls inside ui->scrollAreaWidgetContents here.

    // For a QScrollArea the content widget is taken from widget().
    sizeToContents(ui->scrollArea);

    // Alternatively, pass the content widget explicitly. This is required for
    // QAbstractScrollArea types other than QScrollArea:
    // sizeToContents(ui->scrollArea, ui->scrollAreaWidgetContents);
}
```

## Dynamic contents

Controls added to or removed from the content widget after `sizeToContents()`
do not require another call. The installed event filter watches the content for
`LayoutRequest` and `Resize` events and schedules a recalculation of the
maximum height. The height is also refreshed when the window is shown, when
its screen geometry or orientation changes, and when the workspace is resized.

The maximum height is the height of the top and bottom bars, the non-scroll
part of the UI, the content widget's size hint and the scroll area frame. It is
never lower than the window's minimum height and is clamped to the available
screen height. The width remains controlled by the root UI widget's minimum,
maximum and size policy settings.

Scroll area and content pointers are stored as `QPointer`s, so replacing or
passing `nullptr` disconnects the old content and destroyed widgets are
handled safely.
