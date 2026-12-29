#include "apps/shell/music_desktop_session.h"
#include "apps/shell/widget_style_access.h"

#include "core/widget/widget_preferences_store.h"
#include "platform/windows/local_settings_file_store.h"
#include "platform/windows/music_desktop_controls.h"
#include "platform/windows/text_util.h"
#include "vendor/nlohmann/json.hpp"

#include <shobjidl.h>
#include <algorithm>
#include <set>
#include <utility>

namespace lume::shell {
namespace {

using Json = nlohmann::json;
using platform::windows::MusicDesktopControls;
using platform::windows::WidgetAction;

widget::Preferences WithStyle(widget::Preferences next, int style) {
    const int scale = std::clamp(widget::ScalePercent(next, MusicDesktopControls::StyleWidth(next.style),
        MusicDesktopControls::StyleHeight(next.style)), 80, 180);
    next.style = style;
    return widget::Scaled(next, scale, MusicDesktopControls::StyleWidth(style),
        MusicDesktopControls::StyleHeight(style), MusicDesktopControls::Limits);
}

struct Message {
    enum class Action { Snapshot, Enabled, Material, Scale, Style };
    Action action = Action::Snapshot;
    bool value = false;
    WidgetAction material = WidgetAction::Liquid;
    int scale = 100;
};

std::optional<Message> Parse(const std::wstring& input) {
    if (input.empty() || input.size() > 1024 || input.find(L'\0') != std::wstring::npos) return {};
    try {
        struct Invalid {};
        std::set<std::string> keys;
        const auto json = Json::parse(input.begin(), input.end(),
            [&](int depth, Json::parse_event_t event, Json& value) {
                if (depth > 1 || event == Json::parse_event_t::array_start ||
                    (event == Json::parse_event_t::object_start && depth != 0)) throw Invalid{};
                if (event == Json::parse_event_t::key &&
                    (!keys.insert(value.get<std::string>()).second || keys.size() > 4)) throw Invalid{};
                return true;
            });
        if (!json.is_object() || !json.contains("version") ||
            !json["version"].is_number_integer() || json["version"] != 1 ||
            !json.contains("scope") || json["scope"] != "music-desktop" ||
            !json.contains("action")) return {};
        if (json["action"] == "snapshot" && json.size() == 3) return Message{};
        if (json["action"] == "setEnabled" && json.size() == 4 &&
            json.contains("value") && json["value"].is_boolean())
            return Message{Message::Action::Enabled, json["value"].get<bool>()};
        if (json["action"] == "setScale" && json.size() == 4 && json.contains("value")) {
            const auto& value = json["value"];
            // At the 400 × 190 baseline the 320–720 DIP width bounds are limiting.
            if (!value.is_number_unsigned() || value < 80u || value > 180u) return {};
            Message message{Message::Action::Scale};
            message.scale = value.get<int>();
            return message;
        }
        if (json["action"] == "setStyle" && json.size() == 4 && json.contains("value")) {
            const auto& value = json["value"];
            if (!value.is_number_integer() || value < 1 || value > 4) return {};
            Message message{Message::Action::Style};
            message.scale = value.get<int>();
            return message;
        }
        if (json["action"] == "setMaterial" && json.size() == 4 && json.contains("value")) {
            const auto& value = json["value"];
            if (value == "none") return Message{Message::Action::Material, false, WidgetAction::Transparent};
            if (value == "liquid-glass") return Message{Message::Action::Material, false, WidgetAction::Liquid};
            if (value == "frosted-glass") return Message{Message::Action::Material, false, WidgetAction::Frosted};
            if (value == "acrylic") return Message{Message::Action::Material, false, WidgetAction::Acrylic};
        }
    } catch (...) {}
    return {};
}

struct Applying {
    bool& flag;
    explicit Applying(bool& value) : flag(value) { flag = true; }
    ~Applying() { flag = false; }
};

const char* LoadStatus(widget::LoadState state) {
    switch (state) {
    case widget::LoadState::Fresh: return "fresh";
    case widget::LoadState::Loaded: return "loaded";
    case widget::LoadState::Recovered: return "recovered";
    case widget::LoadState::Failed: return "failed";
    }
    return "failed";
}

std::wstring LoadCenterPath(settings::IFileStore& files, const std::string& path) {
    std::string text;
    if (path.empty() || !files.ReadBounded(path, 8192, text)) return {};
    const auto json = Json::parse(text, nullptr, false);
    if (!json.is_object()) return {};
    const auto version = json.find("version");
    const auto value = json.find("path");
    if (version == json.end() || !version->is_number_integer() || *version != 1 ||
        value == json.end() || !value->is_string()) return {};
    const auto wide = text::Wide(value->get<std::string>());
    if (wide.empty() || wide.size() > 32767 || wide.find(L'\0') != std::wstring::npos) return {};
    return wide;
}

bool SaveCenterPath(settings::IFileStore& files, const std::string& path, const std::wstring& value) {
    if (path.empty()) return true;
    if (value.empty()) {
        files.Remove(path);
        return true;
    }
    const auto utf8 = text::Utf8(value);
    if (utf8.empty()) return false;
    const auto text = Json{{"version", 1}, {"path", utf8}}.dump();
    const auto pending = path + ".tmp";
    if (files.Write(pending, text) && files.Rename(pending, path)) return true;
    files.Remove(pending);
    return false;
}

std::string BasenameUtf8(const std::wstring& path) {
    if (path.empty()) return {};
    const auto slash = path.find_last_of(L"\\/");
    const auto name = slash == std::wstring::npos ? path : path.substr(slash + 1);
    return text::Utf8(name);
}

std::optional<std::wstring> ChooseCenterImageFile(HWND owner) {
    IFileOpenDialog* dialog = nullptr;
    if (FAILED(CoCreateInstance(CLSID_FileOpenDialog, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&dialog))))
        return {};
    const COMDLG_FILTERSPEC filters[]{
        {L"图片文件", L"*.png;*.jpg;*.jpeg;*.bmp;*.gif;*.webp;*.tif;*.tiff;*.heic;*.heif"}};
    std::optional<std::wstring> chosen;
    if (SUCCEEDED(dialog->SetOptions(FOS_FILEMUSTEXIST | FOS_PATHMUSTEXIST | FOS_FORCEFILESYSTEM |
            FOS_DONTADDTORECENT | FOS_NOCHANGEDIR)) &&
        SUCCEEDED(dialog->SetFileTypes(1, filters)) &&
        SUCCEEDED(dialog->SetTitle(L"选择唱片中心图片")) &&
        SUCCEEDED(dialog->Show(owner))) {
        IShellItem* item = nullptr;
        if (SUCCEEDED(dialog->GetResult(&item))) {
            PWSTR path = nullptr;
            if (SUCCEEDED(item->GetDisplayName(SIGDN_FILESYSPATH, &path)) && path) {
                chosen = path;
                CoTaskMemFree(path);
            }
            item->Release();
        }
    }
    dialog->Release();
    return chosen;
}

} // namespace

