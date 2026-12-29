#include "apps/settings-shell/widgets/desktop_widget_page.h"

#include "apps/settings-shell/material/material_settings.h"
#include "apps/settings-shell/widgets/desktop_widget_controller.h"
#include "core/calendar/calendar_date.h"
#include "core/calendar/calendar_types.h"
#include "core/countdown/countdown_event.h"
#include "core/widget/widget_preferences.h"
#include "vendor/nlohmann/json.hpp"

#include <algorithm>
#include <cmath>
#include <iterator>
#include <utility>

namespace lume::remake {
namespace {
using C = lume::ui::PageCommand;
using Widget = DesktopWidgetComponent;
using Json = nlohmann::json;
using labels::Text;

constexpr Text Instances{L"组件实例", L"元件執行個體", L"Widget instance"};
constexpr Text Appearance{L"外观", L"外觀", L"Appearance"};
constexpr Text Style{L"样式", L"樣式", L"Style"};
constexpr Text Styles[]{
    {L"样式一", L"樣式一", L"Style 1"}, {L"样式二", L"樣式二", L"Style 2"},
    {L"样式三", L"樣式三", L"Style 3"}, {L"样式四", L"樣式四", L"Style 4"},
    {L"样式五", L"樣式五", L"Style 5"}, {L"样式六", L"樣式六", L"Style 6"},
    {L"样式七", L"樣式七", L"Style 7"}};
constexpr Text Material{L"材质", L"材質", L"Material"};
constexpr Text Size{L"大小", L"大小", L"Size"};
constexpr Text Color{L"组件颜色", L"元件顏色", L"Widget color"};
constexpr Text PanelColor{L"背景基础色", L"背景基礎色", L"Background color"};
constexpr Text Corner{L"外观圆角", L"外觀圓角", L"Corner radius"};
constexpr Text LoadError{L"无法读取组件设置，原文件已保留。", L"無法讀取元件設定，原始檔案已保留。",
    L"Could not read widget settings. The existing file was preserved."};

C Offset(C first, int index) {
    return static_cast<C>(static_cast<int>(first) + index);
}

std::wstring Percent(int value) { return std::to_wstring(value) + L"%"; }
std::wstring Dips(int value) { return std::to_wstring(value) + L" DIP"; }
std::wstring Number(int value) { return std::to_wstring(value); }
std::wstring Seconds(int value) { return Number(value) + L" 秒"; }
std::wstring SecondsEn(int value) { return Number(value) + L" s"; }
std::wstring Minutes(int value) { return Number(value) + L" 分钟"; }
std::wstring MinutesTw(int value) { return Number(value) + L" 分鐘"; }
std::wstring MinutesEn(int value) { return Number(value) + L" min"; }

std::wstring Wide(const std::string& text) {
    if (text.empty()) return {};
    const int length = static_cast<int>(text.size());
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), length, nullptr, 0);
    std::wstring result(static_cast<std::size_t>(size), L'\0');
    if (size) MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, text.data(), length, result.data(), size);
    return result;
}

struct Option {
    const char* key;
    Text label;
    C command;
};
} // namespace

bool DesktopWidgetPage::Commit(bool ok) {
    SetError(!ok);
    if (ok) RebuildAfterCommit();
    return ok;
}

bool DesktopWidgetPage::Apply(Command command) {
    if (component_ == Widget::Music && controller_.BlockedMusicStyle(command)) return Commit(true);
    return Commit(controller_.Apply(component_, command));
}

bool DesktopWidgetPage::Drag(HWND hwnd, PageBounds b, float x, float y, bool finish) {
    const bool handled = SettingsPage::Drag(hwnd, b, x, y, finish);
    if (handled && finish) Refresh(language_);
    return handled;
}

labels::Text DesktopWidgetPage::Error() const {
    if (*status_.simplified) return status_;
    if (*rows_.Error().simplified) return labels::SettingsSaveFailed;
    return labels::Empty;
}

labels::Text DesktopWidgetPage::Caption(std::wstring value) {
    const auto* text = captions_.emplace_back(std::move(value)).c_str();
    return {text, text, text};
}

// A builder only lives for one snapshot. Callbacks retain the page and the command,
// never a reference to the snapshot or a temporary list of options.
struct DesktopWidgetPage::Builder {
    DesktopWidgetPage& page;
    SettingsRows& rows;
    const Json& state;
    const Json& settings;
    std::string style;

