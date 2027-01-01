#include "platform.h"

#include <SDL3/SDL.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <cstring>

#include "audio/sdl_audio_backend.h"
#include "input/gamepad_guns.h"
#include "input/pointer_guns.h"
#include "input/touch_guns.h"

#ifdef _WIN32
#include <windows.h>

#include "audio/xaudio_backend.h"
#include "input/raw_input_guns.h"
#include "render/d3d11_device.h"
#include "render/d3d12_device.h"
#endif
#ifdef HOTD2_HAVE_SDL_GPU
#include "render/sdl_gpu_device.h"
#endif

namespace platform {

Renderer DefaultRenderer() {
#ifdef _WIN32
    return Renderer::D3D11;
#else
    return Renderer::SdlGpu;
#endif
}

bool ParseRenderer(const std::string& s, Renderer* out) {
    if (s == "d3d11") *out = Renderer::D3D11;
    else if (s == "d3d12") *out = Renderer::D3D12;
    else if (s == "sdlgpu" || s == "sdl_gpu" || s == "gpu") *out = Renderer::SdlGpu;
    else return false;
    return true;
}

bool ParseInput(const std::string& s, Input* out) {
    if (s == "auto") *out = Input::Auto;
    else if (s == "raw" || s == "rawinput") *out = Input::RawInput;
    else if (s == "mouse") *out = Input::Mouse;
    else if (s == "touch") *out = Input::Touch;
    else return false;
    return true;
}

bool ParseAudio(const std::string& s, Audio* out) {
    if (s == "sdl") *out = Audio::Sdl;
    else if (s == "xaudio2" || s == "xaudio") *out = Audio::XAudio2;
    else return false;
    return true;
}

const char* Name(Renderer r) { return r == Renderer::D3D11 ? "d3d11" : r == Renderer::D3D12 ? "d3d12" : "sdlgpu"; }

bool ParseCommonArg(int argc, char** argv, int& i, CommonOptions* o) {
    const std::string a = argv[i];
    if (i + 1 >= argc) return false;
    const std::string v = argv[i + 1];
    bool ok = false;
    if (a == "--renderer") ok = ParseRenderer(v, &o->renderer);
    else if (a == "--input") ok = ParseInput(v, &o->input);
    else if (a == "--audio-backend") ok = ParseAudio(v, &o->audio);
    else return false;
    if (!ok) fprintf(stderr, "bad value for %s: %s\n", a.c_str(), v.c_str());
    ++i;
    return true;
}

const char* CommonUsage() { return "[--renderer d3d11|d3d12|sdlgpu] [--input auto|raw|mouse|touch] [--audio-backend sdl|xaudio2]"; }

namespace {

// FocusedGuns needs the physical held state while inactive to suppress held
// controls on refocus. Share the hint across gun windows and restore it when
// the last one closes; headless captures and viewers never change it.
int gamepadHintUsers = 0;
bool hadGamepadHint = false;
std::string previousGamepadHint;

void AcquireGamepadEvents() {
    if (gamepadHintUsers++ != 0) return;
    const char* value = SDL_GetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS);
    hadGamepadHint = value != nullptr;
    previousGamepadHint = value ? value : "";
    SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, "1", SDL_HINT_OVERRIDE);
}

void ReleaseGamepadEvents() {
    if (--gamepadHintUsers != 0) return;
    const char* value = SDL_GetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS);
    if (value && std::strcmp(value, "1") == 0) {
        SDL_ResetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS);
        if (hadGamepadHint && !SDL_SetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, previousGamepadHint.c_str()) &&
            previousGamepadHint != (SDL_GetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS) ?
                                    SDL_GetHint(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS) : ""))
            SDL_SetHintWithPriority(SDL_HINT_JOYSTICK_ALLOW_BACKGROUND_EVENTS, previousGamepadHint.c_str(), SDL_HINT_OVERRIDE);
    }
    previousGamepadHint.clear();
}

struct AxisBinding { SDL_GamepadAxis sdl; input::GamepadAxis game; };
constexpr AxisBinding gamepadAxes[] = {
    {SDL_GAMEPAD_AXIS_LEFTX, input::GamepadAxis::LeftX},
    {SDL_GAMEPAD_AXIS_LEFTY, input::GamepadAxis::LeftY},
    {SDL_GAMEPAD_AXIS_RIGHTX, input::GamepadAxis::RightX},
    {SDL_GAMEPAD_AXIS_RIGHTY, input::GamepadAxis::RightY},
    {SDL_GAMEPAD_AXIS_LEFT_TRIGGER, input::GamepadAxis::LeftTrigger},
    {SDL_GAMEPAD_AXIS_RIGHT_TRIGGER, input::GamepadAxis::RightTrigger},
};
struct ButtonBinding { SDL_GamepadButton sdl; input::GamepadButton game; };
constexpr ButtonBinding gamepadButtons[] = {
    {SDL_GAMEPAD_BUTTON_SOUTH, input::GamepadButton::South},
    {SDL_GAMEPAD_BUTTON_EAST, input::GamepadButton::East},
    {SDL_GAMEPAD_BUTTON_WEST, input::GamepadButton::West},
    {SDL_GAMEPAD_BUTTON_NORTH, input::GamepadButton::North},
    {SDL_GAMEPAD_BUTTON_BACK, input::GamepadButton::Back},
    {SDL_GAMEPAD_BUTTON_START, input::GamepadButton::Start},
    {SDL_GAMEPAD_BUTTON_LEFT_SHOULDER, input::GamepadButton::LeftShoulder},
    {SDL_GAMEPAD_BUTTON_RIGHT_SHOULDER, input::GamepadButton::RightShoulder},
    {SDL_GAMEPAD_BUTTON_DPAD_UP, input::GamepadButton::Up},
    {SDL_GAMEPAD_BUTTON_DPAD_DOWN, input::GamepadButton::Down},
    {SDL_GAMEPAD_BUTTON_DPAD_LEFT, input::GamepadButton::Left},
    {SDL_GAMEPAD_BUTTON_DPAD_RIGHT, input::GamepadButton::Right},
};