struct MusicDesktopSession::Impl {
    Impl(HINSTANCE instance, MusicDesktopSessionOptions options, CommandHandler commandHandler,
         std::function<void()> openSettings)
        : options(std::move(options)), commandHandler(std::move(commandHandler)),
          openSettings(std::move(openSettings)),
          centerPath(this->options.path.empty() ? std::string{} : this->options.path + ".center"),
          store(this->options.files ? *this->options.files : localFiles, MusicDesktopControls::Limits),
          controls(instance, [this](const auto& command) {
              if (stopped || this->options.verification || !this->commandHandler) return;
              const auto callback = this->commandHandler;
              callback(command);
          }, [this](WidgetAction action, const auto& value) {
              Native(action, value);
              NotifyChanged();
          }, this->options.wake) {
        if (this->options.glassScope) controls.SetGlassScope(this->options.glassScope);
        // Choosing Standard explicitly also replaces any suspended vinyl
        // preference. Dragging the fallback player must not do that.
        controls.SetStyleSelectionHandler([this](int style) {
            Apply(WithStyle(prefs, style), true);
            NotifyChanged();
        });
        controls.SetCustomCenterHandlers(
            [this](HWND owner) {
                if (stopped || applying || !restored) return;
                ChooseCustomCenter(owner);
                NotifyChanged();
            },
            [this] {
                if (stopped || applying || !restored) return;
                ClearCustomCenter();
                NotifyChanged();
            },
            [this](const std::wstring& dropped) {
                if (stopped || applying || !restored) return;
                SetCustomCenterImage(dropped);
                NotifyChanged();
            });
        notifiedState = State();
    }

