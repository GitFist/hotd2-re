#pragma once

#include <string>
#include <vector>

#include "play/display_menu.h"

namespace play {

class UpdatePrompt {
public:
    enum class Action { None, Later, Download, Install, InstallArm64 };

    // offerArm64 adds an explicit switch from an emulated x64 client to the native ARM64 build.
    void Open(const std::string& currentVersion, bool offerArm64 = false);
    void Close() { open_ = false; }
    bool IsOpen() const { return open_; }
    void ShowError(const std::string& message);
    Action Update(const MenuInput& in);
    void ModernHud(game::WorldHud& hud) const;

private:
    int ChoiceCount() const;

    bool open_ = false, firstInput_ = false, offerArm64_ = false;
    int cursor_ = 0;
    std::string version_;
    std::vector<std::string> errorLines_;
    game::MenuPointerFocus pointer_;
};

}  // namespace play
