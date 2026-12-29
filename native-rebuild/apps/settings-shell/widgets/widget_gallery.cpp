#include "apps/settings-shell/widgets/widget_gallery.h"
#include "platform/windows/clock/clock_renderer.h"
#include "platform/windows/calendar/calendar_renderer.h"
#include "platform/windows/weather/weather_view.h"
#include "platform/windows/performance/performance_view.h"
#include "platform/windows/almanac/almanac_view.h"
#include "platform/windows/countdown/countdown_view.h"
#include "platform/windows/pomodoro/pomodoro_view.h"
#include "platform/windows/spectrum/spectrum_view.h"
#include "platform/windows/today_todo/today_todo_view.h"
#include "platform/windows/organizer/organizer_view.h"
#include "platform/windows/music_desktop_controls.h"
#include "platform/windows/lume_resource.h"
#include <wincrypt.h>
#include <cmath>

namespace lume::remake {
namespace {
using W = DesktopWidgetComponent;
using C = ui::PageCommand;
namespace win = platform::windows;
constexpr labels::Text S1{L"样式一",L"樣式一",L"Style 1"};
constexpr labels::Text S2{L"样式二",L"樣式二",L"Style 2"};
constexpr labels::Text S3{L"样式三",L"樣式三",L"Style 3"};
constexpr labels::Text S4{L"样式四",L"樣式四",L"Style 4"};
constexpr labels::Text S5{L"样式五",L"樣式五",L"Style 5"};
constexpr labels::Text S6{L"样式六",L"樣式六",L"Style 6"};
constexpr labels::Text S7{L"样式七",L"樣式七",L"Style 7"};
constexpr labels::Text Standard{L"标准",L"標準",L"Standard"};
std::string SampleMusicCover() {
    const auto resource=FindResourceW(nullptr,MAKEINTRESOURCEW(IDR_MUSIC_PREVIEW_COVER),RT_RCDATA);
    const auto size=resource?SizeofResource(nullptr,resource):0;
    const auto loaded=resource?LoadResource(nullptr,resource):nullptr;
    const auto* data=loaded?static_cast<const BYTE*>(LockResource(loaded)):nullptr;
    if(!data||!size)return {};
    constexpr DWORD flags=CRYPT_STRING_BASE64|CRYPT_STRING_NOCRLF;
    DWORD length=0;
    if(!CryptBinaryToStringA(data,size,flags,nullptr,&length))return {};
    std::string result(length,'\0');
    if(!CryptBinaryToStringA(data,size,flags,result.data(),&length))return {};
    result.resize(length);
    return "data:image/png;base64,"+result;
}
}
const std::vector<WidgetGalleryEntry>& WidgetGalleryEntries() {
    static const std::vector<WidgetGalleryEntry> entries{
        {W::Time,0,C::ClockWelfare,S1,1},{W::Time,1,C::ClockMond,S2,1},
        {W::Time,2,C::ClockInsideDream,S3,1},{W::Time,5,C::ClockSimple,S4,1},
        {W::Time,6,C::ClockLargeDate,S5,1},
        {W::Time,7,C::ClockAnalogClassic,{L"时钟·经典",L"時鐘·經典",L"Clock · Classic"},1},
        {W::Time,8,C::ClockDigitalCard,{L"时钟·数字",L"時鐘·數字",L"Clock · Digital"},1},
        {W::Time,9,C::ClockAnalogMinimal,{L"时钟·简约",L"時鐘·簡約",L"Clock · Minimal"},1},
        {W::Time,10,C::ClockAnalogSquare,{L"时钟·方形",L"時鐘·方形",L"Clock · Square"},1},
        {W::Time,11,C::ClockCityCard,{L"时钟·城市",L"時鐘·城市",L"Clock · City"},1},
        {W::Time,12,C::ClockFlip,{L"时钟·翻页",L"時鐘·翻頁",L"Clock · Flip"},1},
        {W::Time,13,C::ClockGradient,{L"时钟·光影",L"時鐘·光影",L"Clock · Gradient"},1},
        {W::Time,14,C::ClockDayProgress,{L"时钟·今日进度",L"時鐘·今日進度",L"Clock · Day progress"},1},
        {W::Time,15,C::ClockStacked,{L"时钟·双行",L"時鐘·雙行",L"Clock · Stacked"},1},
        {W::Time,16,C::ClockOrbit,{L"时钟·环形",L"時鐘·環形",L"Clock · Orbit"},1},
        {W::Time,17,C::ClockWeatherDial,{L"时钟·天气",L"時鐘·天氣",L"Clock · Weather"},1},
        {W::Calendar,0,C::CalendarSpacious,S1,1},{W::Calendar,1,C::CalendarSplit,S2,1},
        {W::Calendar,3,C::CalendarIsland,S3,1},{W::Calendar,4,C::CalendarTile,S4,1},
        {W::Calendar,5,C::CalendarGrid,S5,1},{W::Calendar,6,C::CalendarCountdown,S6,1},
        {W::Calendar,7,C::CalendarRemaining,S7,1},
        {W::Calendar,8,C::CalendarProgress,{L"日期进度",L"日期進度",L"Date progress"},1},
        {W::Weather,1,C::WeatherStyle1,S1,3},{W::Weather,2,C::WeatherStyle2,S2,3},
        {W::Weather,3,C::WeatherStyle3,S3,3},
        {W::Weather,5,C::WeatherRainfall,{L"降水趋势",L"降水趨勢",L"Precipitation"},3},
        {W::TodayTodo,1,C::Ready,Standard,2},{W::Almanac,1,C::Ready,Standard,3},
        {W::Performance,1,C::PerformanceStyle1,S1,2},
        {W::Performance,2,C::PerformanceStyle2,S2,2},{W::Performance,3,C::PerformanceStyle3,S3,2},
        {W::Music,1,C::Ready,Standard,3},
        {W::Music,2,C::MusicStyleVinyl,{L"黑胶唱片",L"黑膠唱片",L"Vinyl"},3},
        {W::Music,3,C::MusicStyleVinylCompact,{L"横版唱片",L"橫版唱片",L"Wide vinyl"},3},
        {W::Music,4,C::MusicStyleVinylCustom,{L"自定义唱片",L"自訂唱片",L"Custom vinyl"},3},
        {W::Spectrum,1,C::SpectrumStylePulse,S1,3},{W::Spectrum,2,C::SpectrumStyleBlocks,S2,3},
        {W::Spectrum,3,C::SpectrumStyleWaves,S3,3},
        {W::Pomodoro,1,C::PomodoroStyleFirst,S1,2},{W::Pomodoro,2,C::PomodoroStyleLast,S2,2},
        {W::Moments,1,C::MomentsStyleFirst,S1,3},{W::Moments,2,C::MomentsStyleLast,S2,3},
        {W::Countdown,1,C::CountdownStyleFirst,S1,1},
        {W::Countdown,2,static_cast<C>(static_cast<int>(C::CountdownStyleFirst)+1),S2,1},
        {W::Countdown,3,C::CountdownStyleLast,S3,1},{W::Countdown,4,C::CountdownHeader,S4,1},
        {W::Organizer,1,C::Ready,Standard,2}
    };
    return entries;
}
bool WidgetGalleryEntry::Square() const {
    switch (component) {
    case W::Time: return clock::IsCard(static_cast<clock::Style>(style));
    case W::Calendar: return calendar::IsSquare(static_cast<calendar::Theme>(style));
    case W::Performance: return win::PerformanceIsSquare(style);
    case W::Countdown: return win::CountdownIsSquare(style);
    case W::Pomodoro: return win::PomodoroIsSquare(style);
    case W::Moments: return style == 2;
    case W::Music: return style == 2;
    default: return false;
    }
}
struct WidgetGalleryPreview::Impl {
    win::WidgetCanvas canvas;
    std::unique_ptr<win::ClockRenderer> clock;
    std::unique_ptr<win::CalendarRenderer> calendar;
};
WidgetGalleryPreview::WidgetGalleryPreview() : impl_(std::make_unique<Impl>()) {}
WidgetGalleryPreview::~WidgetGalleryPreview() = default;
bool WidgetGalleryPreview::Render(const WidgetGalleryEntry& entry, unsigned dpi, win::WidgetBitmap& bitmap,
                                  bool foregroundOnly) {
    SYSTEMTIME now{};
    GetLocalTime(&now);
    const calendar::Date today{now.wYear,now.wMonth,now.wDay};
    if (entry.component == W::Time) {
        if (!impl_->clock) {
            impl_->clock = std::make_unique<win::ClockRenderer>();
            if (!impl_->clock->Initialize()) { impl_->clock.reset(); return false; }
        }
        win::ClockBitmap frame;
        auto appearance = clock::DefaultProfiles()[entry.style];
        if(foregroundOnly)appearance.material=clock::kMaterialNone;
        clock::Weather sample;
        sample.available=true;sample.city=L"杭州";sample.temperature=22;sample.condition=L"多云";
        sample.hasRange=true;sample.low=16;sample.high=25;
        impl_->clock->SetWeather(std::move(sample));
        if (!impl_->clock->Render(static_cast<clock::Style>(entry.style),appearance,now,dpi,frame)) return false;
        bitmap = {frame.width,frame.height,std::move(frame.pixels)};
        return true;
    }
    if (entry.component == W::Calendar) {
        if (!impl_->calendar) {
            impl_->calendar = std::make_unique<win::CalendarRenderer>();
            if (!impl_->calendar->Initialize()) { impl_->calendar.reset(); return false; }
        }
        calendar::Preferences preferences;
        preferences.theme = static_cast<calendar::Theme>(entry.style);
        calendar::CalendarModel model(today,preferences.theme);
        win::CalendarBitmap frame;
        win::CalendarRenderState view;
        view.foregroundOnly=foregroundOnly;
        if (!impl_->calendar->Render(preferences,model,dpi,frame,view)) return false;
        bitmap = {frame.width,frame.height,std::move(frame.pixels)};
        return true;
    }
    const float width = entry.Square() ? 190.f : 400.f, height = 190.f;
    auto& c = impl_->canvas;
    if (!c.Begin(width,height,dpi)) return false;
    switch (entry.component) {
    case W::Weather: {
        win::WeatherReading reading;
        weather::Snapshot sample;
        sample.cityName = "杭州"; sample.temperature = 22; sample.humidity = 56;
        sample.weatherCode = 100; sample.condition = "晴"; sample.isDay = true;
        sample.forecast.push_back({"2026-12-21",25,16,100,"晴"});
        constexpr double rain[]{.2,.4,1.2,2.8,1.6,.6};
        for (int i=0;i<6;++i) sample.hourly.push_back({"2026-12-21T"+std::to_string(12+i)+":00",22.+i,100,"晴",true,rain[i]});
        if(entry.style==5){sample.condition="小雨";sample.weatherCode=61;}
        reading.snapshot = std::move(sample);
        win::DrawWeather(c,width,height,reading,"hangzhou",entry.style);
        break;
    }
    case W::Performance: {
        performance::Snapshot sample;
        sample.cpu=26; sample.memory=42; sample.gpu=18;
        sample.totalMemory=16ull*1024*1024*1024; sample.usedMemory=7ull*1024*1024*1024;
        sample.download=128*1024; sample.upload=32*1024;
        win::DrawPerformance(c,width,height,sample,false,1,{entry.style});
        break;
    }
    case W::Almanac: { win::AlmanacView view; view.SetDate(today); view.Draw(c,width,height); break; }
    case W::Countdown: {
        countdown::Event event;
        if(entry.style==4) {
            event.preset=countdown::Preset::Custom;event.title=u8"今年剩余";
            event.date=calendar::DaysSinceUnixEpoch({today.year+1,1,1});
        }
        win::DrawCountdown(c,width,height,countdown::Read(event,today),{entry.style});
        break;
    }
    case W::Pomodoro: {
        pomodoro::Timer timer;
        win::DrawPomodoro(c,width,height,timer.State(),{entry.style});
        break;
    }
    case W::Spectrum: {
        std::vector<float> levels(38);
        for (std::size_t i=0;i<levels.size();++i) levels[i]=.18f+.68f*std::abs(std::sin(static_cast<float>(i)*.38f));
        spectrum::Preferences settings;
        if (entry.style==1) win::DrawSpectrumPulse(c,width,height,levels,settings.pulse);
        else if (entry.style==2) win::DrawSpectrumBlocks(c,width,height,levels,settings.blocks);
        else win::DrawSpectrumWaves(c,width,height,levels,settings.waves);
        break;
    }
    case W::TodayTodo: { win::TodayTodoView view; view.Draw(c,width,height); break; }
    case W::Music: {
        win::MusicDesktopControls controls(GetModuleHandleW(nullptr),{});
        auto prefs=widget::Defaults(win::MusicDesktopControls::Limits);
        prefs.style=entry.style;prefs.width=entry.style==2?190:400;prefs.height=190;
        controls.Configure(prefs);
        music::MusicSnapshot sample;
        sample.current=music::Track{"gallery-preview",u8"黑胶时光",u8"Lume · 样式预览",{},"preview",
            SampleMusicCover(),299};
        sample.session=1;sample.position=27;sample.status=music::PlaybackStatus::Playing;sample.playing=true;
        controls.Update(sample,L"让音乐陪伴此刻");
        controls.Draw(c,width,height);
        break;
    }
    case W::Organizer: {
        organizer::Collection collection;
        collection.title = "收纳";
        win::DrawOrganizer(c,width,height,collection,{});
        break;
    }
    case W::Moments: {
        // An empty media widget has this same centered add control.
        const float x=(width-136)/2, y=(height-30)/2;
        c.Rounded({x,y,136,30},15,0xffffff,.14f);
        c.Text(L"添加照片或视频",{x,y+6,136,18},12,0xffffff,.95f,true,win::WidgetTextAlign::Center);
        break;
    }
    default: return false;
    }
    return c.Finish(bitmap);
}
}
