#include "native_gun_feedback.h"

#include <array>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>

#ifdef _WIN32
#include <windows.h>
#endif

namespace input::feedback {

const char* GunTypeName(GunType type) {
    switch (type) {
    case GunType::OpenFire: return "OpenFIRE";
    case GunType::Gun4ir: return "GUN4IR";
    case GunType::Blamcon: return "Blamcon";
    case GunType::Sinden: return "Sinden";
    case GunType::Reaper: return "RS3 Reaper";
    default: return "Off";
    }
}

std::string EncodeGunCommand(GunType type, GunCommand command, int ammoAfterShot) {
    // Protocol references (protocol only; no vendor source is included):
    // OpenFIRE: github.com/TeamOpenFIRE/OpenFIRE-Firmware/wiki/MAMEHOOKER-Documentation
    // GUN4IR: JB Game Lab, JB GUN4IR Manual v1.26 pp.20-21 (S/F/E commands).
    // Blamcon: blamcon.com/get-started-with-blamcon/serial-commands/
    // Count zero on OpenFIRE/GUN4IR pulses means "only if not already queued".
    if (type == GunType::OpenFire || type == GunType::Gun4ir) {
        switch (command) {
        // S6 explicitly hands all feedback to serial, preventing the gun's
        // trigger-driven recoil from also firing alongside game recoil. Unlike
        // separate S0/S1, it does not rely on modes accumulating in firmware.
        case GunCommand::Begin: return "S6\nF0x0\nF1x0\n";
        case GunCommand::Shot: return "F0x2x0\n";
        case GunCommand::Damage: return "F1x2x0\n";
        case GunCommand::Stop: return "F0x0\nF1x0\n";
        case GunCommand::End: return "F0x0\nF1x0\nE\n";
        case GunCommand::Reload: return {};
        }
    } else if (type == GunType::Blamcon) {
        switch (command) {
        case GunCommand::Begin: return "SM.0.1+SM.1.1+FB.0.0+FB.1.0+";
        case GunCommand::Shot: return "FB.0.1+";
        case GunCommand::Damage: return "FB.1.1+";
        case GunCommand::Stop: return "FB.0.0+FB.1.0+";
        case GunCommand::End: return "FB.0.0+FB.1.0+SM.0.0+SM.1.0+";
        case GunCommand::Reload: return {};
        }
    } else if (type == GunType::Reaper) {
        // Retro Shooter Reaper manual, section 6. Commands are exactly two
        // bytes. Only a confirmed final shot can request the slide lock.
        switch (command) {
        case GunCommand::Begin: return "ZS";
        case GunCommand::Shot:
            if (ammoAfterShot == 0) return "Z0";
            if (ammoAfterShot > 0 && ammoAfterShot < 5) return std::string("Z") + char('0' + ammoAfterShot);
            return "Z5"; // full LEDs for larger magazines, unlimited ammo or a menu test
        case GunCommand::Reload: return "Z6";
        case GunCommand::Damage: return "ZZ";
        case GunCommand::Stop:
        case GunCommand::End: return "ZX";
        }
    }
    return {};
}

namespace {
using Clock = std::chrono::steady_clock;
using namespace std::chrono_literals;
bool SerialType(GunType type) {
    return type == GunType::OpenFire || type == GunType::Gun4ir || type == GunType::Blamcon || type == GunType::Reaper;
}

class NativeSerialTransport final : public SerialTransport {
public:
    ~NativeSerialTransport() override { Close(); }
    bool Open(int port, int baudRate) override {
#ifdef _WIN32
        Close();
        if (port < 1 || port > 256) return false;
        const std::wstring path = L"\\\\.\\COM" + std::to_wstring(port);
        handle_ = CreateFileW(path.c_str(), GENERIC_READ | GENERIC_WRITE, 0, nullptr,
                              OPEN_EXISTING, FILE_FLAG_OVERLAPPED, nullptr);
        if (handle_ == INVALID_HANDLE_VALUE) return false;
        DCB dcb{}; dcb.DCBlength = sizeof(dcb);
        if (!GetCommState(handle_, &dcb)) { Close(); return false; }
        dcb.BaudRate = baudRate; dcb.ByteSize = 8; dcb.Parity = NOPARITY; dcb.StopBits = ONESTOPBIT;
        dcb.fBinary = TRUE; dcb.fParity = FALSE;
        dcb.fOutxCtsFlow = FALSE; dcb.fOutxDsrFlow = FALSE;
        dcb.fDtrControl = DTR_CONTROL_ENABLE; dcb.fDsrSensitivity = FALSE;
        dcb.fOutX = FALSE; dcb.fInX = FALSE; dcb.fRtsControl = RTS_CONTROL_DISABLE;
        COMMTIMEOUTS timeouts{}; timeouts.WriteTotalTimeoutConstant = 100;
        if (!SetCommState(handle_, &dcb) || !SetCommTimeouts(handle_, &timeouts)) {
            Close(); return false;
        }
        event_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
        if (!event_) { Close(); return false; }
        return true;
#else
        (void)port; (void)baudRate;
        return false;
#endif
    }
    bool Write(std::string_view bytes) override {
#ifdef _WIN32
        if (handle_ == INVALID_HANDLE_VALUE || !event_ || bytes.empty() || bytes.size() > 128) return false;
        OVERLAPPED ov{}; ov.hEvent = event_; ResetEvent(event_);
        DWORD written = 0;
        BOOL ok = WriteFile(handle_, bytes.data(), static_cast<DWORD>(bytes.size()), &written, &ov);
        if (!ok && GetLastError() == ERROR_IO_PENDING) {
            if (WaitForSingleObject(event_, 100) != WAIT_OBJECT_0) {
                CancelIoEx(handle_, &ov);
                GetOverlappedResult(handle_, &ov, &written, TRUE);
                return false;
            }
            ok = GetOverlappedResult(handle_, &ov, &written, FALSE);
        }
        return ok && written == bytes.size();
#else
        (void)bytes;
        return false;
#endif
    }
    void Close() override {
#ifdef _WIN32
        if (handle_ != INVALID_HANDLE_VALUE) { CancelIoEx(handle_, nullptr); CloseHandle(handle_); handle_ = INVALID_HANDLE_VALUE; }
        if (event_) { CloseHandle(event_); event_ = nullptr; }
#endif
    }
private:
#ifdef _WIN32
    HANDLE handle_ = INVALID_HANDLE_VALUE;
    HANDLE event_ = nullptr;
#endif
};
} // namespace

class GunFeedback::Impl {
public:
    explicit Impl(SerialTransportFactory factory) : factory_(std::move(factory)) {
        if (!factory_) factory_ = [] { return std::make_unique<NativeSerialTransport>(); };
        worker_ = std::thread([this] { Run(); });
    }
    ~Impl() { Close(); }

