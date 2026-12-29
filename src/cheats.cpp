// Game hooks for Enshrouded 1.0.
// Each hook: find the pattern, check the original bytes, then either patch in place or build a
// code cave (jmp in, jmp abs back). Constants and slider values live in our own page, never in
// game structs (except Safe Fall Height, written from the menu side). Every cave was
// cross-checked against ml64 output.

#include "cheats.h"

#include "log.h"
#include "overlay.h"
#include "patch.h"

#include <windows.h>

#include <cstring>
#include <deque>
#include <initializer_list>
#include <vector>

namespace cheats {
namespace {

using Bytes = std::initializer_list<uint8_t>;

struct Hook {
    const char* name = "";
    uintptr_t site = 0;
    size_t len = 0;
    uint8_t original[16] = {};
    uint8_t patched[16] = {};
    bool ready = false;
    bool on = false;
};

// Written by the caves: how often they ran and the last attribute slot they touched.
struct Probe {
    volatile uint32_t hits;
    uint32_t pad;
    volatile uint64_t ptr;
};

struct Cheat {
    Info info;
    bool (*prepare)(Cheat&) = nullptr;
    bool (*customApply)(Cheat&, bool on) = nullptr; // default: all hooks follow `on`
    void (*onValue)(Cheat&) = nullptr;              // extra work when the value changes
    std::vector<Hook*> hooks;
    float* value = nullptr; // read by the cave (sliders)
    bool ready = false;
    bool on = false;
    float cur = 0;
};

constexpr size_t kPageSize = 0x4000;
constexpr uint32_t kTenF = 0x41200000; // 10.0f, marks the player's structs

bool g_initDone = false;
uint8_t* g_page = nullptr;
size_t g_used = 0;
Probe* g_probes = nullptr; // health, stamina, mana
std::deque<Hook> g_hooks;  // stable addresses
std::vector<Cheat> g_cheats;

// --- memory in our page ---------------------------------------------------------------------

void* take(size_t n, size_t align = 16)
{
    size_t p = (g_used + align - 1) & ~(align - 1);
    if (!g_page || p + n > kPageSize)
        return nullptr;
    g_used = p + n;
    return g_page + p;
}

float* dataF(float v)
{
    auto* p = static_cast<float*>(take(4, 4));
    *p = v;
    return p;
}

uint8_t* dataB()
{
    auto* p = static_cast<uint8_t*>(take(1, 1));
    *p = 0;
    return p;
}

uintptr_t* dataPtr()
{
    auto* p = static_cast<uintptr_t*>(take(8, 8));
    *p = 0;
    return p;
}

uint32_t bitsOf(float f)
{
    uint32_t u;
    memcpy(&u, &f, 4);
    return u;
}

bool safeRead(const void* src, void* dst, size_t n)
{
    __try {
        memcpy(dst, src, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

bool safeWrite(void* dst, const void* src, size_t n)
{
    __try {
        memcpy(dst, src, n);
        return true;
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        return false;
    }
}

// For game data in read-only pages (a plain write from a cave there kills the game). Makes the
// range writable, writes and puts the old protection back.
bool protectedWrite(void* dst, const void* src, size_t n)
{
    DWORD old = 0;
    if (!VirtualProtect(dst, n, PAGE_READWRITE, &old) && !VirtualProtect(dst, n, PAGE_WRITECOPY, &old))
        return false;
    bool ok = safeWrite(dst, src, n);
    DWORD tmp = 0;
    VirtualProtect(dst, n, old, &tmp);
    return ok;
}

// --- hooks ----------------------------------------------------------------------------------

Hook& newHook()
{
    return g_hooks.emplace_back();
}

uintptr_t find(const char* name, const char* pattern, int offset = 0)
{
    uintptr_t m = patch::scan(name, pattern);
    return m ? m + offset : 0;
}

// Records the site and checks the bytes we replace are what we expect.
bool locate(Hook& h, const char* name, uintptr_t site, Bytes expected)
{
    h.name = name;
    if (!site)
        return false;
    if (memcmp(reinterpret_cast<const void*>(site), expected.begin(), expected.size()) != 0) {
        LOG("%s: unexpected bytes at site, game code changed, cheat disabled", name);
        return false;
    }
    h.site = site;
    h.len = expected.size();
    memcpy(h.original, expected.begin(), h.len);
    return true;
}

bool inPlace(Hook& h, const char* name, uintptr_t site, Bytes expected, Bytes patched)
{
    if (!locate(h, name, site, expected))
        return false;
    memcpy(h.patched, patched.begin(), patched.size());
    h.ready = true;
    return true;
}

// `build(e, back)` emits the cave body and must end with e.jmpAbs(back) or a ret.
template <typename Build> bool caveHook(Hook& h, const char* name, uintptr_t site, Bytes expected, Build build)
{
    if (!locate(h, name, site, expected))
        return false;
    auto* cave = static_cast<uint8_t*>(take(0x80));
    if (!cave)
        return false;
    patch::Emitter e(cave);
    build(e, h.site + h.len);
    e.commit();

    auto rel = int32_t(reinterpret_cast<intptr_t>(cave) - intptr_t(h.site + 5));
    h.patched[0] = 0xE9;
    memcpy(&h.patched[1], &rel, 4);
    for (size_t i = 5; i < h.len; ++i)
        h.patched[i] = 0x90;
    h.ready = true;
    return true;
}

bool apply(Hook& h, bool on)
{
    if (!h.ready || h.on == on)
        return h.on;
    const uint8_t* expect = on ? h.original : h.patched;
    if (memcmp(reinterpret_cast<const void*>(h.site), expect, h.len) != 0) {
        LOG("%s: site bytes changed by someone else, not touching it", h.name);
        return h.on;
    }
    if (patch::writeCode(h.site, on ? h.patched : h.original, h.len)) {
        h.on = on;
        LOG("%s: %s", h.name, on ? "ON" : "OFF");
    }
    return h.on;
}

bool applyAll(Cheat& c, bool on)
{
    bool all = true;
    for (Hook* h : c.hooks)
        all = apply(*h, on) == on && all;
    if (!all && on) { // keep multi-hook cheats consistent
        for (Hook* h : c.hooks)
            apply(*h, false);
        return false;
    }
    return on;
}

// lock inc [hits] ; push rax ; lea rax,[rcx+rdx*4] ; mov [ptr],rax ; pop rax  (clobbers flags)
void emitProbe(patch::Emitter& e, Probe* p)
{
    e.ripRel({0xF0, 0xFF, 0x05}, const_cast<uint32_t*>(&p->hits))
        .bytes({0x50, 0x48, 0x8D, 0x04, 0x91})
        .ripRel({0x48, 0x89, 0x05}, const_cast<uint64_t*>(&p->ptr))
        .bytes({0x58});
}

// cmp dword [reg+disp32],10.0f  for the player check. `modrm` selects the base register.
void emitIsPlayer(patch::Emitter& e, uint8_t modrm, int32_t disp)
{
    e.bytes({0x81, modrm}).imm32(uint32_t(disp)).imm32(kTenF);
}

// --- PLAYER -----------------------------------------------------------------------------------

// Health change: add [rcx+rdx*4],edi ; lea rcx,[rsp+30h]. edi < 0 is damage. The player's
// attribute block has 800 at +0x14. God Mode and One-Hit Kill share this cave
// and each have a flag byte; the hook is on while either flag is set.
Hook* g_health = nullptr;
uint8_t* g_godFlag = nullptr;
uint8_t* g_killFlag = nullptr;

bool prepareHealth()
{
    if (g_health)
        return g_health->ready;
    g_health = &newHook();
    g_godFlag = dataB();
    g_killFlag = dataB();
    uintptr_t site =
        find("health", "B0 01 48 83 C4 38 C3 CC CC CC CC CC CC CC CC CC CC CC CC 48 89 5C 24 10", 0x7C);
    return caveHook(*g_health, "Health", site, {0x01, 0x3C, 0x91, 0x48, 0x8D, 0x4C, 0x24, 0x30},
                    [](patch::Emitter& e, uintptr_t back) {
                        emitProbe(e, &g_probes[0]);
                        e.bytes({0x81, 0x7C, 0x91, 0x14}).imm32(800); // cmp dword [rcx+rdx*4+14h],800
                        size_t toOther = e.jcc(0x75);                  // jne other
                        e.ripRel({0x80, 0x3D}, g_godFlag, 1).bytes({0x00}); // cmp byte [god],0
                        size_t toAdd = e.jcc(0x74);                    // je add
                        e.bytes({0x85, 0xFF});                         // test edi,edi
                        size_t toSkip = e.jcc(0x78);                   // js skip
                        e.bind(toAdd);
                        e.bytes({0x01, 0x3C, 0x91});                   // add [rcx+rdx*4],edi
                        e.bind(toSkip);
                        e.bytes({0x48, 0x8D, 0x4C, 0x24, 0x30});       // lea rcx,[rsp+30h]
                        e.jmpAbs(back);
                        e.bind(toOther);                               // other entity:
                        e.bytes({0x01, 0x3C, 0x91});                   // add [rcx+rdx*4],edi
                        e.ripRel({0x80, 0x3D}, g_killFlag, 1).bytes({0x00}); // cmp byte [kill],0
                        size_t toDone = e.jcc(0x74);                   // je done
                        e.bytes({0x85, 0xFF});                         // test edi,edi
                        size_t toDone2 = e.jcc(0x79);                  // jns done (heals stay)
                        e.bytes({0xC7, 0x04, 0x91}).imm32(0);          // mov dword [rcx+rdx*4],0
                        e.bind(toDone);
                        e.bind(toDone2);
                        e.bytes({0x48, 0x8D, 0x4C, 0x24, 0x30});       // lea rcx,[rsp+30h]
                        e.jmpAbs(back);
                    });
}

bool applyHealthFlag(uint8_t* flag, bool on)
{
    *flag = on ? 1 : 0;
    bool want = *g_godFlag || *g_killFlag;
    bool now = apply(*g_health, want);
    if (now != want) { // could not patch: undo the flag
        *flag = 0;
        return false;
    }
    return on;
}

bool prepareStamina(Cheat& c)
{
    // Stamina read: mov eax,[rcx+rdx*4] ; mov [rsp+4Ch],eax. Max stamina sits at +8.
    Hook& h = newHook();
    c.hooks = {&h};
    return caveHook(h, "Infinite Stamina", find("stamina", "8B 04 91 89 44 24 4C"),
                    {0x8B, 0x04, 0x91, 0x89, 0x44, 0x24, 0x4C}, [](patch::Emitter& e, uintptr_t back) {
                        emitProbe(e, &g_probes[1]);
                        e.bytes({0x8B, 0x44, 0x91, 0x08})  // mov eax,[rcx+rdx*4+8]
                            .bytes({0x89, 0x04, 0x91})     // mov [rcx+rdx*4],eax
                            .bytes({0x89, 0x44, 0x24, 0x4C}) // mov [rsp+4Ch],eax
                            .jmpAbs(back);
                    });
}

bool prepareMana(Cheat& c)
{
    // Mana read: add rcx,rbx ; mov ebx,[rcx+rdx*4]. The function writes ebx (+regen -cost) back
    // later, so both ebx and the slot become max mana, which sits at slot+4 (the game clamps to it).
    Hook& h = newHook();
    c.hooks = {&h};
    return caveHook(h, "Infinite Mana",
                    find("mana", "0F B7 4B 04 48 03 CB 8B 1C 91 * * 33 C0 8B D8 48 8B 4D C8", 4),
                    {0x48, 0x03, 0xCB, 0x8B, 0x1C, 0x91}, [](patch::Emitter& e, uintptr_t back) {
                        e.bytes({0x48, 0x03, 0xCB}); // add rcx,rbx
                        emitProbe(e, &g_probes[2]);
                        e.bytes({0x8B, 0x5C, 0x91, 0x04}) // mov ebx,[rcx+rdx*4+4]  (max mana)
                            .bytes({0x89, 0x1C, 0x91})    // mov [rcx+rdx*4],ebx    (current = max)
                            .jmpAbs(back);
                    });
}

bool prepareFallDamage(Cheat& c)
{
    // mov [r8+rcx*4],r9d -> add [r8+rcx*4],r9d (in place).
    Hook& h = newHook();
    c.hooks = {&h};
    return inPlace(h, "No Fall Damage", find("fall_damage", "45 89 0C 88 48 8B CB"), {0x45, 0x89, 0x0C, 0x88},
                   {0x45, 0x01, 0x0C, 0x88});
}

bool prepareOxygen(Cheat& c)
{
    // sub [r8+rcx*4],eax -> add (counts up instead of down).
    Hook& h = newHook();
    c.hooks = {&h};
    return inPlace(h, "Infinite Oxygen", find("oxygen", "4C 03 C3 41 29 04 88 48 8B CB E8 * * * * E9", 3),
                   {0x41, 0x29, 0x04, 0x88}, {0x41, 0x01, 0x04, 0x88});
}

bool prepareFrost(Cheat& c)
{
    // Same sub -> add on the frost timer. The pattern has two matches; the first is the right one.
    Hook& h = newHook();
    c.hooks = {&h};
    return inPlace(h, "Infinite Frost", find("frost", "48 8B 45 08 0F B7 40 0C 0F B7 C8 48 85 DB", 0x25),
                   {0x41, 0x29, 0x04, 0x88}, {0x41, 0x01, 0x04, 0x88});
}

bool prepareShroud(Cheat& c)
{
    // Shroud timer: add [r8+rcx*4],eax ; mov rcx,rbx -> pin it at 300.
    Hook& h = newHook();
    c.hooks = {&h};
    return caveHook(h, "Infinite Shroud Timer", find("fog_timer", "41 01 04 88 48 8B CB * * * * * 48 8B 4C"),
                    {0x41, 0x01, 0x04, 0x88, 0x48, 0x8B, 0xCB}, [](patch::Emitter& e, uintptr_t back) {
                        e.bytes({0x41, 0xC7, 0x04, 0x88}).imm32(300) // mov dword [r8+rcx*4],300
                            .bytes({0x48, 0x8B, 0xCB})               // mov rcx,rbx
                            .jmpAbs(back);
                    });
}

// --- MOVE -------------------------------------------------------------------------------------

bool prepareRunSpeed(Cheat& c)
{
    // Player movement: x/z lanes scaled, y left alone. Player = 10.0f at [rax-2B74h].
    Hook& a = newHook();
    Hook& b = newHook();
    c.hooks = {&a, &b};
    c.value = dataF(1.0f);
    static float* factor;
    factor = c.value;
    bool okA = caveHook(a, "Run Speed A", find("speed_a", "F2 0F 10 08 F2 41 0F 59 C5"),
                        {0xF2, 0x0F, 0x10, 0x08, 0xF2, 0x41, 0x0F, 0x59, 0xC5},
                        [](patch::Emitter& e, uintptr_t back) {
                            emitIsPlayer(e, 0xB8, -0x2B74);           // cmp dword [rax-2B74h],10.0f
                            e.bytes({0xF2, 0x0F, 0x10, 0x08});        // movsd xmm1,[rax]
                            e.bytes({0xF2, 0x41, 0x0F, 0x59, 0xC5});  // mulsd xmm0,xmm13
                            size_t done = e.jcc(0x75);                // jne done
                            e.ripRel({0xF3, 0x0F, 0x59, 0x0D}, factor); // mulss xmm1,[factor]
                            e.bind(done);
                            e.jmpAbs(back);
                        });
    bool okB = caveHook(b, "Run Speed B", find("speed_b", "F3 0F 59 78 08 F3 44 0F 59"),
                        {0xF3, 0x0F, 0x59, 0x78, 0x08}, [](patch::Emitter& e, uintptr_t back) {
                            e.bytes({0xF3, 0x0F, 0x59, 0x78, 0x08});  // mulss xmm7,[rax+8]
                            emitIsPlayer(e, 0xB8, -0x2B74);
                            size_t done = e.jcc(0x75);
                            e.ripRel({0xF3, 0x0F, 0x59, 0x3D}, factor); // mulss xmm7,[factor]
                            e.bind(done);
                            e.jmpAbs(back);
                        });
    return okA && okB;
}

bool prepareHighJump(Cheat& c)
{
    // Vertical velocity store: movss [r15+4],xmm1. Scale it first.
    Hook& h = newHook();
    c.hooks = {&h};
    c.value = dataF(1.0f);
    static float* mul;
    mul = c.value;
    return caveHook(h, "High Jump", find("high_jump", "F3 41 0F 11 4F 04 0F 57"),
                    {0xF3, 0x41, 0x0F, 0x11, 0x4F, 0x04}, [](patch::Emitter& e, uintptr_t back) {
                        e.ripRel({0xF3, 0x0F, 0x59, 0x0D}, mul);         // mulss xmm1,[mul]
                        e.bytes({0xF3, 0x41, 0x0F, 0x11, 0x4F, 0x04});   // movss [r15+4],xmm1
                        e.jmpAbs(back);
                    });
}

bool prepareGravity(Cheat& c)
{
    // The gravity getter ends with this ret; return our value instead (vanilla 25).
    Hook& h = newHook();
    c.hooks = {&h};
    c.value = dataF(25.0f);
    static float* g;
    g = c.value;
    return caveHook(h, "Gravity", find("gravity", "C3 CC CC CC CC CC CC CC C7 01 00 00 00 80"),
                    {0xC3, 0xCC, 0xCC, 0xCC, 0xCC}, [](patch::Emitter& e, uintptr_t) {
                        e.ripRel({0xF3, 0x0F, 0x10, 0x05}, g); // movss xmm0,[g]
                        e.bytes({0xC3});                       // ret
                    });
}

bool prepareFallSpeed(Cheat& c)
{
    // Max fall speed getter epilogue: add rsp,28h ; ret. Scale the returned value.
    Hook& h = newHook();
    c.hooks = {&h};
    c.value = dataF(1.0f);
    static float* f;
    f = c.value;
    return caveHook(h, "Fall Speed", find("fall_speed", "48 83 C4 28 C3 CC CC CC CC CC CC CC CC CC F3"),
                    {0x48, 0x83, 0xC4, 0x28, 0xC3}, [](patch::Emitter& e, uintptr_t) {
                        e.ripRel({0xF3, 0x0F, 0x59, 0x05}, f); // mulss xmm0,[f]
                        e.bytes({0x48, 0x83, 0xC4, 0x28});     // add rsp,28h
                        e.bytes({0xC3});                       // ret
                    });
}

bool prepareInfiniteJumps(Cheat& c)
{
    // seta al ; mov [rdi+49h],al stores the "jump used" flag; clear it for the player (E to jump).
    Hook& h = newHook();
    c.hooks = {&h};
    return caveHook(h, "Infinite Jumps", find("force_jump", "0F 97 C0 88 47 49 84"),
                    {0x0F, 0x97, 0xC0, 0x88, 0x47, 0x49}, [](patch::Emitter& e, uintptr_t back) {
                        e.bytes({0x0F, 0x97, 0xC0, 0x88, 0x47, 0x49}); // seta al ; mov [rdi+49h],al
                        emitIsPlayer(e, 0xBF, -0x532C);                // cmp dword [rdi-532Ch],10.0f
                        size_t done = e.jcc(0x75);
                        e.bytes({0xC6, 0x47, 0x49, 0x00});             // mov byte [rdi+49h],0
                        e.bind(done);
                        e.jmpAbs(back);
                    });
}

bool prepareFly(Cheat& c)
{
    // Vertical velocity store movss [rax+4],xmm2; the player gets a small constant upward value.
    Hook& h = newHook();
    c.hooks = {&h};
    return caveHook(h, "Fly (Build Mode)", find("flying", "F3 0F 11 50 04 F3 0F 11 40 08 48 8B 4D AF"),
                    {0xF3, 0x0F, 0x11, 0x50, 0x04}, [](patch::Emitter& e, uintptr_t back) {
                        e.bytes({0xF3, 0x0F, 0x11, 0x50, 0x04});  // movss [rax+4],xmm2
                        emitIsPlayer(e, 0xB8, -0x2B74);
                        size_t done = e.jcc(0x75);
                        e.bytes({0xC7, 0x40, 0x04}).f32(0.03f);   // mov dword [rax+4],0.03f
                        e.bind(done);
                        e.jmpAbs(back);
                    });
}

bool prepareSwimInAir(Cheat& c)
{
    // Movement state byte [rdx+59h]; 0x0A = swimming. Player = 10.0f at [rdx+63CCh].
    Hook& h = newHook();
    c.hooks = {&h};
    return caveHook(h, "Swim in Air", find("swimming", "88 5A 59 48 8B 55 90"),
                    {0x88, 0x5A, 0x59, 0x48, 0x8B, 0x55, 0x90}, [](patch::Emitter& e, uintptr_t back) {
                        e.bytes({0x88, 0x5A, 0x59});            // mov [rdx+59h],bl
                        emitIsPlayer(e, 0xBA, 0x63CC);          // cmp dword [rdx+63CCh],10.0f
                        size_t skip = e.jcc(0x75);
                        e.bytes({0xC6, 0x42, 0x59, 0x0A});      // mov byte [rdx+59h],0Ah
                        e.bind(skip);
                        e.bytes({0x48, 0x8B, 0x55, 0x90});      // mov rdx,[rbp-70h]
                        e.jmpAbs(back);
                    });
}

// Climb thresholds (vanilla 45/55/65 degrees). The cave remembers the struct so OFF can restore.
uintptr_t* g_slopePtr = nullptr;

bool prepareClimb(Cheat& c)
{
    Hook& h = newHook();
    c.hooks = {&h};
    g_slopePtr = dataPtr();
    c.customApply = [](Cheat& self, bool on) {
        bool now = applyAll(self, on);
        if (!on && *g_slopePtr) {
            const float vanilla[3] = {45.0f, 55.0f, 65.0f};
            if (safeWrite(reinterpret_cast<void*>(*g_slopePtr), vanilla, sizeof(vanilla)))
                LOG("Climb Any Slope: restored 45/55/65");
        }
        return now;
    };
    return caveHook(h, "Climb Any Slope", find("slope_angle", "28 F0 F3 0F 10 46 08", 2),
                    {0xF3, 0x0F, 0x10, 0x46, 0x08}, [](patch::Emitter& e, uintptr_t back) {
                        e.bytes({0x81, 0x7E, 0x0C}).imm32(kTenF);    // cmp dword [rsi+0Ch],10.0f
                        size_t load = e.jcc(0x75);                   // jne load
                        e.ripRel({0x48, 0x89, 0x35}, g_slopePtr);    // mov [slopePtr],rsi
                        e.bytes({0xC7, 0x06}).f32(89.9996f);         // mov dword [rsi],89.9996
                        e.bytes({0xC7, 0x46, 0x04}).f32(89.9997f);   // mov dword [rsi+4],89.9997
                        e.bytes({0xC7, 0x46, 0x08}).f32(89.9998f);   // mov dword [rsi+8],89.9998
                        e.bind(load);
                        e.bytes({0xF3, 0x0F, 0x10, 0x46, 0x08});     // movss xmm0,[rsi+8]
                        e.jmpAbs(back);
                    });
}

bool prepareGlider(Cheat& c)
{
    // Glider pitch/turn limits, one function: look-up limit -1.25 rad, look-down 0, turn rate 0.036.
    // Flags set before glide_up are used by the ja after it: only movss there.
    Hook& up = newHook();
    Hook& down = newHook();
    Hook& turn = newHook();
    c.hooks = {&up, &down, &turn};
    static float *upV, *downV, *turnV;
    upV = dataF(-1.25f);
    downV = dataF(0.0f);
    turnV = dataF(0.036f);
    bool ok = caveHook(up, "Glider Up", find("upward_pitch_angle", "F2 0F 11 4C 24 40 77"),
                       {0xF2, 0x0F, 0x11, 0x4C, 0x24, 0x40}, [](patch::Emitter& e, uintptr_t back) {
                           e.ripRel({0xF3, 0x0F, 0x10, 0x05}, upV);        // movss xmm0,[up]
                           e.bytes({0xF2, 0x0F, 0x11, 0x4C, 0x24, 0x40});  // movsd [rsp+40h],xmm1
                           e.jmpAbs(back);
                       });
    ok = caveHook(down, "Glider Down", find("downward_pitch_angle", "F3 41 0F 5D F0 EB 03"),
                  {0xF3, 0x41, 0x0F, 0x5D, 0xF0}, [](patch::Emitter& e, uintptr_t back) {
                      e.ripRel({0xF3, 0x0F, 0x10, 0x35}, downV);   // movss xmm6,[down]
                      e.bytes({0xF3, 0x41, 0x0F, 0x5D, 0xF0});     // minss xmm6,xmm8
                      e.jmpAbs(back);
                  }) && ok;
    ok = caveHook(turn, "Glider Turn", find("turn_angle", "F3 0F 59 D4 0F 28 CF 0F"),
                  {0xF3, 0x0F, 0x59, 0xD4, 0x0F, 0x28, 0xCF}, [](patch::Emitter& e, uintptr_t back) {
                      e.ripRel({0xF3, 0x0F, 0x10, 0x25}, turnV);   // movss xmm4,[turn]
                      e.bytes({0xF3, 0x0F, 0x59, 0xD4});           // mulss xmm2,xmm4
                      e.bytes({0x0F, 0x28, 0xCF});                 // movaps xmm1,xmm7
                      e.jmpAbs(back);
                  }) && ok;
    return ok;
}

// --- WORLD ------------------------------------------------------------------------------------

// World clock store in the daytime update (sub_140ee2f90 on build 27410447):
// mov [rdi+48h],rax ; cmp rax,[r15]. rax = current in-game time, 32.32 fixed point, hour*1000 in
// the high dword at +4Ch; [r15]/[r14] = day window start/end. Always Day and Freeze Time share
// this cave, each with a flag byte; the hook is on while either flag is set.
// Freeze Time keeps the first time it sees and stores that every update (the game recomputes the
// time from its clock each update, so turning Freeze off jumps to the real time again).
// The cmp stays last: its flags are used after we return.
Hook* g_clock = nullptr;
uint8_t* g_dayFlag = nullptr;
uint8_t* g_freezeFlag = nullptr;
uint8_t* g_frozenSet = nullptr;
uintptr_t* g_frozenTime = nullptr;
uint8_t* g_hourFlag = nullptr; // Time of Day: pin the hour to *g_hourVal (hour*1000)
uint32_t* g_hourVal = nullptr;

bool prepareClock()
{
    if (g_clock)
        return g_clock->ready;
    g_clock = &newHook();
    g_dayFlag = dataB();
    g_freezeFlag = dataB();
    g_frozenSet = dataB();
    g_hourFlag = dataB();
    g_hourVal = static_cast<uint32_t*>(take(4, 4));
    *g_hourVal = 12000;
    g_frozenTime = dataPtr();
    return caveHook(*g_clock, "World Clock", find("day_time", "48 89 47 48 49 3B 07"),
                    {0x48, 0x89, 0x47, 0x48, 0x49, 0x3B, 0x07}, [](patch::Emitter& e, uintptr_t back) {
                        e.ripRel({0x80, 0x3D}, g_freezeFlag, 1).bytes({0x00}); // cmp byte [freeze],0
                        size_t toStore = e.jcc(0x74);                          // je store
                        e.ripRel({0x80, 0x3D}, g_frozenSet, 1).bytes({0x00});  // cmp byte [set],0
                        size_t toUse = e.jcc(0x75);                            // jne use
                        e.ripRel({0x48, 0x89, 0x05}, g_frozenTime);            // mov [frozen],rax
                        e.ripRel({0xC6, 0x05}, g_frozenSet, 1).bytes({0x01});  // mov byte [set],1
                        e.bind(toUse);
                        e.ripRel({0x48, 0x8B, 0x05}, g_frozenTime);            // mov rax,[frozen]
                        e.bind(toStore);
                        e.bytes({0x48, 0x89, 0x47, 0x48});                     // mov [rdi+48h],rax
                        e.ripRel({0x80, 0x3D}, g_dayFlag, 1).bytes({0x00});    // cmp byte [day],0
                        size_t toHour = e.jcc(0x74);                           // je hour
                        e.bytes({0xC7, 0x47, 0x4C}).imm32(12000);              // mov dword [rdi+4Ch],12000
                        e.bind(toHour);
                        e.ripRel({0x80, 0x3D}, g_hourFlag, 1).bytes({0x00});   // cmp byte [hour],0
                        size_t toCmp = e.jcc(0x74);                            // je cmp
                        e.bytes({0x50});                                       // push rax
                        e.ripRel({0x8B, 0x05}, g_hourVal);                     // mov eax,[hourVal]
                        e.bytes({0x89, 0x47, 0x4C});                           // mov [rdi+4Ch],eax
                        e.bytes({0x58});                                       // pop rax
                        e.bind(toCmp);
                        e.bytes({0x49, 0x3B, 0x07});                           // cmp rax,[r15]
                        e.jmpAbs(back);
                    });
}

bool applyClockFlag(uint8_t* flag, bool on)
{
    *flag = on ? 1 : 0;
    if (flag == g_freezeFlag && !on)
        *g_frozenSet = 0; // next Freeze captures the time of that moment
    bool want = *g_dayFlag || *g_freezeFlag || *g_hourFlag;
    bool now = apply(*g_clock, want);
    if (now != want) { // could not patch: undo the flag
        *flag = 0;
        return false;
    }
    return on;
}

// Water render parameters live in one big stack struct of the render setup function. The CT wrote
// them with movss [rbp+disp],xmmN; since build 27410447 the compiler writes them inside 16-byte
// vector stores (movaps/movups [rbp+disp],xmmN), and each field has two stores (a block copy and
// the computed value). Each cave replays the original store, then writes our value into the
// field's lane. Field offsets 0x5AC0 / 0x3994 / 0x6350 are unchanged from the CT.
template <typename SetField> bool vecStoreHook(Hook& h, const char* name, uintptr_t site, Bytes orig, SetField set)
{
    return caveHook(h, name, site, orig, [orig, set](patch::Emitter& e, uintptr_t back) {
        e.bytes(orig); // original movaps/movups [rbp+disp],xmmN (rbp-relative, safe to move)
        set(e);
        e.jmpAbs(back);
    });
}

void emitRbpZero(patch::Emitter& e, uint32_t disp)
{
    e.bytes({0xC7, 0x85}).imm32(disp).imm32(0); // mov dword [rbp+disp],0
}

bool prepareTransparentWater(Cheat& c)
{
    // movups [rbp+5AC0h],xmm1 (lane 0 = transparency). One store only.
    Hook& h = newHook();
    c.hooks = {&h};
    return vecStoreHook(h, "Transparent Water", find("transparent_water", "0F 11 8D C0 5A 00 00"),
                        {0x0F, 0x11, 0x8D, 0xC0, 0x5A, 0x00, 0x00}, [](patch::Emitter& e) { emitRbpZero(e, 0x5AC0); });
}

bool prepareInvisibleWater(Cheat& c)
{
    // movaps [rbp+3990h],xmm1 (lane 1 = 0x3994), block copy and computed store.
    Hook& a = newHook();
    Hook& b = newHook();
    c.hooks = {&a, &b};
    auto zero = [](patch::Emitter& e) { emitRbpZero(e, 0x3994); };
    bool ok = vecStoreHook(a, "Invisible Water A", find("invisible_water_a", "0F 29 8D 90 39 00 00 0F 29"),
                           {0x0F, 0x29, 0x8D, 0x90, 0x39, 0x00, 0x00}, zero);
    return vecStoreHook(b, "Invisible Water B", find("invisible_water_b", "0F 29 8D 90 39 00 00 0F 10"),
                        {0x0F, 0x29, 0x8D, 0x90, 0x39, 0x00, 0x00}, zero) && ok;
}

float* g_glow = nullptr;

void emitGlow(patch::Emitter& e)
{
    e.bytes({0x50});                                      // push rax
    e.ripRel({0x8B, 0x05}, g_glow);                       // mov eax,[glow]
    e.bytes({0x89, 0x85}).imm32(0x6350);                  // mov [rbp+6350h],eax
    e.bytes({0x58});                                      // pop rax
}

bool prepareWaterGlow(Cheat& c)
{
    // movaps [rbp+6350h],xmm0 (block copy) and movaps [rbp+6350h],xmm1 (computed), lane 0.
    Hook& a = newHook();
    Hook& b = newHook();
    c.hooks = {&a, &b};
    c.value = dataF(c.info.def);
    g_glow = c.value;
    bool ok = vecStoreHook(a, "Water Glow A", find("water_glow_a", "0F 29 85 50 63 00 00"),
                           {0x0F, 0x29, 0x85, 0x50, 0x63, 0x00, 0x00}, emitGlow);
    return vecStoreHook(b, "Water Glow B", find("water_glow_b", "0F 29 8D 50 63 00 00"),
                        {0x0F, 0x29, 0x8D, 0x50, 0x63, 0x00, 0x00}, emitGlow) && ok;
}

// --- BUILD ------------------------------------------------------------------------------------

// or dword [rdi],imm8 raises a "can't build here" flag; imm 0 makes it a no-op.
// (Patch 1.0.2: the flag pointer moved from r15 to rdi, so 41 83 0F became 83 0F.)
bool prepareBuildFlag(Cheat& c, const char* name, const char* aobName, const char* pattern, uint8_t flag)
{
    Hook& h = newHook();
    c.hooks = {&h};
    return inPlace(h, name, find(aobName, pattern), {0x83, 0x0F, flag}, {0x83, 0x0F, 0x00});
}

bool prepareAltarFar(Cheat& c)
{
    // mov [rsi+69h],dl ; cmp qword [rbp+238h],0. Force the "in altar range" byte to 4 (table).
    // The cmp stays last: a je follows the return. Build 27410447: the frame slot moved from
    // [rbp+200h] to [rbp+238h]; the code before it (or dl,4 / and cl,0FBh / cmove) is unchanged.
    Hook& h = newHook();
    c.hooks = {&h};
    return caveHook(h, "Altar From Any Distance", find("altar_far", "88 56 69 48 83 BD 38 02 00 00 00"),
                    {0x88, 0x56, 0x69, 0x48, 0x83, 0xBD, 0x38, 0x02, 0x00, 0x00, 0x00},
                    [](patch::Emitter& e, uintptr_t back) {
                        e.bytes({0x88, 0x56, 0x69})                                // mov [rsi+69h],dl
                            .bytes({0xC6, 0x46, 0x69, 0x04})                       // mov byte [rsi+69h],4
                            .bytes({0x48, 0x83, 0xBD, 0x38, 0x02, 0x00, 0x00, 0x00}) // cmp qword [rbp+238h],0
                            .jmpAbs(back);
                    });
}

Hook* g_buildRange = nullptr;

bool prepareBuildRange(Cheat& c)
{
    // mov r12d,3 caps how far build parts reach; patch the immediate in place.
    Hook& h = newHook();
    g_buildRange = &h;
    c.hooks = {&h};
    c.onValue = [](Cheat& self) {
        uint32_t range = uint32_t(self.cur + 0.5f);
        memcpy(&g_buildRange->patched[2], &range, 4);
        if (g_buildRange->on) // already patched: rewrite the immediate in place
            patch::writeCode(g_buildRange->site, g_buildRange->patched, g_buildRange->len);
    };
    return inPlace(h, "Build Range", find("hologram_range_limit", "41 BC 03 00 00 00 0F B6 C8 41"),
                   {0x41, 0xBC, 0x03, 0x00, 0x00, 0x00}, {0x41, 0xBC, 0x03, 0x00, 0x00, 0x00});
}

bool prepareFreeCrafting(Cheat& c)
{
    // Recipe cost: mov r15d,[rbp+138h] -> mov r15d,0 ; nop.
    Hook& h = newHook();
    c.hooks = {&h};
    return inPlace(h, "Free Crafting", find("free_craft", "44 8B BD 38 01 00 00"),
                   {0x44, 0x8B, 0xBD, 0x38, 0x01, 0x00, 0x00}, {0x41, 0xBF, 0x00, 0x00, 0x00, 0x00, 0x90});
}

bool prepareDurability(Cheat& c)
{
    // Durability change: add [rcx+rdx*4],r13d ; lea rcx,[rbp-31h]. Skip wear (r13d < 0).
    Hook& h = newHook();
    c.hooks = {&h};
    return caveHook(h, "No Durability Loss", find("weapon_durability", "44 01 2C 91 48 8D 4D CF"),
                    {0x44, 0x01, 0x2C, 0x91, 0x48, 0x8D, 0x4D, 0xCF}, [](patch::Emitter& e, uintptr_t back) {
                        e.bytes({0x45, 0x85, 0xED});          // test r13d,r13d
                        size_t skip = e.jcc(0x78);            // js skip
                        e.bytes({0x44, 0x01, 0x2C, 0x91});    // add [rcx+rdx*4],r13d
                        e.bind(skip);
                        e.bytes({0x48, 0x8D, 0x4D, 0xCF});    // lea rcx,[rbp-31h]
                        e.jmpAbs(back);
                    });
}

// --- CAMERA -----------------------------------------------------------------------------------

bool prepareFirstPerson(Cheat& c)
{
    // mov [rsi+7],al ; mov dl,23h. Force the build-mode first person byte.
    Hook& h = newHook();
    c.hooks = {&h};
    return caveHook(h, "First Person", find("firstperson_view", "88 46 07 B2 23"), {0x88, 0x46, 0x07, 0xB2, 0x23},
                    [](patch::Emitter& e, uintptr_t back) {
                        e.bytes({0x88, 0x46, 0x07})         // mov [rsi+7],al
                            .bytes({0xC6, 0x46, 0x07, 0x01}) // mov byte [rsi+7],1
                            .bytes({0xB2, 0x23})            // mov dl,23h
                            .jmpAbs(back);
                    });
}

bool prepareStableCamera(Cheat& c)
{
    // divss xmm7,xmm6 -> divss xmm6,xmm7: distance no longer rescaled.
    Hook& h = newHook();
    c.hooks = {&h};
    return inPlace(h, "Stable Camera Distance", find("stable_camera", "18 F2 0F 11 4C 24 50 0F", 0x0A),
                   {0xF3, 0x0F, 0x5E, 0xFE}, {0xF3, 0x0F, 0x5E, 0xF7});
}

bool prepareCameraDistance(Cheat& c)
{
    // movss [rsi+40h],xmm0 is the zoom distance; overwrite it with our value.
    Hook& h = newHook();
    c.hooks = {&h};
    c.value = dataF(c.info.def);
    static float* dist;
    dist = c.value;
    return caveHook(h, "Camera Distance", find("camera_distance", "F3 0F 11 46 40 F2"),
                    {0xF3, 0x0F, 0x11, 0x46, 0x40}, [](patch::Emitter& e, uintptr_t back) {
                        e.bytes({0xF3, 0x0F, 0x11, 0x46, 0x40}); // movss [rsi+40h],xmm0
                        e.bytes({0x50});                          // push rax
                        e.ripRel({0x8B, 0x05}, dist);             // mov eax,[dist]
                        e.bytes({0x89, 0x46, 0x40});              // mov [rsi+40h],eax
                        e.bytes({0x58});                          // pop rax
                        e.jmpAbs(back);
                    });
}

bool prepareCenterCamera(Cheat& c)
{
    // Camera offsets x/y/z (movss [rsi+34h/38h/3Ch],xmm) forced to 0 after each store.
    Hook& a = newHook();
    Hook& b = newHook();
    Hook& z = newHook();
    c.hooks = {&a, &b, &z};
    bool ok = caveHook(a, "Center Camera X", find("camera_offset_a", "F3 0F 11 46 34 0F"),
                       {0xF3, 0x0F, 0x11, 0x46, 0x34}, [](patch::Emitter& e, uintptr_t back) {
                           e.bytes({0xF3, 0x0F, 0x11, 0x46, 0x34}).bytes({0xC7, 0x46, 0x34}).imm32(0).jmpAbs(back);
                       });
    ok = caveHook(b, "Center Camera Y", find("camera_offset_b", "F3 0F 11 4E 38 66 0F 6E C8"), {0xF3, 0x0F, 0x11, 0x4E, 0x38},
                  [](patch::Emitter& e, uintptr_t back) {
                      e.bytes({0xF3, 0x0F, 0x11, 0x4E, 0x38}).bytes({0xC7, 0x46, 0x38}).imm32(0).jmpAbs(back);
                  }) && ok;
    ok = caveHook(z, "Center Camera Z", find("camera_offset_c", "F3 0F 11 4E 3C F3 0F 10"),
                  {0xF3, 0x0F, 0x11, 0x4E, 0x3C}, [](patch::Emitter& e, uintptr_t back) {
                      e.bytes({0xF3, 0x0F, 0x11, 0x4E, 0x3C}).bytes({0xC7, 0x46, 0x3C}).imm32(0).jmpAbs(back);
                  }) && ok;
    return ok;
}

// --- more movement, items and position --------------------------------------------------------

// Fly in look direction: the camera pitch store (mov [rbx+149Ch],eax) copies the pitch into our
// data; the vertical velocity add (addss xmm2,[rax+4]) becomes (pitch + 0.5) * speed for the
// player.
bool prepareFlyLook(Cheat& c)
{
    Hook& pitch = newHook();
    Hook& lift = newHook();
    c.hooks = {&pitch, &lift};
    c.value = dataF(c.info.def);
    static float *pitchV, *half, *speed;
    pitchV = dataF(0.0f);
    half = dataF(0.5f);
    speed = c.value;
    bool ok = caveHook(pitch, "Fly Look Pitch", find("pitch_angle", "89 83 9C 14 00 00"),
                       {0x89, 0x83, 0x9C, 0x14, 0x00, 0x00}, [](patch::Emitter& e, uintptr_t back) {
                           e.bytes({0x89, 0x83, 0x9C, 0x14, 0x00, 0x00}); // mov [rbx+149Ch],eax
                           e.ripRel({0x89, 0x05}, pitchV);                // mov [pitch],eax
                           e.jmpAbs(back);
                       });
    ok = caveHook(lift, "Fly Look Lift", find("flying_alt", "F3 0F 58 50 04 F3 0F 58 40 08"),
                  {0xF3, 0x0F, 0x58, 0x50, 0x04}, [](patch::Emitter& e, uintptr_t back) {
                      emitIsPlayer(e, 0xB8, -0x2B74);
                      size_t orig = e.jcc(0x75);
                      e.ripRel({0xF3, 0x0F, 0x58, 0x15}, pitchV); // addss xmm2,[pitch]
                      e.ripRel({0xF3, 0x0F, 0x58, 0x15}, half);   // addss xmm2,[0.5]
                      e.ripRel({0xF3, 0x0F, 0x59, 0x15}, speed);  // mulss xmm2,[speed]
                      e.jmpAbs(back);
                      e.bind(orig);
                      e.bytes({0xF3, 0x0F, 0x58, 0x50, 0x04});    // addss xmm2,[rax+4]
                      e.jmpAbs(back);
                  }) && ok;
    return ok;
}

bool prepareWalkUnderWater(Cheat& c)
{
    // Two returns of the movement-state function: mov al,2Ch / mov al,2Bh -> mov al,0.
    Hook& a = newHook();
    Hook& b = newHook();
    c.hooks = {&a, &b};
    const char* pattern = "48 8B 43 38 0F 57 C0 F3";
    bool ok = inPlace(a, "Walk Under Water A", find("walking_underwater_alt", pattern, -0x15), {0xB0, 0x2C},
                      {0xB0, 0x00});
    ok = inPlace(b, "Walk Under Water B", find("walking_underwater_alt", pattern, 0x15), {0xB0, 0x2B}, {0xB0, 0x00}) &&
         ok;
    return ok;
}

// Max stack: movzx eax,word [rax+14h] ; cmp ecx,eax ; ja full. Raise the limit in the register for
// items that already stack (limit > 1). Item definitions in memory are not written.
int32_t* g_stackMax = nullptr;

bool prepareStackSize(Cheat& c)
{
    Hook& h = newHook();
    c.hooks = {&h};
    g_stackMax = static_cast<int32_t*>(take(4, 4));
    *g_stackMax = int32_t(c.info.def);
    c.onValue = [](Cheat& self) { *g_stackMax = int32_t(self.cur + 0.5f); };
    return caveHook(h, "Max Stack Size", find("stack_size", "0F B7 40 14 3B C8"), {0x0F, 0xB7, 0x40, 0x14, 0x3B, 0xC8},
                    [](patch::Emitter& e, uintptr_t back) {
                        e.bytes({0x0F, 0xB7, 0x40, 0x14});        // movzx eax,word [rax+14h]
                        e.bytes({0x83, 0xF8, 0x01});              // cmp eax,1
                        size_t d1 = e.jcc(0x76);                  // jbe done
                        e.ripRel({0x3B, 0x05}, g_stackMax);       // cmp eax,[max]
                        size_t d2 = e.jcc(0x73);                  // jae done
                        e.ripRel({0x8B, 0x05}, g_stackMax);       // mov eax,[max]
                        e.bind(d1);
                        e.bind(d2);
                        e.bytes({0x3B, 0xC8});                    // cmp ecx,eax (flags for ja)
                        e.jmpAbs(back);
                    });
}

// Building material: movzx edx,byte [r14+458h] (454h before patch 1.0.2) reads the selected block id from the build tool
// state (which the game itself writes). Write our id there first.
uint8_t* g_blockId = nullptr;

bool prepareBlockId(Cheat& c)
{
    Hook& h = newHook();
    c.hooks = {&h};
    g_blockId = dataB();
    *g_blockId = uint8_t(c.info.def);
    c.onValue = [](Cheat& self) { *g_blockId = uint8_t(self.cur + 0.5f); };
    return caveHook(h, "Block Material", find("id_building_block", "41 0F B6 96 58 04 00 00 48 8B 8E E8 00 00 00"),
                    {0x41, 0x0F, 0xB6, 0x96, 0x58, 0x04, 0x00, 0x00}, [](patch::Emitter& e, uintptr_t back) {
                        e.bytes({0x50});                                        // push rax
                        e.ripRel({0x8A, 0x05}, g_blockId);                      // mov al,[id]
                        e.bytes({0x41, 0x88, 0x86, 0x58, 0x04, 0x00, 0x00});    // mov [r14+458h],al
                        e.bytes({0x58});                                        // pop rax
                        e.bytes({0x41, 0x0F, 0xB6, 0x96, 0x58, 0x04, 0x00, 0x00}); // movzx edx,byte [r14+458h]
                        e.jmpAbs(back);
                    });
}

// Fall damage heights (vanilla min 8 / max 16) in the player movement config, the same block the
// slope thresholds live in. Player = 10.0f at [rax+3E94h]. The block is read-only memory, so the
// cave only records the pointer and fallTick() writes from the menu side.
// OFF restores 8/16.
Cheat* g_fallCheat = nullptr;
uintptr_t* g_fallPtr = nullptr;
uintptr_t g_fallWritten = 0; // block that already holds our values
float g_fallValue = 0;

void writeFall(uintptr_t block, float minH, const char* what)
{
    const float v[2] = {minH, minH * 2.0f};
    if (protectedWrite(reinterpret_cast<void*>(block), v, sizeof(v)))
        LOG("Safe Fall Height: %s %.0f/%.0f", what, v[0], v[1]);
    else
        LOG("Safe Fall Height: write to %p failed (%lu)", reinterpret_cast<void*>(block), GetLastError());
}

void fallTick()
{
    if (!g_fallCheat || !g_fallCheat->on || !*g_fallPtr)
        return;
    if (*g_fallPtr == g_fallWritten && g_fallCheat->cur == g_fallValue)
        return;
    g_fallWritten = *g_fallPtr;
    g_fallValue = g_fallCheat->cur;
    writeFall(g_fallWritten, g_fallValue, "set");
}

bool prepareFallHeight(Cheat& c)
{
    Hook& h = newHook();
    c.hooks = {&h};
    g_fallCheat = &c;
    g_fallPtr = dataPtr();
    c.customApply = [](Cheat& self, bool on) {
        bool now = applyAll(self, on);
        if (!on && *g_fallPtr && g_fallWritten) {
            writeFall(*g_fallPtr, 8.0f, "restored");
            g_fallWritten = 0;
        }
        return now;
    };
    return caveHook(h, "Safe Fall Height", find("fall_damage_height", "F3 0F 10 00 0F 2F 40 04"),
                    {0xF3, 0x0F, 0x10, 0x00, 0x0F, 0x2F, 0x40, 0x04}, [](patch::Emitter& e, uintptr_t back) {
                        emitIsPlayer(e, 0xB8, 0x3E94);            // cmp dword [rax+3E94h],10.0f
                        size_t orig = e.jcc(0x75);
                        e.ripRel({0x48, 0x89, 0x05}, g_fallPtr);  // mov [fallPtr],rax
                        e.bind(orig);
                        e.bytes({0xF3, 0x0F, 0x10, 0x00});        // movss xmm0,[rax]
                        e.bytes({0x0F, 0x2F, 0x40, 0x04});        // comiss xmm0,[rax+4] (flags for jb)
                        e.jmpAbs(back);
                    });
}

// Build area sizes: accessor sub_140ead990 (build 27410447) returns entry r8 of a relative array in
// a build config resource: [cfg+1C8h] = int32 offset to the array (from cfg+1C8h), [cfg+1CCh] =
// count, entries = 3 floats (x, y, z). At the site r9 = cfg+1C8h, so the cave records r9 and
// areaTick() scales entries 1..count-1 from the menu side (entry 0 left alone, like the table).
// Resource memory may be read-only: protectedWrite. Originals are kept per table and put back
// when the slider returns to 1.0x.
struct AreaTable {
    uintptr_t hdr = 0;
    uint32_t count = 0;
    float orig[32 * 3] = {};
};
Cheat* g_areaCheat = nullptr;
uintptr_t* g_areaHdr = nullptr;
std::vector<AreaTable> g_areaTables;
float g_areaApplied = 1.0f;

bool areaArray(uintptr_t hdr, float*& arr, uint32_t& count)
{
    int32_t rel = 0;
    if (!safeRead(reinterpret_cast<const void*>(hdr), &rel, 4) || rel == 0 ||
        !safeRead(reinterpret_cast<const void*>(hdr + 4), &count, 4) || count < 2 || count > 32)
        return false;
    arr = reinterpret_cast<float*>(hdr + intptr_t(rel));
    return true;
}

void writeArea(AreaTable& t, float mult)
{
    float* arr = nullptr;
    uint32_t count = 0;
    if (!areaArray(t.hdr, arr, count) || count != t.count)
        return;
    float v[32 * 3];
    for (uint32_t i = 3; i < count * 3; ++i)
        v[i] = t.orig[i] * mult;
    if (protectedWrite(arr + 3, v + 3, (count - 1) * 3 * sizeof(float)))
        LOG("Build Area Size: %.2fx on table %p (%u sizes)", mult, reinterpret_cast<void*>(t.hdr), count);
    else
        LOG("Build Area Size: write to %p failed (%lu)", reinterpret_cast<void*>(arr), GetLastError());
}

void restoreAreas()
{
    for (AreaTable& t : g_areaTables)
        writeArea(t, 1.0f);
    g_areaTables.clear();
    g_areaApplied = 1.0f;
}

void areaTick()
{
    if (!g_areaCheat || !g_areaCheat->on || !g_areaHdr || !*g_areaHdr)
        return;
    uintptr_t hdr = *g_areaHdr;
    float mult = g_areaCheat->cur;
    AreaTable* known = nullptr;
    for (AreaTable& t : g_areaTables)
        if (t.hdr == hdr)
            known = &t;
    if (!known) {
        float* arr = nullptr;
        uint32_t count = 0;
        if (g_areaTables.size() >= 8 || !areaArray(hdr, arr, count))
            return;
        AreaTable t;
        t.hdr = hdr;
        t.count = count;
        if (!safeRead(arr, t.orig, count * 3 * sizeof(float)))
            return;
        for (uint32_t i = 0; i < count * 3; ++i)
            if (!(t.orig[i] > -10000.0f && t.orig[i] < 10000.0f)) { // NaN or not a size: not our table
                LOG("Build Area Size: table %p does not look like sizes, skipped", reinterpret_cast<void*>(hdr));
                return;
            }
        g_areaTables.push_back(t);
        writeArea(g_areaTables.back(), mult);
        g_areaApplied = mult;
        return;
    }
    if (mult != g_areaApplied) {
        for (AreaTable& t : g_areaTables)
            writeArea(t, mult);
        g_areaApplied = mult;
    }
}

bool prepareBuildArea(Cheat& c)
{
    Hook& h = newHook();
    c.hooks = {&h};
    g_areaCheat = &c;
    g_areaHdr = dataPtr();
    c.customApply = [](Cheat& self, bool on) {
        bool now = applyAll(self, on);
        if (!on)
            restoreAreas();
        return now;
    };
    // movsd xmm0,[rdx+rax*4] ; mov eax,[rdx+rax*4+8]  (r9 = cfg+1C8h here)
    return caveHook(h, "Build Area Size", find("build_area", "F2 0F 10 04 82 8B 44 82 08 F2 0F 11 01"),
                    {0xF2, 0x0F, 0x10, 0x04, 0x82}, [](patch::Emitter& e, uintptr_t back) {
                        e.ripRel({0x4C, 0x89, 0x0D}, g_areaHdr); // mov [areaHdr],r9
                        e.bytes({0xF2, 0x0F, 0x10, 0x04, 0x82});  // movsd xmm0,[rdx+rax*4]
                        e.jmpAbs(back);
                    });
}

// --- PROGRESSION (build 27410447) -------------------------------------------------------------
// XP update loop fn 0x1402eafa0: every XP source adds to a pending value; the loop adds pending to
// the XP attribute, zeroes pending and levels up through the game's own code.

// XP gain: add r8,rbx ; add [r8+rcx*4],r15d  (r15d = pending gain). Multiply r15d (16.16 fixed
// point, saturated). rcx/rdx/rbx/r8 are used after the site; flags are not.
uint64_t* g_xpMul = nullptr;

bool prepareXpMultiplier(Cheat& c)
{
    Hook& h = newHook();
    c.hooks = {&h};
    g_xpMul = reinterpret_cast<uint64_t*>(dataPtr());
    *g_xpMul = 65536;
    c.onValue = [](Cheat& self) { *g_xpMul = uint64_t(self.cur * 65536.0f + 0.5f); };
    return caveHook(h, "XP Multiplier", find("xp_gain", "4C 03 C3 45 01 3C 88 48 8B CB E8"),
                    {0x4C, 0x03, 0xC3, 0x45, 0x01, 0x3C, 0x88}, [](patch::Emitter& e, uintptr_t back) {
                        e.bytes({0x45, 0x85, 0xFF});                       // test r15d,r15d
                        size_t toAdd = e.jcc(0x78);                        // js add (losses stay)
                        e.bytes({0x50});                                   // push rax
                        e.bytes({0x44, 0x89, 0xF8});                       // mov eax,r15d
                        e.ripRel({0x48, 0x0F, 0xAF, 0x05}, g_xpMul);       // imul rax,[mul]
                        e.bytes({0x48, 0xC1, 0xE8, 0x10});                 // shr rax,16
                        e.bytes({0x48, 0x3D}).imm32(0x7FFFFFFF);           // cmp rax,7FFFFFFFh
                        size_t toOk = e.jcc(0x76);                         // jbe ok
                        e.bytes({0xB8}).imm32(0x7FFFFFFF);                 // mov eax,7FFFFFFFh
                        e.bind(toOk);
                        e.bytes({0x41, 0x89, 0xC7});                       // mov r15d,eax
                        e.bytes({0x58});                                   // pop rax
                        e.bind(toAdd);
                        e.bytes({0x4C, 0x03, 0xC3});                       // add r8,rbx
                        e.bytes({0x45, 0x01, 0x3C, 0x88});                 // add [r8+rcx*4],r15d
                        e.jmpAbs(back);
                    });
}

// XP value / pending XP slots, captured in the same loop (always on, read-only capture). In a
// local world there is one player; on a self-hosted world with friends it is the last
// player processed.
Hook g_xpHook, g_xpPendHook;
uintptr_t* g_xpPtr = nullptr;
uintptr_t* g_xpPendPtr = nullptr;

void prepareXpCapture()
{
    g_xpPtr = dataPtr();
    g_xpPendPtr = dataPtr();
    // xor r14b,r14b ; mov ebx,[rcx+rdx*4]   (jmp short follows, left alone)
    if (caveHook(g_xpHook, "XP Capture", find("xp_value", "45 32 F6 8B 1C 91 EB 06"),
                 {0x45, 0x32, 0xF6, 0x8B, 0x1C, 0x91}, [](patch::Emitter& e, uintptr_t back) {
                     e.bytes({0x45, 0x32, 0xF6});              // xor r14b,r14b (flags as original)
                     e.bytes({0x50});                          // push rax
                     e.bytes({0x48, 0x8D, 0x04, 0x91});        // lea rax,[rcx+rdx*4]
                     e.ripRel({0x48, 0x89, 0x05}, g_xpPtr);    // mov [xpPtr],rax
                     e.bytes({0x58});                          // pop rax
                     e.bytes({0x8B, 0x1C, 0x91});              // mov ebx,[rcx+rdx*4]
                     e.jmpAbs(back);
                 }))
        apply(g_xpHook, true);
    // xor sil,sil ; mov r15d,[rcx+rdx*4]
    if (caveHook(g_xpPendHook, "XP Pending Capture", find("xp_pending", "40 32 F6 44 8B 3C 91 EB 03"),
                 {0x40, 0x32, 0xF6, 0x44, 0x8B, 0x3C, 0x91}, [](patch::Emitter& e, uintptr_t back) {
                     e.bytes({0x40, 0x32, 0xF6});              // xor sil,sil
                     e.bytes({0x50});                          // push rax
                     e.bytes({0x48, 0x8D, 0x04, 0x91});        // lea rax,[rcx+rdx*4]
                     e.ripRel({0x48, 0x89, 0x05}, g_xpPendPtr); // mov [pendPtr],rax
                     e.bytes({0x58});                          // pop rax
                     e.bytes({0x44, 0x8B, 0x3C, 0x91});        // mov r15d,[rcx+rdx*4]
                     e.jmpAbs(back);
                 }))
        apply(g_xpPendHook, true);
}

// Grant XP: adds to the pending value, so level ups run through the game. Acts as a button: the
// toggle snaps back off.
bool grantXp(uint32_t amount)
{
    if (!g_xpPendPtr || !*g_xpPendPtr)
        return false;
    auto* p = reinterpret_cast<uint32_t*>(*g_xpPendPtr);
    uint32_t v = 0;
    if (!safeRead(p, &v, 4))
        return false;
    uint64_t n = uint64_t(v) + amount;
    v = n > 0x7FFFFFFF ? 0x7FFFFFFF : uint32_t(n);
    bool ok = safeWrite(p, &v, 4);
    LOG("Grant XP: +%u -> pending %u (%s)", amount, v, ok ? "ok" : "failed");
    return ok;
}

// Skill points total, fn 0x1402c2540: knowledge points + skillPointsPerLevel*(level-1);
// available = total - spent. add ecx,edx ; xor eax,eax ; mov [rbx+8],ecx -> add our bonus.
uint32_t* g_spBonus = nullptr;

bool prepareSkillPoints(Cheat& c)
{
    Hook& h = newHook();
    c.hooks = {&h};
    g_spBonus = static_cast<uint32_t*>(take(4, 4));
    *g_spBonus = 0;
    c.onValue = [](Cheat& self) { *g_spBonus = uint32_t(self.cur + 0.5f); };
    return caveHook(h, "Bonus Skill Points", find("skill_total", "03 CA 33 C0 89 4B 08 89 43 04 88 03"),
                    {0x03, 0xCA, 0x33, 0xC0, 0x89, 0x4B, 0x08}, [](patch::Emitter& e, uintptr_t back) {
                        e.bytes({0x03, 0xCA});                    // add ecx,edx
                        e.ripRel({0x03, 0x0D}, g_spBonus);        // add ecx,[bonus]
                        e.bytes({0x33, 0xC0});                    // xor eax,eax (eax must be 0)
                        e.bytes({0x89, 0x4B, 0x08});              // mov [rbx+8],ecx
                        e.jmpAbs(back);
                    });
}

// Dragged stack amount: per-frame read mov eax,[rdi+184h] of the inventory drag UI object;
// [rdi+138h] = 1 while grabbing. Write our amount first. Client UI only (local player).
uint32_t* g_dragAmount = nullptr;

bool prepareDragAmount(Cheat& c)
{
    Hook& h = newHook();
    c.hooks = {&h};
    g_dragAmount = static_cast<uint32_t*>(take(4, 4));
    *g_dragAmount = uint32_t(c.info.def);
    c.onValue = [](Cheat& self) { *g_dragAmount = uint32_t(self.cur + 0.5f); };
    return caveHook(h, "Dragged Item Amount", find("drag_amount", "8B 87 84 01 00 00 0F 57 C9 F3 48 0F 2A C8"),
                    {0x8B, 0x87, 0x84, 0x01, 0x00, 0x00}, [](patch::Emitter& e, uintptr_t back) {
                        e.bytes({0x80, 0xBF, 0x38, 0x01, 0x00, 0x00, 0x01}); // cmp byte [rdi+138h],1
                        size_t toOrig = e.jcc(0x75);                          // jne orig
                        e.bytes({0x50});                                      // push rax
                        e.ripRel({0x8B, 0x05}, g_dragAmount);                 // mov eax,[amount]
                        e.bytes({0x89, 0x87, 0x84, 0x01, 0x00, 0x00});        // mov [rdi+184h],eax
                        e.bytes({0x58});                                      // pop rax
                        e.bind(toOrig);
                        e.bytes({0x8B, 0x87, 0x84, 0x01, 0x00, 0x00});        // mov eax,[rdi+184h]
                        e.jmpAbs(back);
                    });
}

// --- STATS ------------------------------------------------------------------------------------
// Attributes are ECS components; the damage code gets the attacker's components and compares
// nothing player-specific. Player capture: the NetworkPlayerAttributes builder (fragment
// 0x14027cc24, ECS query over players only) holds the current player's component pointers in
// frame slots; store them (last processed player wins). Each stat cave compares its component
// pointer with the captured one. Aangewezen: damage code and builder point at the same live
// components (not provable statically).
struct PlayerComps {
    uintptr_t crit, critDmg, melee, ranged, magic, comfort;
};
Hook g_statCapture;
PlayerComps* g_pc = nullptr;

void prepareStatCapture()
{
    g_pc = static_cast<PlayerComps*>(take(sizeof(PlayerComps), 8));
    *g_pc = {};
    // lea rcx,[rbp+260h] (first arg of the critChance read); rcx free, flags dead.
    if (caveHook(g_statCapture, "Player Stat Capture",
                 find("stat_capture", "44 8B 0D ?? ?? ?? ?? 48 8D 8D 60 02 00 00 4C 8B 85 F0 00 00 00 48 8B 55 A0 E8", 7),
                 {0x48, 0x8D, 0x8D, 0x60, 0x02, 0x00, 0x00}, [](patch::Emitter& e, uintptr_t back) {
                     e.bytes({0x48, 0x8B, 0x4D, 0xA0}).ripRel({0x48, 0x89, 0x0D}, &g_pc->crit);    // [rbp-60h] CritChance
                     e.bytes({0x48, 0x8B, 0x4D, 0xA8}).ripRel({0x48, 0x89, 0x0D}, &g_pc->critDmg); // [rbp-58h] CritDamageMod
                     e.bytes({0x48, 0x8B, 0x4D, 0x58}).ripRel({0x48, 0x89, 0x0D}, &g_pc->melee);   // [rbp+58h] MeleeDamageMod
                     e.bytes({0x48, 0x8B, 0x4D, 0x78}).ripRel({0x48, 0x89, 0x0D}, &g_pc->ranged);  // [rbp+78h] RangedDamageMod
                     e.bytes({0x48, 0x8B, 0x4D, 0x38}).ripRel({0x48, 0x89, 0x0D}, &g_pc->magic);   // [rbp+38h] MagicDamageMod
                     e.bytes({0x48, 0x8B, 0x4D, 0x90}).ripRel({0x48, 0x89, 0x0D}, &g_pc->comfort); // [rbp-70h] Comfort
                     e.bytes({0x48, 0x8D, 0x8D, 0x60, 0x02, 0x00, 0x00});                          // lea rcx,[rbp+260h]
                     e.jmpAbs(back);
                 }))
        apply(g_statCapture, true);
}

// Critical chance: right after the crit-total call (xmm0 = total chance 0..1, the roll compares a
// random 0..1 against it). [rbp+158h] = attacker CritChance component. rax free, flags dead.
float* g_critChance = nullptr;

bool prepareCritChance(Cheat& c)
{
    Hook& h = newHook();
    c.hooks = {&h};
    g_critChance = dataF(c.info.def / 100.0f);
    c.onValue = [](Cheat& self) { *g_critChance = self.cur / 100.0f; };
    return caveHook(h, "Critical Chance", find("crit_chance", "E8 ?? ?? ?? ?? 48 8B 85 B0 01 00 00 44 0F 28 D8 F3 0F 11 44 24 54", 5),
                    {0x48, 0x8B, 0x85, 0xB0, 0x01, 0x00, 0x00}, [](patch::Emitter& e, uintptr_t back) {
                        e.bytes({0x48, 0x8B, 0x85, 0x58, 0x01, 0x00, 0x00}); // mov rax,[rbp+158h]
                        e.ripRel({0x48, 0x3B, 0x05}, &g_pc->crit);           // cmp rax,[pCrit]
                        size_t toOrig = e.jcc(0x75);                         // jne orig
                        e.ripRel({0xF3, 0x0F, 0x10, 0x05}, g_critChance);    // movss xmm0,[chance]
                        e.bind(toOrig);
                        e.bytes({0x48, 0x8B, 0x85, 0xB0, 0x01, 0x00, 0x00}); // mov rax,[rbp+1B0h]
                        e.jmpAbs(back);
                    });
}

// Critical damage: xmm13 = crit damage multiplier (damage += (m-1)*base on a crit), merge point
// before cmp byte [rbp+718h],0 ; jne. [rbp+1B0h] = attacker CritDamageMod. The cmp runs last.
float* g_critDamage = nullptr;

bool prepareCritDamage(Cheat& c)
{
    Hook& h = newHook();
    c.hooks = {&h};
    g_critDamage = dataF(1.0f);
    c.onValue = [](Cheat& self) { *g_critDamage = self.cur; };
    return caveHook(h, "Critical Damage", find("crit_damage", "44 0F 28 EE 80 BD 18 07 00 00 00 75 18", 4),
                    {0x80, 0xBD, 0x18, 0x07, 0x00, 0x00, 0x00}, [](patch::Emitter& e, uintptr_t back) {
                        e.bytes({0x48, 0x8B, 0x85, 0xB0, 0x01, 0x00, 0x00});   // mov rax,[rbp+1B0h]
                        e.ripRel({0x48, 0x3B, 0x05}, &g_pc->critDmg);          // cmp rax,[pCritDmg]
                        size_t toOrig = e.jcc(0x75);                           // jne orig
                        e.ripRel({0xF3, 0x44, 0x0F, 0x59, 0x2D}, g_critDamage); // mulss xmm13,[factor]
                        e.bind(toOrig);
                        e.bytes({0x80, 0xBD, 0x18, 0x07, 0x00, 0x00, 0x00});   // cmp byte [rbp+718h],0
                        e.jmpAbs(back);
                    });
}

// Damage by type: each type function reads its root mod with movss xmm7,[rcx+rdx*4]; rbx = the
// attacker's type-mod component. Multiply xmm7 for the player. Flags dead.
bool prepareTypeDamage(Cheat& c, const char* name, const char* aobName, const char* pattern, uintptr_t* pComp)
{
    Hook& h = newHook();
    c.hooks = {&h};
    c.value = dataF(1.0f); // slider value lives in our page
    static float* factor[3];
    static uintptr_t* comp[3];
    static int n = 0;
    if (n >= 3)
        return false;
    int k = n++;
    factor[k] = c.value;
    comp[k] = pComp;
    auto body = [k](patch::Emitter& e, uintptr_t back) {
        e.bytes({0xF3, 0x0F, 0x10, 0x3C, 0x91});           // movss xmm7,[rcx+rdx*4]
        e.ripRel({0x48, 0x3B, 0x1D}, comp[k]);             // cmp rbx,[pType]
        size_t toDone = e.jcc(0x75);                       // jne done
        e.ripRel({0xF3, 0x0F, 0x59, 0x3D}, factor[k]);     // mulss xmm7,[factor]
        e.bind(toDone);
        e.jmpAbs(back);
    };
    return caveHook(h, name, find(aobName, pattern, 0x2F), {0xF3, 0x0F, 0x10, 0x3C, 0x91}, body);
}

// Comfort: comfort query fn 0x140255d80 writes the summed comfort level:
// add rcx,rbx ; mov [rcx+rdx*4],r14d. rbx = Comfort component; eax free; flags dead.
// Applies at the next comfort refresh; network field is a byte (keep <= 255).
uint32_t* g_comfort = nullptr;

bool prepareComfort(Cheat& c)
{
    Hook& h = newHook();
    c.hooks = {&h};
    g_comfort = static_cast<uint32_t*>(take(4, 4));
    *g_comfort = uint32_t(c.info.def);
    c.onValue = [](Cheat& self) { *g_comfort = uint32_t(self.cur + 0.5f); };
    return caveHook(h, "Max Comfort", find("comfort", "48 03 CB 44 89 34 91 48 8D 8D 60 01 00 00 8B 13"),
                    {0x48, 0x03, 0xCB, 0x44, 0x89, 0x34, 0x91}, [](patch::Emitter& e, uintptr_t back) {
                        e.bytes({0x48, 0x03, 0xCB});                   // add rcx,rbx
                        e.ripRel({0x48, 0x3B, 0x1D}, &g_pc->comfort);  // cmp rbx,[pComfort]
                        size_t toOrig = e.jcc(0x75);                   // jne orig
                        e.ripRel({0x8B, 0x05}, g_comfort);             // mov eax,[comfort]
                        e.bytes({0x89, 0x04, 0x91});                   // mov [rcx+rdx*4],eax
                        e.jmpAbs(back);
                        e.bind(toOrig);
                        e.bytes({0x44, 0x89, 0x34, 0x91});             // mov [rcx+rdx*4],r14d
                        e.jmpAbs(back);
                    });
}

// --- ENEMIES / GAME SPEED -----------------------------------------------------------------------
// Dumb Enemies: every enemy state change runs through sub_140370e10. With bl = 6 (Combat) it tests
// the enemy's Combat feature: test dword [r9+4BCh],1000h. Replace the test's first 2 bytes with
// jmp short 0x140370EC2 (xor al,al ; epilogue) = the change to Combat is refused. Not target
// aware: enemies also leave tamed animals/NPCs alone; enemies already in Combat stay until they
// leave it. Second hook: awareness gain sub_14036d590 gets xmm1 = 0 (no "?"/"!" build-up).
bool prepareDumbEnemies(Cheat& c)
{
    Hook& a = newHook();
    Hook& b = newHook();
    c.hooks = {&a, &b};
    bool ok = inPlace(a, "Dumb Enemies (combat gate)",
                      find("dumb_enemies", "80 FB 06 75 3B 41 F7 81 BC 04 00 00 00 10 00 00", 5),
                      {0x41, 0xF7, 0x81, 0xBC, 0x04, 0x00, 0x00, 0x00, 0x10, 0x00, 0x00},
                      {0xEB, 0x94, 0x81, 0xBC, 0x04, 0x00, 0x00, 0x00, 0x10, 0x00, 0x00});
    return caveHook(b, "Dumb Enemies (awareness)",
                    find("enemy_awareness", "48 8B 51 48 4C 8B C9 F7 82 BC 04 00 00 00 00 00 02"),
                    {0x48, 0x8B, 0x51, 0x48, 0x4C, 0x8B, 0xC9}, [](patch::Emitter& e, uintptr_t back) {
                        e.bytes({0x0F, 0x57, 0xC9});                    // xorps xmm1,xmm1 (gain = 0)
                        e.bytes({0x48, 0x8B, 0x51, 0x48});              // mov rdx,[rcx+48h]
                        e.bytes({0x4C, 0x8B, 0xC9});                    // mov r9,rcx
                        e.jmpAbs(back);
                    }) && ok;
}

// Game Speed: the simulation runs fixed 60 Hz steps; two schedulers (host sub_1409dc780, client
// sub_1409dc1a0) get "now" in ns and decide how many steps to run. Feed both a virtual clock:
// offset += (now - last) * (speed - 1); now += offset. Each site has its own last/offset.
// Once installed the caves stay in (removing them would make "now" jump); off = speed 1.0.
// rax/r10/r11 are free right after the prologue; flags are not used after the site.
uint64_t* g_speedMul = nullptr; // 16.16 fixed point, 65536 = 1.0x
struct SpeedState {
    int64_t last;
    int64_t offset;
};

template <uint8_t MovLastNow2, uint8_t MovRaxNow1, uint8_t MovRaxNow2, uint8_t AddNow1, uint8_t AddNow2>
void emitVirtualClock(patch::Emitter& e, SpeedState* s, uint8_t movLastPrefix)
{
    e.ripRel({0x4C, 0x8B, 0x15}, &s->last);                      // mov r10,[last]
    e.ripRel({movLastPrefix, 0x89, MovLastNow2}, &s->last);     // mov [last],now
    e.bytes({0x4D, 0x85, 0xD2});                                 // test r10,r10
    size_t toApply = e.jcc(0x74);                                // jz apply (first call)
    e.bytes({MovRaxNow1, 0x8B, MovRaxNow2});                     // mov rax,now
    e.bytes({0x49, 0x2B, 0xC2});                                 // sub rax,r10
    e.ripRel({0x4C, 0x8B, 0x1D}, g_speedMul);                    // mov r11,[mul]
    e.bytes({0x49, 0x81, 0xEB}).imm32(65536);                    // sub r11,10000h
    e.bytes({0x49, 0x0F, 0xAF, 0xC3});                           // imul rax,r11
    e.bytes({0x48, 0xC1, 0xF8, 0x10});                           // sar rax,16
    e.ripRel({0x48, 0x01, 0x05}, &s->offset);                    // add [offset],rax
    e.bind(toApply);
    e.ripRel({AddNow1, 0x03, AddNow2}, &s->offset);              // add now,[offset]
}

bool prepareGameSpeed(Cheat& c)
{
    Hook& a = newHook();
    Hook& b = newHook();
    c.hooks = {&a, &b};
    g_speedMul = reinterpret_cast<uint64_t*>(dataPtr());
    *g_speedMul = 65536;
    static SpeedState* host;
    static SpeedState* client;
    host = static_cast<SpeedState*>(take(sizeof(SpeedState), 8));
    client = static_cast<SpeedState*>(take(sizeof(SpeedState), 8));
    *host = {};
    *client = {};
    c.onValue = [](Cheat& self) { *g_speedMul = uint64_t(self.cur * 65536.0f + 0.5f); };
    c.customApply = [](Cheat& self, bool on) {
        *g_speedMul = on ? uint64_t(self.cur * 65536.0f + 0.5f) : 65536;
        if (on)
            return applyAll(self, true); // stays installed afterwards
        return false;
    };
    // host: now = rdx. Original: mov rbx,rdx ; mov byte [rcx+1],0
    bool ok = caveHook(a, "Game Speed (host)", find("speed_host", "48 8B DA C6 41 01 00 48 8B F1 E8"),
                       {0x48, 0x8B, 0xDA, 0xC6, 0x41, 0x01, 0x00}, [](patch::Emitter& e, uintptr_t back) {
                           emitVirtualClock<0x15, 0x48, 0xC2, 0x48, 0x15>(e, host, 0x48); // rdx
                           e.bytes({0x48, 0x8B, 0xDA});                // mov rbx,rdx
                           e.bytes({0xC6, 0x41, 0x01, 0x00});          // mov byte [rcx+1],0
                           e.jmpAbs(back);
                       });
    // client: now = r8. Original: mov rbx,r8 ; mov r14,rdx
    return caveHook(b, "Game Speed (client)", find("speed_client", "C6 42 01 00 48 8B CA 49 8B D8 4C 8B F2 E8", 7),
                    {0x49, 0x8B, 0xD8, 0x4C, 0x8B, 0xF2}, [](patch::Emitter& e, uintptr_t back) {
                        emitVirtualClock<0x05, 0x49, 0xC0, 0x4C, 0x05>(e, client, 0x4C); // r8
                        e.bytes({0x49, 0x8B, 0xD8});                   // mov rbx,r8
                        e.bytes({0x4C, 0x8B, 0xF2});                   // mov r14,rdx
                        e.jmpAbs(back);
                    }) && ok;
}

// --- GIVE ITEM ---------------------------------------------------------------------------------
// The game's own admin "inventory create" handler (fn 0x140402050, build 27410447) runs inside the
// server player-input system fn 0x140409C70 (in-process server of a local or hosted world). The
// game calls it as (sys = r13, itemDef, entityId, action, query = rbp-60h); it opens an inventory
// transaction, creates the items (tops up stacks, then empty slots; the game picks the container)
// and commits. We call it ourselves from a cave at the system's per-player loop head, on the same
// thread, when the menu has a request. The handler reads the item def only as the count
// (word [def+14h], with action+0Eh createFullStack set), so a copy of the def with our count
// gives an exact amount. With more than one player seen, Give refuses (who is "you" is unknown).
struct GiveState {
    volatile LONG pending;
    uint32_t itemId;
    uint32_t count;
    volatile LONG done;
    volatile LONG failed;
    volatile LONG lastError; // 0 ok, 1 unknown item, 2 gear, 3 several players, 4 fault
    volatile ULONGLONG lastSeen;
};
using FnCurEntity = uint32_t* (*)(void* sys, uint32_t* out);
using FnItemLookup = void* (*)(uint32_t itemId, void* db);
using FnAdminCreate = void (*)(void* sys, void* def, uint32_t entity, void* action, void* query);
Hook g_giveHook;
GiveState* g_give = nullptr;
void** g_giveTickPtr = nullptr;
FnCurEntity g_fnCur = nullptr;
FnItemLookup g_fnLookup = nullptr;
FnAdminCreate g_fnAdmin = nullptr;
uint32_t g_seenId[8] = {};
ULONGLONG g_seenAt[8] = {};

int recentPlayers(ULONGLONG now)
{
    int n = 0;
    for (int i = 0; i < 8; ++i)
        n += g_seenId[i] && now - g_seenAt[i] < 3000;
    return n;
}

void notePlayer(uint32_t id, ULONGLONG now)
{
    int slot = -1, oldest = 0;
    for (int i = 0; i < 8; ++i) {
        if (g_seenId[i] == id) {
            slot = i;
            break;
        }
        if (g_seenAt[i] < g_seenAt[oldest])
            oldest = i;
    }
    if (slot < 0)
        slot = oldest;
    g_seenId[slot] = id;
    g_seenAt[slot] = now;
}

void giveCall(void* sys, uint8_t* rbp, uint32_t ent)
{
    void* db = *reinterpret_cast<void**>(rbp + 0x78);
    void* def = g_fnLookup(g_give->itemId, db);
    if (!def) {
        g_give->lastError = 1;
        return;
    }
    // Single items (gear: def+5DCh bit 1) go through the same handler; the menu limits their
    // count to the item's max stack (1). Level and rarity fields of the action stay 0, so the
    // game uses its own defaults for them.
    alignas(16) uint8_t fake[0x20] = {};
    memcpy(fake, def, 0x18);
    *reinterpret_cast<uint16_t*>(fake + 0x14) = uint16_t(g_give->count > 65535 ? 65535 : g_give->count);
    alignas(16) uint8_t act[0x20] = {};
    *reinterpret_cast<uint32_t*>(act) = g_give->itemId;
    act[0x0E] = 1; // createFullStack: count = word [def+14h]
    g_fnAdmin(sys, fake, ent, act, rbp - 0x60);
    g_give->lastError = 0;
    InterlockedIncrement(&g_give->done);
}

void giveTick(void* sys, uint8_t* rbp)
{
    __try {
        uint32_t ent = 0;
        g_fnCur(sys, &ent);
        ULONGLONG now = GetTickCount64();
        g_give->lastSeen = now;
        if (ent)
            notePlayer(ent, now);
        if (!g_give->pending)
            return;
        if (recentPlayers(now) > 1)
            g_give->lastError = 3;
        else
            giveCall(sys, rbp, ent);
    } __except (EXCEPTION_EXECUTE_HANDLER) {
        g_give->lastError = 4;
    }
    if (g_give->lastError)
        InterlockedIncrement(&g_give->failed);
    InterlockedExchange(&g_give->pending, 0);
}

void prepareGive()
{
    g_give = static_cast<GiveState*>(take(sizeof(GiveState), 16));
    memset(const_cast<GiveState*>(g_give), 0, sizeof(GiveState));
    g_giveTickPtr = static_cast<void**>(take(8, 8));
    *g_giveTickPtr = reinterpret_cast<void*>(&giveTick);
    uintptr_t site = find("give_loop", "4C 8B 65 B0 48 8D 95 80 02 00 00 48 8B 5D 50 49 8B CD");
    g_fnAdmin = reinterpret_cast<FnAdminCreate>(
        find("admin_create_fn", "48 89 5C 24 10 55 56 57 41 54 41 55 41 56 41 57 48 8D AC 24 F0 8D FF FF B8 10 73 00 00"));
    g_fnLookup = reinterpret_cast<FnItemLookup>(
        find("item_lookup", "89 4C 24 08 48 83 EC 28 85 C9 74 1B 48 8D 4A 38 48 8D 54 24 30 E8"));
    if (!site || !g_fnAdmin || !g_fnLookup)
        return;
    // current-entity function: the call right after the site (E8 rel32 at site+16h)
    const uint8_t* c = reinterpret_cast<const uint8_t*>(site + 0x16);
    if (c[0] != 0xE8) {
        LOG("Give: unexpected bytes after the site, Give disabled");
        return;
    }
    int32_t rel;
    memcpy(&rel, c + 1, 4);
    g_fnCur = reinterpret_cast<FnCurEntity>(site + 0x1B + intptr_t(rel));
    // mov r12,[rbp-50h] ; lea rdx,[rbp+280h]. rsp is 16-aligned here; volatile regs and flags are
    // dead (the next code reloads rdx/rbx/rcx and calls).
    if (caveHook(g_giveHook, "Give Item", site, {0x4C, 0x8B, 0x65, 0xB0, 0x48, 0x8D, 0x95, 0x80, 0x02, 0x00, 0x00},
                 [](patch::Emitter& e, uintptr_t back) {
                     e.bytes({0x4C, 0x8B, 0x65, 0xB0});                   // mov r12,[rbp-50h]
                     e.bytes({0x48, 0x83, 0xEC, 0x20});                   // sub rsp,20h (shadow space)
                     e.bytes({0x49, 0x8B, 0xCD});                         // mov rcx,r13 (system)
                     e.bytes({0x48, 0x8B, 0xD5});                         // mov rdx,rbp
                     e.ripRel({0xFF, 0x15}, g_giveTickPtr);               // call [giveTick]
                     e.bytes({0x48, 0x83, 0xC4, 0x20});                   // add rsp,20h
                     e.bytes({0x48, 0x8D, 0x95, 0x80, 0x02, 0x00, 0x00}); // lea rdx,[rbp+280h]
                     e.jmpAbs(back);
                 }))
        apply(g_giveHook, true);
}

// --- TELEPORT: waypoint + location slots ------------------------------------------------------
// Client input builder fn 0x1403B4200 copies the local player's map waypoint (24 bytes, three
// int64 32.32, y = up) from [rdi] into its input block; only local-player events reach the site.
// Site: movzx eax,byte [r12] (enable) ; mov [r14+250h],al. rax is free.
Hook g_wpHook;
int64_t* g_wpPos = nullptr;
uint8_t* g_wpOn = nullptr;
uint32_t* g_wpCount = nullptr;

void prepareWaypoint()
{
    g_wpPos = static_cast<int64_t*>(take(24, 8));
    g_wpOn = dataB();
    g_wpCount = static_cast<uint32_t*>(take(4, 4));
    *g_wpCount = 0;
    if (caveHook(g_wpHook, "Waypoint Capture", find("waypoint", "41 0F B6 04 24 41 88 86 50 02 00 00"),
                 {0x41, 0x0F, 0xB6, 0x04, 0x24, 0x41, 0x88, 0x86, 0x50, 0x02, 0x00, 0x00},
                 [](patch::Emitter& e, uintptr_t back) {
                     e.bytes({0x48, 0x8B, 0x07}).ripRel({0x48, 0x89, 0x05}, g_wpPos);            // x
                     e.bytes({0x48, 0x8B, 0x47, 0x08}).ripRel({0x48, 0x89, 0x05}, g_wpPos + 1);  // y
                     e.bytes({0x48, 0x8B, 0x47, 0x10}).ripRel({0x48, 0x89, 0x05}, g_wpPos + 2);  // z
                     e.bytes({0x41, 0x0F, 0xB6, 0x04, 0x24}).ripRel({0x88, 0x05}, g_wpOn);       // enable
                     e.ripRel({0xF0, 0xFF, 0x05}, g_wpCount);                                     // lock inc [count]
                     e.bytes({0x41, 0x0F, 0xB6, 0x04, 0x24});                                     // movzx eax,byte [r12]
                     e.bytes({0x41, 0x88, 0x86, 0x50, 0x02, 0x00, 0x00});                         // mov [r14+250h],al
                     e.jmpAbs(back);
                 }))
        apply(g_wpHook, true);
}

constexpr int kSlots = 4;
int64_t g_slots[kSlots][3] = {};
bool g_slotSet[kSlots] = {};
bool g_slotsLoaded = false;

std::wstring slotsFile()
{
    wchar_t buf[MAX_PATH] = {};
    DWORD n = GetEnvironmentVariableW(L"LOCALAPPDATA", buf, MAX_PATH);
    return n ? std::wstring(buf) + L"\\EnshroudedMenu\\locations.txt" : std::wstring();
}

void loadSlots()
{
    g_slotsLoaded = true;
    std::wstring f = slotsFile();
    FILE* fp = f.empty() ? nullptr : _wfopen(f.c_str(), L"r");
    if (!fp)
        return;
    int i;
    long long x, y, z;
    while (fscanf(fp, "%d %lld %lld %lld", &i, &x, &y, &z) == 4)
        if (i >= 0 && i < kSlots) {
            g_slots[i][0] = x, g_slots[i][1] = y, g_slots[i][2] = z;
            g_slotSet[i] = true;
        }
    fclose(fp);
}

void saveSlots()
{
    std::wstring f = slotsFile();
    FILE* fp = f.empty() ? nullptr : _wfopen(f.c_str(), L"w");
    if (!fp)
        return;
    for (int i = 0; i < kSlots; ++i)
        if (g_slotSet[i])
            fprintf(fp, "%d %lld %lld %lld\n", i, (long long)g_slots[i][0], (long long)g_slots[i][1],
                    (long long)g_slots[i][2]);
    fclose(fp);
}

// Position capture: mov rax,[rdx+8] ; sub rax,[rcx+8] in a distance function. rdx is captured
// only when it looks like the player movement component (run speed 5.0 at +2958h). The position
// is three int64 32.32 fixed-point values at +0/+8/+10h; the high dwords are the integer part.
Hook g_coordHook;
uintptr_t* g_coordPtr = nullptr;
int64_t g_savedPos[3] = {};
bool g_hasSaved = false;

void prepareCoordinates()
{
    g_coordPtr = dataPtr();
    bool ok = caveHook(g_coordHook, "Position Capture",
                       find("coordinates", "48 8B 42 08 48 2B 41 08 F3 48 0F 2A F0 48 8B 42 10 48 2B 41 10 F3 0F"),
                       {0x48, 0x8B, 0x42, 0x08, 0x48, 0x2B, 0x41, 0x08}, [](patch::Emitter& e, uintptr_t back) {
                           e.bytes({0x81, 0xBA, 0x58, 0x29, 0x00, 0x00}).f32(5.0f); // cmp dword [rdx+2958h],5.0f
                           size_t orig = e.jcc(0x75);
                           e.ripRel({0x48, 0x89, 0x15}, g_coordPtr);              // mov [coordPtr],rdx
                           e.bind(orig);
                           e.bytes({0x48, 0x8B, 0x42, 0x08});                     // mov rax,[rdx+8]
                           e.bytes({0x48, 0x2B, 0x41, 0x08});                     // sub rax,[rcx+8]
                           e.jmpAbs(back);
                       });
    if (ok)
        apply(g_coordHook, true); // harmless read-only capture, always on
}

// --- registry ---------------------------------------------------------------------------------

Info toggle(const char* tab, const char* section, const char* label)
{
    Info i;
    i.tab = tab;
    i.section = section;
    i.label = label;
    return i;
}

Info slider(const char* tab, const char* section, const char* label, float min, float max, float def, float step,
            const char* fmt)
{
    Info i = toggle(tab, section, label);
    i.kind = Kind::Slider;
    i.min = min;
    i.max = max;
    i.def = def;
    i.step = step;
    i.fmt = fmt;
    return i;
}

Info toggleSlider(const char* tab, const char* section, const char* label, float min, float max, float def,
                  float step, const char* fmt)
{
    Info i = slider(tab, section, label, min, max, def, step, fmt);
    i.kind = Kind::ToggleSlider;
    return i;
}

Info soon(const char* tab, const char* section, const char* label)
{
    Info i = toggle(tab, section, label);
    i.soon = true;
    return i;
}

void add(Info info, bool (*prepare)(Cheat&))
{
    Cheat c;
    c.info = info;
    c.prepare = prepare;
    c.cur = info.def;
    g_cheats.push_back(std::move(c));
}

void buildRegistry()
{
    add(toggle("Player", "SURVIVAL", "God Mode"), [](Cheat& c) {
        bool ok = prepareHealth(); // creates g_health
        c.hooks = {g_health};
        c.customApply = [](Cheat&, bool on) { return applyHealthFlag(g_godFlag, on); };
        return ok;
    });
    add(toggle("Player", "SURVIVAL", "One-Hit Kill"), [](Cheat& c) {
        bool ok = prepareHealth();
        c.hooks = {g_health};
        c.customApply = [](Cheat&, bool on) { return applyHealthFlag(g_killFlag, on); };
        return ok;
    });
    add(toggle("Player", "SURVIVAL", "Infinite Stamina"), prepareStamina);
    add(toggle("Player", "SURVIVAL", "Infinite Mana"), prepareMana);
    add(toggle("Player", "SURVIVAL", "No Fall Damage"), prepareFallDamage);
    add(toggleSlider("Player", "SURVIVAL", "Safe Fall Height", 8.0f, 200.0f, 50.0f, 1.0f, "%.0f m"),
        prepareFallHeight);
    add(toggle("Player", "ENVIRONMENT", "Infinite Oxygen"), prepareOxygen);
    add(toggle("Player", "ENVIRONMENT", "Infinite Frost"), prepareFrost);
    add(toggle("Player", "ENVIRONMENT", "Infinite Shroud Timer"), prepareShroud);

    add(toggleSlider("Player", "COMBAT", "Critical Chance", 0.0f, 100.0f, 100.0f, 5.0f, "%.0f %%"), prepareCritChance);
    add(slider("Player", "COMBAT", "Critical Damage", 1.0f, 10.0f, 1.0f, 0.25f, "%.2fx"), prepareCritDamage);
    add(slider("Player", "COMBAT", "Melee Damage", 1.0f, 20.0f, 1.0f, 0.5f, "%.1fx"), [](Cheat& c) {
        return prepareTypeDamage(c, "Melee Damage", "melee_dmg", "BA 58 F3 10 69 E8", &g_pc->melee);
    });
    add(slider("Player", "COMBAT", "Ranged Damage", 1.0f, 20.0f, 1.0f, 0.5f, "%.1fx"), [](Cheat& c) {
        return prepareTypeDamage(c, "Ranged Damage", "ranged_dmg", "BA 2F D4 70 21 E8", &g_pc->ranged);
    });
    add(slider("Player", "COMBAT", "Magic Damage", 1.0f, 20.0f, 1.0f, 0.5f, "%.1fx"), [](Cheat& c) {
        return prepareTypeDamage(c, "Magic Damage", "magic_dmg", "BA E3 02 2B 22 E8", &g_pc->magic);
    });
    add(toggleSlider("Player", "COMFORT", "Max Comfort", 1.0f, 255.0f, 60.0f, 1.0f, "%.0f"), prepareComfort);

    add(slider("Player", "PROGRESSION", "XP Multiplier", 1.0f, 20.0f, 1.0f, 0.5f, "%.1fx"), prepareXpMultiplier);
    add(toggleSlider("Player", "PROGRESSION", "Grant XP", 100.0f, 100000.0f, 1000.0f, 100.0f, "%.0f XP"),
        [](Cheat& c) {
            c.customApply = [](Cheat& self, bool on) {
                if (on)
                    grantXp(uint32_t(self.cur + 0.5f));
                return false; // button: snaps back off
            };
            return true;
        });
    add(slider("Player", "PROGRESSION", "Bonus Skill Points", 0.0f, 300.0f, 0.0f, 5.0f, "%.0f"), prepareSkillPoints);

    add(slider("Move", "SPEED", "Run Speed", 1.0f, 3.0f, 1.0f, 0.1f, "%.1fx"), prepareRunSpeed);
    add(slider("Move", "SPEED", "High Jump", 1.0f, 5.0f, 1.0f, 0.1f, "%.1fx"), prepareHighJump);
    add(slider("Move", "SPEED", "Gravity", 0.0f, 25.0f, 25.0f, 0.5f, "%.1f"), prepareGravity);
    add(slider("Move", "SPEED", "Fall Speed", 0.05f, 1.0f, 1.0f, 0.05f, "%.2fx"), prepareFallSpeed);
    add(toggle("Move", "ABILITIES", "Infinite Jumps (E)"), prepareInfiniteJumps);
    add(toggle("Move", "ABILITIES", "Fly (Build Mode)"), prepareFly);
    add(toggleSlider("Move", "ABILITIES", "Fly (Look Direction)", 1.0f, 20.0f, 7.5f, 0.5f, "%.1f"), prepareFlyLook);
    add(toggle("Move", "ABILITIES", "Walk Under Water"), prepareWalkUnderWater);
    add(toggle("Move", "ABILITIES", "Swim in Air"), prepareSwimInAir);
    add(toggle("Move", "ABILITIES", "Climb Any Slope"), prepareClimb);
    add(toggle("Move", "ABILITIES", "Glider Freedom"), prepareGlider);

    add(toggle("World", "TIME", "Always Day"), [](Cheat& c) {
        bool ok = prepareClock(); // creates g_clock
        c.hooks = {g_clock};
        c.customApply = [](Cheat&, bool on) { return applyClockFlag(g_dayFlag, on); };
        return ok;
    });
    add(toggle("World", "TIME", "Freeze Time"), [](Cheat& c) {
        bool ok = prepareClock();
        c.hooks = {g_clock};
        c.customApply = [](Cheat&, bool on) { return applyClockFlag(g_freezeFlag, on); };
        return ok;
    });
    // Pins the clock's hour (high dword of the 32.32 time, hour*1000) every update. With Always Day
    // also on, this hour wins.
    add(toggleSlider("World", "TIME", "Time of Day", 0.0f, 23.5f, 12.0f, 0.5f, "%.1f h"), [](Cheat& c) {
        bool ok = prepareClock();
        c.hooks = {g_clock};
        c.customApply = [](Cheat& self, bool on) {
            *g_hourVal = uint32_t(self.cur * 1000.0f + 0.5f);
            return applyClockFlag(g_hourFlag, on);
        };
        c.onValue = [](Cheat& self) { *g_hourVal = uint32_t(self.cur * 1000.0f + 0.5f); };
        return ok;
    });
    add(slider("World", "TIME", "Game Speed", 0.25f, 4.0f, 1.0f, 0.25f, "%.2fx"), prepareGameSpeed);
    add(toggle("World", "ENEMIES", "Dumb Enemies"), prepareDumbEnemies);
    add(toggle("World", "WATER", "Transparent Water"), prepareTransparentWater);
    add(toggle("World", "WATER", "Invisible Water"), prepareInvisibleWater);
    add(toggleSlider("World", "WATER", "Water Glow", 0.0f, 50.0f, 25.0f, 0.5f, "%.1f"), prepareWaterGlow);

    add(toggle("Build", "BUILDING", "Build Outside Altar"),
        [](Cheat& c) { return prepareBuildFlag(c, "Build Outside Altar", "altar_area", "83 0F 02 8B C3 F6 C3 08", 0x02); });
    add(toggle("Build", "BUILDING", "Build in Shroud"), [](Cheat& c) {
        return prepareBuildFlag(c, "Build in Shroud", "fog_area", "83 0F 04 F3 0F 10 44 24", 0x04);
    });
    add(toggle("Build", "BUILDING", "Build in Crypts"),
        [](Cheat& c) { return prepareBuildFlag(c, "Build in Crypts", "crypt_area", "83 0F 10 EB * 0F 2F D5", 0x10); });
    add(toggle("Build", "BUILDING", "Altar From Any Distance"), prepareAltarFar);
    add(slider("Build", "BUILDING", "Build Range", 3.0f, 32.0f, 3.0f, 1.0f, "%.0f"), prepareBuildRange);
    add(slider("Build", "BUILDING", "Build Area Size", 1.0f, 5.0f, 1.0f, 0.25f, "%.2fx"), prepareBuildArea);
    add(toggleSlider("Build", "BUILDING", "Block Material", 0.0f, 255.0f, 167.0f, 1.0f, "id %.0f"), prepareBlockId);
    add(toggle("Build", "CRAFTING", "Free Crafting"), prepareFreeCrafting);
    add(toggle("Build", "CRAFTING", "No Durability Loss"), prepareDurability);
    add(toggleSlider("Build", "CRAFTING", "Max Stack Size", 10.0f, 9990.0f, 999.0f, 10.0f, "%.0f"), prepareStackSize);
    add(toggleSlider("Build", "INVENTORY", "Dragged Item Amount", 1.0f, 9999.0f, 100.0f, 1.0f, "%.0f"),
        prepareDragAmount);

    add(toggle("Camera", "CAMERA", "First Person"), prepareFirstPerson);
    add(toggle("Camera", "CAMERA", "Stable Camera Distance"), prepareStableCamera);
    add(toggleSlider("Camera", "CAMERA", "Camera Distance", 0.0f, 20.0f, 4.0f, 0.5f, "%.1f"), prepareCameraDistance);
    add(toggle("Camera", "CAMERA", "Center Camera"), prepareCenterCamera);

    // E-Menu's own HDR brightness. Off = Windows SDR white level of the game's monitor (what
    // Windows uses for SDR content in HDR); on = this value. No game hook.
    add(toggleSlider("Camera", "DISPLAY", "Menu Brightness (HDR)", 80.0f, 480.0f, 200.0f, 10.0f, "%.0f nits"),
        [](Cheat& c) {
            c.customApply = [](Cheat& self, bool on) {
                overlay::setPaperWhiteOverride(on ? self.cur : 0.0f);
                return on;
            };
            c.onValue = [](Cheat& self) {
                if (self.on)
                    overlay::setPaperWhiteOverride(self.cur);
            };
            return true;
        });
}

Cheat* at(int i)
{
    return i >= 0 && i < int(g_cheats.size()) ? &g_cheats[i] : nullptr;
}

bool applyCheat(Cheat& c, bool on)
{
    return c.customApply ? c.customApply(c, on) : applyAll(c, on);
}

} // namespace

void init()
{
    if (g_initDone)
        return;
    g_initDone = true;

    g_page = patch::allocNear(reinterpret_cast<uintptr_t>(GetModuleHandleW(nullptr)), kPageSize);
    if (!g_page)
        LOG("cheats: no code cave memory, all cheats unavailable");
    else
        g_probes = static_cast<Probe*>(take(3 * sizeof(Probe), 16));

    buildRegistry();
    if (!g_page)
        return;
    prepareStatCapture(); // before the stat cheats: their caves address g_pc
    for (Cheat& c : g_cheats) {
        if (c.prepare)
            c.ready = c.prepare(c);
        if (c.value)
            *c.value = c.cur;
    }
    prepareCoordinates();
    prepareXpCapture();
    prepareWaypoint();
    prepareGive();
    LOG("cheats: %d registered, %d bytes of cave memory used", int(g_cheats.size()), int(g_used));
}

int count()
{
    return int(g_cheats.size());
}

const Info& info(int i)
{
    return g_cheats[i].info;
}

bool available(int i)
{
    Cheat* c = at(i);
    return c && c->ready && !c->info.soon;
}

bool enabled(int i)
{
    Cheat* c = at(i);
    return c && c->on;
}

float value(int i)
{
    Cheat* c = at(i);
    return c ? c->cur : 0.0f;
}

bool setEnabled(int i, bool on)
{
    Cheat* c = at(i);
    if (!c || !available(i))
        return false;
    c->on = applyCheat(*c, on);
    return c->on;
}

void setValue(int i, float v)
{
    Cheat* c = at(i);
    if (!c || !available(i))
        return;
    c->cur = v;
    if (c->value)
        *c->value = v;
    if (c->onValue)
        c->onValue(*c);
    if (c->info.kind == Kind::Slider) {
        bool want = v < c->info.def - 0.001f || v > c->info.def + 0.001f;
        c->on = applyCheat(*c, want);
    }
}

int activeCount()
{
    int n = 0;
    for (const Cheat& c : g_cheats)
        n += c.on;
    return n;
}

bool position(int pos[3])
{
    if (!g_coordPtr || !*g_coordPtr)
        return false;
    int64_t raw[3];
    if (!safeRead(reinterpret_cast<const void*>(*g_coordPtr), raw, sizeof(raw)))
        return false;
    for (int i = 0; i < 3; ++i)
        pos[i] = int(raw[i] >> 32);
    return true;
}

bool hasSavedPosition()
{
    return g_hasSaved;
}

void savePosition()
{
    if (g_coordPtr && *g_coordPtr && safeRead(reinterpret_cast<const void*>(*g_coordPtr), g_savedPos, sizeof(g_savedPos))) {
        g_hasSaved = true;
        LOG("position saved: %d %d %d", int(g_savedPos[0] >> 32), int(g_savedPos[1] >> 32), int(g_savedPos[2] >> 32));
    }
}

bool teleportToSaved()
{
    if (!g_hasSaved || !g_coordPtr || !*g_coordPtr)
        return false;
    bool ok = safeWrite(reinterpret_cast<void*>(*g_coordPtr), g_savedPos, sizeof(g_savedPos));
    LOG("teleport to saved position: %s", ok ? "ok" : "failed");
    return ok;
}

bool giveReady()
{
    return g_give && g_giveHook.on && GetTickCount64() - g_give->lastSeen < 3000 && recentPlayers(GetTickCount64()) <= 1;
}

const char* giveHint()
{
    if (!g_give || !g_giveHook.on)
        return "Give is not available (game code changed).";
    ULONGLONG now = GetTickCount64();
    if (now - g_give->lastSeen >= 3000)
        return "Give works in your own world (single player or when you host).";
    if (recentPlayers(now) > 1)
        return "Give works only when you are alone in the world for now.";
    switch (g_give->lastError) {
    case 1: return "That item is not known to the game.";
    case 4: return "The game refused the item.";
    default: return "";
    }
}

bool giveItem(uint32_t id, uint32_t count)
{
    if (!giveReady() || g_give->pending || !id || !count)
        return false;
    g_give->itemId = id;
    g_give->count = count;
    InterlockedExchange(&g_give->pending, 1); // last: the game thread picks it up next tick
    LOG("Give: %u x item %u requested", count, id);
    return true;
}

bool hasWaypoint()
{
    return g_wpCount && *g_wpCount && g_wpOn && *g_wpOn;
}

// Map waypoint: same x/z, height = max(waypoint y, current y) + 50 m (the map may give no real
// height). Use with No Fall Damage or Safe Fall Height.
bool teleportToWaypoint()
{
    if (!hasWaypoint() || !g_coordPtr || !*g_coordPtr)
        return false;
    int64_t cur[3], wp[3];
    if (!safeRead(reinterpret_cast<const void*>(*g_coordPtr), cur, sizeof(cur)) || !safeRead(g_wpPos, wp, sizeof(wp)))
        return false;
    int64_t target[3] = {wp[0], (wp[1] > cur[1] ? wp[1] : cur[1]) + (int64_t(50) << 32), wp[2]};
    bool ok = safeWrite(reinterpret_cast<void*>(*g_coordPtr), target, sizeof(target));
    LOG("teleport to waypoint %d %d %d: %s", int(target[0] >> 32), int(target[1] >> 32), int(target[2] >> 32),
        ok ? "ok" : "failed");
    return ok;
}

int locationSlots()
{
    return kSlots;
}

bool hasLocation(int i)
{
    if (!g_slotsLoaded)
        loadSlots();
    return i >= 0 && i < kSlots && g_slotSet[i];
}

void saveLocation(int i)
{
    if (i < 0 || i >= kSlots || !g_coordPtr || !*g_coordPtr)
        return;
    if (!g_slotsLoaded)
        loadSlots();
    if (safeRead(reinterpret_cast<const void*>(*g_coordPtr), g_slots[i], sizeof(g_slots[i]))) {
        g_slotSet[i] = true;
        saveSlots();
        LOG("location %d saved: %d %d %d", i + 1, int(g_slots[i][0] >> 32), int(g_slots[i][1] >> 32),
            int(g_slots[i][2] >> 32));
    }
}

bool teleportToLocation(int i)
{
    if (!hasLocation(i) || !g_coordPtr || !*g_coordPtr)
        return false;
    bool ok = safeWrite(reinterpret_cast<void*>(*g_coordPtr), g_slots[i], sizeof(g_slots[i]));
    LOG("teleport to location %d: %s", i + 1, ok ? "ok" : "failed");
    return ok;
}

void nudgeUp(int units)
{
    if (!g_coordPtr || !*g_coordPtr)
        return;
    auto* y = reinterpret_cast<int64_t*>(*g_coordPtr + 8);
    int64_t v;
    if (safeRead(y, &v, sizeof(v))) {
        v += int64_t(units) << 32;
        safeWrite(y, &v, sizeof(v));
    }
}

void tick()
{
    fallTick();
    areaTick();
}

void debugTick()
{
    static ULONGLONG last = 0;
    static uint32_t prevHits[3] = {};
    ULONGLONG now = GetTickCount64();
    if (!g_probes || now - last < 10000)
        return;
    last = now;

    const char* names[3] = {"Health", "Stamina", "Mana"};
    for (int i = 0; i < 3; ++i) {
        uint32_t hits = g_probes[i].hits;
        if (hits == prevHits[i])
            continue; // hook off or idle
        auto ptr = reinterpret_cast<const int32_t*>(uintptr_t(g_probes[i].ptr));
        int32_t v[12] = {};
        bool ok = ptr && safeRead(ptr - 4, v, sizeof(v));
        // v[4] is the slot itself; 4 dwords before, 7 after.
        LOG("%s probe: +%u hits, slot %p = %d | -10h: %d %d %d %d | +4h..: %d %d %d %d %d %d %d%s", names[i],
            hits - prevHits[i], ptr, v[4], v[0], v[1], v[2], v[3], v[5], v[6], v[7], v[8], v[9], v[10], v[11],
            ok ? "" : " (unreadable)");
        prevHits[i] = hits;
    }
}

} // namespace cheats