    ~Impl() {
        options.notify = {};
        Shutdown();
    }

    void NotifyChanged() {
        if (applying) return;
        const auto current = State();
        if (notifiedState == current) return;
        notifiedState = current;
        if (!options.notify) return;
        const auto callback = options.notify;
        try { callback(current); } catch (...) {}
    }

    bool Runtime(const widget::Preferences& value) noexcept {
        try {
            if (options.verification || !value.enabled) {
                controls.Hide();
                auto hidden = value;
                hidden.enabled = false;
                return controls.Configure(hidden);
            }
            if (!controls.Configure(value)) return false;
            if (controls.Visible() || controls.Show()) return true;
            controls.Hide();
        } catch (...) {}
        return false;
    }

    bool UpdateStyleAccess() {
        if (!member && MemberMusicStyle(prefs.style)) {
            suspended = prefs;
            prefs = WithStyle(prefs, 1);
        } else if (member && suspended) {
            prefs = *suspended;
            suspended.reset();
        } else return false;
        return true;
    }

    void SetMembership(bool active, std::function<void()> request) {
        requestMembership = std::move(request);
        member = active;
        if (stopped || !restored || !UpdateStyleAccess()) return;
        if (!Runtime(prefs)) {
            controls.Hide();
            error = "runtime";
        }
        NotifyChanged();
    }

    bool Restore() {
        if (stopped || applying) return false;
        if (restored) return restoreOk;
        Applying guard(applying);
        restored = true;
        error.clear();
        if (options.path.empty() || options.path.find('\0') != std::string::npos) {
            load = widget::LoadState::Failed;
            error = "path";
            return false;
        }
        try {
            const auto loaded = store.Load(options.path);
            prefs = loaded.value;
            load = loaded.state;
        } catch (...) {
            load = widget::LoadState::Failed;
        }
        if (load == widget::LoadState::Failed) error = "load";
        auto& files = options.files ? *options.files : localFiles;
        customCenterPath = LoadCenterPath(files, centerPath);
        controls.SetCustomCenterImage(customCenterPath);
        bool mediaOk = true;
        if (!options.verification && options.mediaControls) {
            mediaOk = SUCCEEDED(controls.EnableSystemMediaControls());
            if (!mediaOk && error.empty()) error = "smtc";
        }
        UpdateStyleAccess();
        const bool runtimeOk = Runtime(prefs);
        if (!runtimeOk) {
            controls.Hide();
            error = "runtime";
        }
        restoreOk = load != widget::LoadState::Failed && mediaOk && runtimeOk;
        return restoreOk;
    }