    const wchar_t* Tr(Text text) const { return text.For(page.language_); }

    void Group(Text title, C reset) {
        rows.Group(title, [owner = &page, reset] { return owner->Apply(reset); });
    }

    void Action(Text label, C command) {
        rows.Action(label, [owner = &page, command](int) { return owner->Apply(command); });
    }

    void Switch(Text label, const char* key, C on, C off) {
        rows.Switch(label, settings.value(key, false), [owner = &page, on, off](int value) {
            return owner->Apply(value ? on : off);
        });
    }

    void Slider(Text label, C first, int low, int high, int value, SettingsRows::Readout readout = nullptr) {
        rows.Slider(label, labels::Empty, labels::Empty, low, high, 1, std::clamp(value, low, high),
            [owner = &page, first, low](int v) { return owner->Apply(Offset(first, v - low)); }, readout);
    }

    void Choice(Text label, const std::string& value, const std::vector<Option>& options) {
        std::vector<std::wstring> names;
        std::vector<C> commands;
        int selected = 0;
        for (const auto& option : options) {
            if (option.key == value) selected = static_cast<int>(names.size());
            names.emplace_back(Tr(option.label));
            if (DesktopWidgetController::MemberMusicStyle(option.command)) names.back() += L"  VIP";
            commands.push_back(option.command);
        }
        rows.Choice(label, std::move(names), selected,
            [owner = &page, commands = std::move(commands)](int index) {
                return static_cast<std::size_t>(index) < commands.size() && owner->Apply(commands[index]);
            });
    }

    void Instance(C first, C last) {
        const int count = std::clamp(state.value("instances", 1), 1, static_cast<int>(last) - static_cast<int>(first) + 1);
        if (count < 2) return;
        std::vector<std::wstring> names;
        for (int i = 1; i <= count; ++i)
            names.push_back(std::wstring(Tr(WidgetTitle(page.component_))) + L" " + std::to_wstring(i));
        rows.Choice(Instances, std::move(names), std::clamp(state.value("instance", 1), 1, count) - 1,
            [owner = &page, first](int index) {
                if (owner->component_ == Widget::Music)
                    return owner->Commit(owner->controller_.SelectMusicInstance(index + 1));
                return owner->Apply(Offset(first, index));
            });
    }

    void NumberedStyles(std::initializer_list<C> commands) {
        std::vector<std::wstring> names;
        int selected = 0;
        for (std::size_t i = 0; i < commands.size(); ++i) {
            if (style == std::to_string(i + 1)) selected = static_cast<int>(i);
            names.emplace_back(Tr(Styles[i]));
        }
        rows.Choice(Style, std::move(names), selected,
            [owner = &page, options = std::vector<C>(commands)](int index) {
                return static_cast<std::size_t>(index) < options.size() && owner->Apply(options[index]);
            });
    }

    void Surface(C none, C liquid, C frosted, C solid = C::Ready) {
        std::vector<Option> materials{
            {"none", {L"无", L"無", L"None"}, none},
            {"liquid-glass", {L"液态玻璃", L"液態玻璃", L"Liquid glass"}, liquid},
            {"frosted-glass", {L"磨砂玻璃", L"磨砂玻璃", L"Frosted glass"}, frosted}};
        if (solid != C::Ready) materials.push_back({"solid", {L"普通", L"一般", L"Solid"}, solid});
        const auto material = settings.value("material", "liquid-glass");
        Choice(Material, material == "acrylic" ? "liquid-glass" : material, materials);
    }

    void SizeRow(C first, int width = 400, int height = 190) {
        widget::Preferences bounds;
        bounds.width = settings.value("width", width);
        bounds.height = settings.value("height", height);
        // The calendar board preserves its custom aspect ratio and scales by width.
        const auto percent = height ? widget::ScalePercent(bounds, width, height) : widget::ScalePercent(bounds, width);
        Slider(Size, first, widget::MinScalePercent, widget::MaxScalePercent, percent, Percent);
    }

