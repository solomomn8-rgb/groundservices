// Ground Services - native X-Plane 12 plugin (C++ / XPLM SDK)
// Simple pushback + refuel, with menu items and bindable commands.
// No 3D vehicles: the aircraft is moved directly by overriding its position.

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "XPLMDataAccess.h"
#include "XPLMMenus.h"
#include "XPLMPlugin.h"
#include "XPLMProcessing.h"
#include "XPLMUtilities.h"

namespace {

// ---------- tuning ----------
constexpr float PUSH_SPEED = 1.5f;   // m/s (about 3 kt)
constexpr float TURN_RATE  = 4.0f;   // deg/s
constexpr float MAX_PUSH_S = 120.0f; // auto-stop

// ---------- state ----------
enum class Mode { Idle, Straight, TailLeft, TailRight };
Mode  g_mode = Mode::Idle;
float g_pushTime = 0.0f;

enum Action {
    ACT_PUSH_STRAIGHT = 1,
    ACT_PUSH_TAIL_LEFT,
    ACT_PUSH_TAIL_RIGHT,
    ACT_PUSH_STOP,
    ACT_REFUEL_FULL,
    ACT_REFUEL_HALF
};

struct Refs {
    XPLMDataRef onGround, groundSpeed, parkBrake, overridePath;
    XPLMDataRef localX, localZ, localVX, localVZ;
    XPLMDataRef psi, theta, phi, q;
    XPLMDataRef fuelTotal, tankRatio, fuel;
    bool ok = false;
} g;

XPLMMenuID g_menu = nullptr;

struct CmdDef { const char* name; const char* desc; Action act; };
const CmdDef kCmds[] = {
    {"groundsvc/push_straight",   "Pushback straight",   ACT_PUSH_STRAIGHT},
    {"groundsvc/push_tail_left",  "Pushback tail left",  ACT_PUSH_TAIL_LEFT},
    {"groundsvc/push_tail_right", "Pushback tail right", ACT_PUSH_TAIL_RIGHT},
    {"groundsvc/push_stop",       "Pushback stop",       ACT_PUSH_STOP},
    {"groundsvc/refuel_full",     "Refuel to 100%",      ACT_REFUEL_FULL},
    {"groundsvc/refuel_half",     "Refuel to 50%",       ACT_REFUEL_HALF},
};
constexpr int kNumCmds = sizeof(kCmds) / sizeof(kCmds[0]);
XPLMCommandRef g_cmdRefs[kNumCmds] = {};

// ---------- helpers ----------
void logf(const char* fmt, const char* a = "") {
    char buf[256];
    std::snprintf(buf, sizeof(buf), "[GroundSvc] ");
    std::size_t n = std::strlen(buf);
    std::snprintf(buf + n, sizeof(buf) - n, fmt, a);
    std::size_t m = std::strlen(buf);
    if (m < sizeof(buf) - 2) { buf[m] = '\n'; buf[m + 1] = 0; }
    XPLMDebugString(buf);
}

void say(const char* msg) {
    XPLMSpeakString(msg);
    logf("%s", msg);
}

XPLMDataRef find(const char* name) {
    XPLMDataRef r = XPLMFindDataRef(name);
    if (!r) logf("missing dataref: %s", name);
    return r;
}

void setOverride(int v) { XPLMSetDatavi(g.overridePath, &v, 0, 1); }

bool onGround() { return XPLMGetDatai(g.onGround) == 1; }

void writeOrientation(float psiDeg) {
    const float d2r = 0.01745329252f;
    float th = XPLMGetDataf(g.theta) * d2r * 0.5f;
    float ph = XPLMGetDataf(g.phi) * d2r * 0.5f;
    float ps = psiDeg * d2r * 0.5f;
    float cps = std::cos(ps), sps = std::sin(ps);
    float cth = std::cos(th), sth = std::sin(th);
    float cph = std::cos(ph), sph = std::sin(ph);
    float q[4] = {
        cps * cth * cph + sps * sth * sph,
        cps * cth * sph - sps * sth * cph,
        cps * sth * cph + sps * cth * sph,
        -cps * sth * sph + sps * cth * cph,
    };
    XPLMSetDatavf(g.q, q, 0, 4);
    XPLMSetDataf(g.psi, psiDeg);
}

// ---------- pushback ----------
void startPush(Mode m) {
    if (!g.ok) { say("Ground Services: required datarefs missing, see Log.txt"); return; }
    if (!onGround()) { say("Pushback only works on the ground"); return; }
    if (XPLMGetDataf(g.groundSpeed) > 3.0f) { say("Aircraft is moving, stop first"); return; }
    g_mode = m;
    g_pushTime = 0.0f;
    XPLMSetDataf(g.parkBrake, 0.0f);
    setOverride(1);
    say("Pushback started");
}

void stopPush(bool announce) {
    if (g_mode == Mode::Idle) return;
    g_mode = Mode::Idle;
    if (g.ok) {
        setOverride(0);
        XPLMSetDataf(g.parkBrake, 1.0f);
    }
    if (announce) say("Pushback complete, parking brake set");
}

float flightLoop(float dt, float, int, void*) {
    if (g_mode == Mode::Idle || !g.ok) return -1.0f;   // -1 = call again next frame
    if (dt <= 0.0f || dt > 0.5f) return -1.0f;

    g_pushTime += dt;
    if (g_pushTime > MAX_PUSH_S || !onGround()) { stopPush(true); return -1.0f; }

    float psi = XPLMGetDataf(g.psi);
    float h = psi * 0.01745329252f;

    // Local frame: +x east, +z south. Backwards = opposite of heading.
    float vx = -std::sin(h) * PUSH_SPEED;
    float vz =  std::cos(h) * PUSH_SPEED;
    XPLMSetDatad(g.localX, XPLMGetDatad(g.localX) + (double)vx * dt);
    XPLMSetDatad(g.localZ, XPLMGetDatad(g.localZ) + (double)vz * dt);
    XPLMSetDataf(g.localVX, vx);
    XPLMSetDataf(g.localVZ, vz);

    // Tail left = nose swings right = heading increases.
    if (g_mode == Mode::TailLeft)       psi += TURN_RATE * dt;
    else if (g_mode == Mode::TailRight) psi -= TURN_RATE * dt;
    psi = std::fmod(psi, 360.0f);
    if (psi < 0.0f) psi += 360.0f;
    writeOrientation(psi);
    return -1.0f;
}

// ---------- refuel ----------
void refuel(float fraction) {
    if (!g.ok) { say("Ground Services: required datarefs missing, see Log.txt"); return; }
    if (!onGround()) { say("Refuel only on the ground"); return; }
    float cap = XPLMGetDataf(g.fuelTotal);   // kg, all tanks
    float ratio[9] = {}, fuel[9] = {};
    XPLMGetDatavf(g.tankRatio, ratio, 0, 9);
    for (int i = 0; i < 9; ++i) fuel[i] = cap * ratio[i] * fraction;
    XPLMSetDatavf(g.fuel, fuel, 0, 9);
    char msg[64];
    std::snprintf(msg, sizeof(msg), "Refuelled to %d percent", (int)(fraction * 100.0f + 0.5f));
    say(msg);
}

// ---------- dispatch ----------
void doAction(int act) {
    switch (act) {
        case ACT_PUSH_STRAIGHT:   startPush(Mode::Straight);  break;
        case ACT_PUSH_TAIL_LEFT:  startPush(Mode::TailLeft);  break;
        case ACT_PUSH_TAIL_RIGHT: startPush(Mode::TailRight); break;
        case ACT_PUSH_STOP:       stopPush(true);             break;
        case ACT_REFUEL_FULL:     refuel(1.0f);               break;
        case ACT_REFUEL_HALF:     refuel(0.5f);               break;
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
    std::strcpy(outName, "Ground Services");
    std::strcpy(outSig,  "dev.groundservices.pushback");
    std::strcpy(outDesc, "Simple pushback and refuel for X-Plane 12.");

    g.onGround     = find("sim/flightmodel/failures/onground_any");
    g.groundSpeed  = find("sim/flightmodel/position/groundspeed");
    g.parkBrake    = find("sim/flightmodel/controls/parkbrake");
    g.overridePath = find("sim/operation/override/override_planepath");
    g.localX       = find("sim/flightmodel/position/local_x");
    g.localZ       = find("sim/flightmodel/position/local_z");
    g.localVX      = find("sim/flightmodel/position/local_vx");
    g.localVZ      = find("sim/flightmodel/position/local_vz");
    g.psi          = find("sim/flightmodel/position/psi");
    g.theta        = find("sim/flightmodel/position/theta");
    g.phi          = find("sim/flightmodel/position/phi");
    g.q            = find("sim/flightmodel/position/q");
    g.fuelTotal    = find("sim/aircraft/weight/acf_m_fuel_tot");
    g.tankRatio    = find("sim/aircraft/overflow/acf_tank_rat");
    g.fuel         = find("sim/flightmodel/weight/m_fuel");

    g.ok = g.onGround && g.groundSpeed && g.parkBrake && g.overridePath && g.localX &&
           g.localZ && g.localVX && g.localVZ && g.psi && g.theta && g.phi && g.q &&
           g.fuelTotal && g.tankRatio && g.fuel;

    for (int i = 0; i < kNumCmds; ++i) {
        g_cmdRefs[i] = XPLMCreateCommand(kCmds[i].name, kCmds[i].desc);
        XPLMRegisterCommandHandler(g_cmdRefs[i], commandHandler, 1, (void*)(intptr_t)kCmds[i].act);
    }

    int sub = XPLMAppendMenuItem(XPLMFindPluginsMenu(), "Ground Services", nullptr, 1);
    g_menu = XPLMCreateMenu("Ground Services", XPLMFindPluginsMenu(), sub, menuHandler, nullptr);
    XPLMAppendMenuItem(g_menu, "Pushback straight",   (void*)(intptr_t)ACT_PUSH_STRAIGHT,   1);
    XPLMAppendMenuItem(g_menu, "Pushback tail left",  (void*)(intptr_t)ACT_PUSH_TAIL_LEFT,  1);
    XPLMAppendMenuItem(g_menu, "Pushback tail right", (void*)(intptr_t)ACT_PUSH_TAIL_RIGHT, 1);
    XPLMAppendMenuItem(g_menu, "Pushback STOP",       (void*)(intptr_t)ACT_PUSH_STOP,       1);
    XPLMAppendMenuItem(g_menu, "Refuel 100%",         (void*)(intptr_t)ACT_REFUEL_FULL,     1);
    XPLMAppendMenuItem(g_menu, "Refuel 50%",          (void*)(intptr_t)ACT_REFUEL_HALF,     1);

    XPLMRegisterFlightLoopCallback(flightLoop, -1.0f, nullptr);
    logf("%s", g.ok ? "loaded" : "loaded, but some datarefs are missing");
    return 1;
}

PLUGIN_API void XPluginStop(void) {
    stopPush(false);
    XPLMUnregisterFlightLoopCallback(flightLoop, nullptr);
    for (int i = 0; i < kNumCmds; ++i)
        XPLMUnregisterCommandHandler(g_cmdRefs[i], commandHandler, 1, (void*)(intptr_t)kCmds[i].act);
    if (g_menu) { XPLMDestroyMenu(g_menu); g_menu = nullptr; }
}

PLUGIN_API int  XPluginEnable(void) { return 1; }
PLUGIN_API void XPluginDisable(void) { stopPush(false); }
PLUGIN_API void XPluginReceiveMessage(XPLMPluginID, int, void*) {}