    bool Apply(widget::Preferences next, bool choosingStyle = false) {
        if (stopped || applying || !restored) return false;
        // Check the proposed style before configuring or saving it.
        if (!member && MemberMusicStyle(next.style)) {
            if (const auto request = requestMembership) request();
            return false;
        }
        Applying guard(applying);
        if (options.path.empty() || options.path.find('\0') != std::string::npos) {
            error = "path";
            return false;
        }
        const auto previous = prefs;
        if (!widget::Valid(next, MusicDesktopControls::Limits) || !Runtime(next)) {
            error = Runtime(previous) ? "runtime" : "rollback";
            return false;
        }
        if (!options.verification && next.enabled) next = controls.PreferredBounds();
        auto preferred = next;
        if (suspended && !choosingStyle) {
            // Keep the user's original vinyl geometry through sign-in, even if
            // moving or closing the free fallback writes preferences meanwhile.
            if (next.width == previous.width && next.height == previous.height) {
                preferred.style = suspended->style;
                preferred.width = suspended->width;
                preferred.height = suspended->height;
            } else preferred = WithStyle(next, suspended->style);
        }
        bool saved = false;
        try {
            saved = options.path.find('\0') == std::string::npos && store.Save(options.path, preferred);
        } catch (...) {}
        if (!saved) {
            error = Runtime(previous) ? "save" : "rollback";
            return false;
        }
        prefs = next;
        if (choosingStyle) suspended.reset();
        else if (suspended) suspended = preferred;
        load = widget::LoadState::Loaded;
        error.clear();
        return true;
    }

    void Native(WidgetAction action, const widget::Preferences& value) {
        if (stopped || applying || !restored) return;
        switch (action) {
        case WidgetAction::Settings:
            if (openSettings) {
                const auto callback = openSettings;
                try { callback(); } catch (...) { error = "settings"; }
            }
            return;
        case WidgetAction::Close:
        case WidgetAction::Bounds:
        case WidgetAction::Reset:
        case WidgetAction::Lock:
        case WidgetAction::Liquid:
        case WidgetAction::Frosted:
        case WidgetAction::Acrylic:
        case WidgetAction::Transparent:
            // The controls already applied the native action. prefs stays the
            // last committed value until persistence succeeds, for rollback.
            Apply(value);
            return;
        case WidgetAction::Refresh: return;
        case WidgetAction::Solid: return;
        case WidgetAction::Create:
            if (options.create) {
                const auto callback = options.create;
                try { callback(); } catch (...) {}
            }
            return;
        }
    }

    void SetMaterialSelectionHandler(NativeMaterialSelectionHandler handler) {
        materialSelection = std::move(handler);
        if (!materialSelection) { controls.SetMaterialSelectionHandler({}); return; }
        controls.SetMaterialSelectionHandler([this](WidgetAction material, HWND source) {
            if (stopped || applying || !restored) return;
            const auto request = materialSelection;
            if (request) request({NativeMaterialTarget::MusicDesktop, material == WidgetAction::Frosted,
                                  {}, source, material == WidgetAction::Acrylic,
                                  material == WidgetAction::Transparent});
        });
    }

    std::optional<std::wstring> HandleMaterialSelection(const NativeMaterialRequest& request) {
        if (stopped || applying || !restored || request.target != NativeMaterialTarget::MusicDesktop ||
            !request.id.empty() || !request.source || !IsWindow(request.source) ||
            controls.Handle() != request.source || !controls.Visible()) return {};
        auto next = prefs;
        next.transparent = request.transparent;
        next.frosted = !request.transparent && request.frosted && !request.acrylic;
        next.acrylic = !request.transparent && request.acrylic;
        const bool saved = Apply(next);
        return State(true, saved);
    }

    std::wstring SetCustomCenterImage(std::wstring path) {
        if (stopped || applying || !restored) return State(true, false);
        if (!path.empty() && !MusicDesktopControls::IsValidCustomCenterImage(path)) {
            error = "image";
            return State(true, false);
        }
        auto& files = options.files ? *options.files : localFiles;
        if (!SaveCenterPath(files, centerPath, path)) {
            error = "save";
            return State(true, false);
        }
        customCenterPath = std::move(path);
        controls.SetCustomCenterImage(customCenterPath);
        error.clear();
        return State(true, true);
    }

    std::wstring ChooseCustomCenter(HWND owner) {
        if (stopped || applying || !restored) return State(true, false);
        const auto chosen = options.pickCenterImage ? options.pickCenterImage(owner) : ChooseCenterImageFile(owner);
        if (!chosen) {
            if (error == "image") error.clear();
            return State(false, false);
        }
        return SetCustomCenterImage(*chosen);
    }

