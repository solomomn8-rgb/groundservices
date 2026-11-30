//==============================================================================
//  Custom Weather Control Panel — X-Plane 12 Native Plugin (C++, XPLM400 / SDK 4.0+)
//==============================================================================
//  Standalone .xpl plugin — zero Lua / FlyWithLua / Python / SASL dependencies.
//  Built only against the official X-Plane 12 SDK (C API) + OpenGL.
//
//  Dataref policy: strictly XP12 region datarefs under sim/weather/region/.
//  The kDataRefNames constants follow the public XP12 deprecation mapping
//  (sim/weather/*  ->  sim/weather/region/*). Open DataRefEditor inside
//  X-Plane 12, search "sim/weather/region", and adjust the constants below if
//  your installed SDK revision spells any of them differently.
//
//  Install into:
//    X-Plane 12/Resources/plugins/CustomWeather/64/win.xpl   (Windows)
//    X-Plane 12/Resources/plugins/CustomWeather/64/mac.xpl   (macOS)
//    X-Plane 12/Resources/plugins/CustomWeather/64/lin.xpl   (Linux)
//==============================================================================

#if defined(_WIN64) || defined(_WIN32)
#   ifndef IBM
#       define IBM
#   endif
#elif defined(__APPLE__) || defined(__MACH__)
#   ifndef APL
#       define APL
#   endif
#elif defined(__linux__)
#   ifndef LIN
#       define LIN
#   endif
#endif

#ifndef XPLM400
#   define XPLM400
#endif

#include <XPLMDefs.h>
#include <XPLMDataAccess.h>
#include <XPLMDisplay.h>
#include <XPLMMenus.h>
#include <XPLMGraphics.h>
#include <XPLMProcessing.h>
#include <XPLMUtilities.h>

#if defined(IBM)
#   include <windows.h>
#   include <GL/gl.h>
#   ifndef _CRT_SECURE_NO_WARNINGS
#       define _CRT_SECURE_NO_WARNINGS 1
#   endif
#elif defined(APL)
#   include <OpenGL/gl.h>
#elif defined(LIN)
#   include <GL/gl.h>
#endif

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>

//------------------------------------------------------------------------------
// Unit conversions.  XP12 region datarefs are SI (metres, m/s, deg C).
//------------------------------------------------------------------------------
static inline float FtToM(float ft)   { return ft * 0.3048f; }
static inline float MToFt(float m)    { return m * (1.0f / 0.3048f); }
static inline float KtsToMps(float k) { return k * 0.514444f; }
static inline float MpsToKts(float m) { return m * (1.0f / 0.514444f); }
static inline float HpaToInHg(float h){ return h * 0.02952998f; }  // 1013.25 hPa -> 29.92 inHg
static inline float InHgToHpa(float i){ return i * 33.8639f; }

//------------------------------------------------------------------------------
// XP12 region dataref names.  VERIFY WITH DATAREFEDITOR IN X-PLANE 12.
//------------------------------------------------------------------------------
struct DataRefNames {
    const char * weatherSource    = "sim/weather/region/weather_source";       // int   0 = custom, 1 = real-world / live
    const char * updateImmediately= "sim/weather/region/update_immediately";   // int
    const char * variabilityPct   = "sim/weather/region/variability_pct";      // float
    const char * cloudType        = "sim/weather/region/cloud_type";           // int   array [layers]
    const char * cloudBaseM       = "sim/weather/region/cloud_base_msl_m";     // float array [layers] metres MSL
    const char * cloudTopM        = "sim/weather/region/cloud_tops_msl_m";     // float array [layers] metres MSL
    const char * cloudCoverage    = "sim/weather/region/cloud_coverage";       // float array [layers] 0..1
    const char * windAltM         = "sim/weather/region/wind_altitude_msl_m";  // float array [layers] metres MSL
    const char * windDirDeg       = "sim/weather/region/wind_direction_degt";  // float array [layers] degrees true
    const char * windSpeed        = "sim/weather/region/wind_speed_ms";        // float array [layers] m/s   (verify units)
    const char * windGust         = "sim/weather/region/wind_gust_ms";         // float array [layers] m/s   (verify units)
    const char * turbulence       = "sim/weather/region/turbulence";           // float array [layers] 0..1
    const char * visibilityM      = "sim/weather/region/visibility_reported_m";// float metres
    const char * precip           = "sim/weather/region/rain_percent";         // float 0..100 %
    const char * lightning        = "sim/weather/region/lightning_percent";    // float 0..100 %
    const char * barometerInHg    = "sim/weather/region/barometer_sealevel_inhg"; // float inHg
    const char * tempSeaLevelC    = "sim/weather/region/temperature_sealevel_c"; // float deg C
    const char * runwayFriction   = "sim/weather/region/runway_friction";      // float
}; // [PART A END]

//------------------------------------------------------------------------------
// Plugin state (single source of truth for manual/custom weather)
//------------------------------------------------------------------------------
static constexpr int kLayers = 3;

enum class Tab : int { kClouds = 0, kWind = 1, kAtmosphere = 2 };

struct AppState {
    int                 tab = (int)Tab::kClouds;
    bool                liveWeather = false;
    bool                windowVisible = true;

    int                 cloudType[kLayers] = {0, 0, 0};
    float               cloudBaseFt[kLayers] = {2000.f, 4000.f, 6000.f};
    float               cloudTopFt[kLayers]  = {2500.f, 4500.f, 6500.f};
    float               cloudCov[kLayers] = {0.f, 0.f, 0.f};

    float               windAltFt[kLayers] = {0.f, 3000.f, 9000.f};
    float               windDir[kLayers]   = {270.f, 270.f, 270.f};
    float               windSpdKt[kLayers] = {5.f, 10.f, 15.f};
    float               windGustKt[kLayers] = {0.f, 0.f, 0.f};
    float               windTurb[kLayers]  = {0.f, 0.f, 0.f};

    float               visM = 100000.f;
    float               precip = 0.f;        // 0..1 fraction
    float               lightning = 0.f;     // 0..1 fraction
    float               qnhHpa = 1013.25f;
    float               tempC = 15.f;
    int                 runwayState = 0;     // 0 dry, 1 damp, 2 wet, 3 snowy, 4 icy
};
static AppState gApp;

struct DataRefs {
    XPLMDataRef weatherSource = nullptr;
    XPLMDataRef updateImmediately = nullptr;
    XPLMDataRef variabilityPct = nullptr;
    XPLMDataRef cloudType = nullptr;
    XPLMDataRef cloudBaseM = nullptr;
    XPLMDataRef cloudTopM = nullptr;
    XPLMDataRef cloudCoverage = nullptr;
    XPLMDataRef windAltM = nullptr;
    XPLMDataRef windDirDeg = nullptr;
    XPLMDataRef windSpeed = nullptr;
    XPLMDataRef windGust = nullptr;
    XPLMDataRef turbulence = nullptr;
    XPLMDataRef visibilityM = nullptr;
    XPLMDataRef precip = nullptr;
    XPLMDataRef lightning = nullptr;
    XPLMDataRef barometerInHg = nullptr;
    XPLMDataRef tempSeaLevelC = nullptr;
    XPLMDataRef runwayFriction = nullptr;
};
static DataRefs gDR;
static DataRefNames gNames;

