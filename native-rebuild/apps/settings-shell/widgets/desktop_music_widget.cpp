#include "apps/settings-shell/widgets/desktop_music_widget.h"

namespace lume::remake {
namespace {
shell::MusicDesktopSessionOptions MusicOptions(std::string path, DesktopMusicWidget::Notify notify,
        std::function<void()> create) {
    shell::MusicDesktopSessionOptions options;
    options.path = std::move(path);
    // The player being shown already owns the Windows transport controls.
    options.mediaControls = false;
    options.create = std::move(create);
    options.notify = [notify = std::move(notify)](const std::wstring& state) {
        if (notify) notify(state, false);
    };
    return options;
}
} // namespace

DesktopMusicWidget::DesktopMusicWidget(HINSTANCE instance, std::string path, Notify notify,
        std::function<void()> openSettings, shell::MusicDesktopSession::CommandHandler control)
    : session_(instance, MusicOptions(std::move(path), std::move(notify),
        [this] { if (create_) create_(); }), std::move(control), std::move(openSettings)) {}

std::optional<std::wstring> DesktopMusicWidget::HandlePage(ui::PageCommand command, HWND owner) {
    switch (command) {
    case ui::PageCommand::Ready: return State();
    case ui::PageCommand::WidgetResetAppearance: return session_.ResetAppearance();
    case ui::PageCommand::MusicStyleStandard:
        return session_.HandleMessage(LR"({"version":1,"scope":"music-desktop","action":"setStyle","value":1})");
    case ui::PageCommand::MusicStyleVinyl:
        return session_.HandleMessage(LR"({"version":1,"scope":"music-desktop","action":"setStyle","value":2})");
    case ui::PageCommand::MusicStyleVinylCompact:
        return session_.HandleMessage(LR"({"version":1,"scope":"music-desktop","action":"setStyle","value":3})");
    case ui::PageCommand::MusicStyleVinylCustom:
        return session_.HandleMessage(LR"({"version":1,"scope":"music-desktop","action":"setStyle","value":4})");
    case ui::PageCommand::MusicCustomCenterChoose:
        return session_.ChooseCustomCenter(owner);
    case ui::PageCommand::MusicCustomCenterClear:
        return session_.ClearCustomCenter();
    case ui::PageCommand::MusicWidgetEnable:
        return session_.HandleMessage(LR"({"version":1,"scope":"music-desktop","action":"setEnabled","value":true})");
    case ui::PageCommand::MusicWidgetDisable:
        return session_.HandleMessage(LR"({"version":1,"scope":"music-desktop","action":"setEnabled","value":false})");
    default: return {};
    }
}

std::optional<std::wstring> DesktopMusicWidget::SetMaterial(std::string material) {
    if (material != "none" && material != "liquid-glass" && material != "frosted-glass") return {};
    return session_.HandleMessage(LR"({"version":1,"scope":"music-desktop","action":"setMaterial","value":")" +
        std::wstring(material.begin(), material.end()) + LR"("})");
}

std::optional<std::wstring> DesktopMusicWidget::SetScale(int scale) {
    return session_.HandleMessage(LR"({"version":1,"scope":"music-desktop","action":"setScale","value":)" +
        std::to_wstring(scale) + L"}");
}
} // namespace lume::remake