    void CornerRadius() {
        const auto scope = page.controller_.GlassScope(page.component_);
        rows.Group(Corner, [owner = &page, scope] {
            return owner->Commit(owner->materials_.SaveCornerRadius(scope, std::nullopt));
        });
        const auto radius = std::lround(page.materials_.CornerRadius(scope, 22.f));
        rows.Slider(Corner, labels::Empty, labels::Empty, 0, 48, 1, static_cast<int>(radius),
            [owner = &page, scope](int value) {
                return owner->Commit(owner->materials_.SaveCornerRadius(scope, static_cast<float>(value)));
            }, Dips);
    }

    void Build();
    void Calendar();
    void Spectrum();
    void Music();
    void Pomodoro();
    void Moments();
    void Countdown();
    void Organizer();
};

void DesktopWidgetPage::Build() {
    captions_.clear();
    status_ = LoadError;
    if (!controller_.Ready(component_)) controller_.Prepare(component_);
    if (!controller_.Ready(component_)) return;
    const auto state = controller_.State(component_);
    if (!state.is_object() || state.empty()) return;
    if (component_ == Widget::Calendar && (!state.contains("calendar") || !state.at("calendar").is_object())) return;
    if (component_ == Widget::Moments && (!state.contains("items") || !state.at("items").is_array())) return;
    const auto& settings = component_ == Widget::Calendar ? state.at("calendar") : state;
    if (settings.contains("style") && !settings.at("style").is_string()) return;
    const auto error = state.value("error", "");
    if (state.value("loadStatus", "") == "failed" || error == "load") return;
    status_ = labels::Empty;
    if (error == "runtime" || error == "layer" || error == "rollback") {
        status_ = {L"无法显示组件，请重新启用。", L"無法顯示元件，請重新啟用。", L"Could not show the widget. Try enabling it again."};
    } else if (!error.empty()) {
        status_ = labels::SettingsSaveFailed;
    } else if (component_ == Widget::Weather && settings.value("running", false) &&
        !settings.value("loading", false) && !settings.value("weatherError", "").empty()) {
        status_ = {L"无法获取天气，请检查位置和网络。", L"無法取得天氣，請檢查位置和網路。",
            L"Weather unavailable. Check the location and network."};
    }
    rows_.Group(WidgetTitle(component_), [this] {
        return Commit(!controller_.Enabled(component_) || controller_.Toggle(component_, false));
    });
    rows_.Switch({L"在桌面显示", L"在桌面顯示", L"Show on desktop"}, settings.value("enabled", false),
        [this](int on) { return Commit(controller_.Toggle(component_, on != 0)); });
    Builder{*this, rows_, state, settings, settings.value("style", std::string{"1"})}.Build();
}

void DesktopWidgetPage::Builder::Build() {
    switch (page.component_) {
    case Widget::Time: break; // Time has its own page.
    case Widget::Calendar: Calendar(); break;
    case Widget::Weather:
        Instance(C::WeatherInstanceFirst, C::WeatherInstanceLast);
        rows.Disclosure({L"设置天气位置", L"設定天氣位置", L"Set weather location"}, page.openLocation_);
        if (settings.value("running", false) && !settings.value("needsLocation", false))
            Action({L"刷新天气", L"重新整理天氣", L"Refresh weather"}, C::WeatherRefresh);
        Group(Appearance, C::WidgetResetAppearance);
        Choice(Style,style,{{"1",Styles[0],C::WeatherStyle1},{"2",Styles[1],C::WeatherStyle2},
            {"3",Styles[2],C::WeatherStyle3},{"5",{L"降水趋势",L"降水趨勢",L"Precipitation"},C::WeatherRainfall}});
        Surface(C::WeatherMaterialNone, C::WeatherLiquidGlass, C::WeatherFrostedGlass);
        SizeRow(C::WeatherScaleFirst);
        CornerRadius();
        break;
    case Widget::TodayTodo:
        Instance(C::TodayTodoInstanceFirst, C::TodayTodoInstanceLast);
        Group(Appearance, C::WidgetResetAppearance);
        Surface(C::TodayTodoMaterialNone, C::TodayTodoLiquidGlass, C::TodayTodoFrostedGlass, C::TodayTodoSolid);
        SizeRow(C::TodayTodoScaleFirst);
        Action({L"基础色", L"基礎色", L"Base color"}, C::TodayTodoTextColor);
        if (settings.value("material", "") == "solid") Action(PanelColor, C::TodayTodoColor);
        CornerRadius();
        break;
    case Widget::Almanac:
        Instance(C::AlmanacInstanceFirst, C::AlmanacInstanceLast);
        Group(Appearance, C::WidgetResetAppearance);
        Surface(C::AlmanacMaterialNone, C::AlmanacLiquidGlass, C::AlmanacFrostedGlass);
        SizeRow(C::AlmanacScaleFirst);
        CornerRadius();
        break;
    case Widget::Performance:
        Instance(C::PerformanceInstanceFirst, C::PerformanceInstanceLast);
        Group(Appearance, C::WidgetResetAppearance);
        NumberedStyles({C::PerformanceStyle1, C::PerformanceStyle2, C::PerformanceStyle3});
        Surface(C::PerformanceMaterialNone, C::PerformanceLiquidGlass, C::PerformanceFrostedGlass);
        SizeRow(C::PerformanceScaleFirst, style == "3" ? 190 : 400);
        if (style == "2" || style == "3") Action({L"基础色", L"基礎色", L"Base color"}, C::PerformanceColor);
        CornerRadius();
        break;
    case Widget::Music: Music(); break;
    case Widget::Spectrum: Spectrum(); break;
    case Widget::Pomodoro: Pomodoro(); break;
    case Widget::Moments: Moments(); break;
    case Widget::Countdown: Countdown(); break;
    case Widget::Organizer: Organizer(); break;
    }
}