    std::wstring ClearCustomCenter() {
        return SetCustomCenterImage(L"");
    }

    std::wstring State(bool applied = false, bool saved = false) const {
        const bool registered = !stopped && controls.SystemMediaControlsEnabled();
        const bool mediaFailed = !stopped && !options.verification && options.mediaControls && restored &&
                                 FAILED(controls.SystemMediaResult());
        const char* mediaStatus = stopped ? "stopped" : !restored ? "not-restored" :
            options.verification ? "verification" : mediaFailed ? "failed" :
            registered ? "ready" : "inactive";
        const auto text = Json{
            {"version", 1}, {"type", "music-desktop-state"},
            {"enabled", prefs.enabled}, {"running", Running()}, {"stopped", stopped},
            {"locked", prefs.locked}, {"material", prefs.transparent ? "none" : prefs.acrylic ? "acrylic" : prefs.frosted ? "frosted-glass" : "liquid-glass"},
            {"width", prefs.width}, {"height", prefs.height},
            {"style", std::to_string(prefs.style)},
            {"customCenter", !customCenterPath.empty()},
            {"customCenterName", BasenameUtf8(customCenterPath)},
#ifdef LUME_SYSTEM_MEDIA_ONLY
            {"scale", std::clamp(widget::ScalePercent(prefs, MusicDesktopControls::StyleWidth(prefs.style),
                MusicDesktopControls::StyleHeight(prefs.style)), 80, 180)},
#endif
            {"loadStatus", restored ? LoadStatus(load) : "not-restored"},
            {"error", error.empty() && mediaFailed ? "smtc" : error},
            {"smtc", {{"registered", registered}, {"status", mediaStatus}}},
            {"result", applied ? "applied" : "snapshot"}, {"saved", saved}
        }.dump(-1, ' ', true);
        // Only fixed ASCII fields/enums and numbers (plus ASCII-escaped basename)
        // are exposed, never full paths, source URIs, metadata, HRESULTs or exception messages.
        return {text.begin(), text.end()};
    }

    std::optional<std::wstring> HandleMessage(const std::wstring& input) {
        const auto message = Parse(input);
        if (!message) return {};
        if (message->action == Message::Action::Snapshot) return State();
        if (stopped || applying) return {};
        if (!restored) {
            error = "not-restored";
            return State(true, false);
        }
        auto next = prefs;
        if (message->action == Message::Action::Enabled) next.enabled = message->value;
        else if (message->action == Message::Action::Scale) {
            constexpr auto limits = MusicDesktopControls::Limits;
            next = widget::Scaled(next, message->scale, MusicDesktopControls::StyleWidth(next.style),
                MusicDesktopControls::StyleHeight(next.style), limits);
        } else if (message->action == Message::Action::Style) {
            next = WithStyle(next, message->scale);
        } else {
            const auto request = materialSelection;
            if (request && controls.Visible()) {
                request({NativeMaterialTarget::MusicDesktop, message->material == WidgetAction::Frosted,
                         {}, controls.Handle(), message->material == WidgetAction::Acrylic,
                         message->material == WidgetAction::Transparent});
                return std::wstring{}; // The material dispatcher owns the reply.
            }
            next.transparent = message->material == WidgetAction::Transparent;
            next.frosted = message->material == WidgetAction::Frosted;
            next.acrylic = message->material == WidgetAction::Acrylic;
        }
        const bool saved = Apply(next, message->action == Message::Action::Style);
        return State(true, saved);
    }

    bool Running() const { return !stopped && controls.Visible(); }
    void Shutdown() {
        if (stopped) return;
        stopped = true;
        controls.Shutdown();
    }

