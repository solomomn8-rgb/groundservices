// Visual Enhancer - native X-Plane 12 plugin (C++ / XPLM + XPWidgets)
// Control panel with sliders for field of view, time of day, visibility, cloud coverage
// and rain, plus one-click looks. Menu: Plugins > Visual Enhancer.
// Every dataref is optional: anything missing in your version is skipped and logged.

#ifndef NOMINMAX
#define NOMINMAX   // stop windows.h from defining min/max macros
#endif

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "XPLMDataAccess.h"
#include "XPLMDisplay.h"
#include "XPLMMenus.h"
#include "XPLMPlugin.h"
#include "XPLMUtilities.h"
#include "XPStandardWidgets.h"
#include "XPWidgets.h"

namespace {

// ---------- datarefs ----------
struct Refs {
    XPLMDataRef fov = nullptr, localTime = nullptr, visibility = nullptr;
    XPLMDataRef changeMode = nullptr, updateNow = nullptr, cloudCover = nullptr, rain = nullptr;
    int missing = 0;
} g;

void logmsg(const char* a, const char* b = "") {
    char buf[256];
    std::snprintf(buf, sizeof(buf), "[VisualEnhancer] %s%s\n", a, b);
    XPLMDebugString(buf);
}

XPLMDataRef find(const char* name) {
    XPLMDataRef r = XPLMFindDataRef(name);
    if (!r) { logmsg("missing dataref: ", name); ++g.missing; }
    return r;
}

float getF(XPLMDataRef r) { return r ? XPLMGetDataf(r) : 0.0f; }
float getFi(XPLMDataRef r, int idx) {
    float v = 0.0f;
    if (r) XPLMGetDatavf(r, &v, idx, 1);
    return v;
}
void setF(XPLMDataRef r, float v) {
    if (r && XPLMCanWriteDataRef(r)) XPLMSetDataf(r, v);
}
void setFi(XPLMDataRef r, int idx, float v) {
    if (r && XPLMCanWriteDataRef(r)) XPLMSetDatavf(r, &v, idx, 1);
}

// X-Plane 12 weather: change_mode 3 = static (weather stays where you put it)
void holdWeather() {
    if (g.changeMode && XPLMCanWriteDataRef(g.changeMode)) XPLMSetDatai(g.changeMode, 3);
}
void pushWeather() {
    if (g.updateNow && XPLMCanWriteDataRef(g.updateNow)) XPLMSetDatai(g.updateNow, 1);
}
void setCloud(int layer, int percent) {
    holdWeather();
    setFi(g.cloudCover, layer, (float)percent / 100.0f);   // X-Plane 12: 0..1 ratio
    pushWeather();
}

// ---------- sliders ----------
struct Slider {
    const char* label;
    int minV, maxV;
    void (*apply)(int);
    int (*read)();
    void (*fmt)(int, char*, size_t);
    XPWidgetID bar = nullptr, val = nullptr;
    int baseline = 0;
};

Slider g_sl[] = {
    {"Field of view", 40, 110,
     [](int v) { setF(g.fov, (float)v); },
     []() { return (int)std::lround(getF(g.fov)); },
     [](int v, char* o, size_t n) { std::snprintf(o, n, "%d deg", v); }},
    {"Time of day", 0, 1439,
     [](int v) { setF(g.localTime, (float)v * 60.0f); },
     []() { return (int)(getF(g.localTime) / 60.0f); },
     [](int v, char* o, size_t n) { std::snprintf(o, n, "%02d:%02d", v / 60, v % 60); }},
    {"Visibility", 1, 100,
     [](int v) { holdWeather(); setF(g.visibility, (float)v); pushWeather(); },
     []() { return (int)std::lround(getF(g.visibility)); },
     [](int v, char* o, size_t n) { std::snprintf(o, n, "%d mi", v); }},
    {"Clouds layer 1", 0, 100,
     [](int v) { setCloud(0, v); },
     []() { return (int)std::lround(getFi(g.cloudCover, 0) * 100.0f); },
     [](int v, char* o, size_t n) { std::snprintf(o, n, "%d%%", v); }},
    {"Clouds layer 2", 0, 100,
     [](int v) { setCloud(1, v); },
     []() { return (int)std::lround(getFi(g.cloudCover, 1) * 100.0f); },
     [](int v, char* o, size_t n) { std::snprintf(o, n, "%d%%", v); }},
    {"Clouds layer 3", 0, 100,
     [](int v) { setCloud(2, v); },
     []() { return (int)std::lround(getFi(g.cloudCover, 2) * 100.0f); },
     [](int v, char* o, size_t n) { std::snprintf(o, n, "%d%%", v); }},
    {"Rain", 0, 100,
     [](int v) { holdWeather(); setF(g.rain, (float)v / 100.0f); pushWeather(); },
     []() { return (int)std::lround(getF(g.rain) * 100.0f); },
     [](int v, char* o, size_t n) { std::snprintf(o, n, "%d%%", v); }},
};
constexpr int kNumSliders = sizeof(g_sl) / sizeof(g_sl[0]);

// Looks: value per slider, -1 = leave as is.
// order: fov, time, visibility, cloud1, cloud2, cloud3, rain
enum { LOOK_CLEAR = 0, LOOK_MOODY, LOOK_GOLDEN, kNumLooks };
const int kLooks[kNumLooks][kNumSliders] = {
    {-1, -1, 60, 25, 15, 0, 0},          // Clear & crisp
    {-1, -1, 10, 85, 70, 30, 0},         // Moody overcast
    {-1, 18 * 60 + 30, 40, 30, 20, 0, 0} // Golden hour (18:30)
};

enum Action { ACT_TOGGLE = 1, ACT_CLEAR, ACT_MOODY, ACT_GOLDEN, ACT_RESET, ACT_SYNC };

// ---------- UI state ----------
XPWidgetID g_win = nullptr;
XPWidgetID g_btnClear, g_btnMoody, g_btnGolden, g_btnReset, g_btnSync, g_status;
bool g_syncing = false;
bool g_haveBaseline = false;
XPLMMenuID g_menu = nullptr;

struct CmdDef { const char* name; const char* desc; Action act; };
const CmdDef kCmds[] = {
    {"visualx/toggle_panel", "Show or hide the Visual Enhancer panel", ACT_TOGGLE},
    {"visualx/look_clear",   "Look: clear and crisp",                  ACT_CLEAR},
    {"visualx/look_moody",   "Look: moody overcast",                   ACT_MOODY},
    {"visualx/look_golden",  "Look: golden hour",                      ACT_GOLDEN},
    {"visualx/reset",        "Reset visuals to startup values",        ACT_RESET},
};
constexpr int kNumCmds = sizeof(kCmds) / sizeof(kCmds[0]);
XPLMCommandRef g_cmdRefs[kNumCmds] = {};

void updateLabel(int i, int v) {
    if (!g_sl[i].val) return;
    char buf[32];
    g_sl[i].fmt(v, buf, sizeof(buf));
    XPSetWidgetDescriptor(g_sl[i].val, buf);
}

// Set slider i to v: moves the UI knob (if the panel exists) and applies it to the sim.
void setSlider(int i, int v, bool applyToSim) {
    v = (std::max)(g_sl[i].minV, (std::min)(g_sl[i].maxV, v));
    if (g_sl[i].bar) {
        bool was = g_syncing;
        g_syncing = true;
        XPSetWidgetProperty(g_sl[i].bar, xpProperty_ScrollBarSliderPosition, v);
        g_syncing = was;
    }
    updateLabel(i, v);
    if (applyToSim) g_sl[i].apply(v);
}

void syncFromSim() {
    for (int i = 0; i < kNumSliders; ++i) {
        int v = (std::max)(g_sl[i].minV, (std::min)(g_sl[i].maxV, g_sl[i].read()));
        if (!g_haveBaseline) g_sl[i].baseline = v;
        setSlider(i, v, false);
    }
    g_haveBaseline = true;
}

void applyLook(int look) {
    if (!g_haveBaseline) syncFromSim();   // remember startup values before first change
    for (int i = 0; i < kNumSliders; ++i)
        if (kLooks[look][i] >= 0) setSlider(i, kLooks[look][i], true);
}

void resetAll() {
    if (!g_haveBaseline) return;
    for (int i = 0; i < kNumSliders; ++i) setSlider(i, g_sl[i].baseline, true);
}

// ---------- panel ----------
int widgetHandler(XPWidgetMessage msg, XPWidgetID, intptr_t p1, intptr_t) {
    if (msg == xpMessage_CloseButtonPushed) {
        XPHideWidget(g_win);
        return 1;
    }
    if (msg == xpMsg_ScrollBarSliderPositionChanged) {
        if (g_syncing) return 1;
        XPWidgetID src = (XPWidgetID)p1;
        for (int i = 0; i < kNumSliders; ++i) {
            if (src == g_sl[i].bar) {
                int v = (int)XPGetWidgetProperty(src, xpProperty_ScrollBarSliderPosition, nullptr);
                updateLabel(i, v);
                g_sl[i].apply(v);
                return 1;
            }
        }
        return 0;
    }
    if (msg == xpMsg_PushButtonPressed) {
        XPWidgetID src = (XPWidgetID)p1;
        if (src == g_btnClear)       applyLook(LOOK_CLEAR);
        else if (src == g_btnMoody)  applyLook(LOOK_MOODY);
        else if (src == g_btnGolden) applyLook(LOOK_GOLDEN);
        else if (src == g_btnReset)  resetAll();
        else if (src == g_btnSync)   syncFromSim();
        else return 0;
        return 1;
    }
    return 0;
}

XPWidgetID makeCaption(int l, int t, int r, int b, const char* text) {
    return XPCreateWidget(l, t, r, b, 1, text, 0, g_win, xpWidgetClass_Caption);
}

XPWidgetID makeButton(int l, int t, int r, int b, const char* text) {
    XPWidgetID w = XPCreateWidget(l, t, r, b, 1, text, 0, g_win, xpWidgetClass_Button);
    XPSetWidgetProperty(w, xpProperty_ButtonType, xpPushButton);
    XPSetWidgetProperty(w, xpProperty_ButtonBehavior, xpButtonBehaviorPushButton);
    return w;
}

void createPanel() {
    const int W = 470, H = 395;
    int sw = 0, sh = 0;
    XPLMGetScreenSize(&sw, &sh);
    int left = 100;
    int top = (std::max)(H + 20, sh - 100);

    g_win = XPCreateWidget(left, top, left + W, top - H, 1, "Visual Enhancer", 1, nullptr,
                           xpWidgetClass_MainWindow);
    XPSetWidgetProperty(g_win, xpProperty_MainWindowType, xpMainWindowStyle_MainWindow);
    XPSetWidgetProperty(g_win, xpProperty_MainWindowHasCloseBoxes, 1);

    int y = top - 45;
    for (int i = 0; i < kNumSliders; ++i) {
        makeCaption(left + 15, y, left + 165, y - 18, g_sl[i].label);
        g_sl[i].bar = XPCreateWidget(left + 170, y, left + 370, y - 16, 1, "", 0, g_win,
                                     xpWidgetClass_ScrollBar);
        XPSetWidgetProperty(g_sl[i].bar, xpProperty_ScrollBarType, xpScrollBarTypeSlider);
        XPSetWidgetProperty(g_sl[i].bar, xpProperty_ScrollBarMin, g_sl[i].minV);
        XPSetWidgetProperty(g_sl[i].bar, xpProperty_ScrollBarMax, g_sl[i].maxV);
        XPSetWidgetProperty(g_sl[i].bar, xpProperty_ScrollBarPageAmount, 1);
        g_sl[i].val = makeCaption(left + 380, y, left + 455, y - 18, "");
        y -= 30;
    }

    y -= 10;
    makeCaption(left + 15, y, left + 165, y - 18, "Looks");
    y -= 25;
    g_btnClear  = makeButton(left + 15,  y, left + 150, y - 22, "Clear & Crisp");
    g_btnMoody  = makeButton(left + 160, y, left + 295, y - 22, "Moody Clouds");
    g_btnGolden = makeButton(left + 305, y, left + 440, y - 22, "Golden Hour");

    y -= 40;
    g_btnReset = makeButton(left + 15,  y, left + 150, y - 22, "Reset");
    g_btnSync  = makeButton(left + 160, y, left + 295, y - 22, "Read from sim");

    y -= 38;
    char status[96];
    if (g.missing == 0) std::snprintf(status, sizeof(status), "All controls available.");
    else std::snprintf(status, sizeof(status), "%d dataref(s) missing, some sliders do nothing (see Log.txt).", g.missing);
    g_status = makeCaption(left + 15, y, left + 455, y - 18, status);

    XPAddWidgetCallback(g_win, widgetHandler);
    syncFromSim();
}

void togglePanel() {
    if (!g_win) {
        createPanel();
        return;
    }
    if (XPIsWidgetVisible(g_win)) {
        XPHideWidget(g_win);
    } else {
        syncFromSim();
        XPShowWidget(g_win);
        XPBringRootWidgetToFront(g_win);
    }
}

// ---------- dispatch ----------
void doAction(int act) {
    switch (act) {
        case ACT_TOGGLE: togglePanel();          break;
        case ACT_CLEAR:  applyLook(LOOK_CLEAR);  break;
        case ACT_MOODY:  applyLook(LOOK_MOODY);  break;
        case ACT_GOLDEN: applyLook(LOOK_GOLDEN); break;
        case ACT_RESET:  resetAll();             break;
        default: break;
    }
}

int commandHandler(XPLMCommandRef, XPLMCommandPhase phase, void* refcon) {
    if (phase == xplm_CommandBegin) doAction((int)(intptr_t)refcon);
    return 1;
}

void menuHandler(void*, void* item) { doAction((int)(intptr_t)item); }

}  // namespace

