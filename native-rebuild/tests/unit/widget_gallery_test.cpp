#include "apps/settings-shell/widgets/widget_gallery_panel.h"
#include "apps/settings-shell/widgets/desktop_widget_controller.h"
#include "apps/settings-shell/widgets/time_widget_controller.h"
#include "apps/settings-shell/widgets/desktop_widget_page.h"
#include "apps/settings-shell/material/material_settings.h"
#include "apps/settings-shell/widgets/widget_popover.h"
#include "apps/shell/music_desktop_session.h"
#include "apps/settings-shell/ui/settings_canvas.h"
#include "platform/windows/clock/clock_renderer.h"
#include "apps/settings-shell/wallpaper/wallpaper_controller.h"
#include "apps/settings-shell/wallpaper/wallpaper_panel.h"
#include "platform/windows/menu_bar/menu_bar_runtime.h"
#include "platform/windows/lume_window_ids.h"
#include "platform/windows/widget_ui/window_layer_policy.h"
#include "platform/windows/widget_ui/LumeWidgetMenu.h"
#include "platform/windows/wallpaper/static_image.h"
#include <filesystem>
#include <fstream>
#include <iostream>
#include <set>
#include <wincodec.h>
#include <wrl/client.h>
#include <imm.h>

namespace {
namespace fs=std::filesystem;
using namespace lume;
using namespace lume::remake;
using W=DesktopWidgetComponent;
using C=ui::PageCommand;
namespace win=platform::windows;
void Check(bool value,const char* text){if(!value)throw std::runtime_error(text);}
void Pump(unsigned ms=40){
    const auto until=GetTickCount64()+ms;
    do{MSG msg{};while(PeekMessageW(&msg,nullptr,0,0,PM_REMOVE)){TranslateMessage(&msg);DispatchMessageW(&msg);}Sleep(1);}
    while(GetTickCount64()<until);
}
std::string Read(const fs::path& path){std::ifstream file(path,std::ios::binary);return {std::istreambuf_iterator<char>(file),{}};}
bool WritePng(const win::WidgetBitmap& image,const std::wstring& path) {
    using Microsoft::WRL::ComPtr;
    ComPtr<IWICImagingFactory> factory;ComPtr<IWICBitmap> bitmap;
    ComPtr<IWICStream> stream;ComPtr<IWICBitmapEncoder> encoder;ComPtr<IWICBitmapFrameEncode> frame;
    if(!image.width||!image.height||image.pixels.size()!=static_cast<std::size_t>(image.width)*image.height)return false;
    if(FAILED(CoCreateInstance(CLSID_WICImagingFactory,nullptr,CLSCTX_INPROC_SERVER,IID_PPV_ARGS(&factory)))||
       FAILED(factory->CreateBitmapFromMemory(image.width,image.height,GUID_WICPixelFormat32bppPBGRA,image.width*4,
           static_cast<UINT>(image.pixels.size()*4),reinterpret_cast<BYTE*>(const_cast<std::uint32_t*>(image.pixels.data())),&bitmap))||
       FAILED(factory->CreateStream(&stream))||FAILED(stream->InitializeFromFilename(path.c_str(),GENERIC_WRITE))||
       FAILED(factory->CreateEncoder(GUID_ContainerFormatPng,nullptr,&encoder))||
       FAILED(encoder->Initialize(stream.Get(),WICBitmapEncoderNoCache))||
       FAILED(encoder->CreateNewFrame(&frame,nullptr))||FAILED(frame->Initialize(nullptr))||
       FAILED(frame->SetSize(image.width,image.height)))return false;
    auto format=GUID_WICPixelFormat32bppBGRA;
    return SUCCEEDED(frame->SetPixelFormat(&format))&&SUCCEEDED(frame->WriteSource(bitmap.Get(),nullptr))&&
        SUCCEEDED(frame->Commit())&&SUCCEEDED(encoder->Commit());
}
struct MusicChoiceDriver { int selected=0; bool opened=false,chosen=false; ULONGLONG deadline=0; } musicChoice;
void CALLBACK DriveMusicChoice(HWND owner,UINT,UINT_PTR timer,DWORD) {
    const auto popup=FindWindowW(L"LumeWidgetPopover",nullptr);
    const auto choice=FindWindowW(L"Lume.Remake.ChoiceMenu.v1",nullptr);
    if(choice&&IsWindowVisible(choice)) {
        KillTimer(owner,timer);
        musicChoice.chosen=true;
        PostMessageW(choice,WM_KEYDOWN,VK_HOME,0);
        for(int i=0;i<musicChoice.selected;++i)PostMessageW(choice,WM_KEYDOWN,VK_DOWN,0);
        PostMessageW(choice,WM_KEYDOWN,VK_RETURN,0);
    }else if(popup&&!musicChoice.opened&&IsWindowVisible(popup)) {
        musicChoice.opened=true;
        PostMessageW(popup,WM_KEYDOWN,VK_HOME,0);
        PostMessageW(popup,WM_KEYDOWN,VK_RETURN,0);
    }else if(GetTickCount64()>musicChoice.deadline) {
        KillTimer(owner,timer);
        if(popup)PostMessageW(popup,WM_KEYDOWN,VK_ESCAPE,0);
    }
}
void CheckMusicSettings(HWND owner,const fs::path& root) {
    shell::MusicDesktopSessionOptions options;
    options.path=(root/"music-native-menu.json").u8string();options.mediaControls=false;
    shell::MusicDesktopSession music(GetModuleHandleW(nullptr),options,{},{});
    Check(music.Restore()&&music.HandleMessage(
        LR"({"version":1,"scope":"music-desktop","action":"setEnabled","value":true})").has_value(),"music menu fixture");
    auto musicWindow=FindWindowW(L"LumeNativeDesktopWidget",nullptr);
    Check(musicWindow!=nullptr,"native music window");
    for(int style:{3,1,2}) {
        static std::vector<LumeWidgetMenu::Entry> captured;
        captured.clear();
        LumeWidgetMenu::SetWidgetPresenter([](HWND,POINT,const auto& items)->std::optional<UINT>{
            captured=items;return 0;
        });
        SendMessageW(musicWindow,WM_CONTEXTMENU,reinterpret_cast<WPARAM>(musicWindow),MAKELPARAM(100,100));
        LumeWidgetMenu::SetWidgetPresenter(nullptr);
        const auto current=std::stoi(nlohmann::json::parse(music.State()).at("style").get<std::string>());
        const auto parent=std::find_if(captured.begin(),captured.end(),[](const auto& entry){
            return entry.role==LumeWidgetMenu::Role::Style;
        });
        Check(parent!=captured.end()&&parent->children.size()==4&&parent->children[current-1].checked&&
            std::count_if(parent->children.begin(),parent->children.end(),[](const auto& e){return e.checked;})==1,
            "music menu always displays the actual selected style including Standard");
        Check(parent->children[2].label==L"横版唱片","music menu has the new wide vinyl name");
        Check(parent->children[3].label==L"自定义唱片","music menu has the custom vinyl style name");
        InstallWidgetPopover("zh-CN");
        musicChoice={style-1,false,false,GetTickCount64()+4000};
        SetTimer(owner,0x7812,30,DriveMusicChoice);
        SendMessageW(musicWindow,WM_CONTEXTMENU,reinterpret_cast<WPARAM>(musicWindow),MAKELPARAM(100,100));
        KillTimer(owner,0x7812);
        UninstallWidgetPopover();
        Check(musicChoice.chosen&&nlohmann::json::parse(music.State()).at("style")==std::to_string(style),
            "actual music popover dropdown commits the chosen style");
    }
    int prompts=0;
    const auto saved=Read(options.path);
    music.SetMembership(false,[&]{++prompts;});
    Check(nlohmann::json::parse(music.State()).at("style")=="1"&&music.Running(),
        "expiring membership keeps the standard player running");
    LumeWidgetMenu::SetWidgetPresenter([](HWND,POINT,const auto&)->std::optional<UINT>{
        return LumeWidgetMenu::PanelStyleCommand+2;
    });
    SendMessageW(musicWindow,WM_CONTEXTMENU,reinterpret_cast<WPARAM>(musicWindow),MAKELPARAM(100,100));
    LumeWidgetMenu::SetWidgetPresenter(nullptr);
    Check(prompts==1&&nlohmann::json::parse(music.State()).at("style")=="1"&&Read(options.path)==saved,
        "non-member vinyl shortcut is blocked without a settings write");
    music.SetMembership(true,{});
    Check(nlohmann::json::parse(music.State()).at("style")=="2","membership restores the selected record");
    music.SetMembership(false,{});
    LumeWidgetMenu::SetWidgetPresenter([](HWND,POINT,const auto&)->std::optional<UINT>{
        return LumeWidgetMenu::PanelStyleCommand;
    });
    SendMessageW(musicWindow,WM_CONTEXTMENU,reinterpret_cast<WPARAM>(musicWindow),MAKELPARAM(100,100));
    LumeWidgetMenu::SetWidgetPresenter(nullptr);
    music.SetMembership(true,{});
    Check(nlohmann::json::parse(music.State()).at("style")=="1"&&Read(options.path)!=saved,
        "choosing standard from the native menu replaces the suspended vinyl preference");
    music.Shutdown();
    DesktopWidgetController widgets;
    DesktopWidgetOptions widgetOptions;
    widgetOptions.instance=GetModuleHandleW(nullptr);widgetOptions.owner=owner;
    widgetOptions.directory=(root/"music-settings").u8string();widgetOptions.automaticDesktop=false;
    widgets.SetMembership(false,[&]{++prompts;});
    Check(widgets.Initialize(widgetOptions)&&!widgets.Add(W::Music,C::MusicStyleVinyl)&&
        !widgets.Apply(W::Music,C::MusicStyleVinylCompact)&&prompts==3&&!widgets.Ready(W::Music),
        "denied music choices allocate no windows or instances");
    widgets.SetMembership(true,{});
    Check(widgets.Prepare(W::Music)&&
        widgets.Apply(W::Music,C::MusicStyleVinylCompact)&&widgets.SetMusicMaterial("frosted-glass")&&
        widgets.SetMusicScale(160),"prepare a customized disabled music widget");
    MaterialSettings materials;
    Check(materials.Initialize((root/"music-material.json").u8string()),"music material test settings");
    DesktopWidgetPage page(W::Music,widgets,materials,{},{});
    page.Refresh("zh-CN");
    const PageBounds bounds{0,600,700,0};
    Check(page.Click(owner,bounds,575,156),"music appearance heading reset is clickable");
    const auto state=widgets.State(W::Music);
    Check(state.at("scale")==100&&state.at("width")==400&&state.at("height")==190&&
        state.at("style")=="3"&&state.at("material")=="frosted-glass"&&!state.at("enabled").get<bool>(),
        "music size reset preserves style, material and visibility");
    widgets.Shutdown();
    widgets.SetMembership(false,{});
    Check(widgets.Initialize(widgetOptions)&&widgets.State(W::Music).at("style")=="1"&&widgets.SetMusicScale(120),
        "saved vinyl loads as standard before account verification");
    widgets.Shutdown();
    widgets.SetMembership(true,{});
    Check(widgets.Initialize(widgetOptions)&&widgets.State(W::Music).at("style")=="3"&&
        widgets.State(W::Music).at("scale")==120,"updating player size does not overwrite a deferred record selection");
    widgets.Shutdown();
    // Style 4 (custom vinyl) is available without membership and exposes image actions in its context menu.
    {
        const unsigned char customPng[]={
            0x89,0x50,0x4e,0x47,0x0d,0x0a,0x1a,0x0a,0x00,0x00,0x00,0x0d,0x49,0x48,0x44,0x52,
            0x00,0x00,0x00,0x08,0x00,0x00,0x00,0x08,0x08,0x06,0x00,0x00,0x00,0xc4,0x0f,0xbe,
            0x8b,0x00,0x00,0x00,0x01,0x73,0x52,0x47,0x42,0x00,0xae,0xce,0x1c,0xe9,0x00,0x00,
            0x00,0x04,0x67,0x41,0x4d,0x41,0x00,0x00,0xb1,0x8f,0x0b,0xfc,0x61,0x05,0x00,0x00,
            0x00,0x09,0x70,0x48,0x59,0x73,0x00,0x00,0x0e,0xc3,0x00,0x00,0x0e,0xc3,0x01,0xc7,
            0x6f,0xa8,0x64,0x00,0x00,0x00,0x16,0x49,0x44,0x41,0x54,0x28,0x53,0x63,0xf8,0x1f,
            0xc0,0xf0,0x1f,0x1f,0x66,0x40,0x17,0x40,0xc7,0xc3,0x43,0x01,0x00,0x1d,0x7c,0x93,
            0x81,0x16,0xa3,0xcc,0x13,0x00,0x00,0x00,0x00,0x49,0x45,0x4e,0x44,0xae,0x42,0x60,0x82
        };
        const auto imagePath=root/"custom-menu-center.png";
        {
            std::ofstream out(imagePath,std::ios::binary);
            out.write(reinterpret_cast<const char*>(customPng),sizeof(customPng));
        }
        shell::MusicDesktopSessionOptions customOptions;
        customOptions.path=(root/"music-custom-menu.json").u8string();
        customOptions.mediaControls=false;
        customOptions.pickCenterImage=[imagePath](HWND)->std::optional<std::wstring>{return imagePath.wstring();};
        shell::MusicDesktopSession custom(GetModuleHandleW(nullptr),customOptions,{},{});
        custom.SetMembership(false,{});
        Check(custom.Restore()&&custom.HandleMessage(
            LR"({"version":1,"scope":"music-desktop","action":"setEnabled","value":true})").has_value()&&
            custom.HandleMessage(
            LR"({"version":1,"scope":"music-desktop","action":"setStyle","value":4})").has_value(),
            "style 4 is selectable without membership");
        auto customWindow=FindWindowW(L"LumeNativeDesktopWidget",nullptr);
        Check(customWindow!=nullptr,"style 4 native window");
        static std::vector<LumeWidgetMenu::Entry> captured;
        const auto captureMenu=[&]{
            captured.clear();
            LumeWidgetMenu::SetWidgetPresenter([](HWND,POINT,const auto& items)->std::optional<UINT>{
                captured=items;return 0;
            });
            SendMessageW(customWindow,WM_CONTEXTMENU,reinterpret_cast<WPARAM>(customWindow),MAKELPARAM(100,100));
            LumeWidgetMenu::SetWidgetPresenter(nullptr);
        };
        const auto hasLabel=[](const std::wstring& label){
            return std::any_of(captured.begin(),captured.end(),[&](const auto& e){return e.label==label;});
        };
        captureMenu();
        Check(hasLabel(L"更换唱片图片…")&&!hasLabel(L"恢复默认封面"),
            "style 4 menu shows choose action before custom image is set");
        LumeWidgetMenu::SetWidgetPresenter([](HWND,POINT,const auto&)->std::optional<UINT>{
            return LumeWidgetMenu::PanelActionCommand;
        });
        SendMessageW(customWindow,WM_CONTEXTMENU,reinterpret_cast<WPARAM>(customWindow),MAKELPARAM(100,100));
        LumeWidgetMenu::SetWidgetPresenter(nullptr);
        Check(nlohmann::json::parse(custom.State()).at("customCenter")==true,
            "style 4 menu choose action saves custom image");
        captureMenu();
        Check(hasLabel(L"更换唱片图片…")&&hasLabel(L"恢复默认封面"),
            "style 4 menu shows reset action after custom image is set");
        LumeWidgetMenu::SetWidgetPresenter([](HWND,POINT,const auto&)->std::optional<UINT>{
            return LumeWidgetMenu::PanelActionCommand+1;
        });
        SendMessageW(customWindow,WM_CONTEXTMENU,reinterpret_cast<WPARAM>(customWindow),MAKELPARAM(100,100));
        LumeWidgetMenu::SetWidgetPresenter(nullptr);
        Check(nlohmann::json::parse(custom.State()).at("customCenter")==false,
            "style 4 menu reset action clears custom image");
        // Verify right-click "无材质" (command 7) switches and checks the material menu item.
        LumeWidgetMenu::SetWidgetPresenter([](HWND,POINT,const auto&)->std::optional<UINT>{
            return 7u;
        });
        SendMessageW(customWindow,WM_CONTEXTMENU,reinterpret_cast<WPARAM>(customWindow),MAKELPARAM(100,100));
        LumeWidgetMenu::SetWidgetPresenter(nullptr);
        Check(nlohmann::json::parse(custom.State()).at("material")=="none",
            "style 4 menu no-material action persists none material");
        captureMenu();
        const auto matParent=std::find_if(captured.begin(),captured.end(),[](const auto& e){
            return e.role==LumeWidgetMenu::Role::Material;
        });
        const bool noneChecked=matParent!=captured.end()&&std::any_of(matParent->children.begin(),matParent->children.end(),
            [](const auto& child){return child.command==7u&&child.checked;});
        Check(noneChecked,"material submenu marks no-material as checked");
        custom.Shutdown();
        std::error_code ignored;
        fs::remove(imagePath,ignored);
    }
    {
        DesktopWidgetController guestWidgets;
        DesktopWidgetOptions guestOptions=widgetOptions;
        guestOptions.directory=(root/"music-custom-guest").u8string();
        guestWidgets.SetMembership(false,{});
        Check(guestWidgets.Initialize(guestOptions)&&guestWidgets.Add(W::Music,C::MusicStyleVinylCustom)&&
            guestWidgets.State(W::Music).at("style")=="4",
            "guest can add style 4 custom vinyl");
        Check(guestWidgets.SetMusicMaterial("none")&&guestWidgets.State(W::Music).at("material")=="none",
            "music settings API accepts none material");
        guestWidgets.Shutdown();
    }
}
win::WidgetBitmap SaveWindow(HWND hwnd,const fs::path& path) {
    RECT r{};GetClientRect(hwnd,&r);
    BITMAPINFO info{};info.bmiHeader.biSize=sizeof(BITMAPINFOHEADER);
    info.bmiHeader.biWidth=r.right;info.bmiHeader.biHeight=-r.bottom;
    info.bmiHeader.biPlanes=1;info.bmiHeader.biBitCount=32;info.bmiHeader.biCompression=BI_RGB;
    void* pixels=nullptr;auto bitmap=CreateDIBSection(nullptr,&info,DIB_RGB_COLORS,&pixels,nullptr,0);
    auto dc=CreateCompatibleDC(nullptr);auto old=SelectObject(dc,bitmap);
    SendMessageW(hwnd,WM_PRINTCLIENT,reinterpret_cast<WPARAM>(dc),PRF_CLIENT);
    win::WidgetBitmap frame{static_cast<unsigned>(r.right),static_cast<unsigned>(r.bottom),{}};
    const auto* data=static_cast<const std::uint32_t*>(pixels);
    frame.pixels.assign(data,data+frame.width*frame.height);
    Check(WritePng(frame,path.wstring()),"save panel preview");
    SelectObject(dc,old);DeleteDC(dc);DeleteObject(bitmap);
    return frame;
}
void CheckWidgetMenus(HWND owner,const fs::path& root) {
    using Menu=LumeWidgetMenu;
    using Role=Menu::Role;
    static std::vector<Menu::Entry> rows;
    static UINT selection;
    const auto choose=[](HWND window,UINT command){
        Check(window!=nullptr,"desktop window available for right click");
        rows.clear();selection=command;
        Menu::SetWidgetPresenter([](HWND,POINT,const auto& items)->std::optional<UINT>{
            rows=items;return selection;
        });
        SendMessageW(window,WM_CONTEXTMENU,reinterpret_cast<WPARAM>(window),MAKELPARAM(100,100));
        Menu::SetWidgetPresenter(nullptr);
        Check(std::any_of(rows.begin(),rows.end(),[](const auto& row){
            return row.role==Role::Size&&!row.children.empty();
        }),"right-click size choices");
        for(const auto& row:rows) {
            if(row.command==command)return;
            for(const auto& child:row.children)if(child.command==command)return;
        }
        Check(false,"command available in actual right-click menu");
    };
    const auto toggle=[](UINT command){
        return std::any_of(rows.begin(),rows.end(),[&](const auto& row){
            return row.command==command&&row.role==Role::Toggle&&row.checked;
        });
    };
    const auto blue=[]{
        return std::any_of(rows.begin(),rows.end(),[](const auto& row){return row.color==0x007affu;});
    };
    TimeWidgetController clocks;
    Check(clocks.Initialize(GetModuleHandleW(nullptr),(root/"menu-clock.json").u8string(),[&]{return owner;},[]{},[]{})&&
        clocks.Add(C::ClockFlip),"add flip for right click");
    auto window=FindWindowW(L"LumeNativeDesktopClock",nullptr);
    choose(window,Menu::ClockDateCommand);
    Check(toggle(Menu::ClockDateCommand)&&blue()&&!clocks.Settings().Active().showDate,"date switch and accent");
    choose(window,Menu::Clock12HourCommand);
    Check(!toggle(Menu::ClockDateCommand)&&clocks.Settings().Active().twelveHour,"time format submenu");
    choose(window,Menu::ClockFlipCommand);
    Check(toggle(Menu::ClockFlipCommand)&&!clocks.Settings().Active().animateFlip,"animation switch");
    choose(window,Menu::ClockGridCommand);
    Check(toggle(Menu::ClockGridCommand)&&!clocks.Settings().Active().grid,"clock grid switch");
    choose(window,Menu::ClockSolidCommand);
    Check(clocks.Settings().Active().material==clock::kMaterialSolid,"ordinary material applies from the actual clock menu");
    choose(window,0);
    Check(std::any_of(rows.begin(),rows.end(),[](const auto& row){return row.command==Menu::ClockPanelColorCommand;}),
        "ordinary clock exposes its background colour");
    choose(window,8);
    Check(clocks.Settings().Active().material==clock::kMaterialLiquid,"ordinary clock can return to liquid glass");
    int prompts=0;
    clocks.SetMembership(false,[&]{++prompts;});
    choose(window,28);
    Check(!clocks.Apply(C::ClockDayProgress)&&!clocks.Add(C::ClockGradient)&&prompts==3&&
        clocks.InstanceCount()==1&&clocks.Settings().style=="flip","guest cannot pick member clocks by menu, settings or gallery");
    clocks.SetMembership(true,{});
    choose(window,29);
    Check(clocks.Settings().style=="dayProgress"&&clocks.Add(C::ClockGradient)&&clocks.NeedsWeather(),
        "member menu and second instance use premium styles");
    clocks.SetMembership(false,{});
    Check(!clocks.NeedsWeather()&&clocks.Settings().style=="welfare"&&
        clocks.SelectInstance(1)&&clocks.Settings().style=="welfare","membership loss resets all visible clocks");
    clocks.Shutdown();
    Check(clocks.Initialize(GetModuleHandleW(nullptr),(root/"menu-clock.json").u8string(),[&]{return owner;},[]{},[]{})&&
        clocks.Settings().style=="welfare"&&!clocks.NeedsWeather(),"startup must not render premium clocks before sign-in");
    clocks.SetMembership(true,{});
    Check(clocks.SelectInstance(1)&&clocks.Settings().style=="dayProgress"&&
        clocks.SelectInstance(2)&&clocks.Settings().style=="gradient","membership restores both clocks");
    clocks.SetMembership(false,{});
    Check(clocks.Apply(C::ClockOrbit),"free clock can replace fallback");
    clocks.SetMembership(true,{});
    Check(clocks.Settings().style=="orbit","a manual free style choice wins over membership recovery");
    clocks.Shutdown();
    DesktopWidgetController widgets;
    DesktopWidgetOptions options;
    options.instance=GetModuleHandleW(nullptr);options.owner=owner;options.directory=(root/"menu-widgets").u8string();
    options.automaticDesktop=false;
    Check(widgets.Initialize(options)&&widgets.Add(W::Countdown,C::CountdownHeader),"add countdown for right click");
    window=FindWindowW(L"LumeNativeDesktopWidget",L"Lume 倒数日");
    choose(window,Menu::CountdownGridCommand);
    Check(blue()&&toggle(Menu::CountdownGridCommand)&&!widgets.State(W::Countdown).at("grid").get<bool>(),
        "countdown accent and grid switch");
    choose(window,Menu::CountdownEditCommand);
    Pump();
    const auto editor=FindWindowW(L"LumeTodoSheetWindow",nullptr);
    Check(editor&&!toggle(Menu::CountdownGridCommand),"countdown opens title and date editor");
    SendMessageW(editor,WM_CLOSE,0,0);
    widgets.Shutdown();Pump();
}
void Run(const fs::path& root) {
    fs::create_directories(root);
    const auto owner=CreateWindowExW(WS_EX_TOOLWINDOW,L"STATIC",L"Gallery test",WS_POPUP,0,0,800,700,nullptr,nullptr,GetModuleHandleW(nullptr),nullptr);
    Check(owner!=nullptr,"owner");
    CheckWidgetMenus(owner,root);
    CheckMusicSettings(owner,root);
    {
        WidgetGalleryPreview renderer;
        std::set<W> components;
        std::set<W> completed;
        W previous=W::Time;
        int index=0;
        std::vector<std::pair<labels::Text,win::WidgetBitmap>> newStyles;
        for(const auto& entry:WidgetGalleryEntries()) {
            if(entry.component!=previous) {
                completed.insert(previous);
                Check(!completed.count(entry.component),"all styles of each component remain together");
                previous=entry.component;
            }
            components.insert(entry.component);
            for(unsigned dpi:{96u,192u}) {
                win::WidgetBitmap image;
                Check(renderer.Render(entry,dpi,image)&&image.width&&image.height&&
                    image.pixels.size()==static_cast<std::size_t>(image.width)*image.height,"every style renders at 100 and 200 percent");
                Check(std::count_if(image.pixels.begin(),image.pixels.end(),[](auto pixel){return (pixel>>24)>8;})>40,"preview has visible content");
                Check(entry.Square()==(image.width==image.height),"preview layout matches rendered aspect");
                if(dpi==96)Check(WritePng(image,(root/("style-"+std::to_string(index)+".png")).wstring()),"save style preview");
                const bool added=(entry.component==W::Time&&entry.style>=13)||
                    (entry.component==W::Calendar&&entry.style==8)||(entry.component==W::Weather&&entry.style==5)||
                    (entry.component==W::Music&&entry.style>=2);
                if(dpi==96&&added)newStyles.push_back({entry.name,std::move(image)});
            }
            ++index;
        }
        Check(components.size()==12&&index==49&&newStyles.size()==10,"all current component types and styles");
        win::WidgetCanvas sheet;win::WidgetBitmap image;
        const float sheetHeight=88+static_cast<float>((newStyles.size()+2)/3)*240+4;
        Check(sheet.Begin(1280,sheetHeight,96),"new styles sheet canvas");
        sheet.Rounded({0,0,1280,sheetHeight},0,0x10151f);
        sheet.Text(L"Lume  /  新增组件样式",{24,12,1100,40},24,0xf1f5ff,1,true);
        sheet.Text(L"原生绘制预览 · 天气和音乐使用示例数据 · 玻璃底板为预览背景",
            {24,52,1200,22},12,0x9daec5);
        for(std::size_t i=0;i<newStyles.size();++i){
            const float x=24+static_cast<float>(i%3)*416,y=88+static_cast<float>(i/3)*240;
            const auto& frame=newStyles[i].second;
            const float width=static_cast<float>(frame.width),height=static_cast<float>(frame.height);
            sheet.Rounded({x+(400-width)/2,y,width,height},22,0x252d3b);
            sheet.OutlineRounded({x+(400-width)/2,y,width,height},22,0x7d91b1,.8f,.22f);
            sheet.Text(newStyles[i].first.simplified,{x,y+198,400,24},14,0xc6d4e8,1,true,win::WidgetTextAlign::Center);
        }
        Check(sheet.Finish(image),"new styles sheet background");
        for(std::size_t i=0;i<newStyles.size();++i){
            const auto& frame=newStyles[i].second;
            const unsigned left=24+static_cast<unsigned>(i%3)*416+(400-frame.width)/2;
            const unsigned top=88+static_cast<unsigned>(i/3)*240;
            for(unsigned y=0;y<frame.height;++y)for(unsigned x=0;x<frame.width;++x){
                const auto source=frame.pixels[y*frame.width+x];
                const unsigned a=source>>24;
                auto& destination=image.pixels[(top+y)*image.width+left+x];
                unsigned result=0xff000000;
                for(unsigned shift:{0u,8u,16u}){
                    const unsigned channel=std::min(255u,((source>>shift)&255)+(((destination>>shift)&255)*(255-a)+127)/255);
                    result|=channel<<shift;
                }
                destination=result;
            }
        }
        Check(WritePng(image,(root/"new-styles.png").wstring()),"new styles sheet saved");
    }
    {
        win::ClockRenderer renderer;
        auto look=clock::DefaultProfiles()[clock::Index(clock::Style::Flip)];
        SYSTEMTIME now{2026,12,1,21,23,59,59,0};
        win::ClockBitmap before,turn,after;
        Check(renderer.Render(clock::Style::Flip,look,now,96,before,true),"flip renders six digits");
        now.wHour=now.wMinute=now.wSecond=0;now.wDay=22;now.wDayOfWeek=2;
        Check(renderer.Render(clock::Style::Flip,look,now,96,turn,true)&&renderer.Animating(),"midnight starts flip");
        Sleep(160);
        Check(renderer.Render(clock::Style::Flip,look,now,96,turn,true)&&turn.pixels!=before.pixels,"changed digit faces animate");
        Check(WritePng({turn.width,turn.height,turn.pixels},(root/"flip-midnight.png").wstring()),"save flip frame");
        look.animateFlip=false;
        Check(renderer.Render(clock::Style::Flip,look,now,96,after,true)&&!renderer.Animating(),"animation switch stops frame work");
        look.twelveHour=true;look.showDate=false;look.grid=false;
        Check(renderer.Render(clock::Style::Flip,look,now,192,after,true)&&after.width==800,"12-hour layout renders at 200 percent");
    }
    {
        DesktopWidgetController widgets;
        DesktopWidgetOptions options;
        options.instance=GetModuleHandleW(nullptr);options.owner=owner;options.directory=(root/"widgets").u8string();
        options.automaticDesktop=false;
        widgets.SetMembership(true,{});
        Check(widgets.Initialize(options),"initialize widgets");
        TimeWidgetController clocks;
        clocks.SetMembership(true,{});
        const auto clockPath=(root/"clock.json").u8string();
        Check(clocks.Initialize(GetModuleHandleW(nullptr),clockPath,[&]{return owner;},[]{},[]{}),"initialize clocks");
        Check(clocks.Apply(C::ClockEnable)&&clocks.Apply(C::ClockSimple),"customize existing clock");
        const auto original=Read(clockPath);
        int clockCount=1;
        for(const auto& entry:WidgetGalleryEntries()) {
            if(entry.component==W::Time) {
                if(clocks.InstanceCount()<16) {
                    Check(clocks.Add(entry.command),"add selected clock style");
                    Check(clocks.InstanceCount()==static_cast<std::size_t>(++clockCount),"one new clock per click");
                } else {
                    Check(!clocks.Add(entry.command)&&clocks.InstanceCount()==16,"full clock group stays bounded");
                    Check(clocks.Apply(entry.command),"last slot can select remaining clock styles");
                }
                Check(static_cast<int>(clock::ParseStyle(clocks.Settings().style))==entry.style,"clock uses selected style");
                Check(Read(clockPath)==original,"existing clock preferences unchanged");
            }else {
                const auto previous=widgets.State(entry.component);
                Check(widgets.Add(entry.component,entry.command),"add selected widget style");
                const auto state=widgets.State(entry.component);
                Check(widgets.Enabled(entry.component),"added widget enabled");
                const auto& settings=state.contains("calendar")?state.at("calendar"):state;
                if(settings.contains("style")&&entry.component!=W::Spectrum)
                    Check(settings.at("style")==std::to_string(entry.style),"widget uses selected numbered style");
                if(!previous.empty()) {
                    const auto& previousSettings=previous.contains("calendar")?previous.at("calendar"):previous;
                    if(previousSettings.value("enabled",false))
                        Check(state.value("instances",0)>previous.value("instances",0),"one new instance per click");
                }
            }
            Pump();
        }
        Check(clocks.Apply(C::ClockFlip),"select flip for its option checks");
        const auto flipIndex=clocks.SelectedInstance();
        Check(clocks.Apply(C::ClockDateOff)&&clocks.Apply(C::Clock12Hour)&&clocks.Apply(C::ClockFlipOff)&&
            clocks.Apply(C::ClockGridOff),"flip options apply");
        const auto& optionsSaved=clocks.Settings().Active();
        Check(!optionsSaved.showDate&&optionsSaved.twelveHour&&!optionsSaved.animateFlip&&!optionsSaved.grid,
            "flip options retained in active profile");
        Check(widgets.Apply(W::Countdown,C::CountdownGridOff),"countdown grid option applies");
        while(clocks.InstanceCount()<16)Check(clocks.Add(C::ClockSimple),"fill clock slots");
        Check(!clocks.Add(C::ClockSimple)&&clocks.InstanceCount()==16,"full group rejects without changing existing instances");
        clocks.Shutdown();
        Check(clocks.Initialize(GetModuleHandleW(nullptr),clockPath,[&]{return owner;},[]{},[]{}),"restart clocks");
        Check(clocks.InstanceCount()==16&&Read(clockPath)==original,"added clocks persist and original survives restart");
        Check(clocks.SelectInstance(static_cast<int>(flipIndex))&&clocks.Settings().style=="flip"&&
            !clocks.Settings().Active().showDate&&clocks.Settings().Active().twelveHour&&
            !clocks.Settings().Active().animateFlip&&!clocks.Settings().Active().grid,
            "new flip preferences survive restart");
        widgets.Shutdown();
        Check(widgets.Initialize(options)&&widgets.Apply(W::Countdown,static_cast<C>(static_cast<int>(C::CountdownInstanceFirst)+3))&&widgets.State(W::Countdown).at("style")=="4"&&
            !widgets.State(W::Countdown).at("grid").get<bool>(),"header countdown and grid setting survive restart");
        clocks.Shutdown();widgets.Shutdown();Pump();
    }
    {
        win::MenuBarRuntime::Options options;
        options.instance=GetModuleHandleW(nullptr);options.owner=owner;options.systemEffects=false;
        options.materialEffects=true;
        options.foregroundWindow=[]{return static_cast<HWND>(nullptr);};
        int wallpaperOpens=0,widgetOpens=0,dismissals=0;
        SettingsCanvas settingsCanvas;
        Check(settingsCanvas.Initialize("zh-CN"),"initialize the production settings font owner");
        WidgetGalleryPanel panel;
        int addClicks=0,manageClicks=0;
        C last=C::Ready;
        WallpaperController controller([](bool,const wallpaper::CatalogCursor&,const std::atomic<bool>&){
            return wallpaper::CatalogResult{{},"fixture-offline"};
        });
        Check(controller.Initialize(GetModuleHandleW(nullptr),nullptr,(root/"wallpaper").u8string(),{},{}),"offline wallpaper");
        WallpaperPanel wallpapers(controller);
        wallpapers.Configure((root/"covers").u8string(),&settingsCanvas);
        unsigned titleReads=0;
        panel.Configure(&settingsCanvas,[&](const auto& entry){++addClicks;last=entry.command;return true;},[&]{++manageClicks;},
            [&]{++titleReads;return wallpapers.TitleCover();});
        const auto firstCover=wallpapers.TitleCover();
        Check(firstCover&&firstCover->width&&firstCover->height,"first wallpaper cover ready before either panel");
        bool animations=false;
        options.wallpaperHandler=[&](HWND h,RECT r){if(h){++wallpaperOpens;wallpapers.Toggle(h,r,"zh-CN",animations);}else wallpapers.Close();};
        options.widgetHandler=[&](HWND h,RECT r){if(h){++widgetOpens;panel.Toggle(h,r,"zh-CN",animations);}else{++dismissals;panel.Close();}};
        win::MenuBarRuntime bar;
        menu_bar::Preferences prefs;
        Check(bar.Initialize(options,prefs),"bar starts");
        bar.Refresh();Pump();
        const auto handles=bar.Handles();Check(!handles.empty(),"bar exists");
        const auto handle=handles.front();RECT bounds{};GetWindowRect(handle,&bounds);
        win::WidgetBitmap barFrame;
        Check(bar.CaptureFrame(handle,barFrame)&&WritePng(barFrame,(root/"top-bar.png").wstring()),"save spaced bar");
        const auto widget=bar.WidgetAnchor(handle),wallpaper=bar.WallpaperAnchor(handle);
        Check(!IsRectEmpty(&widget)&&!IsRectEmpty(&wallpaper)&&widget.left>=wallpaper.right,"distinct adjacent shortcuts");
        const auto click=[&](HWND h,int x,int y){SendMessageW(h,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(x,y));SendMessageW(h,WM_LBUTTONUP,0,MAKELPARAM(x,y));Pump();};
        click(handle,(widget.left+widget.right)/2-bounds.left,(widget.bottom-widget.top)/2);
        Check(panel.Handle()!=nullptr&&widgetOpens==1&&!wallpaperOpens,"widget button opens only component gallery");
        auto popup=panel.Handle();const auto dpi=GetDpiForWindow(popup);
        const auto dip=[&](int v){return MulDiv(v,dpi,96);};
        const auto green=[&](const win::WidgetBitmap& image,int x,int y){
            const auto pixel=image.pixels.at(dip(y)*image.width+dip(x));
            return ((pixel>>8)&255)>((pixel>>16)&255)+80;
        };
        Check(!green(SaveWindow(popup,root/"panel-all.png"),45,175),"plus hidden at rest");
        const auto hover=[&](int y){SendMessageW(popup,WM_MOUSEMOVE,0,MAKELPARAM(dip(140),dip(y)));UpdateWindow(popup);};
        hover(175);
        Check(green(SaveWindow(popup,root/"panel-hover.png"),45,175),"hover reveals green add button inside the preview");
        SendMessageW(popup,WM_MOUSELEAVE,0,0);UpdateWindow(popup);
        Check(!green(SaveWindow(popup,root/"panel-leave.png"),45,175),"leaving hides plus");
        click(popup,dip(140),dip(205));
        Check(!addClicks&&panel.Handle()==popup,"preview click neither adds nor opens settings");
        hover(175);
        click(popup,dip(40),dip(170));
        Check(addClicks==1&&last==C::ClockWelfare,"rectangle plus adds matching style");
        const auto wheel=[&](int delta){
            SendMessageW(popup,WM_MOUSEWHEEL,MAKEWPARAM(0,static_cast<WORD>(delta)),0);Pump();
        };
        wheel(-1220);
        hover(440);
        const auto mixed=SaveWindow(popup,root/"panel-mixed.png");
        Check(green(mixed,75,389),"square follows wide clocks in the same list");
        const auto alpha=[&](int x,int y){return mixed.pixels.at(dip(y)*mixed.width+dip(x))>>24;};
        if(alpha(14,55)<250) {
            std::set<std::uint32_t> colors;
            for(int y=23;y<61;++y)for(int x=15;x<203;++x)
                if(alpha(x,y)>250)colors.insert(mixed.pixels.at(dip(y)*mixed.width+dip(x))&0xffffff);
            Check(colors.size()>40&&titleReads==1,"widget title paints the shared first wallpaper cover");
            // The material is a separate visual. Only the input alpha may
            // remain in clear areas of the widget's foreground bitmap.
            Check(alpha(140,130)>150&&alpha(45,177)<=2&&alpha(80,409)<=2,
                "pale surround leaves both desktop glass panes unobstructed");
            std::cout<<"Desktop glass foreground alpha: "<<alpha(45,177)<<", "<<alpha(80,409)<<'\n';
        }else std::cout<<"Opaque fallback (material unavailable)\n";
        click(popup,dip(70),dip(384));
        Check(addClicks==2&&last==C::ClockAnalogClassic,"square plus adds matching style");
        const auto& gallery=WidgetGalleryEntries();
        const auto timeCount=std::count_if(gallery.begin(),gallery.end(),[](const auto& item){return item.component==W::Time;});
        wheel(-305*static_cast<int>(timeCount-4));
        hover(210);
        Check(green(SaveWindow(popup,root/"panel-calendar.png"),45,175),"calendar plus uses the same inset");
        click(popup,dip(40),dip(170));
        Check(addClicks==3&&last==C::CalendarSpacious,"wide calendar follows square clocks");
        click(popup,dip(175),dip(82));
        SaveWindow(popup,root/"panel-focus.png");
        SendMessageW(popup,WM_MOUSEWHEEL,MAKEWPARAM(0,static_cast<WORD>(-WHEEL_DELTA)),0);Pump();
        SendMessageW(popup,WM_KEYDOWN,VK_HOME,0);SendMessageW(popup,WM_KEYDOWN,VK_RETURN,0);Pump();
        Check(addClicks==4&&last==C::Ready,"keyboard selection returns to the first productivity widget");
        click(popup,dip(30),dip(82));
        const auto showStyle=[&](C command,const char* file) {
            SendMessageW(popup,WM_KEYDOWN,VK_HOME,0);
            const auto selected=std::find_if(gallery.begin(),gallery.end(),[&](const auto& item){return item.command==command;});
            Check(selected!=gallery.end(),"style available in gallery");
            for(auto i=gallery.begin();i!=selected;++i)SendMessageW(popup,WM_KEYDOWN,VK_DOWN,0);
            Pump();SaveWindow(popup,root/file);
        };
        showStyle(C::CountdownHeader,"panel-countdown-new.png");
        showStyle(C::ClockFlip,"panel-clock-new.png");
        int prompts=0;
        panel.SetMembership(false,[&]{++prompts;});
        showStyle(C::ClockDayProgress,"panel-clock-membership.png");
        SendMessageW(popup,WM_KEYDOWN,VK_RETURN,0);Pump();
        Check(prompts==1&&addClicks==4&&!panel.Handle(),"member previews stay visible but guest keyboard activation is gated");
        panel.SetMembership(true,{});
        panel.Toggle(handle,bar.WidgetAnchor(handle),"zh-CN",false);Pump();
        popup=panel.Handle();
        showStyle(C::MusicStyleVinylCompact,"panel-music-membership.png");
        SendMessageW(popup,WM_KEYDOWN,VK_RETURN,0);Pump();
        Check(addClicks==5&&last==C::MusicStyleVinylCompact,"verified member can add wide vinyl from the gallery");
        prefs.widgetShortcut=false;
        Check(bar.Apply(prefs)&&!panel.Handle()&&dismissals==1&&bar.Handles()==handles,"disable closes gallery without recreating bars");
        const auto hiddenWidget=bar.WidgetAnchor(handle),keptWallpaper=bar.WallpaperAnchor(handle);
        Check(IsRectEmpty(&hiddenWidget)&&!IsRectEmpty(&keptWallpaper),"wallpaper remains available");
        prefs.widgetShortcut=true;Check(bar.Apply(prefs),"reenable shortcut");
        for(const char* language:{"zh-CN","zh-TW","en"}) {
            settingsCanvas.SetLanguage(language);
            SettingsCanvas popupCanvas;
            Check(popupCanvas.InitializePopup(language,&settingsCanvas)&&
                popupCanvas.note&&popupCanvas.note==settingsCanvas.note,
                "the shared popup path retains the caption font in every language");
            const auto anchor=bar.WidgetAnchor(handle);
            panel.Toggle(handle,anchor,language,false);Pump();
            Check(panel.Handle()!=nullptr,"localized panel opens");
            SaveWindow(panel.Handle(),root/(std::string("panel-")+language+".png"));
            SendMessageW(panel.Handle(),WM_KEYDOWN,VK_ESCAPE,0);Pump();
            Check(!panel.Handle(),"escape closes");
        }
        const auto shortcut=[&](RECT anchor,bool cancel) {
            const POINT screen{(anchor.left+anchor.right)/2,(anchor.bottom+anchor.top)/2};
            const HWND receiver=WindowFromPoint(screen);
            const auto source=wallpapers.Handle()?wallpapers.Handle():panel.Handle();
            bool covered=false;
            for(auto h=GetWindow(handle,GW_HWNDFIRST);h;h=GetWindow(h,GW_HWNDNEXT)) {
                if(!source||GetPropW(h,window_ids::GlassSurfaceOwnerProp)!=source||!IsWindowVisible(h))continue;
                RECT rect{};GetWindowRect(h,&rect);
                auto region=CreateRectRgn(0,0,0,0);
                if(GetWindowRgn(h,region)!=ERROR) {
                    RECT box{};GetRgnBox(region,&box);OffsetRect(&box,rect.left,rect.top);
                    std::cout<<"glass top "<<box.top<<", bar bottom "<<anchor.bottom<<", hit bar "<<(receiver==handle)<<std::endl;
                    covered=covered||box.top<anchor.bottom;
                }
                DeleteObject(region);
            }
            Check(!covered,"popup material overlaps the shortcut strip");
            Check(receiver==handle,"actual pointer reaches the adjacent shortcut");
            const auto point=MAKELPARAM(screen.x-bounds.left,screen.y-bounds.top);
            SendMessageW(receiver,WM_LBUTTONDOWN,MK_LBUTTON,point);
            if(cancel)SendMessageW(handle,WM_CANCELMODE,0,0);
            SendMessageW(handle,WM_LBUTTONUP,0,point);
            Pump(800);
        };
        for(bool enabled:{false,true}) {
            animations=enabled;
            shortcut(bar.WallpaperAnchor(handle),enabled);
            Check(wallpapers.Handle()&&!panel.Handle(),"single press to wallpaper");
            const auto wallpaperFrame=SaveWindow(wallpapers.Handle(),root/(enabled?"wallpaper-animated.png":"wallpaper-title.png"));
            const auto wallpaperDpi=GetDpiForWindow(wallpapers.Handle());
            const auto alphaAt=[&](int x,int y){
                return wallpaperFrame.pixels.at(MulDiv(y,wallpaperDpi,96)*wallpaperFrame.width+MulDiv(x,wallpaperDpi,96))>>24;
            };
            std::set<std::uint32_t> colors;
            for(int y=23;y<61;++y)for(int x=15;x<203;++x)
                if(alphaAt(x,y)>250)colors.insert(wallpaperFrame.pixels.at(
                    MulDiv(y,wallpaperDpi,96)*wallpaperFrame.width+MulDiv(x,wallpaperDpi,96))&0xffffff);
            Check(colors.size()>40&&wallpapers.TitleCover()->pixels==firstCover->pixels,
                "wallpaper title retains the actual first cover");
            shortcut(bar.WidgetAnchor(handle),true);
            Check(!wallpapers.Handle()&&panel.Handle(),"single press to widgets despite cancellation");
        }
        Check(wallpaperOpens==2&&widgetOpens==3,"one toggle per press in both directions");
        const auto materialCount=bar.Inspect().materialLeases;
        prefs.material=menu_bar::Material::Liquid;
        Check(bar.Apply(prefs)&&bar.Handles()==handles,"liquid glass applies without recreating the bar");
        Pump(1000);
        const auto liquid=bar.Inspect();
        Check(liquid.materialLeases==materialCount&&liquid.materialsReady>0&&!liquid.materialFailures,
            "liquid glass uses the existing material presenter and reaches a ready frame");
        Check(bar.CaptureFrame(handle,barFrame)&&WritePng(barFrame,(root/"top-bar-liquid.png").wstring()),"liquid bar foreground");
        SaveWindow(panel.Handle(),root/"panel-shared-cover.png");
        shortcut(bar.WallpaperAnchor(handle),false);
        Check(wallpapers.Handle()&&!panel.Handle(),"liquid bar wallpaper shortcut remains clickable");
        shortcut(bar.WidgetAnchor(handle),false);
        Check(panel.Handle()&&!wallpapers.Handle(),"liquid bar widget shortcut remains clickable");
        RECT panelBounds{};GetClientRect(panel.Handle(),&panelBounds);
        click(panel.Handle(),dip(120),panelBounds.bottom-dip(20));
        Pump(160);
        Check(manageClicks==1&&!panel.Handle(),"footer opens component management");
        auto lowAnchor=bar.WidgetAnchor(handle);
        MONITORINFO monitor{sizeof(monitor)};
        Check(GetMonitorInfoW(MonitorFromRect(&lowAnchor,MONITOR_DEFAULTTONEAREST),&monitor),"short viewport monitor");
        lowAnchor.bottom=monitor.rcWork.bottom-338;lowAnchor.top=lowAnchor.bottom-30;
        panel.Toggle(handle,lowAnchor,"en",false);Pump();
        Check(panel.Handle()!=nullptr,"short viewport panel opens");
        SendMessageW(panel.Handle(),WM_KEYDOWN,VK_END,0);Pump();
        SendMessageW(panel.Handle(),WM_KEYDOWN,VK_RETURN,0);Pump();
        Check(addClicks==6,"short viewport keyboard selection remains reachable");
        panel.Close();
        panel.Toggle(handle,bar.WidgetAnchor(handle),"zh-CN",true);Pump(400);
        auto animated=panel.Handle();
        for(int tab=1;tab<4;++tab) {
            const auto before=SaveWindow(animated,root/("tab-before-"+std::to_string(tab)+".png"));
            SendMessageW(animated,WM_LBUTTONDOWN,MK_LBUTTON,MAKELPARAM(dip(tab*70+35),dip(82)));
            SendMessageW(animated,WM_LBUTTONUP,0,MAKELPARAM(dip(tab*70+35),dip(82)));Pump(35);
            const auto middle=SaveWindow(animated,root/("tab-slide-"+std::to_string(tab)+".png"));
            Pump(320);
            const auto after=SaveWindow(animated,root/("tab-after-"+std::to_string(tab)+".png"));
            Check(middle.pixels!=before.pixels&&middle.pixels!=after.pixels,"each category has an intermediate sliding frame");
        }
        SendMessageW(animated,WM_KEYDOWN,VK_LEFT,0);Pump(45);
        SendMessageW(animated,WM_KEYDOWN,VK_RIGHT,0);Pump(350);
        SendMessageW(animated,WM_KEYDOWN,VK_HOME,0);
        SendMessageW(animated,WM_KEYDOWN,VK_RETURN,0);Pump();
        Check(addClicks==7&&last==C::WeatherStyle1,"fast reversal keeps destination page actions");
        panel.Close();wallpapers.Toggle(handle,bar.WallpaperAnchor(handle),"zh-CN",false);Pump(70);
        const auto wallpaperWindow=wallpapers.Handle();
        const auto panelDpi=GetDpiForWindow(wallpaperWindow);
        const auto px=[&](int v){return MulDiv(v,panelDpi,96);};
        const auto panelClick=[&](int x,int y){click(wallpaperWindow,px(x),px(y));};
        const auto marker=[&](const win::WidgetBitmap& image,int center) {
            // Count bright pixels in the underline band, clear of text and the tab labels.
            int lit=0;
            for(int y=px(96);y<px(102);++y) for(int x=px(center-7);x<px(center+7);++x) {
                const auto color=image.pixels.at(y*image.width+x);
                if((color&255)>220 && ((color>>8)&255)>220 && ((color>>16)&255)>220)++lit;
            }
            return lit>=px(6);
        };
        panelClick(140,84);
        Check(marker(SaveWindow(wallpaperWindow,root/"wallpaper-latest.png"),140),"center tab selects latest");
        panelClick(264,84);
        Check(marker(SaveWindow(wallpaperWindow,root/"wallpaper-mine.png"),233),"right edge belongs to downloads");
        SendMessageW(wallpaperWindow,WM_KEYDOWN,VK_RIGHT,0);
        Pump();
        Check(marker(SaveWindow(wallpaperWindow,root/"wallpaper-featured-return.png"),47),
              "right from downloads wraps directly to featured");
        SendMessageW(wallpaperWindow,WM_KEYDOWN,VK_LEFT,0);
        Pump();
        Check(marker(SaveWindow(wallpaperWindow,root/"wallpaper-left-wrap.png"),233),
              "left from featured wraps directly to downloads");
        // Only drive the selector: the test never applies a wallpaper to the desktop.
        auto& projection=const_cast<WallpaperState&>(controller.State());
        WallpaperItem local;
        local.id="panel-local";
        local.title=L"测试壁纸";
        local.downloaded=local.inLibrary=true;
        const auto coverPath=root/"wallpaper-test-cover.png";
        Check(WritePng({firstCover->width,firstCover->height,firstCover->pixels},coverPath.wstring()),
              "prepare local panel cover");
        local.thumbnail=coverPath.u8string();
        projection.items={local};
        projection.displays.resize(2);
        projection.displays[0].id=79;
        projection.displays[0].wallpaperId=local.id;
        projection.displays[0].state="playing";
        projection.displays[1].id=153;
        ++projection.itemsVersion;
        wallpapers.DataChanged();
        Pump(150);
        const auto moveTo=[&](int x,int y){
            SendMessageW(wallpaperWindow,WM_MOUSEMOVE,0,MAKELPARAM(MulDiv(x,panelDpi,96),MulDiv(y,panelDpi,96)));
            Pump(35);
        };
        moveTo(140,185);
        const auto normal=SaveWindow(wallpaperWindow,root/"wallpaper-card.png");
        panelClick(140,185);
        moveTo(220,237);
        const auto selectedCard=SaveWindow(wallpaperWindow,root/"wallpaper-action.png");
        panelClick(220,237);
        const auto screenOptions=SaveWindow(wallpaperWindow,root/"wallpaper-targets.png");
        const auto changedPixels=[&](const auto& a,const auto& b) {
            int n=0;
            for(int y=133;y<176;++y) for(int x=108;x<243;++x) {
                const auto at=MulDiv(y,panelDpi,96)*a.width+MulDiv(x,panelDpi,96);
                if(a.pixels.at(at)!=b.pixels.at(at))++n;
            }
            return n;
        };
        Check(changedPixels(normal,selectedCard)<50 && changedPixels(selectedCard,screenOptions)>500,
              "only the bottom-right action opens the screen menu");
        SendMessageW(wallpaperWindow,WM_KEYDOWN,VK_ESCAPE,0);
        Pump();
        Check(wallpapers.Handle()==wallpaperWindow,"dismiss screen list without leaving the wallpaper panel");
        projection.items.resize(4,local);
        for(std::size_t i=1;i<projection.items.size();++i) projection.items[i].id+=std::to_string(i);
        ++projection.itemsVersion;
        wallpapers.DataChanged();
        Pump(100);
        moveTo(234,84);
        const auto tabs=SaveWindow(wallpaperWindow,root/"wallpaper-three-tabs.png");
        Check(marker(tabs,233) && !marker(tabs,47) && !marker(tabs,140),"only the third tab is selected");
        // The same official cover, downloaded or not, must be unobstructed at rest.
        panelClick(140,84);
        Pump(120);
        auto remote=local;
        remote.id="panel-remote";
        remote.title=L"伊犁绿色山脊";
        remote.official=remote.inCatalog=true;
        remote.downloaded=remote.inLibrary=false;
        remote.panelRank=1;
        projection.items={remote};
        projection.hasImages=true;
        projection.displays.resize(2);
        projection.displays[0].id=79;
        projection.displays[1].id=153;
        ++projection.itemsVersion;
        wallpapers.DataChanged();
        Pump(150);
        const auto available=SaveWindow(wallpaperWindow,root/"wallpaper-available.png");
        // Capture the hover before the private desktop posts WM_MOUSELEAVE for
        // its real cursor, which need not be over the injected pointer position.
        const auto hoverAction=[&]{
            SendMessageW(wallpaperWindow,WM_MOUSEMOVE,0,MAKELPARAM(px(149),px(238)));
            UpdateWindow(wallpaperWindow);
        };
        hoverAction();
        const auto download=SaveWindow(wallpaperWindow,root/"wallpaper-download-apply.png");
        moveTo(140,84);
        projection.items[0].downloaded=true;
        ++projection.itemsVersion;
        wallpapers.DataChanged();
        Pump(70);
        const auto downloaded=SaveWindow(wallpaperWindow,root/"wallpaper-downloaded.png");
        hoverAction();
        const auto apply=SaveWindow(wallpaperWindow,root/"wallpaper-apply.png");
        const auto differences=[&](const auto& a,const auto& b,int left,int top,int right,int bottom){
            int count=0;
            for(int y=px(top);y<px(bottom);++y) for(int x=px(left);x<px(right);++x) {
                const auto pos=y*a.width+x;
                count+=a.pixels.at(pos)!=b.pixels.at(pos);
            }
            return count;
        };
        Check(differences(available,downloaded,226,110,274,163)==0,"downloaded covers have no checkmark");
        Check(differences(download,apply,130,221,166,255)==0 && differences(download,apply,171,221,269,255)>50,
              "only the combined action label changes on download");
        for (const auto* locale : {"en","zh-TW"}) {
            wallpapers.Close();
            wallpapers.Toggle(handle,bar.WallpaperAnchor(handle),locale,true);
            Pump(350);
            const auto localized=wallpapers.Handle();
            SendMessageW(localized,WM_KEYDOWN,VK_LEFT,0);
            Pump(50);
            SendMessageW(localized,WM_KEYDOWN,VK_RIGHT,0);
            Pump(55);
            SendMessageW(localized,WM_KEYDOWN,VK_LEFT,0);
            Pump(350);
            const auto frame=SaveWindow(localized,root/(std::string("wallpaper-three-tabs-")+locale+".png"));
            Check(marker(frame,233),"rapid keyboard reversal finishes on localized downloads");
        }
        wallpapers.Close();
        bar.Shutdown();panel.Close();Pump();
        bar.SetWidgetHandler({});
        bar.SetWallpaperHandler({});
    }
    DestroyWindow(owner);
}
}
int wmain(int argc,wchar_t** argv) {
    if(argc==2) {
        // New material threads inherit the process desktop, not the caller's
        // SetThreadDesktop. Keep all glass HWNDs on the same private desktop.
        auto name=L"LumeGallery-"+std::to_wstring(GetCurrentProcessId());
        const auto desktop=CreateDesktopW(name.c_str(),nullptr,nullptr,0,GENERIC_ALL,nullptr);
        if(!desktop)return 1;
        STARTUPINFOW startup{sizeof(startup)};
        startup.lpDesktop=name.data();
        PROCESS_INFORMATION child{};
        auto command=std::wstring(L"\"")+argv[0]+L"\" \""+argv[1]+L"\" --isolated";
        DWORD code=1;
        if(CreateProcessW(nullptr,command.data(),nullptr,nullptr,TRUE,0,nullptr,nullptr,&startup,&child)) {
            if(WaitForSingleObject(child.hProcess,90000)==WAIT_OBJECT_0)GetExitCodeProcess(child.hProcess,&code);
            else TerminateProcess(child.hProcess,1);
            CloseHandle(child.hThread);CloseHandle(child.hProcess);
        }
        CloseDesktop(desktop);
        return static_cast<int>(code);
    }
    if(argc!=3||std::wstring(argv[2])!=L"--isolated")return 2;
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    if(FAILED(CoInitializeEx(nullptr,COINIT_APARTMENTTHREADED)))return 1;
    std::string failure;
    ImmDisableIME(0);
    win::window_layer::contextReader=[]{return win::window_layer::Context{};};
    try{Run(fs::absolute(argv[1])/std::to_wstring(GetCurrentProcessId()));}
    catch(const std::exception& error){failure=error.what();}
    win::window_layer::contextReader={};CoUninitialize();
    if(!failure.empty()){std::cerr<<"FAIL: "<<failure<<'\n';return 1;}
    std::cout<<"PASS: 48 previews, independent additions, restart, limit, bar integration and panel input\n";
}
