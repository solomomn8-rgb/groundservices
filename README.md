# Ground Services (native X-Plane 12 plugin)

Pushback (straight / tail left / tail right / stop) and refuel (100% / 50%).
Menu: Plugins > Ground Services. Also bindable commands: groundsvc/push_straight,
push_tail_left, push_tail_right, push_stop, refuel_full, refuel_half.

## Build (needs a C++ compiler + CMake + the X-Plane SDK)
1. Download the SDK from developer.x-plane.com/sdk and unzip it.
2. Build for your OS:

   Windows (Visual Studio, x64 Native Tools prompt):
     cmake -B build -DXPSDK=C:/path/to/XPSDK -A x64
     cmake --build build --config Release

   macOS:
     cmake -B build -DXPSDK=/path/to/XPSDK && cmake --build build

   Linux:
     cmake -B build -DXPSDK=/path/to/XPSDK -DCMAKE_BUILD_TYPE=Release && cmake --build build

3. Copy build/GroundServices/ (it contains 64/win.xpl, mac.xpl or lin.xpl) into
   X-Plane 12/Resources/plugins/

## Notes
- Untested in a live sim. Problems get logged to Log.txt as "[GroundSvc]".
- The aircraft is moved directly (no tug model). Pushback auto-stops after 120 s.