    MusicDesktopSessionOptions options;
    CommandHandler commandHandler;
    std::function<void()> openSettings;
    NativeMaterialSelectionHandler materialSelection;
    std::string centerPath;
    std::wstring customCenterPath;
    platform::windows::LocalSettingsFileStore localFiles;
    widget::PreferencesStore store;
    widget::Preferences prefs = widget::Defaults(MusicDesktopControls::Limits);
    std::optional<widget::Preferences> suspended;
    std::function<void()> requestMembership;
    bool member = true; // Hosts without account integration retain their original policy.
    widget::LoadState load = widget::LoadState::Fresh;
    bool stopped = false, applying = false, restored = false, restoreOk = false;
    std::string error;
    std::wstring notifiedState;
    MusicDesktopControls controls;
};

MusicDesktopSession::MusicDesktopSession(HINSTANCE instance, MusicDesktopSessionOptions options,
    CommandHandler commandHandler, std::function<void()> openSettings)
    : impl_(std::make_unique<Impl>(instance, std::move(options),
        std::move(commandHandler), std::move(openSettings))) {}
MusicDesktopSession::~MusicDesktopSession() = default;
HWND MusicDesktopSession::Handle() const { return impl_->controls.Handle(); }
void MusicDesktopSession::SetGlassScope(std::uint32_t scope) { impl_->controls.SetGlassScope(scope); }
void MusicDesktopSession::SetMaterialSelectionHandler(NativeMaterialSelectionHandler handler) { impl_->SetMaterialSelectionHandler(std::move(handler)); }
std::optional<std::wstring> MusicDesktopSession::HandleMaterialSelection(const NativeMaterialRequest& request) {
    auto result = impl_->HandleMaterialSelection(request);
    if (result) impl_->NotifyChanged();
    return result;
}
bool MusicDesktopSession::Restore() {
    const bool ok = impl_->Restore();
    impl_->NotifyChanged();
    return ok;
}
void MusicDesktopSession::SetMembership(bool member, std::function<void()> requestMembership) {
    impl_->SetMembership(member, std::move(requestMembership));
}
void MusicDesktopSession::Update(const music::MusicSnapshot& snapshot, bool external,
                                 platform::windows::MusicDesktopCapabilities capabilities, std::wstring lyric) {
    if (!impl_->stopped) {
        impl_->controls.SetExternal(external, capabilities);
        impl_->controls.Update(snapshot, std::move(lyric));
        impl_->NotifyChanged();
    }
}
std::wstring MusicDesktopSession::ResetAppearance() {
    auto next = widget::DefaultAppearance(impl_->prefs, MusicDesktopControls::Limits);
    next.style = impl_->prefs.style;
    next.width = MusicDesktopControls::StyleWidth(next.style);
    next.height = MusicDesktopControls::StyleHeight(next.style);
    const bool saved = impl_->Apply(next);
    auto result = impl_->State(true, saved);
    impl_->NotifyChanged();
    return result;
}
std::optional<std::wstring> MusicDesktopSession::HandleMessage(const std::wstring& message) {
    auto result = impl_->HandleMessage(message);
    if (result) impl_->NotifyChanged();
    return result;
}
std::wstring MusicDesktopSession::ChooseCustomCenter(HWND owner) {
    auto result = impl_->ChooseCustomCenter(owner);
    impl_->NotifyChanged();
    return result;
}
std::wstring MusicDesktopSession::ClearCustomCenter() {
    auto result = impl_->ClearCustomCenter();
    impl_->NotifyChanged();
    return result;
}
std::wstring MusicDesktopSession::SetCustomCenterImage(std::wstring path) {
    auto result = impl_->SetCustomCenterImage(std::move(path));
    impl_->NotifyChanged();
    return result;
}
std::wstring MusicDesktopSession::State() const { return impl_->State(); }
bool MusicDesktopSession::Enabled() const { return impl_->prefs.enabled; }
bool MusicDesktopSession::Running() const { return impl_->Running(); }
void MusicDesktopSession::Shutdown() {
    impl_->Shutdown();
    impl_->NotifyChanged();
}

} // namespace lume::shell