//------------------------------------------------------------------------------
// Array dataref helpers (XP12 style: XPLMGetDatavf / XPLMSetDatavf)
//------------------------------------------------------------------------------
static bool GetArrayF(XPLMDataRef ref, float * out, int count) {
    if (!ref) { std::memset(out, 0, (size_t)count * sizeof(float)); return false; }
    XPLMGetDatavf(ref, out, 0, count);
    return true;
}
static bool SetArrayF(XPLMDataRef ref, const float * in, int count) {
    if (!ref) return false;
    XPLMSetDatavf(ref, in, 0, count);
    return true;
}
static bool GetArrayI(XPLMDataRef ref, int * out, int count) {
    if (!ref) { std::memset(out, 0, (size_t)count * sizeof(int)); return false; }
    XPLMGetDatavi(ref, out, 0, count);
    return true;
}
static bool SetArrayI(XPLMDataRef ref, const int * in, int count) {
    if (!ref) return false;
    XPLMSetDatavi(ref, in, 0, count);
    return true;
}

//------------------------------------------------------------------------------
// Debug logging
//------------------------------------------------------------------------------
static void LogMissing(const char * name, XPLMDataRef ref) {
    if (!ref) {
        char msg[260];
        std::snprintf(msg, sizeof(msg), "[CustomWeather] WARNING: dataref not found: %s\n", name);
        XPLMDebugString(msg);
    }
}
static void DebugPrint(const char * msg) { XPLMDebugString(msg); }

//------------------------------------------------------------------------------
// Dataref caching (called from XPluginStart)
//------------------------------------------------------------------------------
static void InitDataRefs() {
    gDR.weatherSource = XPLMFindDataRef(gNames.weatherSource);
    gDR.updateImmediately = XPLMFindDataRef(gNames.updateImmediately);
    gDR.variabilityPct = XPLMFindDataRef(gNames.variabilityPct);
    gDR.cloudType = XPLMFindDataRef(gNames.cloudType);
    gDR.cloudBaseM = XPLMFindDataRef(gNames.cloudBaseM);
    gDR.cloudTopM = XPLMFindDataRef(gNames.cloudTopM);
    gDR.cloudCoverage = XPLMFindDataRef(gNames.cloudCoverage);
    gDR.windAltM = XPLMFindDataRef(gNames.windAltM);
    gDR.windDirDeg = XPLMFindDataRef(gNames.windDirDeg);
    gDR.windSpeed = XPLMFindDataRef(gNames.windSpeed);
    gDR.windGust = XPLMFindDataRef(gNames.windGust);
    gDR.turbulence = XPLMFindDataRef(gNames.turbulence);
    gDR.visibilityM = XPLMFindDataRef(gNames.visibilityM);
    gDR.precip = XPLMFindDataRef(gNames.precip);
    gDR.lightning = XPLMFindDataRef(gNames.lightning);
    gDR.barometerInHg = XPLMFindDataRef(gNames.barometerInHg);
    gDR.tempSeaLevelC = XPLMFindDataRef(gNames.tempSeaLevelC);
    gDR.runwayFriction = XPLMFindDataRef(gNames.runwayFriction);

    LogMissing(gNames.weatherSource, gDR.weatherSource);
    LogMissing(gNames.updateImmediately, gDR.updateImmediately);
    LogMissing(gNames.cloudType, gDR.cloudType);
    LogMissing(gNames.cloudBaseM, gDR.cloudBaseM);
    LogMissing(gNames.cloudTopM, gDR.cloudTopM);
    LogMissing(gNames.cloudCoverage, gDR.cloudCoverage);
    LogMissing(gNames.windAltM, gDR.windAltM);
    LogMissing(gNames.windDirDeg, gDR.windDirDeg);
    LogMissing(gNames.windSpeed, gDR.windSpeed);
    LogMissing(gNames.windGust, gDR.windGust);
    LogMissing(gNames.turbulence, gDR.turbulence);
    LogMissing(gNames.visibilityM, gDR.visibilityM);
    LogMissing(gNames.precip, gDR.precip);
    LogMissing(gNames.lightning, gDR.lightning);
    LogMissing(gNames.barometerInHg, gDR.barometerInHg);
    LogMissing(gNames.tempSeaLevelC, gDR.tempSeaLevelC);
    LogMissing(gNames.runwayFriction, gDR.runwayFriction);
    DebugPrint("[CustomWeather] Datarefs cached.\n");
} // [PART B END]

static int RunwayStateFromFriction(float fr) {
    if (fr > 0.70f) return 0;  // dry
    if (fr > 0.55f) return 1;  // damp
    if (fr > 0.40f) return 2;  // wet
    if (fr > 0.20f) return 3;  // snowy
    return 4;                  // icy
}
static float FrictionForRunwayState(int s) {
    switch (s) {
        case 0: return 0.85f;
        case 1: return 0.65f;
        case 2: return 0.45f;
        case 3: return 0.25f;
        default: return 0.12f;
    }
}

//------------------------------------------------------------------------------
// Read current sim weather into our UI state (read-only sync)
//------------------------------------------------------------------------------
static void SyncFromSim() {
    float fbuf[kLayers];
    int ibuf[kLayers];
    if (gDR.weatherSource) gApp.liveWeather = (XPLMGetDatai(gDR.weatherSource) == 1);

    if (gDR.cloudType)   { GetArrayI(gDR.cloudType, ibuf, kLayers);   for (int i = 0; i < kLayers; i++) gApp.cloudType[i] = ibuf[i]; }
    if (gDR.cloudBaseM)  { GetArrayF(gDR.cloudBaseM, fbuf, kLayers);  for (int i = 0; i < kLayers; i++) gApp.cloudBaseFt[i] = MToFt(fbuf[i]); }
    if (gDR.cloudTopM)   { GetArrayF(gDR.cloudTopM, fbuf, kLayers);   for (int i = 0; i < kLayers; i++) gApp.cloudTopFt[i] = MToFt(fbuf[i]); }
    if (gDR.cloudCoverage){ GetArrayF(gDR.cloudCoverage, fbuf, kLayers); for (int i = 0; i < kLayers; i++) gApp.cloudCov[i] = fbuf[i]; }
    if (gDR.windAltM)    { GetArrayF(gDR.windAltM, fbuf, kLayers);    for (int i = 0; i < kLayers; i++) gApp.windAltFt[i] = MToFt(fbuf[i]); }
    if (gDR.windDirDeg)  { GetArrayF(gDR.windDirDeg, fbuf, kLayers);  for (int i = 0; i < kLayers; i++) gApp.windDir[i] = fbuf[i]; }
    if (gDR.windSpeed)   { GetArrayF(gDR.windSpeed, fbuf, kLayers);   for (int i = 0; i < kLayers; i++) gApp.windSpdKt[i] = MpsToKts(fbuf[i]); }
    if (gDR.windGust)    { GetArrayF(gDR.windGust, fbuf, kLayers);    for (int i = 0; i < kLayers; i++) gApp.windGustKt[i] = MpsToKts(fbuf[i]); }
    if (gDR.turbulence)  { GetArrayF(gDR.turbulence, fbuf, kLayers);  for (int i = 0; i < kLayers; i++) gApp.windTurb[i] = fbuf[i]; }
    if (gDR.visibilityM)        gApp.visM = XPLMGetDataf(gDR.visibilityM);
    if (gDR.precip)             gApp.precip = XPLMGetDataf(gDR.precip) * 0.01f;
    if (gDR.lightning)          gApp.lightning = XPLMGetDataf(gDR.lightning) * 0.01f;
    if (gDR.barometerInHg)      gApp.qnhHpa = InHgToHpa(XPLMGetDataf(gDR.barometerInHg));
    if (gDR.tempSeaLevelC)      gApp.tempC = XPLMGetDataf(gDR.tempSeaLevelC);
    if (gDR.runwayFriction)     gApp.runwayState = RunwayStateFromFriction(XPLMGetDataf(gDR.runwayFriction));
} // [PART C1 END]

