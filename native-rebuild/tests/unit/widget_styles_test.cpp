#include "apps/shell/music_desktop_session.h"
#include "core/calendar/calendar_preferences_codec.h"
#include "core/calendar/time_progress.h"
#include "core/weather/weather_preferences.h"
#include "core/settings/json_settings_codec.h"
#include "platform/windows/clock/clock_renderer.h"
#include "platform/windows/widget_ui/window_layer_policy.h"
#include "weather_fixtures.h"
#include <cmath>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>

namespace {
using namespace lume;
namespace win=platform::windows;
using Json=nlohmann::json;
void Check(bool value,const char* message){if(!value)throw std::runtime_error(message);}
void Pump(unsigned milliseconds){
    const auto until=GetTickCount64()+milliseconds;
    do{
        MSG msg{};
        while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)){TranslateMessage(&msg);DispatchMessageW(&msg);}
        Sleep(1);
    }while(GetTickCount64()<until);
}
struct Files:settings::IFileStore {
    std::map<std::string,std::string> values;
    bool fail=false;
    bool Read(const std::string& path,std::string& out)const override{
        const auto it=values.find(path);if(it==values.end())return false;out=it->second;return true;
    }
    bool Exists(const std::string& path)const override{return values.count(path)!=0;}
    bool Write(const std::string& path,const std::string& text)override{if(fail)return false;values[path]=text;return true;}
    bool Rename(const std::string& from,const std::string& to)override{
        if(fail||!Exists(from))return false;values[to]=values[from];values.erase(from);return true;
    }
    bool Remove(const std::string& path)override{values.erase(path);return true;}
};
void ClockStyles(){
    settings::JsonSettingsCodec codec;settings::SettingsSnapshot settings,restored;
    for(const auto& profile:clock::DefaultProfiles())
        Check(profile.material==clock::kMaterialFrosted,"every clock defaults to frosted glass");
    const auto defaults=clock::DefaultProfiles();
    Check(defaults[clock::Index(clock::Style::DayProgress)].accent==0x009aff&&
        defaults[clock::Index(clock::Style::Orbit)].accent==0x009aff,"both progress clocks use the sampled blue");
    win::ClockRenderer renderer;
    const SYSTEMTIME now{2026,12,3,23,20,36,8,0};
    for(auto style:{clock::Style::Gradient,clock::Style::DayProgress,clock::Style::Stacked,clock::Style::Orbit,clock::Style::WeatherDial}){
        settings.clock.style=clock::StyleName(style);
        auto& profile=settings.clock.Active();
        profile.x=-420;profile.color=0xc4defa;profile.accent=0x599bff;
        std::string text;
        Check(codec.Encode(settings,text)&&codec.Decode(text,restored),"new clock profile roundtrip");
        Check(restored.clock.style==settings.clock.style&&restored.clock.Active().x==-420&&
            restored.clock.Active().accent==0x599bff,"new clock preserves position and colour");
        for(unsigned dpi:{96u,120u,192u})for(int scale:{40,100,180,300}){
            auto look=profile;look.scale=scale;
            win::ClockBitmap frame;
            Check(renderer.Render(style,look,now,dpi,frame,true)&&!frame.pixels.empty(),"new clocks render across scale and DPI");
            Check(frame.width==static_cast<unsigned>(std::lround((clock::IsCard(style)?190.:400.)*scale/100*dpi/96)),
                "new clock physical dimensions");
            Check(!renderer.Animating(),"static clock styles have no frame animation");
        }
    }
    clock::Weather reading;reading.available=true;reading.temperature=15;reading.city=L"杭州";reading.condition=L"小雨";
    auto look=clock::DefaultProfiles()[clock::Index(clock::Style::WeatherDial)];
    win::ClockBitmap before,after;
    Check(renderer.Render(clock::Style::WeatherDial,look,now,96,before),"empty weather clock");
    renderer.SetWeather(reading);
    Check(renderer.Render(clock::Style::WeatherDial,look,now,96,after)&&before.pixels!=after.pixels,"clock uses shared weather snapshot");
    for(std::size_t i=0;i<clock::kStyleCount;++i)
        Check(clock::Index(clock::ParseStyle(clock::StyleName(static_cast<clock::Style>(i))))==i,"clock slots remain stable");
    for(std::size_t i=0;i<clock::kStyleCount;++i){
        const auto style=static_cast<clock::Style>(i);
        if(clock::Retired(style))continue;
        auto p=clock::DefaultProfiles()[i];
        p.material=clock::kMaterialSolid;p.panelColor=0x28303b;
        settings.clock.style=clock::StyleName(style);settings.clock.Active()=p;
        std::string encoded;
        Check(codec.Encode(settings,encoded)&&codec.Decode(encoded,restored)&&
            restored.clock.Active().material==clock::kMaterialSolid&&restored.clock.Active().panelColor==0x28303b,
            "solid clock material and background survive restore");
        win::ClockBitmap frame;
        Check(renderer.Render(style,p,now,120,frame,true)&&frame.panel,"every visible clock supports solid material");
        const auto pixel=frame.pixels[3*frame.width+30];
        Check(pixel==0xff28303b&&frame.pixels[0]==0,"solid clock has an opaque colour and rounded transparent corners");
    }
}
void CalendarProgress(){
    calendar::CalendarPreferencesCodec codec;
    calendar::Preferences p,restored;
    for(const auto& appearance:p.appearances)
        Check(appearance.material==calendar::Material::FrostedGlass,"every calendar theme defaults to frosted glass");
    Check(p.appearances[calendar::ThemeProfileIndex(calendar::Theme::Progress)].highlightColor.rgb==0x009aff,
        "date progress uses the sampled blue");
    p.theme=calendar::Theme::Progress;p.Active()->x=-360;p.ActiveAppearance().highlightColor={0x649fff,210};
    std::string encoded;
    Check(codec.Encode(p,encoded)&&codec.Decode(encoded,restored),"progress calendar roundtrip");
    Check(restored.theme==p.theme&&restored.Active()->x==-360&&restored.HighlightColor().alpha==210,"progress calendar retains its own profile");
    auto old=Json::parse(encoded);
    old["version"]=7;old["theme"]="remaining";old["profiles"].erase("progress");
    Check(codec.Decode(old.dump(),restored)&&restored.theme==calendar::Theme::Remaining,
        "version 7 calendars restore without the new profile");
    Check(restored.profiles[calendar::ThemeProfileIndex(calendar::Theme::Progress)].width==190,"new calendar profile starts at default size");
    const auto leap=calendar::TimeProgress({2024,2,29},43200);
    Check(std::abs(leap[0]-.5)<1e-10&&std::abs(leap[1]-28.5/29)<1e-10&&std::abs(leap[2]-59.5/366)<1e-10,
        "leap day fractions");
    const auto first=calendar::TimeProgress({2027,1,1},0);
    const auto end=calendar::TimeProgress({2026,12,31},86400);
    Check(first[0]==0&&first[1]==0&&first[2]==0&&end[0]==1&&end[1]==1&&end[2]==1,"day month year boundaries");
}
void Rainfall(){
    using namespace weather_fixture;
    auto body=MetBody();
    auto sample=weather::ParseMet(body.dump(),Shanghai,"auto",Now,Now,Local);
    Check(sample&&!sample->hourly.front().precipitationAmount,"missing rainfall remains unknown");
    for(auto& row:body["properties"]["timeseries"])
        row["data"]["next_1_hours"]["details"]["precipitation_amount"]=.8;
    sample=weather::ParseMet(body.dump(),Shanghai,"auto",Now,Now,Local);
    Check(sample&&sample->hourly.size()==6&&sample->hourly.front().precipitationAmount==.8,"provider hourly rainfall parsed");
    sample->hourly[0].precipitationAmount=0;
    const auto text=weather::EncodeCache(*sample);
    const auto restored=text?weather::DecodeCache(*text,"auto",Now):std::nullopt;
    Check(restored&&restored->hourly[0].precipitationAmount==0&&restored->hourly[1].precipitationAmount==.8,"rainfall cache retains zero and nonzero amounts");
    sample->hourly[0].precipitationAmount=-1;
    Check(!weather::ValidSnapshot(*sample)&&!weather::EncodeCache(*sample),"negative rainfall rejected");
    weather::Preferences prefs,read;prefs.style=5;
    std::string settings;
    Check(weather::EncodePreferences(prefs,settings)&&weather::DecodePreferences(settings,read)&&read.style==5,"rainfall style persists");
}
void MusicPersistence(){
    Files files;
    {
        shell::MusicDesktopSession session(GetModuleHandleW(nullptr),{"music.json",true,&files},{},{});
        Check(session.Restore(),"fresh music session");
        auto result=session.HandleMessage(LR"({"version":1,"scope":"music-desktop","action":"setStyle","value":2})");
        Check(result&&Json::parse(*result).at("saved")==true,"vinyl style save");
        Check(session.HandleMessage(LR"({"version":1,"scope":"music-desktop","action":"setScale","value":180})").has_value(),"vinyl scaling");
        const auto state=Json::parse(session.State());
        Check(state.at("style")=="2"&&state.at("width")==342&&state.at("height")==342,"square vinyl geometry");
        const auto previous=files.values.at("music.json");
        files.fail=true;
        result=session.HandleMessage(LR"({"version":1,"scope":"music-desktop","action":"setStyle","value":3})");
        Check(result&&!Json::parse(*result).at("saved").get<bool>()&&files.values.at("music.json")==previous,
            "failed style save preserves last committed music profile");
        files.fail=false;
        session.Shutdown();
    }
    shell::MusicDesktopSession restored(GetModuleHandleW(nullptr),{"music.json",true,&files},{},{});
    Check(restored.Restore(),"vinyl session restore");
    const auto state=Json::parse(restored.State());
    Check(state.at("style")=="2"&&state.at("width")==342&&state.at("height")==342,"vinyl style and size restored");
    Check(restored.HandleMessage(LR"({"version":1,"scope":"music-desktop","action":"setStyle","value":3})").has_value(),"compact vinyl selection");
    const auto wide=Json::parse(restored.State());
    Check(wide.at("width")==720&&wide.at("height")==342,"mini player keeps scale and its aspect ratio");
    // Style 4 custom center image persistence (including non-ASCII filename).
    const unsigned char orangePng[]={
        0x89,0x50,0x4e,0x47,0x0d,0x0a,0x1a,0x0a,0x00,0x00,0x00,0x0d,0x49,0x48,0x44,0x52,
        0x00,0x00,0x00,0x08,0x00,0x00,0x00,0x08,0x08,0x06,0x00,0x00,0x00,0xc4,0x0f,0xbe,
        0x8b,0x00,0x00,0x00,0x01,0x73,0x52,0x47,0x42,0x00,0xae,0xce,0x1c,0xe9,0x00,0x00,
        0x00,0x04,0x67,0x41,0x4d,0x41,0x00,0x00,0xb1,0x8f,0x0b,0xfc,0x61,0x05,0x00,0x00,
        0x00,0x09,0x70,0x48,0x59,0x73,0x00,0x00,0x0e,0xc3,0x00,0x00,0x0e,0xc3,0x01,0xc7,
        0x6f,0xa8,0x64,0x00,0x00,0x00,0x16,0x49,0x44,0x41,0x54,0x28,0x53,0x63,0xf8,0x1f,
        0xc0,0xf0,0x1f,0x1f,0x66,0x40,0x17,0x40,0xc7,0xc3,0x43,0x01,0x00,0x1d,0x7c,0x93,
        0x81,0x16,0xa3,0xcc,0x13,0x00,0x00,0x00,0x00,0x49,0x45,0x4e,0x44,0xae,0x42,0x60,0x82
    };
    const auto tempImage=std::filesystem::temp_directory_path()/L"lume_测试唱片封面.png";
    {
        std::ofstream out(tempImage,std::ios::binary);
        out.write(reinterpret_cast<const char*>(orangePng),sizeof(orangePng));
    }
    Check(restored.HandleMessage(LR"({"version":1,"scope":"music-desktop","action":"setStyle","value":4})").has_value(),
        "custom vinyl style selection");
    const auto setReply=Json::parse(restored.SetCustomCenterImage(tempImage.wstring()));
    Check(setReply.at("saved")==true&&setReply.at("customCenter")==true&&files.Exists("music.json.center"),
        "custom center image persists to sidecar file");
    restored.Shutdown();
    shell::MusicDesktopSession customRestored(GetModuleHandleW(nullptr),{"music.json",true,&files},{},{});
    Check(customRestored.Restore(),"restore custom vinyl session");
    const auto customState=Json::parse(customRestored.State());
    Check(customState.at("style")=="4"&&customState.at("customCenter")==true&&
        customState.at("customCenterName")==u8"lume_测试唱片封面.png",
        "custom vinyl style and non-ASCII center image name restored cleanly");
    const auto clearReply=Json::parse(customRestored.ClearCustomCenter());
    Check(clearReply.at("saved")==true&&clearReply.at("customCenter")==false&&!files.Exists("music.json.center"),
        "clearing custom center image removes sidecar file");
    const auto noneReply=Json::parse(*customRestored.HandleMessage(
        LR"({"version":1,"scope":"music-desktop","action":"setMaterial","value":"none"})"));
    Check(noneReply.at("saved")==true&&noneReply.at("material")=="none",
        "no-material mode saves on music widget");
    customRestored.Shutdown();
    shell::MusicDesktopSession noneRestored(GetModuleHandleW(nullptr),{"music.json",true,&files},{},{});
    Check(noneRestored.Restore()&&Json::parse(noneRestored.State()).at("material")=="none",
        "no-material mode restores after restart");
    const auto frostedReply=Json::parse(*noneRestored.HandleMessage(
        LR"({"version":1,"scope":"music-desktop","action":"setMaterial","value":"frosted-glass"})"));
    Check(frostedReply.at("saved")==true&&frostedReply.at("material")=="frosted-glass",
        "switching back from no-material to frosted glass succeeds");
    noneRestored.Shutdown();
    std::error_code ignored;
    std::filesystem::remove(tempImage,ignored);
}
music::MusicSnapshot Sample(){
    music::MusicSnapshot value;
    value.session=1;value.status=music::PlaybackStatus::Playing;value.playing=true;value.position=27;
    value.current=music::Track{"sample","Track title","Artist","Album","preview","",299};
    value.queue={*value.current,*value.current};return value;
}
constexpr const char* Cover="data:image/png;base64,"
    "iVBORw0KGgoAAAANSUhEUgAAAAQAAAAECAYAAACp8Z5+AAAAAXNSR0IArs4c6QAAAARnQU1BAACxjwv8YQUAAAAJcEhZcwAAEnQAABJ0Ad5mH3gAAAAxSURBVBhXFchBEQAwDMOwoAu6YjKIEPJueioJNnjBBZNii1dcfxz28A53P4Yd3nDDB+zQKPEuAbupAAAAAElFTkSuQmCC";
