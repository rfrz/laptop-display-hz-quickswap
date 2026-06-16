# laptop-display-hz-quickswap

A lightweight Windows system tray utility that allows you to quickly change your laptop's internal display refresh rate and can automatically adjust it to save battery.

## Features

- **Dynamic Tray Icon**: Displays your current refresh rate number directly in the Windows system tray.
- **Quick Switch Menu**: Right-click the tray icon to quickly switch between all supported refresh rates for your internal panel.
- **Auto Switch (Battery Saver)**: Automatically switches to the lowest refresh rate when your laptop runs on battery power, and switches back to the highest refresh rate when plugged in.
- **Smart Duplicate Mode Handling**: Automatically pauses operations when your display is cloned/duplicated to an external monitor to prevent display configuration conflicts.
- **Lightweight & Native**: Written in standard C++ using native Windows API (GDI, User32, ShellAPI) for minimal resource footprint.

## Requirements

- Windows OS
- A laptop with an internal display supporting multiple refresh rates (e.g., 60Hz, 120Hz, 144Hz, etc.)

## Building from Source

You can compile `main.cpp` using any C++ compiler that supports the Windows SDK (such as MSVC).

### Using MSVC (Developer Command Prompt)
```cmd
cl /EHsc /W4 /O2 main.cpp user32.lib gdi32.lib shell32.lib advapi32.lib
```

*Note: Ensure you compile it as a Windowed application (not a Console application) if you are setting up a project in Visual Studio, so no empty command prompt window appears when running.*

## Usage

1. Run the compiled executable.
2. A new icon will appear in your system tray showing your current active refresh rate.
3. **Right-click** the tray icon to view a list of available refresh rates for your screen. Click any rate to apply it immediately.
4. **Auto Switch**: Click the `Auto Switch` option in the menu to toggle automatic power-state detection. Your preference is saved to the Windows Registry.
5. Click **Exit** to close the application.

## How It Works

- **Display Detection**: Uses `QueryDisplayConfig` and `EnumDisplaySettingsW` to find the internal display device and parse its supported refresh rates, filtering out duplicates with the same resolution.
- **Power Monitoring**: Listens to `WM_POWERBROADCAST` messages to dynamically trigger a refresh rate change when the AC adapter is plugged in or unplugged.
- **Icon Generation**: Uses GDI functions to dynamically draw an icon containing text of the current refresh rate and assigns it to the `NOTIFYICONDATA` struct.
- **State Persistence**: Saves the "Auto Switch" setting to the Registry path `HKCU\Software\RefRateApp`.