//------------------------------------------------------------------------------
// Presets
//------------------------------------------------------------------------------
enum class Preset : int { kClear = 0, kFair = 1, kIFR = 2, kStorm = 3, kBlizzard = 4, kCavok = 5 };

static void ApplyPreset(int preset) {
    gApp.liveWeather = false;
    if (gDR.weatherSource) XPLMSetDatai(gDR.weatherSource, 0);

    for (int i = 0; i < kLayers; i++) {
        gApp.cloudType[i] = 0;
        gApp.cloudBaseFt[i] = 2000.f;
        gApp.cloudTopFt[i] = 2500.f;
        gApp.cloudCov[i] = 0.f;
        gApp.windAltFt[i] = (i == 0) ? 0.f : (i == 1 ? 3000.f : 9000.f);
        gApp.windDir[i] = 270.f;
        gApp.windSpdKt[i] = 5.f;
        gApp.windGustKt[i] = 0.f;
        gApp.windTurb[i] = 0.f;
    }
    gApp.visM = 100000.f;
    gApp.precip = 0.f;
    gApp.lightning = 0.f;
    gApp.qnhHpa = 1013.25f;
    gApp.tempC = 15.f;
    gApp.runwayState = 0;

    switch ((Preset)preset) {
        case Preset::kFair:
            gApp.cloudType[0] = 3; gApp.cloudBaseFt[0] = 3500.f; gApp.cloudTopFt[0] = 5500.f; gApp.cloudCov[0] = 0.30f;
            gApp.windSpdKt[0] = 8.f; gApp.windSpdKt[1] = 12.f;
            gApp.visM = 80000.f; gApp.qnhHpa = 1018.f; gApp.tempC = 20.f;
            break;
        case Preset::kIFR:
            gApp.cloudType[0] = 2; gApp.cloudBaseFt[0] = 800.f; gApp.cloudTopFt[0] = 1500.f; gApp.cloudCov[0] = 1.0f;
            gApp.cloudType[1] = 2; gApp.cloudBaseFt[1] = 2500.f; gApp.cloudTopFt[1] = 4000.f; gApp.cloudCov[1] = 0.90f;
            gApp.windSpdKt[0] = 10.f;
            gApp.visM = 3000.f; gApp.qnhHpa = 1008.f; gApp.tempC = 10.f; gApp.runwayState = 1;
            break;
        case Preset::kStorm:
            gApp.cloudType[0] = 4; gApp.cloudBaseFt[0] = 2000.f; gApp.cloudTopFt[0] = 45000.f; gApp.cloudCov[0] = 0.85f;
            gApp.windDir[0] = 240.f; gApp.windSpdKt[0] = 25.f; gApp.windGustKt[0] = 40.f; gApp.windTurb[0] = 0.70f;
            gApp.windDir[1] = 240.f; gApp.windSpdKt[1] = 35.f; gApp.windGustKt[1] = 50.f; gApp.windTurb[1] = 0.80f;
            gApp.visM = 5000.f; gApp.precip = 0.80f; gApp.lightning = 0.90f; gApp.qnhHpa = 1005.f; gApp.tempC = 18.f; gApp.runwayState = 2;
            break;
        case Preset::kBlizzard:
            gApp.cloudType[0] = 2; gApp.cloudBaseFt[0] = 1000.f; gApp.cloudTopFt[0] = 3000.f; gApp.cloudCov[0] = 1.0f;
            gApp.cloudType[1] = 2; gApp.cloudBaseFt[1] = 3500.f; gApp.cloudTopFt[1] = 6000.f; gApp.cloudCov[1] = 0.90f;
            gApp.windDir[0] = 30.f; gApp.windSpdKt[0] = 20.f; gApp.windGustKt[0] = 35.f; gApp.windTurb[0] = 0.50f;
            gApp.visM = 800.f; gApp.precip = 0.90f; gApp.lightning = 0.f; gApp.qnhHpa = 1000.f; gApp.tempC = -8.f; gApp.runwayState = 3;
            break;
        case Preset::kClear:
        case Preset::kCavok:
        default:
            break; // CAVOK defaults already applied above
    }
    PushToSim();
} // [PART C2 END]

//------------------------------------------------------------------------------
// Push full UI state to the sim (instant, thanks to update_immediately)
//------------------------------------------------------------------------------
static void PushToSim() {
    if (gDR.updateImmediately) XPLMSetDatai(gDR.updateImmediately, 1);
    if (gDR.variabilityPct) XPLMSetDataf(gDR.variabilityPct, 0.0f);
    if (!gApp.liveWeather && gDR.weatherSource) XPLMSetDatai(gDR.weatherSource, 0);

    int itypes[kLayers] = { gApp.cloudType[0], gApp.cloudType[1], gApp.cloudType[2] };
    if (gDR.cloudType) SetArrayI(gDR.cloudType, itypes, kLayers);

    float fb[kLayers], ft[kLayers], fc[kLayers];
    for (int i = 0; i < kLayers; i++) {
        fb[i] = FtToM(gApp.cloudBaseFt[i]);
        ft[i] = FtToM(gApp.cloudTopFt[i]);
        fc[i] = gApp.cloudCov[i];
    }
    if (gDR.cloudBaseM) SetArrayF(gDR.cloudBaseM, fb, kLayers);
    if (gDR.cloudTopM) SetArrayF(gDR.cloudTopM, ft, kLayers);
    if (gDR.cloudCoverage) SetArrayF(gDR.cloudCoverage, fc, kLayers);

    float wa[kLayers], wd[kLayers], ws[kLayers], wg[kLayers], wt[kLayers];
    for (int i = 0; i < kLayers; i++) {
        wa[i] = FtToM(gApp.windAltFt[i]);
        wd[i] = gApp.windDir[i];
        ws[i] = KtsToMps(gApp.windSpdKt[i]);
        wg[i] = KtsToMps(gApp.windGustKt[i]);
        wt[i] = gApp.windTurb[i];
    }
    if (gDR.windAltM) SetArrayF(gDR.windAltM, wa, kLayers);
    if (gDR.windDirDeg) SetArrayF(gDR.windDirDeg, wd, kLayers);
    if (gDR.windSpeed) SetArrayF(gDR.windSpeed, ws, kLayers);
    if (gDR.windGust) SetArrayF(gDR.windGust, wg, kLayers);
    if (gDR.turbulence) SetArrayF(gDR.turbulence, wt, kLayers);

    if (gDR.visibilityM) XPLMSetDataf(gDR.visibilityM, gApp.visM);
    if (gDR.precip) XPLMSetDataf(gDR.precip, gApp.precip * 100.0f);
    if (gDR.lightning) XPLMSetDataf(gDR.lightning, gApp.lightning * 100.0f);
    if (gDR.barometerInHg) XPLMSetDataf(gDR.barometerInHg, HpaToInHg(gApp.qnhHpa));
    if (gDR.tempSeaLevelC) XPLMSetDataf(gDR.tempSeaLevelC, gApp.tempC);
    if (gDR.runwayFriction) XPLMSetDataf(gDR.runwayFriction, FrictionForRunwayState(gApp.runwayState));
}

