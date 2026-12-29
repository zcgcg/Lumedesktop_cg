#pragma once
#include "apps/shell/material_selection_request.h"
#include "apps/shell/music_desktop_session.h"

#include <utility>

namespace lume::remake {

// WidgetInstances owns the group switch, selection and slot persistence.
// The existing music session owns its window and individual preferences.
class DesktopMusicWidget final {
public:
    using Notify = std::function<void(const std::wstring&, bool)>;
    DesktopMusicWidget(HINSTANCE, std::string path, Notify, std::function<void()> openSettings,
        shell::MusicDesktopSession::CommandHandler control);

    bool Restore() { return session_.Restore(); }
    void SetMembership(bool member, std::function<void()> request) {
        session_.SetMembership(member, std::move(request));
    }
    void Shutdown() { session_.Shutdown(); }
    HWND Handle() const { return session_.Handle(); }
    bool Enabled() const { return session_.Enabled(); }
    bool Running() const { return session_.Running(); }
    std::wstring State() const { return session_.State(); }
    std::optional<std::wstring> HandlePage(ui::PageCommand, HWND owner = nullptr);
    std::optional<std::wstring> SetMaterial(std::string);
    std::optional<std::wstring> SetScale(int);
    void SetCreateHandler(std::function<void()> handler) { create_ = std::move(handler); }
    void SetGlassScope(std::uint32_t scope) { session_.SetGlassScope(scope); }
    // Music handles material commands in its own native menu.
    void SetMaterialSelectionHandler(shell::MaterialSelectionHandler) {}
    void Update(const music::MusicSnapshot& snapshot, std::wstring lyric,
                platform::windows::MusicDesktopCapabilities capabilities) {
        session_.Update(snapshot, true, capabilities, std::move(lyric));
    }

private:
    std::function<void()> create_;
    shell::MusicDesktopSession session_;
};
} // namespace lume::remake