void DesktopWidgetPage::Builder::Calendar() {
    Instance(C::CalendarInstanceFirst, C::CalendarInstanceLast);
    Group(Appearance, C::CalendarResetAppearance);
    const auto theme = settings.value("theme", "spacious");
    Choice(Style, theme, {
        {"spacious", Styles[0], C::CalendarSpacious}, {"split", Styles[1], C::CalendarSplit},
        {"island", Styles[2], C::CalendarIsland}, {"tile", Styles[3], C::CalendarTile},
        {"grid", Styles[4], C::CalendarGrid}, {"countdown", Styles[5], C::CalendarCountdown},
        {"remaining", Styles[6], C::CalendarRemaining},
        {"progress",{L"日期进度",L"日期進度",L"Date progress"},C::CalendarProgress}});
    Surface(C::CalendarMaterialNone, C::CalendarLiquidGlass, C::CalendarFrostedGlass, C::CalendarSolid);
    const auto parsed = calendar::ParseTheme(theme).value_or(calendar::Theme::Spacious);
    SizeRow(C::CalendarScaleFirst, calendar::IsSquare(parsed) ? 190 : 400);
    Action({L"基础色", L"基礎色", L"Base color"}, C::CalendarTextColor);
    Action({L"强调色", L"強調色", L"Accent color"}, C::CalendarHighlightColor);
    if (settings.value("material", "") == "solid") Action(PanelColor, C::CalendarPanelColor);
    CornerRadius();
}

void DesktopWidgetPage::Builder::Music() {
    Instance(C::MusicWidgetInstanceFirst, C::MusicWidgetInstanceLast);
    rows.Group(Appearance, [owner = &page] {
        return owner->Commit(owner->controller_.SetMusicScale(100));
    });
    Choice(Style,style,{{"1",{L"标准",L"標準",L"Standard"},C::MusicStyleStandard},
        {"2",{L"黑胶唱片",L"黑膠唱片",L"Vinyl"},C::MusicStyleVinyl},
        {"3",{L"横版唱片",L"橫版唱片",L"Wide vinyl"},C::MusicStyleVinylCompact},
        {"4",{L"自定义唱片",L"自訂唱片",L"Custom vinyl"},C::MusicStyleVinylCustom}});
    const auto material = settings.value("material", "liquid-glass");
    const int materialIndex = material == "none" ? 0 : material == "frosted-glass" ? 2 : 1;
    rows.Choice(Material, {Tr({L"无", L"無", L"None"}),
        Tr({L"液态玻璃", L"液態玻璃", L"Liquid glass"}),
        Tr({L"磨砂玻璃", L"磨砂玻璃", L"Frosted glass"})},
        materialIndex, [owner = &page](int index) {
            const char* next = index == 0 ? "none" : index == 2 ? "frosted-glass" : "liquid-glass";
            return owner->Commit(owner->controller_.SetMusicMaterial(next));
        });
    rows.Slider(Size, labels::Empty, labels::Empty, 80, 180, 1, std::clamp(settings.value("scale", 100), 80, 180),
        [owner = &page](int value) { return owner->Commit(owner->controller_.SetMusicScale(value)); }, Percent);
    if (style == "4") {
        const bool hasCustom = settings.value("customCenter", false);
        const auto name = Wide(settings.value("customCenterName", ""));
        rows.Group(hasCustom && !name.empty()
            ? page.Caption(std::wstring(Tr({L"唱片中心图片", L"唱片中心圖片", L"Disc center image"})) + L"  ·  " + name)
            : Text{L"唱片中心图片", L"唱片中心圖片", L"Disc center image"});
        Action(hasCustom
            ? Text{L"更换唱片图片…", L"更換唱片圖片…", L"Change disc image…"}
            : Text{L"选择唱片图片…", L"選擇唱片圖片…", L"Choose disc image…"}, C::MusicCustomCenterChoose);
        if (hasCustom)
            Action({L"恢复默认封面", L"恢復預設封面", L"Reset disc image"}, C::MusicCustomCenterClear);
    }
    CornerRadius();
}