static void SetCustomMode() {
    gApp.liveWeather = false;
    if (gDR.weatherSource) XPLMSetDatai(gDR.weatherSource, 0);
}
static void SetLiveWeather(bool on) {
    gApp.liveWeather = on;
    if (gDR.weatherSource) XPLMSetDatai(gDR.weatherSource, on ? 1 : 0);
    if (!on) PushToSim();
}
static void ApplyCavok() { ApplyPreset((int)Preset::kCavok); } // [PART C3 END]

//------------------------------------------------------------------------------
// Geometry & hit testing
//------------------------------------------------------------------------------
struct Rect { float l, t, r, b; };
static inline bool PtInRect(const Rect & rc, float x, float y) {
    return x >= rc.l && x <= rc.r && y >= rc.b && y <= rc.t;
}

struct Layout {
    Rect liveBtn, cavokBtn;
    Rect presetBtn[5];
    Rect tab[3];
    float contentTop, contentBottom;
    Rect typeBtn[3];
    Rect baseSlider[3], topSlider[3], covSlider[3];
    Rect windAltSlider[3], windDirSlider[3], windSpdSlider[3], windGustSlider[3], windTurbSlider[3];
    Rect visSlider, precipSlider, lightningSlider, qnhSlider, tempSlider;
    Rect runwayBtn[5];
};
static Layout gLayout;

static void ComputeLayout(int w, int h) {
    const float P = 12.0f;
    float W = (float)w, H = (float)h;
    W = std::max(W, 740.f); H = std::max(H, 520.f);

    float my = H - 56.0f;
    float bh = 40.0f;
    gLayout.liveBtn = {P, my, P + 170.f, my - bh};
    gLayout.cavokBtn = {P + 182.f, my, P + 182.f + 130.f, my - bh};

    float px = P + 394.f;
    float pbw = 60.f, pgap = 6.f;
    for (int i = 0; i < 5; i++) {
        gLayout.presetBtn[i] = {px, my, px + pbw, my - bh};
        px += pbw + pgap;
    }

    float ty = my - bh - 16.0f;
    float th = 30.0f;
    float tw = (W - 2.f * P - 2.f * 10.f) / 3.f;
    for (int i = 0; i < 3; i++) {
        float tx = P + i * (tw + 10.f);
        gLayout.tab[i] = {tx, ty, tx + tw, ty - th};
    }

    float contentTop = ty - th - 10.f;
    float contentBottom = P + 24.f;
    gLayout.contentTop = contentTop;
    gLayout.contentBottom = contentBottom;

    // ---- Clouds tab ----
    {
        float cy = contentTop - 8.f;
        float rowPitch = 80.f;
        for (int i = 0; i < 3; i++) {
            float ry = cy - i * rowPitch;
            gLayout.typeBtn[i] = {P + 56.f, ry - 6.f, P + 206.f, ry - 38.f};
            gLayout.baseSlider[i] = {P + 226.f, ry - 10.f, P + 386.f, ry - 18.f};
            gLayout.topSlider[i]  = {P + 406.f, ry - 10.f, P + 566.f, ry - 18.f};
            gLayout.covSlider[i]  = {P + 586.f, ry - 10.f, P + 716.f, ry - 18.f};
        }
    }

    // ---- Wind tab ----
    {
        float wy = contentTop - 8.f;
        float rowPitch = 72.f;
        float sx = P + 66.f;
        float sw = (W - 2.f * P - 66.f - 4.f * 10.f) / 5.f;
        for (int i = 0; i < 3; i++) {
            float ry = wy - i * rowPitch;
            float x0 = sx;
            float x1 = x0 + sw + 10.f;
            float x2 = x1 + sw + 10.f;
            float x3 = x2 + sw + 10.f;
            float x4 = x3 + sw + 10.f;
            gLayout.windAltSlider[i] = {x0, ry - 10.f, x0 + sw, ry - 18.f};
            gLayout.windDirSlider[i] = {x1, ry - 10.f, x1 + sw, ry - 18.f};
            gLayout.windSpdSlider[i] = {x2, ry - 10.f, x2 + sw, ry - 18.f};
            gLayout.windGustSlider[i] = {x3, ry - 10.f, x3 + sw, ry - 18.f};
            gLayout.windTurbSlider[i] = {x4, ry - 10.f, x4 + sw, ry - 18.f};
        }
    }

    // ---- Atmosphere tab ----
    {
        float ay = contentTop - 8.f;
        float rowH = 52.f;
        float trackX = P + 170.f;
        float trackW = 300.f;
        auto row = [&](Rect & track) {
            track = {trackX, ay - 8.f, trackX + trackW, ay - 16.f};
            ay -= rowH;
        };
        row(gLayout.visSlider);
        row(gLayout.precipSlider);
        row(gLayout.lightningSlider);
        row(gLayout.qnhSlider);
        row(gLayout.tempSlider);
        float rbw = 64.f, rbgap = 8.f, rbx = P;
        for (int i = 0; i < 5; i++) {
            gLayout.runwayBtn[i] = {rbx, ay - 34.f, rbx + rbw, ay};
            rbx += rbw + rbgap;
        }
    }
} // [PART D1 END]