float NormalizeGamepadAxis(SDL_GamepadAxis axis, Sint16 value) {
    if (axis == SDL_GAMEPAD_AXIS_LEFT_TRIGGER || axis == SDL_GAMEPAD_AXIS_RIGHT_TRIGGER)
        return value > 0 ? static_cast<float>(value) / 32767.0f : 0.0f;
    return static_cast<float>(value) / (value < 0 ? 32768.0f : 32767.0f);
}

Key MapKey(SDL_Keycode k) {
    switch (k) {
    case SDLK_ESCAPE: return Key::Escape;
    case SDLK_RETURN: case SDLK_KP_ENTER: return Key::Enter;
    case SDLK_SPACE: return Key::Space;
    case SDLK_BACKSPACE: return Key::Backspace;
    case SDLK_LEFT: return Key::Left;
    case SDLK_RIGHT: return Key::Right;
    case SDLK_UP: return Key::Up;
    case SDLK_DOWN: return Key::Down;
    case SDLK_PAGEUP: return Key::PageUp;
    case SDLK_PAGEDOWN: return Key::PageDown;
    case SDLK_A: return Key::A;
    case SDLK_P: return Key::P;
    case SDLK_F8: return Key::F8;
    case SDLK_F10: case SDLK_PAUSE: return Key::F10;
    case SDLK_G: return Key::G;
    case SDLK_H: return Key::H;
    default: return Key::Unknown;
    }
}

}  // namespace

// A gun source whose aim is re-normalized from the window's client area to the game image rectangle inside it
// (Platform::SetGameImage): pillarbox / letterbox bars count as off screen. Wraps the raw-input and SDL mouse sources
// (the touch source maps its fingers itself, TouchConfig::aspect).
class MappedGuns final : public input::GunSource {
public:
    input::GunSource* inner = nullptr;
    SDL_Window* window = nullptr;
    input::ImageRect image;
    bool mapped = false, gameSpace = false, cursorConfined = false;

    const char* Name() const override { return inner ? inner->Name() : "none"; }
    void BeginFrame() override {
        if (inner) inner->BeginFrame();
    }
    input::PlayerState Player(int index) const override {
        input::PlayerState ps = inner ? inner->Player(index) : input::PlayerState{};
        if (!ps.connected || !mapped || !window) return ps;
        if (!gameSpace) {
            int w = 1, h = 1;
            SDL_GetWindowSizeInPixels(window, &w, &h);
            float gx, gy;
            const bool inside = input::WindowToImage(ps.x * float(w), ps.y * float(h), image, &gx, &gy);
            ps.x = gx;
            ps.y = gy;
            ps.onScreen = ps.onScreen && inside;
        }
        // A sampled desktop pointer can predate the active clip after a
        // resize or focus change. Apply the same bounds to both mouse paths
        // after polling. Absolute guns and touch retain offscreen reloads.
        if (cursorConfined && (!gameSpace || ps.relative) && !ps.onScreen &&
            image.w > 0 && image.h > 0 && std::isfinite(ps.x) && std::isfinite(ps.y)) {
            ps.x = std::clamp(ps.x, 0.f, float(image.w - 1) / image.w);
            ps.y = std::clamp(ps.y, 0.f, float(image.h - 1) / image.h);
            ps.onScreen = true;
        }
        return ps;
    }
};

struct Platform::Impl {
    Options opt;
    bool sdlVideo = false;
    bool sdlGamepad = false, gamepadEvents = false;
    SDL_Window* window = nullptr;
    SDL_Cursor* cursor = nullptr;
    Input input = Input::Auto;
    input::PointerGuns pointer;
    input::Lightguns lightguns;
    input::TouchGuns touch;
    MappedGuns mapped;
    input::GamepadGuns gamepads{&mapped};
    struct Pad { SDL_JoystickID id = 0; SDL_Gamepad* device = nullptr; bool rumbling = false; };
    std::array<Pad, input::kMaxPlayers> pads{};
    Uint64 gamepadUpdateNS = 0;

    int GamepadSlot(SDL_JoystickID id) const {
        for (int slot = 0; slot < input::kMaxPlayers; ++slot)
            if (pads[slot].id == id) return slot;
        return -1;
    }