void DesktopWidgetPage::Builder::Spectrum() {
    Instance(C::SpectrumInstanceFirst, C::SpectrumInstanceLast);
    Group(Appearance, C::WidgetResetAppearance);
    Choice(Style, style, {{"pulse", Styles[0], C::SpectrumStylePulse},
        {"blocks", Styles[1], C::SpectrumStyleBlocks}, {"waves", Styles[2], C::SpectrumStyleWaves}});
    Surface(C::SpectrumMaterialNone, C::SpectrumLiquidGlass, C::SpectrumFrostedGlass);
    Slider(Size, C::SpectrumSizeFirst, 50, 300, settings.value("scale", 100), Percent);
    const bool pulse = style == "pulse", waves = style == "waves";
    const auto bars = settings.value(style, Json::object());
    Slider({L"线条宽度", L"線條寬度", L"Bar width"}, pulse ? C::SpectrumPulseBarWidthFirst :
        waves ? C::SpectrumWavesBarWidthFirst : C::SpectrumBarWidthFirst, 2, 24, bars.value("barWidth", 9), Dips);
    Slider({L"线条间距", L"線條間距", L"Bar spacing"}, pulse ? C::SpectrumPulseBarGapFirst :
        waves ? C::SpectrumWavesBarGapFirst : C::SpectrumBarGapFirst, 0, 12, bars.value("barGap", 3), Dips);
    if (style == "blocks") Action(Color, C::SpectrumColor);
    Action({L"恢复当前样式默认设置", L"還原目前樣式預設值", L"Restore defaults for this style"}, C::SpectrumReset);
}

void DesktopWidgetPage::Builder::Moments() {
    Instance(C::MomentsInstanceFirst, C::MomentsInstanceLast);
    const auto& items = settings.at("items");
    const auto count = static_cast<int>(items.size());
    rows.Group(page.Caption(std::wstring(Tr({L"照片和视频", L"相片和影片", L"Photos and videos"})) +
        L"  " + Number(count) + L" / 60"));
    if (count < 60)
        Action({L"添加照片或视频…", L"加入相片或影片…", L"Add photos or videos…"}, C::MomentsAdd);
    if (count > 0) Action({L"全部移除", L"全部移除", L"Remove all"}, C::MomentsClear);
    Group({L"轮播", L"輪播", L"Slideshow"}, C::MomentsResetSlideshow);
    Slider({L"每张照片停留", L"每張相片停留", L"Time per photo"}, C::MomentsIntervalFirst,
        3, 600, settings.value("interval", 8), page.language_ == "en" ? SecondsEn : Seconds);
    Switch({L"随机顺序", L"隨機順序", L"Shuffle"}, "shuffle", C::MomentsShuffleOn, C::MomentsShuffleOff);
    Group(Appearance, C::WidgetResetAppearance);
    NumberedStyles({C::MomentsStyleFirst, C::MomentsStyleLast});
    Surface(C::MomentsMaterialNone, C::MomentsLiquidGlass, C::MomentsFrostedGlass);
    SizeRow(C::MomentsScaleFirst, style == "2" ? 190 : 400);
    CornerRadius();
    if (count == 0) return;
    rows.Group({L"从轮播中移除", L"從輪播中移除", L"Remove from slideshow"});
    for (int index = 0; index < count; ++index) {
        const auto& item = items.at(index);
        const auto label = item.value("video", false) ? Tr({L"移除视频", L"移除影片", L"Remove video"}) :
            Tr({L"移除照片", L"移除相片", L"Remove photo"});
        Action(page.Caption(std::wstring(label) + L" · " + Wide(item.value("name", ""))),
            Offset(C::MomentsRemoveFirst, index));
    }
}