//------------------------------------------------------------------------------
// Minimal immediate-mode drawing over OpenGL (window coords: origin bottom-left)
//------------------------------------------------------------------------------
static void BeginDraw(int l, int t, int r, int b) {
    glPushAttrib(GL_ENABLE_BIT | GL_COLOR_BUFFER_BIT | GL_CURRENT_BIT | GL_LINE_BIT);
    glDisable(GL_DEPTH_TEST);
    glEnable(GL_BLEND);
    glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
    glLoadIdentity();
    glOrtho((double)l, (double)r, (double)b, (double)t, -1.0, 1.0);
    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glLoadIdentity();
}
static void EndDraw() {
    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();
    glMatrixMode(GL_PROJECTION);
    glPopMatrix();
    glPopAttrib();
}
static void FillRect(float l, float t, float r, float b, float rr, float gg, float bb, float aa) {
    glColor4f(rr, gg, bb, aa);
    glBegin(GL_QUADS);
    glVertex2f(l, t);
    glVertex2f(r, t);
    glVertex2f(r, b);
    glVertex2f(l, b);
    glEnd();
}
static void StrokeRect(float l, float t, float r, float b, float rr, float gg, float bb, float aa, float width) {
    glLineWidth(width);
    glColor4f(rr, gg, bb, aa);
    glBegin(GL_LINE_LOOP);
    glVertex2f(l, t);
    glVertex2f(r, t);
    glVertex2f(r, b);
    glVertex2f(l, b);
    glEnd();
}
static float FontCharWidth(xplmFontID f) {
    float cw = 0.f, mh = 0.f;
    int mono = 0;
    XPLMGetFontDimensions(f, &cw, &mh, &mono);
    return cw > 0.f ? cw : 7.5f;
}
static float TextWidth(xplmFontID f, const char * s) {
    return (float)std::strlen(s) * FontCharWidth(f);
}
static void DrawText(float x, float y, const char * s, float rr, float gg, float bb, xplmFontID f = xplmFont_Proportional) {
    float color[3] = {rr, gg, bb};
    XPLMDrawString(color, x, y, s, nullptr, 0, f);
}
static void DrawTextCentered(float cx, float y, const char * s, float rr, float gg, float bb, xplmFontID f = xplmFont_Proportional) {
    DrawText(cx - 0.5f * TextWidth(f, s), y, s, rr, gg, bb, f);
}
static inline float Val01(float v, float mn, float mx) {
    if (mx == mn) return 0.f;
    float t = (v - mn) / (mx - mn);
    return std::clamp(t, 0.f, 1.f);
}

static void DrawButton(const Rect & rc, const char * label, bool active, const float color[3]) {
    float c[3] = { active ? color[0] : 0.16f, active ? color[1] : 0.16f, active ? color[2] : 0.16f };
    FillRect(rc.l, rc.t, rc.r, rc.b, c[0], c[1], c[2], 0.92f);
    StrokeRect(rc.l, rc.t, rc.r, rc.b, active ? 0.9f : 0.45f, active ? 0.9f : 0.45f, active ? 0.9f : 0.45f, 0.6f);
    float ty = rc.b + 0.5f * (rc.t - rc.b) - 7.f;
    DrawTextCentered(0.5f * (rc.l + rc.r), ty, label, active ? 0.95f : 0.6f, active ? 0.95f : 0.6f, active ? 0.95f : 0.6f);
}

static void DrawSlider(const Rect & track, float t01, const char * label, const char * value, bool active) {
    t01 = std::clamp(t01, 0.f, 1.f);
    float cy = 0.5f * (track.t + track.b);
    FillRect(track.l, cy + 5.f, track.r, cy - 5.f, 0.18f, 0.18f, 0.2f, 0.9f);
    float fx = track.l + t01 * (track.r - track.l);
    if (fx > track.l) {
        FillRect(track.l, cy + 5.f, fx, cy - 5.f, active ? 0.18f : 0.12f, active ? 0.55f : 0.30f, active ? 0.95f : 0.55f, active ? 0.95f : 0.6f);
    }
    FillRect(fx - 6.f, cy + 10.f, fx + 6.f, cy - 10.f, 0.92f, 0.92f, 0.96f, 1.0f);
    StrokeRect(fx - 6.f, cy + 10.f, fx + 6.f, cy - 10.f, 0.35f, 0.35f, 0.4f, 0.8f);
    DrawText(track.l, track.t + 5.f, label, 0.72f, 0.72f, 0.82f);
    float vw = TextWidth(xplmFont_Proportional, value);
    DrawText(0.5f * (track.l + track.r) - 0.5f * vw, track.b - 17.f, value, 0.9f, 0.9f, 0.95f);
}

static const char * kRunwayNames[5] = { "Dry", "Damp", "Wet", "Snowy", "Icy" };
static const float kRunwayColors[5][3] = {
    { 0.30f, 0.60f, 0.30f },
    { 0.60f, 0.55f, 0.25f },
    { 0.25f, 0.45f, 0.75f },
    { 0.80f, 0.72f, 0.30f },
    { 0.90f, 0.30f, 0.30f }
};
static const float presetColor[3]   = { 0.22f, 0.22f, 0.24f };
static const float cloudBtnColor[3] = { 0.24f, 0.24f, 0.27f }; // [PART D2 END]