    void SampleGamepad(int slot) {
        for (const auto& binding : gamepadAxes)
            gamepads.SetAxis(slot, binding.game, NormalizeGamepadAxis(binding.sdl, SDL_GetGamepadAxis(pads[slot].device, binding.sdl)));
        for (const auto& binding : gamepadButtons)
            gamepads.SetButton(slot, binding.game, SDL_GetGamepadButton(pads[slot].device, binding.sdl));
    }

    void OpenGamepad(SDL_JoystickID id) {
        if (!id || GamepadSlot(id) >= 0) return;
        for (int slot = 0; slot < input::kMaxPlayers; ++slot) {
            if (pads[slot].device) continue;
            SDL_Gamepad* device = SDL_OpenGamepad(id);
            if (!device) return;
            pads[slot] = {id, device};
            gamepads.SetConnected(slot, true);
            SampleGamepad(slot);
            return;
        }
    }

    void OpenGamepads() {
        int count = 0;
        SDL_JoystickID* ids = SDL_GetGamepads(&count);
        for (int i = 0; i < count; ++i) OpenGamepad(ids[i]);
        SDL_free(ids);
    }

    void CloseGamepad(int slot) {
        StopGamepadRumble(slot);
        if (pads[slot].device) SDL_CloseGamepad(pads[slot].device);
        pads[slot] = {};
        gamepads.SetConnected(slot, false);
    }
    void StopGamepadRumble(int slot) {
        auto& pad = pads[slot];
        if (pad.device && pad.rumbling) SDL_RumbleGamepad(pad.device, 0, 0, 0);
        pad.rumbling = false;
    }
    // Application activation (Event::Type::Focus): the last state reported, and the state the platform saw last.
    bool activeReported = true, activeNow = true;
#ifdef _WIN32
    HWND hwnd = nullptr;
    input::RawInputGuns raw;
    // WM_ACTIVATEAPP is sent (not posted), so it never passes SDL's message hook: the window procedure is subclassed.
    WNDPROC sdlProc = nullptr;
    static Impl* activeImpl;
    static LRESULT CALLBACK ActivateProc(HWND h, UINT msg, WPARAM wp, LPARAM lp) {
        Impl* self = activeImpl;
        if (msg == WM_ACTIVATEAPP && self) self->activeNow = wp != 0;
        return CallWindowProcW(self ? self->sdlProc : DefWindowProcW, h, msg, wp, lp);
    }
    static bool SDLCALL MessageHook(void* user, MSG* msg) {
        Impl* self = static_cast<Impl*>(user);
        if (self->input == Input::RawInput && ((msg->message == WM_INPUT && self->activeNow) || msg->message == WM_INPUT_DEVICE_CHANGE))
            self->raw.HandleMessage(msg->message, msg->wParam, msg->lParam);
        return true;  // SDL still dispatches it (DefWindowProc cleans up WM_INPUT)
    }
#endif

    // The system pointer over the client area, normalized (outside the window: outside 0..1).
    bool PointerQuery(float* nx, float* ny) const {
#ifdef _WIN32
        POINT pt;
        RECT rc;
        if (!hwnd || !GetCursorPos(&pt)) return false;
        ScreenToClient(hwnd, &pt);
        GetClientRect(hwnd, &rc);
        *nx = rc.right > 0 ? static_cast<float>(pt.x) / rc.right : 0.5f;
        *ny = rc.bottom > 0 ? static_cast<float>(pt.y) / rc.bottom : 0.5f;
        return true;
#else
        if (!window) return false;
        float gx, gy;
        int wx, wy, ww, wh;
        SDL_GetGlobalMouseState(&gx, &gy);
        SDL_GetWindowPosition(window, &wx, &wy);
        SDL_GetWindowSize(window, &ww, &wh);
        *nx = ww > 0 ? (gx - wx) / ww : 0.5f;
        *ny = wh > 0 ? (gy - wy) / wh : 0.5f;
        return true;
#endif
    }

    void Normalize(float x, float y, float* nx, float* ny) const {
        int w = 1, h = 1;
        if (window) SDL_GetWindowSize(window, &w, &h);
        *nx = w > 0 ? x / w : 0.5f;
        *ny = h > 0 ? y / h : 0.5f;
    }
};

#ifdef _WIN32
Platform::Impl* Platform::Impl::activeImpl = nullptr;
#endif

Platform::Platform() : impl_(std::make_unique<Impl>()) {}

Platform::~Platform() {
    SetCursorConfined(false);
    SetCursorVisible(true);
#ifdef _WIN32
    if (impl_->sdlVideo) SDL_SetWindowsMessageHook(nullptr, nullptr);
    if (impl_->sdlProc && impl_->hwnd) SetWindowLongPtrW(impl_->hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(impl_->sdlProc));
    if (Impl::activeImpl == impl_.get()) Impl::activeImpl = nullptr;
#endif
    for (int slot = 0; slot < input::kMaxPlayers; ++slot) impl_->CloseGamepad(slot);
    if (impl_->sdlGamepad) SDL_QuitSubSystem(SDL_INIT_GAMEPAD);
    if (impl_->gamepadEvents) ReleaseGamepadEvents();
    if (impl_->cursor) SDL_DestroyCursor(impl_->cursor);
    if (impl_->window) SDL_DestroyWindow(impl_->window);
    if (impl_->sdlVideo) SDL_QuitSubSystem(SDL_INIT_VIDEO | SDL_INIT_EVENTS);
}

