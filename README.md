# Custom Weather Control Panel — X-Plane 12

Standalone, native C++ plugin (`.xpl`) built solely against the official X-Plane 12 SDK
(XPLM400 / SDK 4.0+). Zero dependencies on Lua, FlyWithLua, Python, or SASL — just the
SDK and OpenGL.

## Features

- **Plugins → Weather Controller → Toggle Control Panel** menu integration.
- Native draggable/resizable floating window (`xplm_WindowDecorationRoundRectangle`,
  `xplm_WindowLayerFloatingWindows`, `XPLMSetWindowPositioningMode` for VR / multi-monitor).
- **Master controls:** Live Weather toggle (writes `sim/weather/region/weather_source`),
  RESET (CAVOK), and 1-click presets: Clear, Fair Weather, Overcast IFR, Thunderstorm, Blizzard.
  Any manual change automatically switches to CUSTOM mode (weather_source = 0).
- **Tab 1 — Clouds:** 3 independent layers; cloud type cycle (Clear/Cirrus/Stratus/Cumulus/Cb),
  base & tops altitude (ft → m, tops clamped ≥ base + 500 ft), coverage 0–100 %.
- **Tab 2 — Wind & Turbulence:** Surface / Mid / Upper layers; altitude (ft → m),
  direction 0–360°, speed & gust (kt → m/s), turbulence 0–1.
- **Tab 3 — Atmosphere & Surface:** visibility 100 m–100 km, precipitation, lightning,
  QNH (hPa + inHg), sea-level temperature (−40…+50 °C), runway state buttons
  (Dry / Damp / Wet / Snowy / Icy) via runway friction dataref.

## Build

Requirements: CMake 3.16+, the X-Plane 12 SDK, a C++17 compiler.

Set `XPLANE_SDK_DIR` to your X-Plane 12 SDK folder (the one that contains `C headers`
and `Libs`).

### Windows (64-bit)
```powershell
cmake -S . -B build -G "Visual Studio 17 2022" -A x64 -DXPLANE_SDK_DIR="C:/X-Plane SDK"
cmake --build build --config Release
# Result: build/Release/win.xpl
```

### macOS
```bash
cmake -S . -B build -DXPLANE_SDK_DIR="/Applications/X-Plane 12/Resources/plugins/SDK"
cmake --build build -c Release
# Result: build/mac.xpl
```

### Linux
```bash
cmake -S . -B build -DXPLANE_SDK_DIR="$HOME/X-Plane SDK"
cmake --build build -c Release
# Result: build/lin.xpl
```

## Install

Copy the produced binary into:

```
X-Plane 12/
└── Resources/
    └── plugins/
        └── CustomWeather/
            └── 64/
                ├── win.xpl   (Windows)
                ├── mac.xpl   (macOS)
                └── lin.xpl   (Linux)
```

All three platform binaries may live side by side in `64/`; X-Plane loads the one
matching the running platform.

## Run

Launch X-Plane 12 → **Plugins → Weather Controller → Toggle Control Panel**.

## Dataref note

All XP12 region dataref names are collected in `DataRefNames` at the top of
`main.cpp`. Open **DataRefEditor** inside X-Plane 12, search `sim/weather/region`,
and adjust the constants if your installed SDK revision spells any of them
differently. Missing datarefs are reported in `Log.txt` at plugin startup.