//------------------------------------------------------------------------------
// Window drawing callback
//------------------------------------------------------------------------------
static void DrawWindow(XPLMWindowID window, void * refcon) {
    (void)refcon;
    int l = 0, t = 0, r = 0, b = 0;
    XPLMGetWindowGeometry(window, &l, &t, &r, &b);
    ComputeLayout(r - l, t - b);
    const Layout & G = gLayout;
    float W = (float)(r - l);
    float H = (float)(t - b);
    const float P = 12.0f;
    float my = H - 56.0f;
    float mcy = 0.5f * (G.liveBtn.t + G.liveBtn.b) - 7.f;

    BeginDraw(0, (int)H, (int)W, 0);

    FillRect(0.f, H, W, 0.f, 0.06f, 0.06f, 0.07f, 0.96f);
    XPLMDrawTranslucentDarkBox(0.f, H, W, 0.f);

    DrawText(14.f, H - 22.f, "CUSTOM WEATHER CONTROL PANEL", 1.f, 1.f, 1.f);
    DrawText(14.f, H - 36.f, "X-Plane 12  •  sim/weather/region  •  Native C++ (XPLM400)", 0.55f, 0.55f, 0.6f);

    // ---- master controls ----
    float colorLive[3] = { 0.14f, 0.62f, 0.22f };
    DrawButton(G.liveBtn, gApp.liveWeather ? "LIVE WEATHER  ON" : "LIVE WEATHER", gApp.liveWeather, colorLive);
    float colorReset[3] = { 0.7f, 0.22f, 0.22f };
    DrawButton(G.cavokBtn, "RESET (CAVOK)", false, colorReset);
    DrawText(P + 316.f, mcy, "PRESETS:", 0.7f, 0.7f, 0.8f);
    const char * presetLabels[5] = { "Clear", "Fair", "IFR", "Storm", "Blizzard" };
    for (int i = 0; i < 5; i++)
        DrawButton(G.presetBtn[i], presetLabels[i], false, presetColor);

    // ---- tabs ----
    const char * tabNames[3] = { "CLOUDS", "WIND & TURBULENCE", "ATMOSPHERE" };
    for (int i = 0; i < 3; i++) {
        bool sel = (gApp.tab == i);
        float tabColor[3] = { sel ? 0.22f : 0.16f, sel ? 0.55f : 0.16f, sel ? 0.95f : 0.16f };
        DrawButton(G.tab[i], tabNames[i], sel, tabColor);
    } // [PART E1 END]

    // ---- status footer ----
    char status[256];
    std::snprintf(status, sizeof(status), "Live weather: %s   |   Click a preset or move any control to enter CUSTOM mode",
                  gApp.liveWeather ? "ACTIVE (controls locked)" : "off (custom)");
    DrawText(P, gLayout.contentBottom + 4.f, status, 0.6f, 0.6f, 0.65f);

    bool contentEnabled = !gApp.liveWeather;

    // ---- tab content ----
    if (gApp.tab == (int)Tab::kClouds) {
        const char * layerNames[3] = { "LAYER 0", "LAYER 1", "LAYER 2" };
        const char * cloudNames[5] = { "Clear", "Cirrus", "Stratus", "Cumulus", "Cb" };
        for (int i = 0; i < 3; i++) {
            float cy = 0.5f * (G.typeBtn[i].t + G.typeBtn[i].b);
            DrawText(P, cy - 6.f, layerNames[i], 0.8f, 0.8f, 0.9f);
            int ct = std::clamp(gApp.cloudType[i], 0, 4);
            DrawButton(G.typeBtn[i], cloudNames[ct], false, cloudBtnColor);
            char val[64];
            std::snprintf(val, sizeof(val), "%.0f ft", gApp.cloudBaseFt[i]);
            DrawSlider(G.baseSlider[i], Val01(gApp.cloudBaseFt[i], 0.f, 40000.f), "BASE", val, contentEnabled);
            std::snprintf(val, sizeof(val), "%.0f ft", gApp.cloudTopFt[i]);
            DrawSlider(G.topSlider[i], Val01(gApp.cloudTopFt[i], 0.f, 60000.f), "TOP", val, contentEnabled);
            std::snprintf(val, sizeof(val), "%.0f %%", gApp.cloudCov[i] * 100.f);
            DrawSlider(G.covSlider[i], Val01(gApp.cloudCov[i], 0.f, 1.f), "COV", val, contentEnabled);
        }
    } else if (gApp.tab == (int)Tab::kWind) {
        const char * layerNames[3] = { "SURFACE", "MID", "UPPER" };
        const char * sLabels[5] = { "ALT", "DIR", "SPD", "GUST", "TURB" };
        for (int i = 0; i < 3; i++) {
            float cy = 0.5f * (G.windAltSlider[i].t + G.windAltSlider[i].b);
            DrawText(P, cy - 6.f, layerNames[i], 0.8f, 0.8f, 0.9f);
            char val[64];
            std::snprintf(val, sizeof(val), "%.0f ft", gApp.windAltFt[i]);
            DrawSlider(G.windAltSlider[i], Val01(gApp.windAltFt[i], 0.f, 40000.f), sLabels[0], val, contentEnabled);
            std::snprintf(val, sizeof(val), "%.0f deg", gApp.windDir[i]);
            DrawSlider(G.windDirSlider[i], Val01(gApp.windDir[i], 0.f, 360.f), sLabels[1], val, contentEnabled);
            std::snprintf(val, sizeof(val), "%.0f kt", gApp.windSpdKt[i]);
            DrawSlider(G.windSpdSlider[i], Val01(gApp.windSpdKt[i], 0.f, 100.f), sLabels[2], val, contentEnabled);
            std::snprintf(val, sizeof(val), "%.0f kt", gApp.windGustKt[i]);
            DrawSlider(G.windGustSlider[i], Val01(gApp.windGustKt[i], 0.f, 120.f), sLabels[3], val, contentEnabled);
            std::snprintf(val, sizeof(val), "%.2f", gApp.windTurb[i]);
            DrawSlider(G.windTurbSlider[i], Val01(gApp.windTurb[i], 0.f, 1.f), sLabels[4], val, contentEnabled);
        }
    } else {
        char val[64];
        std::snprintf(val, sizeof(val), "%.0f m", gApp.visM);
        DrawText(P, G.visSlider.t + 3.f, "VISIBILITY", 0.72f, 0.72f, 0.82f);
        DrawSlider(G.visSlider, Val01(gApp.visM, 100.f, 100000.f), "", val, contentEnabled);
        std::snprintf(val, sizeof(val), "%.2f", gApp.precip);
        DrawText(P, G.precipSlider.t + 3.f, "PRECIPITATION", 0.72f, 0.72f, 0.82f);
        DrawSlider(G.precipSlider, Val01(gApp.precip, 0.f, 1.f), "", val, contentEnabled);
        std::snprintf(val, sizeof(val), "%.2f", gApp.lightning);
        DrawText(P, G.lightningSlider.t + 3.f, "LIGHTNING", 0.72f, 0.72f, 0.82f);
        DrawSlider(G.lightningSlider, Val01(gApp.lightning, 0.f, 1.f), "", val, contentEnabled);
        std::snprintf(val, sizeof(val), "%.2f hPa  /  %.2f inHg", gApp.qnhHpa, HpaToInHg(gApp.qnhHpa));
        DrawText(P, G.qnhSlider.t + 3.f, "QNH / PRESSURE", 0.72f, 0.72f, 0.82f);
        DrawSlider(G.qnhSlider, Val01(gApp.qnhHpa, 950.f, 1050.f), "", val, contentEnabled);
        std::snprintf(val, sizeof(val), "%.0f deg C", gApp.tempC);
        DrawText(P, G.tempSlider.t + 3.f, "TEMP (SEA LEVEL)", 0.72f, 0.72f, 0.82f);
        DrawSlider(G.tempSlider, Val01(gApp.tempC, -40.f, 50.f), "", val, contentEnabled);
        for (int i = 0; i < 5; i++)
            DrawButton(G.runwayBtn[i], kRunwayNames[i], gApp.runwayState == i, kRunwayColors[i]);
    }

    // ---- live weather lock overlay ----
    if (gApp.liveWeather) {
        FillRect(P, gLayout.contentBottom, W - P, gLayout.contentTop, 0.f, 0.f, 0.f, 0.5f);
        DrawTextCentered(0.5f * W, 0.5f * (gLayout.contentBottom + gLayout.contentTop),
                         "CONTROLS LOCKED — LIVE WEATHER IS ACTIVE", 1.f, 0.85f, 0.85f);
        DrawTextCentered(0.5f * W, 0.5f * (gLayout.contentBottom + gLayout.contentTop) - 20.f,
                         "Click LIVE WEATHER to return to custom mode", 0.9f, 0.9f, 0.9f);
    }

    EndDraw();
} // [PART E END]

//------------------------------------------------------------------------------
// Mouse / drag handling
//------------------------------------------------------------------------------
enum class DragKind : int { kNone, kCloudBase, kCloudTop, kCloudCov,
                            kWindAlt, kWindDir, kWindSpd, kWindGust, kWindTurb,
                            kVis, kPrecip, kLightning, kQnh, kTemp };

struct Drag {
    bool active = false;
    DragKind kind = DragKind::kNone;
    int layer = 0;
    float trackLeft = 0.f, trackRight = 0.f;
    float * ptr = nullptr;
    float vmin = 0.f, vmax = 0.f;
};
static Drag gDrag;

static void ClampCloudLayer(int i) {
    if (gApp.cloudTopFt[i] < gApp.cloudBaseFt[i] + 500.f) gApp.cloudTopFt[i] = gApp.cloudBaseFt[i] + 500.f;
    if (gApp.cloudBaseFt[i] > gApp.cloudTopFt[i] - 500.f) gApp.cloudBaseFt[i] = gApp.cloudTopFt[i] - 500.f;
} // [PART F1 END]

