// Weather Controller - native X-Plane 12 plugin (XPLM400)
//
// A modern, custom-drawn control panel for X-Plane 12's regional weather
// (sim/weather/region/*). No GUI library: everything is drawn in the window draw
// callback with XPLMDrawString + immediate-mode OpenGL, as in the official SDK samples.
//
// Menu:  Plugins > Weather Controller > Toggle Control Panel
// Command: weathercontroller/toggle_panel (bindable to a key or button)

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <vector>

#include "XPLMDataAccess.h"
#include "XPLMDefs.h"
#include "XPLMDisplay.h"
#include "XPLMGraphics.h"
#include "XPLMMenus.h"
#include "XPLMPlugin.h"
#include "XPLMUtilities.h"

#if IBM
  #include <windows.h>
#endif
#if APL
  #define GL_SILENCE_DEPRECATION 1
  #include <OpenGL/gl.h>
#else
  #include <GL/gl.h>
#endif

#ifndef XPLM301
  #error This plugin needs the XPLM301 (or newer) SDK
#endif

namespace {

// ====================================================================================
// Small helpers (own min/max/clamp so Windows macros can never interfere)
// ====================================================================================
template <class T> inline T mn(T a, T b) { return a < b ? a : b; }
template <class T> inline T mx(T a, T b) { return a > b ? a : b; }
template <class T> inline T clampv(T v, T lo, T hi) { return v < lo ? lo : (v > hi ? hi : v); }
inline float lerp(float a, float b, float t) { return a + (b - a) * t; }
float lerpAngle(float a, float b, float t) {
    float d = std::fmod(b - a + 540.0f, 360.0f) - 180.0f;
    float r = std::fmod(a + d * t + 360.0f, 360.0f);
    return r;
}

// ====================================================================================
// Units and X-Plane enums
// ====================================================================================
constexpr float FT_TO_M = 0.3048f;
constexpr float M_PER_SM = 1609.344f;
constexpr float HPA_TO_INHG = 0.0295300f;

// X-Plane documents sim/weather/region/wind_speed_msc and shear_speed_msc as KNOTS (the
// name is misleading). If your sim turns out to use m/s, set this to 0.514444f.
constexpr float WIND_DREF_PER_KT = 1.0f;

// sim/weather/region/weather_source: 0 Preset, 1 Real Weather, 2 Controlpad, 3 Plugin
constexpr int SRC_PRESET = 0, SRC_REAL = 1, SRC_CONTROLPAD = 2, SRC_PLUGIN = 3;
constexpr int SOURCE_FOR_CUSTOM = SRC_PRESET;  // change to SRC_PLUGIN (3) if X-Plane keeps overwriting
// sim/weather/region/change_mode: 3 = Static, 7 = Using Real Weather
constexpr int MODE_STATIC = 3, MODE_REAL = 7;

// sim/weather/region/runway_friction: dry 0, wet 1-3, puddly 4-6, snowy 7-9, icy 10-12
const float kFriction[5] = {0.0f, 2.0f, 5.0f, 8.0f, 11.0f};
const char* const kRunwayNames[5] = {"Dry", "Damp", "Wet", "Snowy", "Icy"};
// sim/weather/region/cloud_type: 0 Cirrus, 1 Stratus, 2 Cumulus, 3 Cumulonimbus
const char* const kCloudNames[5] = {"Clear", "Cirrus", "Stratus", "Cumulus", "Cumulonimbus"};

// ====================================================================================
// Dataref cache
// ====================================================================================
struct Refs {
    XPLMDataRef source = nullptr, changeMode = nullptr, updateNow = nullptr;
    XPLMDataRef cloudType = nullptr, cloudBase = nullptr, cloudTops = nullptr, cloudCover = nullptr;
    XPLMDataRef windAlt = nullptr, windDir = nullptr, windSpeed = nullptr;
    XPLMDataRef shearDir = nullptr, shearSpeed = nullptr, turbulence = nullptr;
    XPLMDataRef pressure = nullptr, seaTemp = nullptr, tempAloft = nullptr, dewpoint = nullptr;
    XPLMDataRef visibility = nullptr, rain = nullptr, runway = nullptr;
    XPLMDataRef vrEnabled = nullptr;
    int missing = 0;
} R;

void logLine(const char* a, const char* b = "") {
    char buf[320];
    std::snprintf(buf, sizeof(buf), "[WeatherController] %s%s\n", a, b);
    XPLMDebugString(buf);
}

XPLMDataRef findRef(const char* name) {
    XPLMDataRef r = XPLMFindDataRef(name);
    if (!r) { logLine("missing dataref: ", name); ++R.missing; }
    return r;
}

bool canWrite(XPLMDataRef r) { return r && XPLMCanWriteDataRef(r); }
int getI(XPLMDataRef r) { return r ? XPLMGetDatai(r) : 0; }
float getF(XPLMDataRef r) { return r ? XPLMGetDataf(r) : 0.0f; }
void setI(XPLMDataRef r, int v) { if (canWrite(r)) XPLMSetDatai(r, v); }
void setF(XPLMDataRef r, float v) { if (canWrite(r)) XPLMSetDataf(r, v); }
int arrLen(XPLMDataRef r) { return r ? XPLMGetDatavf(r, nullptr, 0, 0) : 0; }
bool getArr(XPLMDataRef r, float* out, int n) { return r && n > 0 && XPLMGetDatavf(r, out, 0, n) > 0; }
void setArr(XPLMDataRef r, float* in, int n) { if (canWrite(r) && n > 0) XPLMSetDatavf(r, in, 0, n); }

// ====================================================================================
// Weather model (what the UI shows) - single source of truth
// ====================================================================================
struct Cloud { int type; float cov; float baseFt; float topsFt; };   // type: 0 clear, 1..4 cirrus..CB
struct WindL { float altFt, dir, spd, gust, turb; };                 // turb 0..1 (written x10)

struct Model {
    Cloud cloud[3];
    WindL wind[3];
    float visT;      // 0..1 on a log scale, 100 m .. 100 km
    float rain;      // 0..1
    float storm;     // 0..1 (macro, see applyStormMacro)
    float hpa;       // sea level pressure
    float tempC;     // sea level temperature
    int runway;      // 0..4 index into kFriction
} m;

float g_lastTempC = 15.0f;
bool g_customTaken = false;
bool g_dirtyClouds = false, g_dirtyWind = false, g_dirtyAtmo = false;

float metersFromT(float t) { return 100.0f * std::pow(10.0f, 3.0f * clampv(t, 0.0f, 1.0f)); }
float tFromMeters(float mtr) { return clampv(std::log10(mx(mtr, 100.0f) / 100.0f) / 3.0f, 0.0f, 1.0f); }

void setCloud(Cloud& c, int type, float cov, float baseFt, float topsFt) {
    c.type = type; c.cov = cov; c.baseFt = baseFt; c.topsFt = topsFt;
}
void setWind(WindL& w, float altFt, float dir, float spd, float gust, float turb) {
    w.altFt = altFt; w.dir = dir; w.spd = spd; w.gust = gust; w.turb = turb;
}

void clampCloud(Cloud& c) {
    c.baseFt = clampv(c.baseFt, 0.0f, 49000.0f);
    c.topsFt = clampv(c.topsFt, 500.0f, 50000.0f);
    if (c.topsFt < c.baseFt + 500.0f) c.topsFt = mn(c.baseFt + 500.0f, 50000.0f);
    if (c.topsFt < c.baseFt + 500.0f) c.baseFt = c.topsFt - 500.0f;   // base was at the very top
    c.cov = clampv(c.cov, 0.0f, 1.0f);
}

void clampWind() {
    m.wind[0].altFt = clampv(m.wind[0].altFt, 0.0f, 5000.0f);
    m.wind[1].altFt = clampv(mx(m.wind[1].altFt, m.wind[0].altFt + 1000.0f), 0.0f, 30000.0f);
    m.wind[2].altFt = clampv(mx(m.wind[2].altFt, m.wind[1].altFt + 1000.0f), 0.0f, 50000.0f);
    for (int i = 0; i < 3; ++i) {
        m.wind[i].dir = clampv(m.wind[i].dir, 0.0f, 360.0f);
        m.wind[i].spd = mx(m.wind[i].spd, 0.0f);
        m.wind[i].gust = mx(m.wind[i].gust, 0.0f);
        m.wind[i].turb = clampv(m.wind[i].turb, 0.0f, 1.0f);
    }
}

void initModel() {
    setCloud(m.cloud[0], 0, 0.0f, 3000.0f, 5000.0f);
    setCloud(m.cloud[1], 0, 0.0f, 8000.0f, 10000.0f);
    setCloud(m.cloud[2], 0, 0.0f, 28000.0f, 30000.0f);
    setWind(m.wind[0], 0.0f, 270.0f, 0.0f, 0.0f, 0.0f);
    setWind(m.wind[1], 6000.0f, 270.0f, 0.0f, 0.0f, 0.0f);
    setWind(m.wind[2], 30000.0f, 270.0f, 0.0f, 0.0f, 0.0f);
    m.visT = 1.0f; m.rain = 0.0f; m.storm = 0.0f;
    m.hpa = 1013.25f; m.tempC = 15.0f; m.runway = 0;
}

// ====================================================================================
// Writing the model into X-Plane
// ====================================================================================
void shiftArray(XPLMDataRef r, float delta) {
    int n = mn(arrLen(r), 16);
    if (n <= 0 || !canWrite(r)) return;
    float a[16];
    if (!getArr(r, a, n)) return;
    for (int i = 0; i < n; ++i) a[i] += delta;
    setArr(r, a, n);
}

void applyTemperature(float newC) {
    float delta = newC - g_lastTempC;
    setF(R.seaTemp, newC);
    if (std::fabs(delta) > 0.001f) {          // keep the whole temperature profile consistent
        shiftArray(R.tempAloft, delta);
        shiftArray(R.dewpoint, delta);
    }
    g_lastTempC = newC;
}

void applyClouds() {
    float type[3], base[3], tops[3], cov[3];
    for (int i = 0; i < 3; ++i) {
        Cloud& c = m.cloud[i];
        clampCloud(c);
        type[i] = c.type > 0 ? (float)(c.type - 1) : 2.0f;
        cov[i] = c.type > 0 ? c.cov : 0.0f;
        base[i] = c.baseFt * FT_TO_M;
        tops[i] = c.topsFt * FT_TO_M;
    }
    setArr(R.cloudType, type, 3);
    setArr(R.cloudBase, base, 3);
    setArr(R.cloudTops, tops, 3);
    setArr(R.cloudCover, cov, 3);
    setI(R.updateNow, 1);
}

// The UI has 3 wind layers; X-Plane 12 has 13. Layers 0, middle and top follow the UI,
// everything in between is interpolated so the profile stays smooth and ascending.
void applyWind() {
    clampWind();
    int n = mn(13, arrLen(R.windSpeed));
    if (n < 2) return;
    float alt[13], dir[13], spd[13], shd[13], shs[13], trb[13];
    const int idx[3] = {0, n / 2, n - 1};
    for (int k = 0; k < n; ++k) {
        int seg = (k <= idx[1]) ? 0 : 1;
        int a = idx[seg], b = idx[seg + 1];
        float t = (b == a) ? 0.0f : (float)(k - a) / (float)(b - a);
        const WindL& A = m.wind[seg];
        const WindL& B = m.wind[seg + 1];
        alt[k] = lerp(A.altFt, B.altFt, t) * FT_TO_M;
        dir[k] = lerpAngle(A.dir, B.dir, t);
        spd[k] = lerp(A.spd, B.spd, t) * WIND_DREF_PER_KT;
        shd[k] = dir[k];
        shs[k] = lerp(A.gust, B.gust, t) * WIND_DREF_PER_KT;
        trb[k] = lerp(A.turb, B.turb, t) * 10.0f;       // dataref range is 0..10
    }
    setArr(R.windAlt, alt, n);
    setArr(R.windDir, dir, n);
    setArr(R.windSpeed, spd, n);
    setArr(R.shearDir, shd, n);
    setArr(R.shearSpeed, shs, n);
    setArr(R.turbulence, trb, n);
    setI(R.updateNow, 1);
}

void applyAtmo() {
    setF(R.visibility, metersFromT(m.visT) / M_PER_SM);
    setF(R.rain, clampv(m.rain, 0.0f, 1.0f));
    setF(R.pressure, m.hpa * 100.0f);
    applyTemperature(m.tempC);
    setF(R.runway, kFriction[clampv(m.runway, 0, 4)]);
    setI(R.updateNow, 1);
}

void pushAll() { applyClouds(); applyWind(); applyAtmo(); }

// XP12 has no lightning/thunderstorm dataref: storms come from cumulonimbus. This macro
// turns cloud layer 1 into a growing CB cell (the cloud tab shows what it did).
void applyStormMacro(float s) {
    if (s <= 0.001f) return;
    Cloud& c = m.cloud[0];
    c.type = 4;
    c.cov = 0.30f + 0.70f * s;
    c.baseFt = 2000.0f;
    c.topsFt = 12000.0f + 30000.0f * s;
    clampCloud(c);
}

// ====================================================================================
// Reading the sim into the model
// ====================================================================================
void syncModelFromSim() {
    float type[3], base[3], tops[3], cov[3];
    if (getArr(R.cloudType, type, 3) && getArr(R.cloudBase, base, 3) &&
        getArr(R.cloudTops, tops, 3) && getArr(R.cloudCover, cov, 3)) {
        for (int i = 0; i < 3; ++i) {
            Cloud& c = m.cloud[i];
            c.cov = clampv(cov[i], 0.0f, 1.0f);
            c.baseFt = base[i] / FT_TO_M;
            c.topsFt = tops[i] / FT_TO_M;
            c.type = c.cov > 0.02f ? (int)std::lround(clampv(type[i], 0.0f, 3.0f)) + 1 : 0;
            clampCloud(c);
        }
    }

    int n = mn(13, arrLen(R.windSpeed));
    if (n >= 2) {
        float alt[13], dir[13], spd[13], shs[13], trb[13];
        bool ok = getArr(R.windAlt, alt, n) && getArr(R.windDir, dir, n) && getArr(R.windSpeed, spd, n);
        if (ok) {
            if (!getArr(R.shearSpeed, shs, n)) for (int k = 0; k < n; ++k) shs[k] = 0.0f;
            if (!getArr(R.turbulence, trb, n)) for (int k = 0; k < n; ++k) trb[k] = 0.0f;
            const int idx[3] = {0, n / 2, n - 1};
            for (int i = 0; i < 3; ++i) {
                int k = idx[i];
                setWind(m.wind[i], alt[k] / FT_TO_M, dir[k], spd[k] / WIND_DREF_PER_KT,
                        shs[k] / WIND_DREF_PER_KT, clampv(trb[k] / 10.0f, 0.0f, 1.0f));
            }
            clampWind();
        }
    }

    if (R.pressure) m.hpa = clampv(getF(R.pressure) / 100.0f, 940.0f, 1060.0f);
    if (R.seaTemp) { m.tempC = clampv(getF(R.seaTemp), -40.0f, 50.0f); g_lastTempC = getF(R.seaTemp); }
    if (R.visibility) m.visT = tFromMeters(getF(R.visibility) * M_PER_SM);
    if (R.rain) m.rain = clampv(getF(R.rain), 0.0f, 1.0f);
    if (R.runway) {
        float f = getF(R.runway);
        m.runway = f < 0.5f ? 0 : (f <= 3.5f ? 1 : (f <= 6.5f ? 2 : (f <= 9.5f ? 3 : 4)));
    }
}

// ====================================================================================
// Master controls and presets
// ====================================================================================
bool isLive() { return getI(R.source) == SRC_REAL; }

void goLive() {
    setI(R.source, SRC_REAL);
    setI(R.changeMode, MODE_REAL);
    setI(R.updateNow, 1);
    g_customTaken = false;
}

// Switch X-Plane to manual weather (weather_source 0) the first time the user touches a
// control, or when leaving Live Weather. Start from what the sim currently shows.
void takeControl() {
    if (isLive()) syncModelFromSim();
    setI(R.source, SOURCE_FOR_CUSTOM);
    setI(R.changeMode, MODE_STATIC);
    setI(R.updateNow, 1);
    g_customTaken = true;
}

void ensureCustom() { if (isLive() || !g_customTaken) takeControl(); }

void clearClouds() {
    setCloud(m.cloud[0], 0, 0.0f, 3000.0f, 5000.0f);
    setCloud(m.cloud[1], 0, 0.0f, 8000.0f, 10000.0f);
    setCloud(m.cloud[2], 0, 0.0f, 28000.0f, 30000.0f);
}

void presetCavok() {
    clearClouds();
    setWind(m.wind[0], 0.0f, m.wind[0].dir, 0.0f, 0.0f, 0.0f);
    setWind(m.wind[1], 6000.0f, m.wind[1].dir, 0.0f, 0.0f, 0.0f);
    setWind(m.wind[2], 30000.0f, m.wind[2].dir, 0.0f, 0.0f, 0.0f);
    m.visT = 1.0f; m.rain = 0.0f; m.storm = 0.0f;
    m.hpa = 1013.25f; m.tempC = 15.0f; m.runway = 0;
}

void presetClear() {
    clearClouds();
    setWind(m.wind[0], 0.0f, 270.0f, 5.0f, 0.0f, 0.02f);
    setWind(m.wind[1], 6000.0f, 270.0f, 12.0f, 0.0f, 0.02f);
    setWind(m.wind[2], 30000.0f, 280.0f, 30.0f, 0.0f, 0.05f);
    m.visT = tFromMeters(60000.0f); m.rain = 0.0f; m.storm = 0.0f;
    m.hpa = 1018.0f; m.tempC = 18.0f; m.runway = 0;
}

void presetFair() {
    setCloud(m.cloud[0], 3, 0.35f, 4000.0f, 6500.0f);
    setCloud(m.cloud[1], 1 /*cirrus*/, 0.25f, 28000.0f, 31000.0f);
    setCloud(m.cloud[2], 0, 0.0f, 33000.0f, 35000.0f);
    setWind(m.wind[0], 0.0f, 250.0f, 8.0f, 4.0f, 0.10f);
    setWind(m.wind[1], 6000.0f, 260.0f, 18.0f, 0.0f, 0.10f);
    setWind(m.wind[2], 30000.0f, 270.0f, 35.0f, 0.0f, 0.15f);
    m.visT = tFromMeters(35000.0f); m.rain = 0.0f; m.storm = 0.0f;
    m.hpa = 1016.0f; m.tempC = 20.0f; m.runway = 0;
}

void presetOvercast() {
    setCloud(m.cloud[0], 2, 1.00f, 600.0f, 2200.0f);
    setCloud(m.cloud[1], 2, 0.70f, 3500.0f, 6500.0f);
    setCloud(m.cloud[2], 0, 0.0f, 28000.0f, 30000.0f);
    setWind(m.wind[0], 0.0f, 220.0f, 10.0f, 5.0f, 0.15f);
    setWind(m.wind[1], 6000.0f, 240.0f, 22.0f, 0.0f, 0.15f);
    setWind(m.wind[2], 30000.0f, 260.0f, 40.0f, 0.0f, 0.10f);
    m.visT = tFromMeters(2500.0f); m.rain = 0.25f; m.storm = 0.0f;
    m.hpa = 1007.0f; m.tempC = 9.0f; m.runway = 1;
}

void presetStorm() {
    setCloud(m.cloud[0], 4, 0.85f, 2000.0f, 38000.0f);
    setCloud(m.cloud[1], 3, 0.60f, 6000.0f, 10000.0f);
    setCloud(m.cloud[2], 1, 0.50f, 32000.0f, 36000.0f);
    setWind(m.wind[0], 0.0f, 200.0f, 20.0f, 25.0f, 0.60f);
    setWind(m.wind[1], 6000.0f, 220.0f, 35.0f, 20.0f, 0.70f);
    setWind(m.wind[2], 30000.0f, 240.0f, 55.0f, 10.0f, 0.50f);
    m.visT = tFromMeters(4000.0f); m.rain = 0.80f; m.storm = 0.80f;
    m.hpa = 1002.0f; m.tempC = 24.0f; m.runway = 2;
}

void presetBlizzard() {
    setCloud(m.cloud[0], 2, 1.00f, 400.0f, 5000.0f);
    setCloud(m.cloud[1], 2, 1.00f, 6000.0f, 12000.0f);
    setCloud(m.cloud[2], 0, 0.0f, 28000.0f, 30000.0f);
    setWind(m.wind[0], 0.0f, 330.0f, 28.0f, 20.0f, 0.50f);
    setWind(m.wind[1], 6000.0f, 340.0f, 40.0f, 15.0f, 0.50f);
    setWind(m.wind[2], 30000.0f, 350.0f, 60.0f, 10.0f, 0.40f);
    m.visT = tFromMeters(400.0f); m.rain = 0.90f; m.storm = 0.0f;   // falls as snow below 0 C
    m.hpa = 996.0f; m.tempC = -9.0f; m.runway = 3;
}

void runPreset(void (*fn)()) {
    ensureCustom();
    fn();
    pushAll();
}

void regenWeather() {
    XPLMCommandRef c = XPLMFindCommand("sim/operation/regen_weather");
    if (c) XPLMCommandOnce(c);
}

// ====================================================================================
// Immediate-mode UI core
// ====================================================================================
struct Rect { float l, b, r, t; };
struct Col { float r, g, b, a; };

const Col C_BG    {0.055f, 0.063f, 0.082f, 0.97f};
const Col C_CARD  {0.095f, 0.106f, 0.137f, 1.0f};
const Col C_BTN   {0.150f, 0.165f, 0.208f, 1.0f};
const Col C_BTNH  {0.205f, 0.225f, 0.282f, 1.0f};
const Col C_BTNP  {0.110f, 0.122f, 0.155f, 1.0f};
const Col C_OFF   {0.100f, 0.108f, 0.135f, 1.0f};
const Col C_LINE  {0.190f, 0.210f, 0.265f, 1.0f};
const Col C_TXT   {0.925f, 0.945f, 0.975f, 1.0f};
const Col C_DIM   {0.560f, 0.600f, 0.690f, 1.0f};
const Col C_FAINT {0.380f, 0.410f, 0.480f, 1.0f};
const Col C_ACC   {0.255f, 0.575f, 1.000f, 1.0f};
const Col C_ACCH  {0.370f, 0.655f, 1.000f, 1.0f};
const Col C_GRN   {0.180f, 0.780f, 0.460f, 1.0f};
const Col C_GRNH  {0.260f, 0.850f, 0.540f, 1.0f};
const Col C_RED   {0.640f, 0.200f, 0.230f, 1.0f};
const Col C_REDH  {0.780f, 0.270f, 0.300f, 1.0f};
const Col C_AMB   {0.980f, 0.760f, 0.220f, 1.0f};
const Col C_TRACK {0.205f, 0.225f, 0.285f, 1.0f};

enum class Sty { Neutral, Accent, Green, Red, Tab };

constexpr float TOP_INSET = 24.0f;   // leave room for X-Plane's title bar
constexpr float PAD = 14.0f;
constexpr float BTN_H = 28.0f;
constexpr float ROW_H = 28.0f;
constexpr float HEAD_H = 24.0f;
constexpr float FOOT_H = 28.0f;

XPLMWindowID g_win = nullptr;
XPLMMenuID g_menu = nullptr;
XPLMCommandRef g_cmd = nullptr;

int g_tab = 0;                       // 0 clouds, 1 wind, 2 atmosphere
float g_scroll = 0.0f, g_contentH = 0.0f;
float g_x0 = 0.0f, g_x1 = 0.0f;
Rect g_clip = {0, 0, 0, 0}, g_view = {0, 0, 0, 0};
int g_fontH = 12;
int g_idCounter = 0, g_pressedId = 0, g_activeId = 0;
int g_liveSync = 0, g_hintFrames = 0;
int g_hoverX = -100000, g_hoverY = -100000, g_hoverAge = 999;
bool g_captured = false;
std::vector<Rect> g_hot;

struct Mouse { int x = 0, y = 0; bool down = false, pressed = false, released = false; } g_m;

inline bool inside(const Rect& q, int x, int y) { return x >= q.l && x <= q.r && y >= q.b && y <= q.t; }
bool hoverIn(const Rect& q) {
    if (g_m.down) return inside(q, g_m.x, g_m.y);
    return g_hoverAge < 4 && inside(q, g_hoverX, g_hoverY);
}
bool rectVisible(const Rect& q) { return q.t <= g_clip.t + 0.5f && q.b >= g_clip.b - 0.5f; }

// ---- drawing primitives -------------------------------------------------------------
void gfxState() { XPLMSetGraphicsState(0, 0, 0, 0, 1, 1, 0); }

void fillRect(const Rect& q, const Col& c) {
    gfxState();
    glColor4f(c.r, c.g, c.b, c.a);
    glBegin(GL_QUADS);
    glVertex2f(q.l, q.b); glVertex2f(q.r, q.b); glVertex2f(q.r, q.t); glVertex2f(q.l, q.t);
    glEnd();
}

void fillRRect(const Rect& q, float rad, const Col& c) {
    float w = q.r - q.l, h = q.t - q.b;
    if (w <= 0.0f || h <= 0.0f) return;
    rad = mn(rad, mn(w, h) * 0.5f);
    gfxState();
    glColor4f(c.r, c.g, c.b, c.a);
    glBegin(GL_TRIANGLE_FAN);
    glVertex2f((q.l + q.r) * 0.5f, (q.b + q.t) * 0.5f);
    const float cx[4] = {q.r - rad, q.l + rad, q.l + rad, q.r - rad};
    const float cy[4] = {q.t - rad, q.t - rad, q.b + rad, q.b + rad};
    const int steps = 6;
    for (int k = 0; k < 4; ++k) {
        for (int s = 0; s <= steps; ++s) {
            float a = (k * 90.0f + s * 90.0f / steps) * 0.0174532925f;
            glVertex2f(cx[k] + rad * std::cos(a), cy[k] + rad * std::sin(a));
        }
    }
    glVertex2f(cx[0] + rad, cy[0]);
    glEnd();
}

void fillCircle(float x, float y, float rad, const Col& c) {
    gfxState();
    glColor4f(c.r, c.g, c.b, c.a);
    glBegin(GL_TRIANGLE_FAN);
    glVertex2f(x, y);
    const int n = 20;
    for (int i = 0; i <= n; ++i) {
        float a = (float)i / n * 6.2831853f;
        glVertex2f(x + rad * std::cos(a), y + rad * std::sin(a));
    }
    glEnd();
}

void drawText(float x, float y, const char* s, const Col& c) {
    float col[3] = {c.r, c.g, c.b};
    XPLMDrawString(col, (int)x, (int)y, const_cast<char*>(s), nullptr, xplmFont_Proportional);
}
float textW(const char* s) { return XPLMMeasureString(xplmFont_Proportional, s, (int)std::strlen(s)); }
float baselineIn(const Rect& r) { return r.b + (r.t - r.b - (float)g_fontH) * 0.5f + 2.0f; }
void textCentered(const Rect& r, const char* s, const Col& c) {
    drawText(r.l + (r.r - r.l - textW(s)) * 0.5f, baselineIn(r), s, c);
}
void textRight(const Rect& r, const char* s, const Col& c) {
    drawText(r.r - textW(s), baselineIn(r), s, c);
}
void textLeft(const Rect& r, const char* s, const Col& c) { drawText(r.l, baselineIn(r), s, c); }

// ---- widgets ------------------------------------------------------------------------
bool uiButton(const Rect& r, const char* label, Sty sty, bool on, bool enabled) {
    int id = ++g_idCounter;
    if (!rectVisible(r)) return false;
    g_hot.push_back(r);
    bool hover = enabled && hoverIn(r);
    bool pressing = enabled && g_pressedId == id && g_m.down;

    Col bg = C_BTN, fg = C_TXT;
    switch (sty) {
        case Sty::Neutral:
            bg = on ? C_ACC : (hover ? C_BTNH : C_BTN); fg = C_TXT; break;
        case Sty::Accent:
            bg = on ? C_ACC : (hover ? C_BTNH : C_BTN); fg = on ? Col{1, 1, 1, 1} : C_DIM; break;
        case Sty::Green:
            bg = on ? (hover ? C_GRNH : C_GRN) : (hover ? C_BTNH : C_BTN);
            fg = on ? Col{0.02f, 0.10f, 0.05f, 1.0f} : C_GRN; break;
        case Sty::Red:
            bg = hover ? C_REDH : C_RED; fg = Col{1.0f, 0.93f, 0.93f, 1.0f}; break;
        case Sty::Tab:
            bg = on ? C_ACC : (hover ? C_BTNH : C_CARD); fg = on ? Col{1, 1, 1, 1} : C_DIM; break;
    }
    if (pressing) bg = (sty == Sty::Red) ? C_RED : C_BTNP;
    if (!enabled) { bg = C_OFF; fg = C_FAINT; }

    fillRRect(r, 7.0f, bg);
    textCentered(r, label, fg);

    bool clicked = false;
    if (g_m.pressed && inside(r, g_m.x, g_m.y)) {
        if (enabled) g_pressedId = id; else g_hintFrames = 240;
    }
    if (g_m.released && enabled && g_pressedId == id && inside(r, g_m.x, g_m.y)) clicked = true;
    return clicked;
}

// Draws a labelled slider row at the given top edge (uses g_x0/g_x1). Returns true when the
// user changed the value this frame.
bool uiSlider(float top, const char* label, float* v, float lo, float hi, const char* valueText,
              bool enabled, float step) {
    int id = ++g_idCounter;
    Rect row{g_x0, top - ROW_H, g_x1, top};
    if (!rectVisible(row)) return false;
    g_hot.push_back(row);

    float width = g_x1 - g_x0;
    float labelW = mn(190.0f, width * 0.32f);
    float valW = mn(176.0f, width * 0.30f);
    float trL = g_x0 + labelW + 6.0f;
    float trR = g_x1 - valW - 8.0f;
    if (trR - trL < 60.0f) trR = trL + 60.0f;
    float cy = (row.b + row.t) * 0.5f;
    Rect hit{trL - 9.0f, cy - 13.0f, trR + 9.0f, cy + 13.0f};

    if (g_m.pressed && inside(hit, g_m.x, g_m.y)) {
        if (enabled) g_activeId = id; else g_hintFrames = 240;
    }
    bool changed = false;
    if (enabled && g_activeId == id && (g_m.down || g_m.released)) {
        float nt = clampv((g_m.x - trL) / (trR - trL), 0.0f, 1.0f);
        float nv = lo + nt * (hi - lo);
        if (step > 0.0f) nv = std::round(nv / step) * step;
        nv = clampv(nv, lo, hi);
        if (nv != *v) { *v = nv; changed = true; }
    }

    float t = clampv((*v - lo) / (hi - lo), 0.0f, 1.0f);
    bool active = (g_activeId == id);
    bool hover = enabled && hoverIn(hit);
    float kx = trL + (trR - trL) * t;

    textLeft(Rect{row.l, row.b, row.l + labelW, row.t}, label, enabled ? C_DIM : C_FAINT);
    fillRRect(Rect{trL, cy - 3.0f, trR, cy + 3.0f}, 3.0f, C_TRACK);
    if (kx > trL + 1.0f) fillRRect(Rect{trL, cy - 3.0f, kx, cy + 3.0f}, 3.0f, enabled ? C_ACC : C_LINE);
    float kr = (active || hover) ? 9.5f : 8.0f;
    fillCircle(kx, cy, kr, enabled ? (active ? C_ACCH : Col{0.93f, 0.95f, 0.98f, 1.0f}) : C_LINE);
    if (enabled) fillCircle(kx, cy, kr - 4.0f, C_ACC);
    textRight(Rect{trR + 12.0f, row.b, row.r, row.t}, valueText, enabled ? C_TXT : C_FAINT);
    return changed;
}

void uiHeader(float top, const char* text) {
    ++g_idCounter;
    Rect r{g_x0, top - HEAD_H, g_x1, top};
    if (!rectVisible(r)) return;
    drawText(g_x0, r.b + 6.0f, text, C_ACC);
    float lx = g_x0 + textW(text) + 10.0f;
    fillRect(Rect{lx, r.b + 10.0f, g_x1, r.b + 11.0f}, C_LINE);
}

void uiNote(float top, const char* text) {
    ++g_idCounter;
    Rect r{g_x0, top - 20.0f, g_x1, top};
    if (!rectVisible(r)) return;
    drawText(g_x0, r.b + 5.0f, text, C_FAINT);
}

// ====================================================================================
// Tabs
// ====================================================================================
void fmtFeet(float v, char* o, size_t n) { std::snprintf(o, n, "%d ft", (int)std::lround(v)); }
void fmtPct(float v, char* o, size_t n) { std::snprintf(o, n, "%d%%", (int)std::lround(v * 100.0f)); }

float tabClouds(float y, bool live) {
    const char* names[3] = {"CLOUD LAYER 1  (LOW)", "CLOUD LAYER 2  (MID)", "CLOUD LAYER 3  (HIGH)"};
    char txt[64];
    for (int i = 0; i < 3; ++i) {
        Cloud& c = m.cloud[i];
        uiHeader(y, names[i]); y -= HEAD_H;

        std::snprintf(txt, sizeof(txt), "Type:  %s   (click to cycle)", kCloudNames[c.type]);
        Rect br{g_x0, y - BTN_H, g_x0 + mn(320.0f, g_x1 - g_x0), y};
        if (uiButton(br, txt, Sty::Neutral, c.type > 0, !live)) {
            c.type = (c.type + 1) % 5;
            if (c.type > 0 && c.cov < 0.05f) c.cov = 0.5f;
            g_dirtyClouds = true;
        }
        y -= BTN_H + 6.0f;

        float v = c.baseFt;
        fmtFeet(v, txt, sizeof(txt));
        if (uiSlider(y, "Base altitude", &v, 0.0f, 40000.0f, txt, !live, 100.0f)) {
            c.baseFt = v; clampCloud(c); g_dirtyClouds = true;
        }
        y -= ROW_H;

        v = c.topsFt;
        fmtFeet(v, txt, sizeof(txt));
        if (uiSlider(y, "Tops altitude", &v, 500.0f, 50000.0f, txt, !live, 100.0f)) {
            c.topsFt = v; clampCloud(c); g_dirtyClouds = true;
        }
        y -= ROW_H;

        v = c.cov;
        fmtPct(v, txt, sizeof(txt));
        if (uiSlider(y, "Coverage", &v, 0.0f, 1.0f, txt, !live, 0.01f)) {
            c.cov = v; g_dirtyClouds = true;
        }
        y -= ROW_H + 10.0f;
    }
    uiNote(y, "Tops are kept at least 500 ft above the base. Clouds take about a minute to fade in.");
    y -= 24.0f;
    return y;
}

float tabWind(float y, bool live) {
    const char* names[3] = {"SURFACE WIND", "MID WIND", "UPPER WIND"};
    const float altLo[3] = {0.0f, 1000.0f, 5000.0f};
    const float altHi[3] = {5000.0f, 30000.0f, 50000.0f};
    const float altStep[3] = {100.0f, 500.0f, 500.0f};
    char txt[64];
    for (int i = 0; i < 3; ++i) {
        WindL& w = m.wind[i];
        uiHeader(y, names[i]); y -= HEAD_H;

        float v = w.altFt;
        fmtFeet(v, txt, sizeof(txt));
        if (uiSlider(y, "Altitude (MSL)", &v, altLo[i], altHi[i], txt, !live, altStep[i])) {
            w.altFt = v; clampWind(); g_dirtyWind = true;
        }
        y -= ROW_H;

        v = w.dir;
        std::snprintf(txt, sizeof(txt), "%03d deg", (int)std::lround(v) % 360);
        if (uiSlider(y, "Direction (from)", &v, 0.0f, 360.0f, txt, !live, 1.0f)) {
            w.dir = v; g_dirtyWind = true;
        }
        y -= ROW_H;

        v = w.spd;
        std::snprintf(txt, sizeof(txt), "%d kt", (int)std::lround(v));
        if (uiSlider(y, "Speed", &v, 0.0f, 100.0f, txt, !live, 1.0f)) {
            w.spd = v; g_dirtyWind = true;
        }
        y -= ROW_H;

        v = w.gust;
        std::snprintf(txt, sizeof(txt), "%d kt", (int)std::lround(v));
        if (uiSlider(y, "Gust / shear", &v, 0.0f, 60.0f, txt, !live, 1.0f)) {
            w.gust = v; g_dirtyWind = true;
        }
        y -= ROW_H;

        v = w.turb;
        std::snprintf(txt, sizeof(txt), "%.2f", v);
        if (uiSlider(y, "Turbulence", &v, 0.0f, 1.0f, txt, !live, 0.01f)) {
            w.turb = v; g_dirtyWind = true;
        }
        y -= ROW_H + 10.0f;
    }
    uiNote(y, "Three control layers; X-Plane's 13 wind layers are interpolated between them.");
    y -= 24.0f;
    return y;
}

float tabAtmo(float y, bool live) {
    char txt[96];
    uiHeader(y, "VISIBILITY AND PRECIPITATION"); y -= HEAD_H;

    float v = m.visT;
    float meters = metersFromT(v);
    if (meters < 1000.0f) std::snprintf(txt, sizeof(txt), "%d m", (int)(std::lround(meters / 10.0f) * 10));
    else std::snprintf(txt, sizeof(txt), "%.1f km", meters / 1000.0f);
    if (uiSlider(y, "Visibility", &v, 0.0f, 1.0f, txt, !live, 0.0f)) { m.visT = v; g_dirtyAtmo = true; }
    y -= ROW_H;

    v = m.rain;
    std::snprintf(txt, sizeof(txt), "%.2f", v);
    if (uiSlider(y, "Rain / precipitation", &v, 0.0f, 1.0f, txt, !live, 0.01f)) { m.rain = v; g_dirtyAtmo = true; }
    y -= ROW_H;

    v = m.storm;
    if (v < 0.01f) std::snprintf(txt, sizeof(txt), "off"); else std::snprintf(txt, sizeof(txt), "%.2f", v);
    if (uiSlider(y, "Thunderstorm", &v, 0.0f, 1.0f, txt, !live, 0.01f)) {
        m.storm = v; applyStormMacro(v); g_dirtyClouds = true;
    }
    y -= ROW_H;
    uiNote(y, "XP12 has no lightning dataref: this builds a cumulonimbus cell in cloud layer 1.");
    y -= 28.0f;

    uiHeader(y, "PRESSURE AND TEMPERATURE"); y -= HEAD_H;

    v = m.hpa;
    std::snprintf(txt, sizeof(txt), "%.1f hPa / %.2f inHg", v, v * HPA_TO_INHG);
    if (uiSlider(y, "QNH / pressure", &v, 940.0f, 1060.0f, txt, !live, 0.25f)) { m.hpa = v; g_dirtyAtmo = true; }
    y -= ROW_H;

    v = m.tempC;
    std::snprintf(txt, sizeof(txt), "%.1f C", v);
    if (uiSlider(y, "Sea level temperature", &v, -40.0f, 50.0f, txt, !live, 0.5f)) { m.tempC = v; g_dirtyAtmo = true; }
    y -= ROW_H + 10.0f;

    uiHeader(y, "RUNWAY SURFACE"); y -= HEAD_H;
    const float gap = 8.0f;
    float bw = ((g_x1 - g_x0) - 4.0f * gap) / 5.0f;
    for (int i = 0; i < 5; ++i) {
        float bx = g_x0 + i * (bw + gap);
        if (uiButton(Rect{bx, y - BTN_H, bx + bw, y}, kRunwayNames[i], Sty::Neutral, m.runway == i, !live)) {
            m.runway = i; g_dirtyAtmo = true;
        }
    }
    y -= BTN_H + 14.0f;
    uiNote(y, "Precipitation falls as snow when the sea level temperature is below freezing.");
    y -= 24.0f;
    return y;
}

// ====================================================================================
// Window callbacks
// ====================================================================================
void drawCb(XPLMWindowID win, void*) {
    int l, t, r, b;
    XPLMGetWindowGeometry(win, &l, &t, &r, &b);
    XPLMGetFontDimensions(xplmFont_Proportional, nullptr, &g_fontH, nullptr);
    if (g_fontH < 8) g_fontH = 12;

    g_idCounter = 0;
    g_hot.clear();
    ++g_hoverAge;
    if (g_hintFrames > 0) --g_hintFrames;

    const int src = getI(R.source);
    const bool live = (src == SRC_REAL);
    if (live) {
        g_customTaken = false;
        if (++g_liveSync >= 30) { g_liveSync = 0; syncModelFromSim(); }   // mirror the real weather
    }

    Rect full{(float)l, (float)b, (float)r, (float)t};
    g_clip = full;
    fillRRect(Rect{l + 3.0f, b + 3.0f, r - 3.0f, t - TOP_INSET}, 10.0f, C_BG);

    g_x0 = l + PAD;
    g_x1 = r - PAD;
    const float W = g_x1 - g_x0;
    float y = t - TOP_INSET - 12.0f;

    // ---- master controls ----
    const float gap = 8.0f;
    const float usable = W - 3.0f * gap;
    const float bw[4] = {usable * 0.27f, usable * 0.20f, usable * 0.29f, usable * 0.24f};
    float bx = g_x0;
    if (uiButton(Rect{bx, y - BTN_H, bx + bw[0], y}, "LIVE WEATHER", Sty::Green, live, true)) goLive();
    bx += bw[0] + gap;
    if (uiButton(Rect{bx, y - BTN_H, bx + bw[1], y}, "CUSTOM", Sty::Accent, !live, true)) {
        if (live) takeControl();
    }
    bx += bw[1] + gap;
    if (uiButton(Rect{bx, y - BTN_H, bx + bw[2], y}, "RESET (CAVOK)", Sty::Red, false, true)) runPreset(presetCavok);
    bx += bw[2] + gap;
    if (uiButton(Rect{bx, y - BTN_H, bx + bw[3], y}, "REFRESH SKY", Sty::Neutral, false, true)) regenWeather();
    y -= BTN_H + 8.0f;

    // status line
    {
        char st[160];
        const char* srcName = src == SRC_PRESET ? "Preset" : src == SRC_REAL ? "Real Weather"
                            : src == SRC_CONTROLPAD ? "Controlpad" : src == SRC_PLUGIN ? "Plugin" : "Unknown";
        if (!R.source) std::snprintf(st, sizeof(st), "weather_source dataref not found - see Log.txt");
        else if (live) std::snprintf(st, sizeof(st), "LIVE WEATHER active  -  sliders locked (X-Plane source: %s)", srcName);
        else std::snprintf(st, sizeof(st), "CUSTOM WEATHER active  -  X-Plane source: %s", srcName);
        Rect sr{g_x0, y - 18.0f, g_x1, y};
        fillCircle(g_x0 + 5.0f, (sr.b + sr.t) * 0.5f, 4.5f, live ? C_GRN : C_ACC);
        textLeft(Rect{g_x0 + 16.0f, sr.b, sr.r, sr.t}, st, live ? C_GRN : C_DIM);
        y -= 24.0f;
    }

    // ---- presets ----
    drawText(g_x0, y - 14.0f, "QUICK PRESETS", C_FAINT);
    y -= 20.0f;
    {
        struct P { const char* name; void (*fn)(); };
        const P presets[5] = {{"Clear", presetClear}, {"Fair Weather", presetFair},
                              {"Overcast IFR", presetOvercast}, {"Thunderstorm", presetStorm},
                              {"Blizzard", presetBlizzard}};
        float pw = (W - 4.0f * gap) / 5.0f;
        for (int i = 0; i < 5; ++i) {
            float px = g_x0 + i * (pw + gap);
            if (uiButton(Rect{px, y - BTN_H, px + pw, y}, presets[i].name, Sty::Neutral, false, true))
                runPreset(presets[i].fn);
        }
        y -= BTN_H + 12.0f;
    }

    // ---- tabs ----
    {
        const char* tabs[3] = {"Clouds", "Wind and Turbulence", "Atmosphere and Surface"};
        fillRRect(Rect{g_x0, y - 34.0f, g_x1, y}, 9.0f, C_CARD);
        float tw = (W - 8.0f) / 3.0f;
        for (int i = 0; i < 3; ++i) {
            float tx = g_x0 + 4.0f + i * tw;
            if (uiButton(Rect{tx + 2.0f, y - 31.0f, tx + tw - 2.0f, y - 3.0f}, tabs[i], Sty::Tab, g_tab == i, true)) {
                g_tab = i;
                g_scroll = 0.0f;
            }
        }
        y -= 34.0f + 10.0f;
    }

    // ---- scrolling content viewport ----
    g_view = Rect{g_x0, b + FOOT_H, g_x1, y};
    const float viewH = g_view.t - g_view.b;
    if (viewH > 60.0f) {
        float maxScroll = mx(0.0f, g_contentH - viewH);
        g_scroll = clampv(g_scroll, 0.0f, maxScroll);
        g_clip = g_view;
        float cy = g_view.t + g_scroll;
        float endY = cy;
        switch (g_tab) {
            case 0: endY = tabClouds(cy, live); break;
            case 1: endY = tabWind(cy, live); break;
            default: endY = tabAtmo(cy, live); break;
        }
        g_contentH = cy - endY;

        if (g_contentH > viewH + 1.0f) {   // slim scrollbar
            float trackT = g_view.t, trackB = g_view.b;
            float thumbH = mx(24.0f, (trackT - trackB) * viewH / g_contentH);
            float frac = g_scroll / mx(1.0f, g_contentH - viewH);
            float thumbT = trackT - (trackT - trackB - thumbH) * frac;
            g_clip = full;
            fillRRect(Rect{g_x1 + 4.0f, trackB, g_x1 + 8.0f, trackT}, 2.0f, C_CARD);
            fillRRect(Rect{g_x1 + 4.0f, thumbT - thumbH, g_x1 + 8.0f, thumbT}, 2.0f, C_LINE);
        }
    }

    // ---- footer ----
    g_clip = full;
    if (g_hintFrames > 0)
        drawText(g_x0, b + 10.0f, "Live Weather is on. Click CUSTOM or a preset to take control.", C_AMB);
    else
        drawText(g_x0, b + 10.0f, "Mouse wheel scrolls. Changes are written to sim/weather/region/*.", C_FAINT);

    // ---- apply what the user changed this frame ----
    if (g_dirtyClouds || g_dirtyWind || g_dirtyAtmo) {
        if (!live) {
            ensureCustom();
            if (g_dirtyClouds) applyClouds();
            if (g_dirtyWind) applyWind();
            if (g_dirtyAtmo) applyAtmo();
        }
        g_dirtyClouds = g_dirtyWind = g_dirtyAtmo = false;
    }

    // ---- end of frame input bookkeeping ----
    g_m.pressed = false;
    if (g_m.released) {
        g_m.released = false;
        g_pressedId = 0;
        g_activeId = 0;
    }
}

int mouseCb(XPLMWindowID win, int x, int y, XPLMMouseStatus status, void*) {
    g_m.x = x;
    g_m.y = y;
    if (status == xplm_MouseDown) {
        if (!XPLMIsWindowInFront(win)) XPLMBringWindowToFront(win);
        bool hit = false;
        for (const Rect& q : g_hot) if (inside(q, x, y)) { hit = true; break; }
        if (!hit) return 0;                 // let X-Plane handle it (moving / resizing)
        g_captured = true;
        g_m.down = true;
        g_m.pressed = true;
        return 1;
    }
    if (!g_captured) return 0;
    if (status == xplm_MouseUp) {
        g_m.down = false;
        g_m.released = true;
        g_captured = false;
    }
    return 1;
}

int rightClickCb(XPLMWindowID, int, int, XPLMMouseStatus, void*) { return 0; }
void keyCb(XPLMWindowID, char, XPLMKeyFlags, char, void*, int) {}

XPLMCursorStatus cursorCb(XPLMWindowID, int x, int y, void*) {
    g_hoverX = x;
    g_hoverY = y;
    g_hoverAge = 0;
    return xplm_CursorDefault;
}

int wheelCb(XPLMWindowID, int x, int y, int wheel, int clicks, void*) {
    if (wheel != 0 || !inside(g_view, x, y)) return 0;
    g_scroll -= (float)clicks * 36.0f;
    return 1;
}

void defaultGeometry(int out[4]) {      // left, top, right, bottom
    int L, T, Rt, B;
    XPLMGetScreenBoundsGlobal(&L, &T, &Rt, &B);
    int h = mn(720, T - B - 120);
    if (h < 480) h = 480;
    out[0] = L + 80;
    out[1] = T - 80;
    out[2] = out[0] + 600;
    out[3] = out[1] - h;
}

void createWindow() {
    int g[4];
    defaultGeometry(g);
    XPLMCreateWindow_t p = {};
    p.structSize = sizeof(p);
    p.left = g[0];
    p.top = g[1];
    p.right = g[2];
    p.bottom = g[3];
    p.visible = 1;
    p.drawWindowFunc = drawCb;
    p.handleMouseClickFunc = mouseCb;
    p.handleRightClickFunc = rightClickCb;
    p.handleMouseWheelFunc = wheelCb;
    p.handleKeyFunc = keyCb;
    p.handleCursorFunc = cursorCb;
    p.refcon = nullptr;
    p.layer = xplm_WindowLayerFloatingWindows;
    p.decorateAsFloatingWindow = xplm_WindowDecorationRoundRectangle;
    g_win = XPLMCreateWindowEx(&p);
    if (!g_win) { logLine("could not create window"); return; }
    XPLMSetWindowTitle(g_win, "Weather Controller");
    XPLMSetWindowResizingLimits(g_win, 500, 480, 1600, 1400);
    const int vr = R.vrEnabled ? XPLMGetDatai(R.vrEnabled) : 0;
    XPLMSetWindowPositioningMode(g_win, vr ? xplm_WindowVR : xplm_WindowPositionFree, -1);
}

void togglePanel() {
    if (!g_win) {
        initModel();
        syncModelFromSim();
        createWindow();
        return;
    }
    if (XPLMGetWindowIsVisible(g_win)) {
        XPLMSetWindowIsVisible(g_win, 0);
    } else {
        syncModelFromSim();
        XPLMSetWindowIsVisible(g_win, 1);
        XPLMBringWindowToFront(g_win);
    }
}

int toggleCommand(XPLMCommandRef, XPLMCommandPhase phase, void*) {
    if (phase == xplm_CommandBegin) togglePanel();
    return 1;
}

void menuHandler(void*, void*) { togglePanel(); }

}  // namespace