bool Platform::Init(const Options& o, std::string* error) {
    Impl& m = *impl_;
    m.opt = o;
    if (!o.window) return true;  // headless
    m.input = o.input;
    if (m.input == Input::Auto) {
#if defined(_WIN32)
        m.input = Input::RawInput;
#elif defined(SDL_PLATFORM_ANDROID) || defined(SDL_PLATFORM_IOS)
        m.input = Input::Touch;
#else
        m.input = Input::Mouse;
#endif
    }
#ifndef _WIN32
    if (m.input == Input::RawInput) m.input = Input::Mouse;
#endif
    // Touch on a desktop: let the mouse produce finger events for testing (left button = one finger).
    if (o.guns && m.input == Input::Touch) SDL_SetHint(SDL_HINT_MOUSE_TOUCH_EVENTS, "1");
#ifdef _WIN32
    // SDL's raw keyboard path supplies distinct device IDs for local two-keyboard play.
    if (o.guns) SDL_SetHint(SDL_HINT_WINDOWS_RAW_KEYBOARD, "1");
#endif
    if (!SDL_InitSubSystem(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) {
        if (error) *error = std::string("SDL_Init: ") + SDL_GetError();
        return false;
    }
    m.sdlVideo = true;
    m.window = SDL_CreateWindow(o.title.c_str(), o.width, o.height, (o.resizable ? SDL_WINDOW_RESIZABLE : 0) | (o.hidden ? SDL_WINDOW_HIDDEN : 0));
    if (!m.window) {
        if (error) *error = std::string("SDL_CreateWindow: ") + SDL_GetError();
        return false;
    }
#ifdef _WIN32
    m.hwnd = static_cast<HWND>(SDL_GetPointerProperty(SDL_GetWindowProperties(m.window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
    if (m.hwnd && !Impl::activeImpl) {
        Impl::activeImpl = &m;
        m.sdlProc = reinterpret_cast<WNDPROC>(SetWindowLongPtrW(m.hwnd, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(&Impl::ActivateProc)));
    }
#endif
    if (o.guns) {
        AcquireGamepadEvents();
        m.gamepadEvents = true;
        if (!SDL_InitSubSystem(SDL_INIT_GAMEPAD)) {
            if (error) *error = std::string("SDL gamepad init: ") + SDL_GetError();
            return false;
        }
        m.sdlGamepad = true;
        m.gamepadUpdateNS = SDL_GetTicksNS();
        m.cursor = SDL_CreateSystemCursor(SDL_SYSTEM_CURSOR_CROSSHAIR);
        if (m.cursor) SDL_SetCursor(m.cursor);
#ifdef _WIN32
        m.raw.Raw().setup = &m.lightguns;
        SDL_SetWindowsMessageHook(&Impl::MessageHook, &m);
        if (m.input == Input::RawInput) {
            // Our raw-input registration on SDL's window. SDL only registers raw mouse input itself in relative mouse
            // mode (which would take the registration over), so the port never enables relative mode.
            if (!m.raw.Init(m.hwnd)) {
                if (error) *error = "RegisterRawInputDevices failed";
                return false;
            }
            SDL_SetWindowsMessageHook(&Impl::MessageHook, &m);
        }
#endif
        m.pointer.pointerQuery = [&m](float* nx, float* ny) { return m.PointerQuery(nx, ny); };
        int w, h;
        SDL_GetWindowSize(m.window, &w, &h);
        m.touch.config.displayW = static_cast<float>(w);
        m.touch.config.displayH = static_cast<float>(h);
        Guns();
        m.OpenGamepads();
    }
    return true;
}

bool Platform::ShowWindow(std::string* error) {
    if (!impl_->window) return true;  // headless: do not initialize video or affect another window
#ifdef _WIN32
    const auto flags = SDL_GetWindowFlags(impl_->window);
    const bool pendingFullscreen = (flags & SDL_WINDOW_HIDDEN) && (flags & SDL_WINDOW_FULLSCREEN);
    // SDL temporarily uses its borderless-windowed style before applying pending fullscreen. Its Windows defaults
    // retain WS_CAPTION/WS_THICKFRAME there, which can flash before the first GPU present. Suppress them only during
    // this reveal; ordinary windowed mode keeps its decorations and the caller's effective hints are restored.
    const char* hints[] = {"SDL_BORDERLESS_WINDOWED_STYLE", "SDL_BORDERLESS_RESIZABLE_STYLE"};
    std::string previous[2];
    bool hadPrevious[2] = {};
    if (pendingFullscreen) for (int i = 0; i < 2; ++i) {
        const char* value = SDL_GetHint(hints[i]);
        hadPrevious[i] = value != nullptr;
        if (value) previous[i] = value;
        SDL_SetHintWithPriority(hints[i], "0", SDL_HINT_OVERRIDE);
    }
#endif
    const bool shown = SDL_ShowWindow(impl_->window) && SDL_SyncWindow(impl_->window);
    if (!shown && error) *error = std::string("Show window: ") + SDL_GetError();
#ifdef _WIN32
    if (pendingFullscreen) for (int i = 0; i < 2; ++i) {
        SDL_ResetHint(hints[i]);
        if (hadPrevious[i] && !SDL_SetHint(hints[i], previous[i].c_str()) &&
            previous[i] != (SDL_GetHint(hints[i]) ? SDL_GetHint(hints[i]) : ""))
            SDL_SetHintWithPriority(hints[i], previous[i].c_str(), SDL_HINT_OVERRIDE);
    }
#endif
    return shown;
}

bool Platform::PollEvent(Event* e) {
    Impl& m = *impl_;
    if (!m.sdlVideo) return false;
    const bool guns = m.opt.guns;
    SDL_Event ev;
    auto focusChange = [&] {
        if (m.activeNow == m.activeReported) return false;
        if (!m.activeNow) StopGamepadRumble();
        m.activeReported = m.activeNow;
        *e = Event{};
        e->type = Event::Type::Focus;
        e->active = m.activeNow;
        return true;
    };
    if (focusChange()) return true;
    while (SDL_PollEvent(&ev)) {
        *e = Event{};
        switch (ev.type) {
        case SDL_EVENT_GAMEPAD_ADDED:
            if (guns) m.OpenGamepad(ev.gdevice.which);
            continue;
        case SDL_EVENT_GAMEPAD_REMOVED:
            if (guns) {
                const int slot = m.GamepadSlot(ev.gdevice.which);
                if (slot >= 0) {
                    m.CloseGamepad(slot);
                    m.OpenGamepads();  // a previously ignored third pad may use the freed slot
                }
            }
            continue;
        case SDL_EVENT_GAMEPAD_REMAPPED:
            if (guns) {
                const int slot = m.GamepadSlot(ev.gdevice.which);
                if (slot >= 0) m.SampleGamepad(slot);
            }
            continue;
        case SDL_EVENT_GAMEPAD_AXIS_MOTION:
            if (guns) {
                const int slot = m.GamepadSlot(ev.gaxis.which);
                if (slot >= 0) for (const auto& binding : gamepadAxes)
                    if (binding.sdl == ev.gaxis.axis)
                        m.gamepads.SetAxis(slot, binding.game, NormalizeGamepadAxis(binding.sdl, ev.gaxis.value));
            }
            continue;
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
        case SDL_EVENT_GAMEPAD_BUTTON_UP:
            if (guns) {
                const int slot = m.GamepadSlot(ev.gbutton.which);
                if (slot >= 0) for (const auto& binding : gamepadButtons)
                    if (binding.sdl == ev.gbutton.button)
                        m.gamepads.SetButton(slot, binding.game, ev.type == SDL_EVENT_GAMEPAD_BUTTON_DOWN);
            }
            continue;
        case SDL_EVENT_WINDOW_FOCUS_GAINED:
        case SDL_EVENT_WINDOW_FOCUS_LOST:
            if (ev.window.windowID != SDL_GetWindowID(m.window)) continue;
            if (ev.type == SDL_EVENT_WINDOW_FOCUS_GAINED && m.mapped.cursorConfined) {
                // Another SDL window can take the active grab away. Reapply
                // the gameplay request when our window receives focus again.
                SDL_SetWindowMouseGrab(m.window, false);
                SetCursorConfined(true);
            }
#ifndef _WIN32
            m.activeNow = ev.type == SDL_EVENT_WINDOW_FOCUS_GAINED;
            if (focusChange()) return true;
#endif
            continue;
        case SDL_EVENT_QUIT:
        case SDL_EVENT_WINDOW_CLOSE_REQUESTED:
            e->type = Event::Type::Quit;
            return true;
        case SDL_EVENT_WINDOW_RESIZED:
            m.touch.config.displayW = static_cast<float>(ev.window.data1);
            m.touch.config.displayH = static_cast<float>(ev.window.data2);
            continue;
        case SDL_EVENT_KEY_DOWN:
        case SDL_EVENT_KEY_UP: {
            const bool down = ev.type == SDL_EVENT_KEY_DOWN;
            e->type = down ? Event::Type::KeyDown : Event::Type::KeyUp;
            e->key = MapKey(ev.key.key);
            if (ev.key.key == SDLK_F2) e->key = Key::F2;
            e->scanCode = static_cast<uint16_t>(ev.key.scancode);
            e->keyboardId = ev.key.which;
            e->ch = ev.key.key >= 32 && ev.key.key < 127 ? static_cast<char>(ev.key.key) : 0;  // SDL keycodes are ASCII there
            e->shift = (ev.key.mod & SDL_KMOD_SHIFT) != 0;
            e->alt = (ev.key.mod & SDL_KMOD_ALT) != 0;
            e->altGr = (ev.key.mod & (SDL_KMOD_RALT | SDL_KMOD_MODE)) != 0;
            e->repeat = ev.key.repeat;
            return true;
        }
        case SDL_EVENT_TEXT_INPUT:
            e->type = Event::Type::Text;
            e->text = ev.text.text ? ev.text.text : "";
            return true;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
        case SDL_EVENT_MOUSE_BUTTON_UP: {
            const bool down = ev.type == SDL_EVENT_MOUSE_BUTTON_DOWN;
            if (guns && m.input == Input::Mouse) {
                float nx, ny;
                m.Normalize(ev.button.x, ev.button.y, &nx, &ny);
                m.pointer.OnButton(ev.button.which, ev.button.button, down, nx, ny);
            }
            e->type = down ? Event::Type::MouseDown : Event::Type::MouseUp;
            e->button = ev.button.button;
            e->x = ev.button.x;
            e->y = ev.button.y;
            return true;
        }
        case SDL_EVENT_MOUSE_MOTION:
            if (guns && m.input == Input::Mouse) {
                float nx, ny;
                m.Normalize(ev.motion.x, ev.motion.y, &nx, &ny);
                m.pointer.OnMotion(ev.motion.which, nx, ny);
            }
            e->type = Event::Type::MouseMove;
            e->x = ev.motion.x;
            e->y = ev.motion.y;
            return true;
        case SDL_EVENT_MOUSE_WHEEL:
            e->type = Event::Type::MouseWheel;
            e->wheel = ev.wheel.y;
            return true;
        case SDL_EVENT_FINGER_DOWN:
        case SDL_EVENT_FINGER_MOTION:
        case SDL_EVENT_FINGER_UP:
        case SDL_EVENT_FINGER_CANCELED:
            if (guns && m.input == Input::Touch) {
                const double t = static_cast<double>(ev.tfinger.timestamp) * 1e-9;
                if (ev.type == SDL_EVENT_FINGER_DOWN) m.touch.OnFingerDown(ev.tfinger.fingerID, ev.tfinger.x, ev.tfinger.y, t);
                else if (ev.type == SDL_EVENT_FINGER_MOTION) m.touch.OnFingerMove(ev.tfinger.fingerID, ev.tfinger.x, ev.tfinger.y, t);
                else m.touch.OnFingerUp(ev.tfinger.fingerID, t);
            }
            continue;
        default:
            continue;
        }
    }
    if (guns && m.input == Input::Touch) m.touch.Update(static_cast<double>(SDL_GetTicksNS()) * 1e-9);
    if (m.sdlGamepad) {
        const Uint64 now = SDL_GetTicksNS();
        m.gamepads.Update(static_cast<double>(now - m.gamepadUpdateNS) * 1e-9);
        m.gamepadUpdateNS = now;
    }
    return false;
}

double Platform::Seconds() const {
    return static_cast<double>(SDL_GetPerformanceCounter()) / static_cast<double>(SDL_GetPerformanceFrequency());
}

void Platform::Delay(int ms) { SDL_Delay(static_cast<Uint32>(ms)); }
char Platform::KeyCharacter(uint16_t scanCode, bool shift, bool altGr) {
    // SDL's Windows keymap stores the AltGr level under SDL_KMOD_MODE (Ctrl+Alt in ToUnicode).
    const SDL_Keymod mod = static_cast<SDL_Keymod>((shift ? SDL_KMOD_LSHIFT : 0) | (altGr ? SDL_KMOD_MODE : 0));
    const SDL_Keycode key = SDL_GetKeyFromScancode(static_cast<SDL_Scancode>(scanCode), mod, false);
    if (key < 32 || key >= 127) return 0;
    const char c = static_cast<char>(key);
    return c >= 'A' && c <= 'Z' ? static_cast<char>(c-'A'+'a') : c;
}
void Platform::SetTextInput(bool enabled) {
    if (!impl_->window) return;
    const bool active = SDL_TextInputActive(impl_->window);
    if (enabled && !active) SDL_StartTextInput(impl_->window);
    else if (!enabled && active) SDL_StopTextInput(impl_->window);
}

input::GunSource* Platform::Guns() {
    Impl& m = *impl_;
    if (!m.window || !m.opt.guns) return nullptr;
    m.mapped.window = m.window;
    m.mapped.gameSpace = m.input == Input::Touch || m.input == Input::RawInput;
    m.mapped.inner = m.input == Input::RawInput ? static_cast<input::GunSource*>(&m.lightguns) :
                     m.input == Input::Touch ? static_cast<input::GunSource*>(&m.touch) : &m.pointer;
    return &m.gamepads; // stable address when the source changes with a Wii wrapper attached
}
input::Lightguns& Platform::Lightguns() { return impl_->lightguns; }
input::GamepadGuns& Platform::Controllers() { return impl_->gamepads; }
bool Platform::RumbleGamepad(int localSlot, uint16_t low, uint16_t high, uint32_t milliseconds) {
    Impl& m = *impl_;
    if (localSlot < 0 || localSlot >= input::kMaxPlayers) return false;
    auto& pad = m.pads[localSlot];
    if (!pad.device || ((low || high) && !m.activeNow)) return false;
    const bool ok = SDL_RumbleGamepad(pad.device, low, high, milliseconds);
    if (ok) pad.rumbling = (low || high) && milliseconds != 0;
    return ok;
}
void Platform::StopGamepadRumble() {
    for (int slot = 0; slot < input::kMaxPlayers; ++slot) impl_->StopGamepadRumble(slot);
}
Input Platform::CurrentInput() const { return impl_->input; }
bool Platform::SetCursorVisible(bool visible) {
    if (!impl_->sdlVideo || !impl_->window) return false;
    if (SDL_CursorVisible() == visible) return true;
    return visible ? SDL_ShowCursor() : SDL_HideCursor();
}
bool Platform::CursorVisible() const {
    return !impl_->sdlVideo || !impl_->window || SDL_CursorVisible();
}
bool Platform::SetCursorConfined(bool confined) {
    if (!impl_->sdlVideo || !impl_->window) return false;
    // A 4:3 game in a fullscreen desktop has side bars. Keeping the mouse in
    // the window lets it enter those bars, which the gun mapper treats as an
    // off-screen shot (and otherwise snaps to 0,0). Confine it to the picture.
    SDL_Rect rect{};
    const bool image = confined && impl_->mapped.mapped;
    if (image) {
        int ww = 1, wh = 1, pw = 1, ph = 1;
        SDL_GetWindowSize(impl_->window, &ww, &wh);
        SDL_GetWindowSizeInPixels(impl_->window, &pw, &ph);
        const auto& r = impl_->mapped.image;
        rect.x = static_cast<int>(std::ceil(double(r.x) * ww / std::max(pw, 1)));
        rect.y = static_cast<int>(std::ceil(double(r.y) * wh / std::max(ph, 1)));
        rect.w = std::max(1, static_cast<int>(double(r.x + r.w) * ww / std::max(pw, 1)) - rect.x);
        rect.h = std::max(1, static_cast<int>(double(r.y + r.h) * wh / std::max(ph, 1)) - rect.y);
    }
    const SDL_Rect* current = SDL_GetWindowMouseRect(impl_->window);
    const bool sameRect = image ? current && SDL_RectsEqual(current, &rect) : !current;
    if (!sameRect && !SDL_SetWindowMouseRect(impl_->window, image ? &rect : nullptr)) return false;
    if (impl_->mapped.cursorConfined == confined && SDL_GetWindowMouseGrab(impl_->window) == confined) return true;
    if (!SDL_SetWindowMouseGrab(impl_->window, confined)) return false;
    impl_->mapped.cursorConfined = confined;
    return true;
}
bool Platform::SetInput(Input mode, std::string* error) {
    auto& m=*impl_;
    if(mode!=Input::Mouse && mode!=Input::RawInput){if(error)*error="Choose mouse or light guns";return false;}
    if(!m.window || !m.opt.guns){if(error)*error="Input requires a game window";return false;}
    if(mode==m.input)return true;
#ifdef _WIN32
    if(mode==Input::RawInput && !m.raw.Init(m.hwnd)){if(error)*error="Could not read light guns";return false;}
#else
    if(mode==Input::RawInput){if(error)*error="Separate light guns require Windows";return false;}
#endif
    #ifdef _WIN32
    m.raw.Raw().ClearDevices();
    #endif
    m.lightguns.ClearLive();
    m.pointer = input::PointerGuns{};
    m.pointer.pointerQuery=[&m](float* x,float* y){return m.PointerQuery(x,y);};
    m.input=mode;
    Guns();
    return true;
}

void Platform::ClientSize(int* w, int* h) const {
    *w = impl_->opt.width;
    *h = impl_->opt.height;
    if (impl_->window) SDL_GetWindowSize(impl_->window, w, h);
}

bool Platform::SetFullscreen(bool on, bool exclusive) {
    Impl& m = *impl_;
    if (!m.window) return false;
    const SDL_DisplayID display = SDL_GetDisplayForWindow(m.window);
    const SDL_DisplayMode* mode = on && exclusive ? SDL_GetCurrentDisplayMode(display) : nullptr;
    if (on && exclusive && !mode) return false;
    if (!SDL_SetWindowFullscreenMode(m.window, mode)) return false;
    if (!SDL_SetWindowFullscreen(m.window, on)) return false;
    SDL_SyncWindow(m.window);
    return true;
}

std::vector<Platform::DisplayInfo> Platform::Displays() const {
    std::vector<DisplayInfo> result;
    if (!impl_->window) return result;
    int count = 0;
    SDL_DisplayID* ids = SDL_GetDisplays(&count);
    if (!ids) return result;
    for (int i = 0; i < count; ++i) {
        DisplayInfo info;
        const char* name = SDL_GetDisplayName(ids[i]);
        info.name = name ? name : "Display";
        if (const auto* mode = SDL_GetCurrentDisplayMode(ids[i])) {
            info.width = mode->w; info.height = mode->h; info.refresh = mode->refresh_rate;
        }
        result.push_back(info);
    }
    SDL_free(ids);
    return result;
}

bool Platform::MoveToDisplay(int index) {
    if (!impl_->window || index < 0) return false;
    int count = 0;
    SDL_DisplayID* ids = SDL_GetDisplays(&count);
    if (!ids) return false;
    const bool valid = index < count;
    const bool result = valid && SDL_SetWindowPosition(impl_->window,
        SDL_WINDOWPOS_CENTERED_DISPLAY(ids[index]), SDL_WINDOWPOS_CENTERED_DISPLAY(ids[index]));
    SDL_free(ids);
    if (result) SDL_SyncWindow(impl_->window);
    return result;
}

bool Platform::IsFullscreen() const {
    return impl_->window && (SDL_GetWindowFlags(impl_->window) & SDL_WINDOW_FULLSCREEN) != 0;
}

bool Platform::SetWindowSize(int w, int h) {
    Impl& m = *impl_;
    if (!m.window || w <= 0 || h <= 0) return false;
    if (!SDL_SetWindowSize(m.window, w, h)) return false;
    const SDL_DisplayID d = SDL_GetDisplayForWindow(m.window);  // re-centred on its display (a bigger window may not fit where it was)
    SDL_SetWindowPosition(m.window, SDL_WINDOWPOS_CENTERED_DISPLAY(d), SDL_WINDOWPOS_CENTERED_DISPLAY(d));
    SDL_SyncWindow(m.window);
    return true;
}

bool Platform::UsableDisplaySize(int* w, int* h) const {
    const Impl& m = *impl_;
    if (!m.window) return false;
    SDL_Rect r;
    const SDL_DisplayID d = SDL_GetDisplayForWindow(m.window);
    if (!d || !SDL_GetDisplayUsableBounds(d, &r)) return false;
    int top = 0, left = 0, bottom = 0, right = 0;  // the window's decorations (title bar, frame)
    SDL_GetWindowBordersSize(m.window, &top, &left, &bottom, &right);
    *w = r.w - left - right;
    *h = r.h - top - bottom;
    if (*w <= 0) *w = r.w;
    if (*h <= 0) *h = r.h;
    return true;
}

void Platform::SetGameImage(const input::ImageRect& image) {
    Impl& m = *impl_;
    m.mapped.image = image;
    m.mapped.mapped = true;
    if (!m.window) return;
    int w = 1, h = 1;
    SDL_GetWindowSizeInPixels(m.window, &w, &h);
    // the touch source maps over the window's aspect itself: bars when the image does not fill the window
    const bool whole = image.x == 0 && image.y == 0 && image.w >= w && image.h >= h;
    m.touch.config.aspect = whole ? input::Aspect::Stretch : input::Aspect::Pillarbox43;
    m.touch.config.displayW = static_cast<float>(w);
    m.touch.config.displayH = static_cast<float>(h);
    m.lightguns.SetImage(float(image.x)/w,float(image.y)/h,float(image.w)/w,float(image.h)/h);
    if (m.mapped.cursorConfined) SetCursorConfined(true);
}

bool Platform::OpenReleasePage() {
    return SDL_OpenURL("https://github.com/GitFist/hotd2-re/releases/latest");
}

std::unique_ptr<port::GpuDevice> Platform::CreateGpu(Renderer r, int width, int height, bool followWindowSize, int syncInterval,
                                                     std::string* error) {
    Impl& m = *impl_;
    port::GpuDeviceDesc d;
    d.width = width;
    d.height = height;
    d.offscreen = m.window == nullptr;
    d.followWindowSize = followWindowSize;
    d.syncInterval = syncInterval;
    if (r == Renderer::D3D11) {
#ifdef _WIN32
        d.nativeWindow = m.hwnd;
        return port::CreateD3D11Device(d, error);
#else
        if (error) *error = "the D3D11 renderer is only available on Windows";
        return nullptr;
#endif
    }
    if (r == Renderer::D3D12) {
#ifdef _WIN32
        d.nativeWindow = m.hwnd;
        return port::CreateD3D12Device(d, error);
#else
        if (error) *error = "the D3D12 renderer is only available on Windows";
        return nullptr;
#endif
    }
#ifdef HOTD2_HAVE_SDL_GPU
    if (!m.sdlVideo) {  // SDL_CreateGPUDevice needs the video subsystem, also off-screen
        if (!SDL_InitSubSystem(SDL_INIT_VIDEO | SDL_INIT_EVENTS)) {
            if (error) *error = std::string("SDL_Init: ") + SDL_GetError();
            return nullptr;
        }
        m.sdlVideo = true;
    }
    d.nativeWindow = m.window;
    return port::CreateSdlGpuDevice(d, error);
#else
    if (error) *error = "built without the SDL_GPU renderer (HOTD2_SDL_GPU=OFF)";
    return nullptr;
#endif
}

std::unique_ptr<port::AudioOutput> Platform::CreateAudio(Audio a, const std::string& gameDir, std::string* error) {
    std::unique_ptr<port::AudioOutput> out;
    if (a == Audio::XAudio2) {
#ifdef _WIN32
        out = std::make_unique<port::XAudioBackend>();
#else
        if (error) *error = "XAudio2 is only available on Windows";
        return nullptr;
#endif
    } else {
        out = port::CreateSdlAudio();
    }
    if (!out->Init(gameDir)) {
        if (error) *error = std::string(out->Name()) + " audio init failed: " + SDL_GetError();
        return nullptr;
    }
    return out;
}

bool Platform::SavePng(const std::string& path, const std::vector<uint8_t>& rgba, int width, int height) {
    if (rgba.size() < static_cast<size_t>(width) * height * 4) return false;
    SDL_Surface* s = SDL_CreateSurfaceFrom(width, height, SDL_PIXELFORMAT_RGBA32, const_cast<uint8_t*>(rgba.data()), width * 4);
    if (!s) return false;
    const bool ok = SDL_SavePNG(s, path.c_str());
    SDL_DestroySurface(s);
    return ok;
}

}  // namespace platform