static int MouseClick(XPLMWindowID window, int x, int y, XPLMMouseStatus mouse, void * refcon) {
    (void)refcon;
    int l = 0, t = 0, r = 0, b = 0;
    XPLMGetWindowGeometry(window, &l, &t, &r, &b);
    ComputeLayout(r - l, t - b);
    const Layout & G = gLayout;
    float fx = (float)x, fy = (float)y;

    switch (mouse) {
        case xls_MouseDown: {
            gDrag.active = false;
            if (PtInRect(G.liveBtn, fx, fy)) { SetLiveWeather(!gApp.liveWeather); return 1; }
            if (PtInRect(G.cavokBtn, fx, fy)) { ApplyCavok(); return 1; }
            for (int i = 0; i < 5; i++)
                if (PtInRect(G.presetBtn[i], fx, fy)) { ApplyPreset(i); return 1; }
            for (int i = 0; i < 3; i++)
                if (PtInRect(G.tab[i], fx, fy)) { gApp.tab = i; return 1; }
            if (gApp.liveWeather) return 1; // manual controls locked while live weather runs
// [PART F2 END]

            if (gApp.tab == (int)Tab::kClouds) {
                for (int i = 0; i < kLayers; i++) {
                    if (PtInRect(G.typeBtn[i], fx, fy)) {
                        gApp.cloudType[i] = (gApp.cloudType[i] + 1) % 5;
                        PushToSim();
                        return 1;
                    }
                    if (PtInRect(G.baseSlider[i], fx, fy)) {
                        gDrag.active = true; gDrag.kind = DragKind::kCloudBase; gDrag.layer = i;
                        gDrag.trackLeft = G.baseSlider[i].l;  gDrag.trackRight = G.baseSlider[i].r;
                        gDrag.ptr = &gApp.cloudBaseFt[i]; gDrag.vmin = 0.f; gDrag.vmax = 40000.f;
                        return 1;
                    }
                    if (PtInRect(G.topSlider[i], fx, fy)) {
                        gDrag.active = true; gDrag.kind = DragKind::kCloudTop; gDrag.layer = i;
                        gDrag.trackLeft = G.topSlider[i].l; gDrag.trackRight = G.topSlider[i].r;
                        gDrag.ptr = &gApp.cloudTopFt[i];
                        gDrag.vmin = gApp.cloudBaseFt[i] + 500.f; gDrag.vmax = 60000.f;
                        return 1;
                    }
                    if (PtInRect(G.covSlider[i], fx, fy)) {
                        gDrag.active = true; gDrag.kind = DragKind::kCloudCov; gDrag.layer = i;
                        gDrag.trackLeft = G.covSlider[i].l; gDrag.trackRight = G.covSlider[i].r;
                        gDrag.ptr = &gApp.cloudCov[i]; gDrag.vmin = 0.f; gDrag.vmax = 1.f;
                        return 1;
                    }
                }
            } else if (gApp.tab == (int)Tab::kWind) {
                for (int i = 0; i < kLayers; i++) {
                    if (PtInRect(G.windAltSlider[i], fx, fy)) {
                        gDrag.active = true; gDrag.kind = DragKind::kWindAlt; gDrag.layer = i;
                        gDrag.trackLeft = G.windAltSlider[i].l; gDrag.trackRight = G.windAltSlider[i].r;
                        gDrag.ptr = &gApp.windAltFt[i]; gDrag.vmin = 0.f; gDrag.vmax = 40000.f;
                        return 1;
                    }
                    if (PtInRect(G.windDirSlider[i], fx, fy)) {
                        gDrag.active = true; gDrag.kind = DragKind::kWindDir; gDrag.layer = i;
                        gDrag.trackLeft = G.windDirSlider[i].l; gDrag.trackRight = G.windDirSlider[i].r;
                        gDrag.ptr = &gApp.windDir[i]; gDrag.vmin = 0.f; gDrag.vmax = 360.f;
                        return 1;
                    }
                    if (PtInRect(G.windSpdSlider[i], fx, fy)) {
                        gDrag.active = true; gDrag.kind = DragKind::kWindSpd; gDrag.layer = i;
                        gDrag.trackLeft = G.windSpdSlider[i].l; gDrag.trackRight = G.windSpdSlider[i].r;
                        gDrag.ptr = &gApp.windSpdKt[i]; gDrag.vmin = 0.f; gDrag.vmax = 100.f;
                        return 1;
                    }
                    if (PtInRect(G.windGustSlider[i], fx, fy)) {
                        gDrag.active = true; gDrag.kind = DragKind::kWindGust; gDrag.layer = i;
                        gDrag.trackLeft = G.windGustSlider[i].l; gDrag.trackRight = G.windGustSlider[i].r;
                        gDrag.ptr = &gApp.windGustKt[i]; gDrag.vmin = 0.f; gDrag.vmax = 120.f;
                        return 1;
                    }
                    if (PtInRect(G.windTurbSlider[i], fx, fy)) {
                        gDrag.active = true; gDrag.kind = DragKind::kWindTurb; gDrag.layer = i;
                        gDrag.trackLeft = G.windTurbSlider[i].l; gDrag.trackRight = G.windTurbSlider[i].r;
                        gDrag.ptr = &gApp.windTurb[i]; gDrag.vmin = 0.f; gDrag.vmax = 1.f;
                        return 1;
                    }
                }
            } else {
                if (PtInRect(G.visSlider, fx, fy)) {
                    gDrag.active = true; gDrag.kind = DragKind::kVis;
                    gDrag.trackLeft = G.visSlider.l; gDrag.trackRight = G.visSlider.r;
                    gDrag.ptr = &gApp.visM; gDrag.vmin = 100.f; gDrag.vmax = 100000.f;
                    return 1;
                }
                if (PtInRect(G.precipSlider, fx, fy)) {
                    gDrag.active = true; gDrag.kind = DragKind::kPrecip;
                    gDrag.trackLeft = G.precipSlider.l; gDrag.trackRight = G.precipSlider.r;
                    gDrag.ptr = &gApp.precip; gDrag.vmin = 0.f; gDrag.vmax = 1.f;
                    return 1;
                }
                if (PtInRect(G.lightningSlider, fx, fy)) {
                    gDrag.active = true; gDrag.kind = DragKind::kLightning;
                    gDrag.trackLeft = G.lightningSlider.l; gDrag.trackRight = G.lightningSlider.r;
                    gDrag.ptr = &gApp.lightning; gDrag.vmin = 0.f; gDrag.vmax = 1.f;
                    return 1;
                }
                if (PtInRect(G.qnhSlider, fx, fy)) {
                    gDrag.active = true; gDrag.kind = DragKind::kQnh;
                    gDrag.trackLeft = G.qnhSlider.l; gDrag.trackRight = G.qnhSlider.r;
                    gDrag.ptr = &gApp.qnhHpa; gDrag.vmin = 950.f; gDrag.vmax = 1050.f;
                    return 1;
                }
                if (PtInRect(G.tempSlider, fx, fy)) {
                    gDrag.active = true; gDrag.kind = DragKind::kTemp;
                    gDrag.trackLeft = G.tempSlider.l; gDrag.trackRight = G.tempSlider.r;
                    gDrag.ptr = &gApp.tempC; gDrag.vmin = -40.f; gDrag.vmax = 50.f;
                    return 1;
                }
                for (int i = 0; i < 5; i++)
                    if (PtInRect(G.runwayBtn[i], fx, fy)) { gApp.runwayState = i; PushToSim(); return 1; }
            }
            return 0;
        }
        case xls_Drag: {
            if (!gDrag.active || gDrag.trackRight <= gDrag.trackLeft) return 0;
            float tt = (fx - gDrag.trackLeft) / (gDrag.trackRight - gDrag.trackLeft);
            tt = std::clamp(tt, 0.f, 1.f);
            *gDrag.ptr = gDrag.vmin + tt * (gDrag.vmax - gDrag.vmin);
            switch (gDrag.kind) {
                case DragKind::kCloudBase:
                case DragKind::kCloudTop:
                    ClampCloudLayer(gDrag.layer);
                    break;
                case DragKind::kCloudCov:
                    *gDrag.ptr = std::clamp(*gDrag.ptr, 0.f, 1.f);
                    break;
                case DragKind::kWindAlt:
                    *gDrag.ptr = std::clamp(*gDrag.ptr, 0.f, 40000.f);
                    break;
                case DragKind::kWindDir:
                    *gDrag.ptr = std::clamp(*gDrag.ptr, 0.f, 360.f);
                    break;
                case DragKind::kWindSpd:
                    *gDrag.ptr = std::clamp(*gDrag.ptr, 0.f, 200.f);
                    break;
                case DragKind::kWindGust:
                    *gDrag.ptr = std::clamp(*gDrag.ptr, 0.f, 150.f);
                    break;
                case DragKind::kWindTurb:
                    *gDrag.ptr = std::clamp(*gDrag.ptr, 0.f, 1.f);
                    break;
                case DragKind::kVis:
                    *gDrag.ptr = std::clamp(*gDrag.ptr, 100.f, 100000.f);
                    break;
                case DragKind::kPrecip:
                    *gDrag.ptr = std::clamp(*gDrag.ptr, 0.f, 1.f);
                    break;
                case DragKind::kLightning:
                    *gDrag.ptr = std::clamp(*gDrag.ptr, 0.f, 1.f);
                    break;
                case DragKind::kQnh:
                    *gDrag.ptr = std::clamp(*gDrag.ptr, 950.f, 1050.f);
                    break;
                case DragKind::kTemp:
                    *gDrag.ptr = std::clamp(*gDrag.ptr, -40.f, 50.f);
                    break;
                default:
                    break;
            }
            PushToSim();
            return 1;
        }
        case xls_MouseUp: {
            gDrag.active = false;
            return 0;
        }
        default:
            return 0;
    }
} // [PART F END]