win::WidgetBitmap Frame(win::MusicDesktopControls& controls,int width,int height){
    win::WidgetCanvas canvas;win::WidgetBitmap frame;
    Check(canvas.Begin(static_cast<float>(width),static_cast<float>(height),96),"music canvas");
    controls.Draw(canvas,static_cast<float>(width),static_cast<float>(height));
    Check(canvas.Finish(frame),"music frame");return frame;
}
void MusicPlayback(){
    {
        auto image=std::make_shared<win::WidgetBitmap>();
        image->width=8;image->height=4;image->pixels.assign(32,0xffed5970);
        win::WidgetCanvas canvas;win::WidgetBitmap frame;
        Check(canvas.Begin(32,32,96)&&canvas.RotatedImage(image,{6,6,20,20},0,10)&&canvas.Finish(frame),"non-square record artwork");
        Check((frame.pixels[7*32+16]>>24)>200&&frame.pixels[6*32+6]==0,"record artwork fills its circular crop");
    }
    std::vector<ui::MusicAction> commands;
    win::MusicDesktopControls controls(GetModuleHandleW(nullptr),[&](const auto& command){commands.push_back(command.action);});
    auto prefs=widget::Defaults(win::MusicDesktopControls::Limits);
    prefs.width=prefs.height=190;prefs.style=2;prefs.x=prefs.y=80;prefs.placed=true;
    Check(controls.Configure(prefs),"configure square vinyl");
    auto sample=Sample();sample.current->artwork=Cover;controls.Update(sample);
    const auto silent=Frame(controls,190,190);
    Pump(80);
    Check(!controls.Handle()&&silent.pixels==Frame(controls,190,190).pixels,"offscreen playback creates no window or animation timer");
    Check(controls.Show(),"show square vinyl");Pump(40);
    const auto before=Frame(controls,190,190);
    Pump(220);
    BOOL motion=TRUE;SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&motion,0);
    Check((before.pixels!=Frame(controls,190,190).pixels)==(motion!=FALSE),"vinyl follows system animation preference");
    const auto dpi=GetDpiForWindow(controls.Handle());
    const auto click=[&](int x,int y){
        const auto point=MAKELPARAM(MulDiv(x,static_cast<int>(dpi),96),MulDiv(y,static_cast<int>(dpi),96));
        SendMessageW(controls.Handle(),WM_LBUTTONDOWN,MK_LBUTTON,point);
        SendMessageW(controls.Handle(),WM_LBUTTONUP,0,point);
    };
    click(65,97);
    Check(!commands.empty()&&commands.back()==ui::MusicAction::Previous,"vinyl previous button controls transport");
    click(95,97);
    Check(commands.back()==ui::MusicAction::Toggle,"vinyl play button controls transport");
    click(125,97);
    Check(commands.back()==ui::MusicAction::Next,"vinyl next button controls transport");
    sample.status=music::PlaybackStatus::Paused;sample.playing=false;controls.Update(sample);
    const auto paused=Frame(controls,190,190);Pump(150);
    Check(paused.pixels==Frame(controls,190,190).pixels,"paused vinyl stops rotating");
    SendMessageW(controls.Handle(),WM_MOUSEMOVE,0,
        MAKELPARAM(MulDiv(50,static_cast<int>(dpi),96),MulDiv(70,static_cast<int>(dpi),96)));
    const auto hovered=Frame(controls,190,190);
    for(int left:{50,80,110}){
        unsigned changed=0;
        for(int y=82;y<112;++y)for(int x=left;x<left+30;++x)
            changed+=paused.pixels[y*190+x]!=hovered.pixels[y*190+x];
        Check(changed>12,"hover displays each of the three vinyl transport buttons");
    }
    SendMessageW(controls.Handle(),WM_MOUSELEAVE,0,0);
    controls.Update(sample,L"同步歌词第一行");
    const auto lyric=Frame(controls,190,190);
    Check(lyric.pixels!=paused.pixels,"vinyl renders the current lyric");
    controls.Update(sample,L"同步歌词第二行");
    Check(Frame(controls,190,190).pixels!=lyric.pixels,"vinyl updates the current lyric");
    controls.Update(sample);
    sample.current->id="no-cover";sample.current->artwork.clear();controls.Update(sample);
    const auto missing=Frame(controls,190,190);
    Check(missing.pixels[82*190+90]!=paused.pixels[82*190+90],"switching to a track without cover clears the old artwork");
    sample.current->id="new-cover";sample.current->artwork=Cover;controls.Update(sample);
    Check(Frame(controls,190,190).pixels[82*190+90]!=missing.pixels[82*190+90],"next track artwork is decoded and shown");
    controls.Hide();sample=Sample();controls.Update(sample);
    const auto hidden=Frame(controls,190,190);Pump(150);
    Check(hidden.pixels==Frame(controls,190,190).pixels&&!controls.Handle(),"hidden vinyl stops rotating and releases its window");
    prefs.style=3;prefs.width=400;prefs.height=190;
    Check(controls.Configure(prefs)&&controls.Show(),"show mini vinyl");
    controls.Update(sample,L"迷你播放器同步歌词");
    click(209,142);
    Check(commands.back()==ui::MusicAction::Previous,"mini previous button controls transport");
    click(266,141);
    Check(commands.back()==ui::MusicAction::Toggle,"mini play button controls transport");
    click(323,142);
    Check(commands.back()==ui::MusicAction::Next,"mini next button controls transport");
    controls.Hide();
    // Style 4 custom center image rendering rules:
    // - empty (no track): show custom image
    // - playing: show custom image
    // - paused: show track artwork (NOT custom image)
    // - cleared: fall back to track artwork / placeholder
    // - style 3: unaffected even when custom image is configured
    {
        const unsigned char orangePng[]={
            0x89,0x50,0x4e,0x47,0x0d,0x0a,0x1a,0x0a,0x00,0x00,0x00,0x0d,0x49,0x48,0x44,0x52,
            0x00,0x00,0x00,0x08,0x00,0x00,0x00,0x08,0x08,0x06,0x00,0x00,0x00,0xc4,0x0f,0xbe,
            0x8b,0x00,0x00,0x00,0x01,0x73,0x52,0x47,0x42,0x00,0xae,0xce,0x1c,0xe9,0x00,0x00,
            0x00,0x04,0x67,0x41,0x4d,0x41,0x00,0x00,0xb1,0x8f,0x0b,0xfc,0x61,0x05,0x00,0x00,
            0x00,0x09,0x70,0x48,0x59,0x73,0x00,0x00,0x0e,0xc3,0x00,0x00,0x0e,0xc3,0x01,0xc7,
            0x6f,0xa8,0x64,0x00,0x00,0x00,0x16,0x49,0x44,0x41,0x54,0x28,0x53,0x63,0xf8,0x1f,
            0xc0,0xf0,0x1f,0x1f,0x66,0x40,0x17,0x40,0xc7,0xc3,0x43,0x01,0x00,0x1d,0x7c,0x93,
            0x81,0x16,0xa3,0xcc,0x13,0x00,0x00,0x00,0x00,0x49,0x45,0x4e,0x44,0xae,0x42,0x60,0x82
        };
        const auto tempImage=std::filesystem::temp_directory_path()/L"lume_custom_render_test.png";
        {
            std::ofstream out(tempImage,std::ios::binary);
            out.write(reinterpret_cast<const char*>(orangePng),sizeof(orangePng));
        }
        const auto labelSame=[](const win::WidgetBitmap& a,const win::WidgetBitmap& b){
            for(int y=85;y<110;++y)for(int x=70;x<82;++x)
                if(a.pixels[y*400+x]!=b.pixels[y*400+x])return false;
            return true;
        };
        prefs.style=4;prefs.width=400;prefs.height=190;
        Check(controls.Configure(prefs),"configure style 4 custom vinyl");
        music::MusicSnapshot empty;
        controls.Update(empty);
        const auto emptyDefault=Frame(controls,400,190);
        controls.SetCustomCenterImage(tempImage.wstring());
        const auto emptyCustom=Frame(controls,400,190);
        Check(!labelSame(emptyDefault,emptyCustom),"style 4 empty shows custom center image");

        auto playingTrack=Sample();playingTrack.current->artwork=Cover;
        playingTrack.status=music::PlaybackStatus::Playing;playingTrack.playing=true;
        controls.Update(playingTrack);
        const auto playingCustom=Frame(controls,400,190);
        Check(!labelSame(playingCustom,emptyDefault),"style 4 playing shows custom center image");

        auto pausedTrack=playingTrack;
        pausedTrack.status=music::PlaybackStatus::Paused;pausedTrack.playing=false;
        controls.Update(pausedTrack);
        const auto pausedWithCustom=Frame(controls,400,190);

        prefs.style=3;
        Check(controls.Configure(prefs),"switch to style 3 with custom image kept");
        const auto style3Paused=Frame(controls,400,190);
        Check(labelSame(pausedWithCustom,style3Paused),"style 4 paused shows track artwork instead of custom image");
        controls.Update(playingTrack);
        const auto style3Playing=Frame(controls,400,190);
        Check(!labelSame(playingCustom,style3Playing),"style 3 playing ignores custom center image");

        // Verify Style 4 right-column title uses blue-to-red gradient, while Style 3 stays neutral white.
        const auto checkTitleGradient=[](const win::WidgetBitmap& frame,bool expectGradient){
            int minX=400,maxX=-1,colored=0;
            struct SamplePx{int x;int r;int b;};
            std::vector<SamplePx> samples;
            for(int y=40;y<65;++y)for(int x=184;x<382;++x){
                const auto px=frame.pixels[y*400+x];
                const int a=(px>>24)&255,r=(px>>16)&255,g=(px>>8)&255,b=px&255;
                if(a<120)continue;
                if((std::max)({std::abs(r-g),std::abs(r-b),std::abs(g-b)})>20){
                    ++colored;
                    minX=(std::min)(minX,x);maxX=(std::max)(maxX,x);
                    samples.push_back({x,r,b});
                }
            }
            if(!expectGradient){
                Check(colored==0,"style 3 title text remains neutral white");
                return;
            }
            Check(colored>20&&maxX>minX+20,"style 4 title text renders colored gradient pixels");
            const int span=maxX-minX;
            double leftB=0,leftR=0,rightB=0,rightR=0;
            int leftN=0,rightN=0;
            for(const auto& s:samples){
                if(s.x<=minX+span/3){leftB+=s.b;leftR+=s.r;++leftN;}
                else if(s.x>=maxX-span/3){rightB+=s.b;rightR+=s.r;++rightN;}
            }
            Check(leftN>0&&rightN>0&&leftB/leftN>leftR/leftN+20&&rightR/rightN>rightB/rightN+20,
                "style 4 title transitions from blue on the left to red on the right");
        };
        checkTitleGradient(playingCustom,true);
        checkTitleGradient(style3Playing,false);

        prefs.style=4;
        Check(controls.Configure(prefs),"switch back to style 4");
        controls.SetCustomCenterImage(L"");
        controls.Update(playingTrack);
        const auto playingCleared=Frame(controls,400,190);
        Check(labelSame(playingCleared,style3Playing),"clearing custom image falls back to track artwork while playing");
        controls.Update(empty);
        const auto emptyCleared=Frame(controls,400,190);
        Check(labelSame(emptyCleared,emptyDefault),"clearing custom image falls back to placeholder when empty");
        std::error_code ignored;
        std::filesystem::remove(tempImage,ignored);
    }
    for(int style:{1,2,3,4}){
        prefs.style=style;prefs.width=win::MusicDesktopControls::StyleWidth(style);prefs.height=win::MusicDesktopControls::StyleHeight(style);
        Check(controls.Configure(prefs),"switch music style");
        Check(!Frame(controls,prefs.width,prefs.height).pixels.empty(),"all music styles render");
    }
    controls.Shutdown();Check(!controls.Show(),"shutdown cannot restart playback UI");
}
}
int wmain(int argc,wchar_t** argv){
    if(argc==1){
        const auto name=L"LumeWidgetStyles-"+std::to_wstring(GetCurrentProcessId());
        const auto desktop=CreateDesktopW(name.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);if(!desktop)return 2;
        auto location=L"WinSta0\\"+name;
        STARTUPINFOW startup{sizeof(startup)};startup.lpDesktop=location.data();
        PROCESS_INFORMATION child{};
        auto command=std::wstring(L"\"")+argv[0]+L"\" --isolated";
        DWORD code=1;
        if(CreateProcessW(nullptr,command.data(),nullptr,nullptr,TRUE,0,nullptr,nullptr,&startup,&child)){
            if(WaitForSingleObject(child.hProcess,60000)==WAIT_OBJECT_0)GetExitCodeProcess(child.hProcess,&code);
            else TerminateProcess(child.hProcess,1);
            CloseHandle(child.hThread);CloseHandle(child.hProcess);
        }
        CloseDesktop(desktop);return static_cast<int>(code);
    }
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if(FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED)))return 2;
    win::window_layer::contextReader=[]{return win::window_layer::Context{};};
    int result=0;
    try{ClockStyles();CalendarProgress();Rainfall();MusicPersistence();MusicPlayback();}
    catch(const std::exception& error){std::cerr<<"FAIL: "<<error.what()<<'\n';result=1;}
    win::window_layer::contextReader={};CoUninitialize();
    if(!result)std::cout<<"PASS: new widget persistence, old calendar migration, leap dates, rainfall, native vinyl controls and animation lifecycle\n";
    return result;
}