void DesktopWidgetPage::Builder::Pomodoro() {
    Instance(C::PomodoroInstanceFirst, C::PomodoroInstanceLast);
    constexpr Text focus{L"专注", L"專注", L"Focus"};
    constexpr Text shortBreak{L"短休息", L"短休息", L"Short break"};
    constexpr Text longBreak{L"长休息", L"長休息", L"Long break"};
    if (settings.value("running", false)) {
        const auto phase = settings.value("phase", "focus");
        std::wstring summary = Tr(phase == "focus" ? focus : phase == "shortBreak" ? shortBreak : longBreak);
        summary += L"  " + Number(settings.value("round", 1)) + L" / " + Number(settings.value("rounds", 4));
        summary += Tr({L"  ·  今日完成 ", L"  ·  今日完成 ", L"  ·  Completed today: "});
        summary += Number(settings.value("completed", 0));
        rows.Group(page.Caption(std::move(summary)));
        Action(settings.value("timing", false) ? Text{L"暂停", L"暫停", L"Pause"} :
            Text{L"开始", L"開始", L"Start"}, C::PomodoroToggle);
        Action({L"跳过这一段", L"跳過這一段", L"Skip this phase"}, C::PomodoroSkip);
        Action({L"重置计时", L"重設計時", L"Reset timer"}, C::PomodoroRestart);
    }
    Group({L"时长", L"時長", L"Duration"}, C::PomodoroResetDuration);
    const auto minutes = page.language_ == "en" ? MinutesEn : page.language_ == "zh-TW" ? MinutesTw : Minutes;
    Slider(focus, C::PomodoroFocusFirst, 1, 120, settings.value("focus", 25), minutes);
    Slider(shortBreak, C::PomodoroShortBreakFirst, 1, 60, settings.value("shortBreak", 5), minutes);
    Slider(longBreak, C::PomodoroLongBreakFirst, 1, 60, settings.value("longBreak", 15), minutes);
    Slider({L"长休息前的专注次数", L"長休息前的專注次數", L"Rounds per long break"},
        C::PomodoroRoundsFirst, 2, 8, settings.value("rounds", 4), Number);
    Switch({L"自动开始下一段", L"自動開始下一段", L"Automatically start the next phase"},
        "autoStart", C::PomodoroAutoStartOn, C::PomodoroAutoStartOff);
    Switch({L"结束时播放提示音", L"結束時播放提示音", L"Play a sound when a phase ends"},
        "sound", C::PomodoroSoundOn, C::PomodoroSoundOff);
    Group(Appearance, C::WidgetResetAppearance);
    NumberedStyles({C::PomodoroStyleFirst, C::PomodoroStyleLast});
    Surface(C::PomodoroMaterialNone, C::PomodoroLiquidGlass, C::PomodoroFrostedGlass);
    SizeRow(C::PomodoroScaleFirst, style == "2" ? 190 : 400);
    Action({L"基础色", L"基礎色", L"Base color"}, C::PomodoroColor);
    CornerRadius();
}