//------------------------------------------------------------------------------
// Unused window callbacks (XPLM requires non-null callbacks)
//------------------------------------------------------------------------------
static int CursorHit(XPLMWindowID, int, int, void *) { return 0; }           // default cursor
static int MouseWheelHit(XPLMWindowID, int, int, int, void *) { return 0; }
static int KeyHit(XPLMWindowID, char, XPLMKeyFlags, int, void *) { return 0; }
static int RightClickHit(XPLMWindowID, int, int, XPLMMouseStatus, void *) { return 0; }

//------------------------------------------------------------------------------
// Menu
//------------------------------------------------------------------------------
static XPLMMenuID gMenu = nullptr;
static XPLMWindowID gWindow = nullptr;

static void MenuHandler(void *, void *) {
    gApp.windowVisible = !gApp.windowVisible;
    if (gWindow) XPLMSetWindowVisibility(gWindow, gApp.windowVisible ? 1 : 0);
}

static void CreateMenu() {
    XPLMMenuID pluginsMenu = XPLMFindPluginsMenu();
    gMenu = XPLMCreateMenu(pluginsMenu, "Weather Controller", MenuHandler, nullptr);
    XPLMAppendMenuItem(gMenu, "Toggle Control Panel", nullptr, 1);
}

//------------------------------------------------------------------------------
// Window
//------------------------------------------------------------------------------
static void CreateWindow() {
    int left = 100, top = 920, right = 1040, bottom = 100;
    XPLMCreateWindow_t params = {};
    params.structSize = (int)sizeof(params);
    params.left = left;
    params.top = top;
    params.right = right;
    params.bottom = bottom;
    params.visible = 1;
    params.layer = xplm_WindowLayerFloatingWindows;
    params.decorateAsFloatingWindow = xplm_WindowDecorationRoundRectangle;
    params.drawWindowFunc = DrawWindow;
    params.handleMouseClickFunc = MouseClick;
    params.handleKeyFunc = KeyHit;
    params.handleCursorFunc = CursorHit;
    params.handleMouseWheelFunc = MouseWheelHit;
    params.refcon = nullptr;
    params.handleRightClickFunc = RightClickHit;
    gWindow = XPLMCreateWindowEx(&params);
    if (gWindow) {
        XPLMSetWindowPositioningMode(gWindow, xplm_WindowPositionFree, -1);
        XPLMSetWindowResizingLimits(gWindow, 740, 520, 1800, 1400);
    }
}

//------------------------------------------------------------------------------
// Plugin entry points (C linkage, exported)
//------------------------------------------------------------------------------
#if defined(IBM)
#   define PLUGIN_EXPORT __declspec(dllexport)
#else
#   define PLUGIN_EXPORT
#endif

extern "C" {

PLUGIN_EXPORT int XPluginStart(char * outName, char * outSig, char * outDesc) {
    std::strncpy(outName, "Custom Weather Control Panel", 255); outName[255] = '\0';
    std::strncpy(outSig, "com.example.xp12.customweather", 255); outSig[255] = '\0';
    std::strncpy(outDesc, "Native X-Plane 12 Custom Weather Control Panel — C++, XPLM400, sim/weather/region", 255); outDesc[255] = '\0';

    InitDataRefs();
    SyncFromSim();
    if (gDR.updateImmediately) XPLMSetDatai(gDR.updateImmediately, 1);

    CreateMenu();
    CreateWindow();

    DebugPrint("[CustomWeather] Plugin started.\n");
    return 1;
}

PLUGIN_EXPORT void XPluginStop(void) {
    if (gMenu) { XPLMDestroyMenu(gMenu); gMenu = nullptr; }
    if (gWindow) { XPLMDestroyWindow(gWindow); gWindow = nullptr; }
    DebugPrint("[CustomWeather] Plugin stopped.\n");
}

PLUGIN_EXPORT int XPluginEnable(void) { return 1; }
PLUGIN_EXPORT void XPluginDisable(void) {}

PLUGIN_EXPORT void XPluginReceiveMessage(XPLMPluginID inFrom, int inMsg, void * inParam) {
    (void)inFrom; (void)inParam;
    if (inMsg == XPLM_MSG_PLANE_LOADED) SyncFromSim();
}

} // extern "C"
// [PART G END]