    bool Configure(int slot, GunType type, int port) {
        if (slot < 0 || slot >= 2) return false;
        std::lock_guard lock(mutex_);
        if (closed_) return false;
        if (!SerialType(type)) { type = GunType::Off; port = 0; }
        auto& s = slots_[slot];
        if (s.type == type && s.port == port) return s.problem.empty();
        s.type = type; s.port = port;
        ++s.revision; s.ClearPending();
        // P1 retains a contested port. Revalidate both slots whenever either
        // changes, so a rejected P2 configuration automatically becomes usable
        // when P1 moves away (including swapping the two ports in the menu).
        for (int p = 0; p < 2; ++p) {
            auto& item = slots_[p];
            const bool valid = item.type == GunType::Off || (item.port >= 1 && item.port <= 256);
            const bool duplicate = p == 1 && item.type != GunType::Off && slots_[0].type != GunType::Off &&
                                   item.port >= 1 && item.port <= 256 && item.port == slots_[0].port;
            const std::string problem = !valid ? "Choose COM1 - COM256" : duplicate ? "COM port already assigned" : "";
            if (item.problem != problem) {
                item.problem = problem; ++item.revision; item.ClearPending();
                item.status = !problem.empty() ? problem : item.type == GunType::Off ? "Off" : active_ ? "Connecting" : "Inactive";
            } else if (p == slot) {
                item.status = !problem.empty() ? problem : item.type == GunType::Off ? "Off" : active_ ? "Connecting" : "Inactive";
            }
        }
        changed_.notify_one();
        return s.problem.empty();
    }
    void SetActive(bool active) {
        std::lock_guard lock(mutex_);
        if (closed_ || active_ == active) return;
        active_ = active;
        for (auto& s : slots_) {
            ++s.revision; s.ClearPending();
            if (s.problem.empty()) s.status = s.type == GunType::Off ? "Off" : active ? "Connecting" : "Stopping";
        }
        changed_.notify_one();
    }
    void Pulse(int slot, GunCommand command, int ammo = -1) {
        if (slot < 0 || slot >= 2) return;
        std::lock_guard lock(mutex_);
        auto& s = slots_[slot];
        if (closed_ || !active_ || s.type == GunType::Off || !s.problem.empty() || s.status != "Ready") return;
        if (command == GunCommand::Reload) {
            if (s.type != GunType::Reaper) return;
            s.reload = true;
            s.shot = false; // a reload supersedes a pending empty-magazine command
        } else if (command == GunCommand::Damage) {
            s.damage = true; s.damageAt = Clock::now();
        } else {
            s.ammo = ammo; s.shot = true; s.shotAt = Clock::now();
        }
        changed_.notify_one();
    }
    std::string Status(int slot) const {
        if (slot < 0 || slot >= 2) return "Off";
        std::lock_guard lock(mutex_);
        return slots_[slot].status;
    }
    void Close() {
        {
            std::lock_guard lock(mutex_);
            if (closed_) return;
            closed_ = true; active_ = false;
            for (auto& s : slots_) { ++s.revision; s.ClearPending(); }
        }
        changed_.notify_one();
        if (worker_.joinable()) worker_.join();
    }

private:
    struct Slot {
        GunType type = GunType::Off;
        int port = 0;
        uint64_t revision = 1;
        bool shot = false, damage = false, reload = false;
        int ammo = -1;
        void ClearPending() { shot = damage = reload = false; }
        Clock::time_point shotAt{}, damageAt{};
        std::string problem, status = "Off";
    };
    struct Session {
        std::unique_ptr<SerialTransport> transport;
        GunType type = GunType::Off;
        int port = 0;
        uint64_t revision = 0;
        bool handoff = false;
        Clock::time_point shotAt{}, damageAt{}, lastWrite{};
        bool Write(GunCommand command, int ammo = -1) {
            const bool ok = transport->Write(EncodeGunCommand(type, command, ammo));
            lastWrite = Clock::now();
            return ok;
        }
    };
    // A quick pause/resume or a port swap can reopen the same physical gun
    // immediately after ZX. Its minimum command interval survives the handle.
    std::array<Clock::time_point, 257> reopenAt_{};
    void Disconnect(Session& session) {
        if (session.transport) {
            if (session.handoff) {
                const bool reaper = session.type == GunType::Reaper;
                if (reaper) std::this_thread::sleep_until(session.lastWrite + 100ms);
                session.Write(GunCommand::End);
                if (reaper) reopenAt_[session.port] = session.lastWrite + 100ms;
            }
            session.transport->Close(); session.transport.reset();
        }
        session.handoff = false;
        session.shotAt = session.damageAt = session.lastWrite = {};
    }
    bool Current(int slot, uint64_t revision) const {
        std::lock_guard lock(mutex_);
        return !closed_ && active_ && slots_[slot].revision == revision;
    }
    void SetStatus(int slot, uint64_t revision, std::string value) {
        std::lock_guard lock(mutex_);
        if (slots_[slot].revision == revision) slots_[slot].status = std::move(value);
    }
    // Coalesce bursts per port. Wait only when neither player can send, and
    // wake on new input or reconfiguration so a second gun never waits for
    // the first gun's cooldown. The gameplay thread never sleeps on serial I/O.
    bool NextBatch(const std::array<Session, 2>& sessions, std::array<std::optional<Slot>, 2>& batch, bool& active) {
        std::unique_lock lock(mutex_);
        while (!closed_) {
            const auto now = Clock::now();
            auto wake = Clock::time_point::max();
            for (int p = 0; p < 2; ++p) {
                auto& s = slots_[p];
                const auto& session = sessions[p];
                const bool changed = session.revision != s.revision;
                if (!changed && !s.shot && !s.reload && !s.damage) continue;
                if (changed && !session.transport && active_ && s.type != GunType::Off && s.problem.empty()) {
                    const auto& other = sessions[1-p];
                    if (other.transport && other.port == s.port) continue; // release before changing ownership
                    if (now < reopenAt_[s.port]) {
                        if (reopenAt_[s.port] < wake) wake = reopenAt_[s.port];
                        continue;
                    }
                }
                if (session.type == GunType::Reaper && session.handoff) {
                    const bool lockSlide = !changed && !s.reload && s.shot && s.ammo == 0;
                    const auto due = session.lastWrite + (lockSlide ? 110ms : 100ms);
                    if (now < due) {
                        if (due < wake) wake = due;
                        continue;
                    }
                }
                auto& d = batch[p].emplace(s);
                if (changed || s.type != GunType::Reaper) {
                    s.ClearPending();
                } else if (s.reload) {
                    s.reload = false;
                    d.shot = d.damage = false;
                } else if (s.shot && (s.ammo == 0 || !s.damage)) {
                    s.shot = false;
                    d.damage = false;
                } else {
                    s.damage = false;
                    d.shot = false;
                }
            }
            if (batch[0] || batch[1]) { active = active_; return true; }
            if (wake == Clock::time_point::max()) changed_.wait(lock);
            else changed_.wait_until(lock, wake);
        }
        return false;
    }
    void Run() {
        std::array<Session, 2> sessions;
        for (;;) {
            std::array<std::optional<Slot>, 2> batch;
            bool active = false;
            if (!NextBatch(sessions, batch, active)) break;
            for (int p = 0; p < 2; ++p) {
                if (!batch[p]) continue;
                const auto& d = *batch[p]; auto& session = sessions[p];
                if (session.revision != d.revision) {
                    // Separate handoff and open so both slots can release their
                    // old ports first, including when the two ports are swapped.
                    if (session.transport) { Disconnect(session); continue; }
                    session.revision = d.revision; session.type = d.type; session.port = d.port;
                    if (!d.problem.empty()) continue;
                    if (!active || d.type == GunType::Off) {
                        SetStatus(p, d.revision, d.type == GunType::Off ? "Off" : "Inactive");
                        continue;
                    }
                    SetStatus(p, d.revision, "Connecting");
                    session.transport = factory_();
                    if (!session.transport || !session.transport->Open(d.port, d.type == GunType::Reaper ? 115200 : 9600)) {
                        Disconnect(session); SetStatus(p, d.revision, "COM" + std::to_string(d.port) + " unavailable");
                        continue;
                    }
                    if (!Current(p, d.revision)) { Disconnect(session); continue; }
                    // Mark handoff before writing: even a partial start gets an End attempt.
                    session.handoff = true;
                    if (!session.Write(GunCommand::Begin)) {
                        Disconnect(session); SetStatus(p, d.revision, "Connection lost"); continue;
                    }
                    if (!Current(p, d.revision)) { Disconnect(session); continue; }
                    SetStatus(p, d.revision, "Ready");
                }
                if (!active || !session.transport || !session.handoff || !Current(p, d.revision)) continue;
                const auto now = Clock::now();
                if (d.type == GunType::Reaper) {
                    // Reload and empty are persistent state changes. A stale
                    // recoil pulse, in contrast, must never play back later.
                    bool ok = true;
                    if (d.reload) ok = session.Write(GunCommand::Reload);
                    else if (d.shot && (d.ammo == 0 || now - d.shotAt <= 150ms))
                        ok = session.Write(GunCommand::Shot, d.ammo);
                    else if (d.damage && now - d.damageAt <= 250ms)
                        ok = session.Write(GunCommand::Damage);
                    if (!ok) { Disconnect(session); SetStatus(p, d.revision, "Connection lost"); }
                    continue;
                }
                auto pulse = [&](bool pending, Clock::time_point queued, Clock::time_point& last, auto interval, GunCommand command) {
                    if (!pending || now - queued > 100ms || (last != Clock::time_point{} && now - last < interval)) return true;
                    if (!Current(p, d.revision)) return true;
                    if (!session.Write(command)) return false;
                    last = Clock::now(); return true;
                };
                if (!pulse(d.shot, d.shotAt, session.shotAt, 80ms, GunCommand::Shot) ||
                    !pulse(d.damage, d.damageAt, session.damageAt, 250ms, GunCommand::Damage)) {
                    Disconnect(session); SetStatus(p, d.revision, "Connection lost");
                }
            }
        }
        for (auto& session : sessions) Disconnect(session);
    }

    SerialTransportFactory factory_;
    mutable std::mutex mutex_;
    std::condition_variable changed_;
    std::array<Slot, 2> slots_;
    bool active_ = false, closed_ = false;
    std::thread worker_;
};

GunFeedback::GunFeedback(SerialTransportFactory factory) : impl_(std::make_unique<Impl>(std::move(factory))) {}
GunFeedback::~GunFeedback() = default;
bool GunFeedback::Configure(int slot, GunType type, int port) { return impl_->Configure(slot, type, port); }
void GunFeedback::SetActive(bool active) { impl_->SetActive(active); }
void GunFeedback::Shot(int slot, int ammo) { impl_->Pulse(slot, GunCommand::Shot, ammo); }
void GunFeedback::Reload(int slot) { impl_->Pulse(slot, GunCommand::Reload); }
void GunFeedback::Damage(int slot) { impl_->Pulse(slot, GunCommand::Damage); }
void GunFeedback::Stop() { impl_->SetActive(false); }
void GunFeedback::Close() { impl_->Close(); }
std::string GunFeedback::Status(int slot) const { return impl_->Status(slot); }

} // namespace input::feedback