void DesktopWidgetPage::Builder::Countdown() {
    Instance(C::CountdownInstanceFirst, C::CountdownInstanceLast);
    constexpr Text days[]{{L"自定义", L"自訂", L"Custom"}, {L"元旦", L"元旦", L"New Year’s Day"},
        {L"春节", L"春節", L"Spring Festival"}, {L"劳动节", L"勞動節", L"Labor Day"},
        {L"端午节", L"端午節", L"Dragon Boat Festival"}, {L"中秋节", L"中秋節", L"Mid-Autumn Festival"},
        {L"国庆节", L"國慶節", L"National Day"}, {L"圣诞节", L"聖誕節", L"Christmas"}};
    static_assert(std::size(days) == countdown::kPresetCount);
    const auto preset = countdown::ParsePreset(settings.value("preset", "custom")).value_or(countdown::Preset::Custom);
    const bool custom = preset == countdown::Preset::Custom;
    const bool countUp = settings.value("mode", "down") == "up";
    std::wstring summary = custom ? Wide(settings.value("title", "")) : Tr(days[static_cast<int>(preset)]);
    if (settings.value("set", false)) {
        if (const auto date = calendar::AddDays({1970, 1, 1}, settings.value("date", 0))) {
            summary += L"  ·  " + Number(date->year) + L"." + Number(date->month) + L"." + Number(date->day);
        }
    } else {
        summary += Tr({L"  ·  未设置日期", L"  ·  未設定日期", L"  ·  No date set"});
    }
    Group(page.Caption(std::move(summary)), C::CountdownResetCounting);
    Action({L"编辑标题和日期…", L"編輯標題與日期…", L"Edit title and date…"}, C::CountdownEdit);
    std::vector<std::wstring> options;
    for (const auto& day : days) options.emplace_back(Tr(day));
    rows.Choice({L"日子", L"日子", L"Event"}, std::move(options), static_cast<int>(preset),
        [owner = &page](int index) { return owner->Apply(Offset(C::CountdownPresetFirst, index)); });
    Choice({L"计数方式", L"計數方式", L"Counting"}, countUp ? "up" : "down", {
        {"down", {L"倒数", L"倒數", L"Count down"}, C::CountdownCountUpOff},
        {"up", {L"正数", L"正數", L"Count up"}, C::CountdownCountUpOn}});
    if (custom && !countUp)
        Switch({L"每年重复", L"每年重複", L"Repeat yearly"}, "yearly", C::CountdownYearlyOn, C::CountdownYearlyOff);
    Group(Appearance, C::WidgetResetAppearance);
    NumberedStyles({C::CountdownStyleFirst, Offset(C::CountdownStyleFirst, 1), C::CountdownStyleLast,C::CountdownHeader});
    if(style=="4")Switch({L"显示网格线",L"顯示網格線",L"Show grid"},"grid",C::CountdownGridOn,C::CountdownGridOff);
    Surface(C::CountdownMaterialNone, C::CountdownLiquidGlass, C::CountdownFrostedGlass);
    SizeRow(C::CountdownScaleFirst, style == "1"||style=="4" ? 400 : 190);
    Action({L"基础色", L"基礎色", L"Base color"}, C::CountdownColor);
    Action({L"强调色", L"強調色", L"Accent color"}, C::CountdownAccent);
    CornerRadius();
}

void DesktopWidgetPage::Builder::Organizer() {
    Instance(C::OrganizerInstanceFirst, C::OrganizerInstanceLast);
    if (!settings.value("selectedCollectionId", "").empty())
        rows.Editable({L"名称", L"名稱", L"Name"}, page.Caption(Wide(settings.value("title", ""))), page.editTitle_);
    Group({L"图标", L"圖示", L"Icons"}, C::OrganizerResetIcons);
    Slider({L"图标大小", L"圖示大小", L"Icon size"}, C::OrganizerIconScaleFirst, 50, 120,
        settings.value("iconScale", 100), Percent);
    Slider({L"图标间距", L"圖示間距", L"Icon spacing"}, C::OrganizerIconSpacingFirst, 0, 24,
        settings.value("iconSpacing", 8), Dips);
    Switch({L"显示图标名称", L"顯示圖示名稱", L"Show icon names"},
        "showNames", C::OrganizerShowNamesOn, C::OrganizerShowNamesOff);
    Switch({L"自动收纳新图标", L"自動收納新圖示", L"Collect new icons automatically"},
        "collectNew", C::OrganizerCollectNewOn, C::OrganizerCollectNewOff);
    Group(Appearance, C::WidgetResetAppearance);
    Surface(C::OrganizerMaterialNone, C::OrganizerLiquidGlass, C::OrganizerFrostedGlass);
    Action({L"基础色", L"基礎色", L"Base color"}, C::OrganizerTextColor);
}

} // namespace lume::remake