// ---------- plugin entry points ----------
PLUGIN_API int XPluginStart(char* outName, char* outSig, char* outDesc) {
    std::strcpy(outName, "Visual Enhancer");
    std::strcpy(outSig,  "dev.visualenhancer.panel");
    std::strcpy(outDesc, "Slider panel and looks for field of view, time, weather and clouds.");

    g.fov        = find("sim/graphics/view/field_of_view_deg");
    g.localTime  = find("sim/time/local_time_sec");
    g.visibility = find("sim/weather/region/visibility_reported_sm");
    g.changeMode = find("sim/weather/region/change_mode");
    g.updateNow  = find("sim/weather/region/update_immediately");
    g.cloudCover = find("sim/weather/region/cloud_coverage_percent");
    g.rain       = find("sim/weather/region/rain_percent");

    for (int i = 0; i < kNumCmds; ++i) {
        g_cmdRefs[i] = XPLMCreateCommand(kCmds[i].name, kCmds[i].desc);
        XPLMRegisterCommandHandler(g_cmdRefs[i], commandHandler, 1, (void*)(intptr_t)kCmds[i].act);
    }

    int sub = XPLMAppendMenuItem(XPLMFindPluginsMenu(), "Visual Enhancer", nullptr, 1);
    g_menu = XPLMCreateMenu("Visual Enhancer", XPLMFindPluginsMenu(), sub, menuHandler, nullptr);
    XPLMAppendMenuItem(g_menu, "Open control panel",  (void*)(intptr_t)ACT_TOGGLE, 1);
    XPLMAppendMenuItem(g_menu, "Look: Clear & Crisp", (void*)(intptr_t)ACT_CLEAR,  1);
    XPLMAppendMenuItem(g_menu, "Look: Moody Clouds",  (void*)(intptr_t)ACT_MOODY,  1);
    XPLMAppendMenuItem(g_menu, "Look: Golden Hour",   (void*)(intptr_t)ACT_GOLDEN, 1);
    XPLMAppendMenuItem(g_menu, "Reset to startup",    (void*)(intptr_t)ACT_RESET,  1);

    logmsg("loaded");
    return 1;
}

PLUGIN_API void XPluginStop(void) {
    for (int i = 0; i < kNumCmds; ++i)
        XPLMUnregisterCommandHandler(g_cmdRefs[i], commandHandler, 1, (void*)(intptr_t)kCmds[i].act);
    if (g_menu) { XPLMDestroyMenu(g_menu); g_menu = nullptr; }
    if (g_win) { XPDestroyWidget(g_win, 1); g_win = nullptr; }
}

PLUGIN_API int  XPluginEnable(void) { return 1; }
PLUGIN_API void XPluginDisable(void) { if (g_win) XPHideWidget(g_win); }
PLUGIN_API void XPluginReceiveMessage(XPLMPluginID, int, void*) {}