// ====================================================================================
// Plugin lifecycle
// ====================================================================================
PLUGIN_API int XPluginStart(char* outName, char* outSig, char* outDesc) {
    std::strcpy(outName, "Weather Controller");
    std::strcpy(outSig, "dev.weathercontroller.panel");
    std::strcpy(outDesc, "Modern control panel for X-Plane 12 regional weather.");

    R.source      = findRef("sim/weather/region/weather_source");
    R.changeMode  = findRef("sim/weather/region/change_mode");
    R.updateNow   = findRef("sim/weather/region/update_immediately");
    R.cloudType   = findRef("sim/weather/region/cloud_type");
    R.cloudBase   = findRef("sim/weather/region/cloud_base_msl_m");
    R.cloudTops   = findRef("sim/weather/region/cloud_tops_msl_m");
    R.cloudCover  = findRef("sim/weather/region/cloud_coverage_percent");
    R.windAlt     = findRef("sim/weather/region/wind_altitude_msl_m");
    R.windDir     = findRef("sim/weather/region/wind_direction_degt");
    R.windSpeed   = findRef("sim/weather/region/wind_speed_msc");
    R.shearDir    = findRef("sim/weather/region/shear_direction_degt");
    R.shearSpeed  = findRef("sim/weather/region/shear_speed_msc");
    R.turbulence  = findRef("sim/weather/region/turbulence");
    R.pressure    = findRef("sim/weather/region/sealevel_pressure_pas");
    R.seaTemp     = findRef("sim/weather/region/sealevel_temperature_c");
    R.tempAloft   = findRef("sim/weather/region/temperatures_aloft_deg_c");
    R.dewpoint    = findRef("sim/weather/region/dewpoint_deg_c");
    R.visibility  = findRef("sim/weather/region/visibility_reported_sm");
    R.rain        = findRef("sim/weather/region/rain_percent");
    R.runway      = findRef("sim/weather/region/runway_friction");
    R.vrEnabled   = XPLMFindDataRef("sim/graphics/VR/enabled");

    initModel();

    g_cmd = XPLMCreateCommand("weathercontroller/toggle_panel", "Show or hide the Weather Controller panel");
    XPLMRegisterCommandHandler(g_cmd, toggleCommand, 1, nullptr);

    int sub = XPLMAppendMenuItem(XPLMFindPluginsMenu(), "Weather Controller", nullptr, 1);
    g_menu = XPLMCreateMenu("Weather Controller", XPLMFindPluginsMenu(), sub, menuHandler, nullptr);
    XPLMAppendMenuItem(g_menu, "Toggle Control Panel", nullptr, 1);

    logLine(R.missing == 0 ? "loaded" : "loaded, but some datarefs are missing");
    return 1;
}

PLUGIN_API void XPluginStop(void) {
    if (g_cmd) XPLMUnregisterCommandHandler(g_cmd, toggleCommand, 1, nullptr);
    if (g_menu) { XPLMDestroyMenu(g_menu); g_menu = nullptr; }
    if (g_win) { XPLMDestroyWindow(g_win); g_win = nullptr; }
}

PLUGIN_API int XPluginEnable(void) { return 1; }

PLUGIN_API void XPluginDisable(void) {
    if (g_win) XPLMSetWindowIsVisible(g_win, 0);
}

PLUGIN_API void XPluginReceiveMessage(XPLMPluginID inFrom, int inMsg, void*) {
    if (!g_win || inFrom != XPLM_PLUGIN_XPLANE) return;
    if (inMsg == XPLM_MSG_ENTERED_VR) {
        XPLMSetWindowPositioningMode(g_win, xplm_WindowVR, -1);
    } else if (inMsg == XPLM_MSG_EXITING_VR && XPLMWindowIsInVR(g_win)) {
        XPLMSetWindowPositioningMode(g_win, xplm_WindowPositionFree, -1);
        int g[4];
        defaultGeometry(g);
        XPLMSetWindowGeometry(g_win, g[0], g[1], g[2], g[3]);
    }
}
