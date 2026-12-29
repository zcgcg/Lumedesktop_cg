#pragma once
#include "apps/settings-shell/settings_text.h"
#include "apps/settings-shell/ui/settings_canvas.h"
#include "platform/windows/widget_ui/LumeWidgetMenu.h"

namespace lume::remake::popover {
using Role = LumeWidgetMenu::Role;
using Entry = LumeWidgetMenu::Entry;
using D2D1::ColorF;

inline std::wstring Label(const Entry& item, std::string_view lang) {
    using labels::Text;
    switch (item.role) {
    case Role::Lock: return (item.checked ? Text{L"解锁位置", L"解鎖位置", L"Unlock position"} :
        Text{L"锁定位置", L"鎖定位置", L"Lock position"}).For(lang);
    case Role::Create: return Text{L"新建同类组件", L"新增同類元件", L"Add another widget"}.For(lang);
    case Role::Settings: if (!item.useActionLabel) return Text{L"设置", L"設定", L"Settings"}.For(lang); break;
    case Role::Close: if (!item.useActionLabel) return Text{L"删除组件", L"刪除元件", L"Remove widget"}.For(lang); break;
    case Role::Material: return Text{L"材质", L"材質", L"Material"}.For(lang);
    case Role::Position: return Text{L"位置", L"位置", L"Position"}.For(lang);
    case Role::Size: return Text{L"尺寸", L"尺寸", L"Size"}.For(lang);
    case Role::Refresh: return Text{L"刷新天气", L"重新整理天氣", L"Refresh weather"}.For(lang);
    case Role::Edit: return Text{L"编辑待办", L"編輯待辦", L"Edit task"}.For(lang);
    case Role::Delete: return Text{L"删除待办", L"刪除待辦", L"Delete task"}.For(lang);
    case Role::Location: return Text{L"手动定位", L"手動定位", L"Location"}.For(lang);
    default: break;
    }
    static constexpr Text names[]{
        {L"时间样式", L"時間樣式", L"Clock style"}, {L"基础色", L"基礎色", L"Base color"},
        {L"强调色", L"強調色", L"Accent color"},
        {L"外观", L"外觀", L"Appearance"}, {L"动画", L"動畫", L"Animation"},
        {L"编辑倒数日", L"編輯倒數日", L"Edit countdown"},
        {L"打开设置", L"開啟設定", L"Open settings"}, {L"关闭组件", L"關閉元件", L"Close widget"},
        {L"关闭 Dock", L"關閉 Dock", L"Close Dock"}, {L"新建收纳", L"新增收納", L"New collection"},
        {L"添加开始菜单", L"新增開始功能表", L"Add Start menu"},
        {L"背景基础色", L"背景基礎色", L"Background color"},
        {L"自定义", L"自訂", L"Custom"},
        {L"日历样式", L"日曆樣式", L"Calendar style"}, {L"天气样式", L"天氣樣式", L"Weather style"},
        {L"音频样式", L"音訊樣式", L"Spectrum style"}, {L"性能样式", L"效能樣式", L"Monitor style"},
        {L"线条宽度", L"線條寬度", L"Bar width"}, {L"线条间距", L"線條間距", L"Bar spacing"},
        {L"组件颜色", L"元件顏色", L"Widget color"},
        {L"倒数日样式", L"倒數日樣式", L"Countdown style"}, {L"番茄钟样式", L"番茄鐘樣式", L"Timer style"},
        {L"时光样式", L"時光樣式", L"Photo style"}, {L"新建待办", L"新增待辦", L"New task"},
        {L"样式一", L"樣式一", L"Style 1"}, {L"样式二", L"樣式二", L"Style 2"},
        {L"样式三", L"樣式三", L"Style 3"}, {L"样式四", L"樣式四", L"Style 4"},
        {L"样式五", L"樣式五", L"Style 5"}, {L"样式六", L"樣式六", L"Style 6"},
        {L"样式七", L"樣式七", L"Style 7"}, {L"样式八", L"樣式八", L"Style 8"},
        {L"时钟·经典", L"時鐘·經典", L"Clock · Classic"}, {L"时钟·数字", L"時鐘·數字", L"Clock · Digital"},
        {L"时钟·简约", L"時鐘·簡約", L"Clock · Minimal"}, {L"时钟·方形", L"時鐘·方形", L"Clock · Square"},
        {L"时钟·城市", L"時鐘·城市", L"Clock · City"}, {L"居中", L"置中", L"Center"},
        {L"时钟·翻页", L"時鐘·翻頁", L"Clock · Flip"},
        {L"时钟·光影",L"時鐘·光影",L"Clock · Gradient"},
        {L"时钟·今日进度",L"時鐘·今日進度",L"Clock · Day progress"},
        {L"时钟·双行",L"時鐘·雙行",L"Clock · Stacked"},
        {L"时钟·环形",L"時鐘·環形",L"Clock · Orbit"},
        {L"时钟·天气",L"時鐘·天氣",L"Clock · Weather"},
        {L"日期进度",L"日期進度",L"Date progress"},
        {L"降水趋势",L"降水趨勢",L"Precipitation"},
        {L"音乐样式",L"音樂樣式",L"Music style"},
        {L"标准",L"標準",L"Standard"},{L"黑胶唱片",L"黑膠唱片",L"Vinyl"},
        {L"横版唱片",L"橫版唱片",L"Wide vinyl"},
        {L"自定义唱片",L"自訂唱片",L"Custom vinyl"},
        {L"更换唱片图片…",L"更換唱片圖片…",L"Choose disc image…"},
        {L"恢复默认封面",L"恢復預設封面",L"Reset disc image"},
        {L"显示日期",L"顯示日期",L"Show date"},{L"时间格式",L"時間格式",L"Time format"},
        {L"12小时制",L"12小時制",L"12-hour"},{L"24小时制",L"24小時制",L"24-hour"},
        {L"翻页动画",L"翻頁動畫",L"Flip animation"},{L"显示网格线",L"顯示網格線",L"Show grid"},
        {L"水平居中", L"水平置中", L"Center horizontally"}, {L"显示方式", L"顯示方式", L"Display"},
        {L"展开方式", L"展開方式", L"Expansion"}, {L"收缩", L"收合", L"Collapsed"},
        {L"重命名", L"重新命名", L"Rename"}, {L"图标设置", L"圖示設定", L"Icon settings"},
        {L"展开", L"展開", L"Expanded"}, {L"折叠", L"摺疊", L"Collapsed"},
        {L"列表", L"清單", L"List"}, {L"图标", L"圖示", L"Icons"},
        {L"地区列表不可用，打开设置", L"地區清單無法使用，開啟設定", L"Regions unavailable. Open settings"},
        {L"全省", L"全省", L"Entire province"}, {L"全市", L"全市", L"Entire city"},
        {L"无材质", L"無材質", L"None"}, {L"普通", L"一般", L"Solid"},
        labels::IslandStandardMaterial,
        {L"液态玻璃", L"液態玻璃", L"Liquid glass"}, {L"磨砂玻璃", L"磨砂玻璃", L"Frosted glass"},
        {L"亚克力材质", L"壓克力材質", L"Acrylic"}
    };
    for (const auto& name : names) if (name.simplified == item.label) return name.For(lang);
    return item.label;
}

inline void Icon(SettingsCanvas& c, Role role, float x, float y, D2D1_COLOR_F ink) {
    c.SetBrush(ink);
    auto line = [&](float x1, float y1, float x2, float y2, float stroke = 1.5f) {
        c.target->DrawLine({x + x1, y + y1}, {x + x2, y + y2}, c.brush.Get(), stroke);
    };
    auto ring = [&](float radius) {
        c.target->DrawEllipse({{x, y}, radius, radius}, c.brush.Get(), 1.55f);
    };
    switch (role) {
    case Role::Lock:
        c.target->PushAxisAlignedClip({x-7, y-11, x+7, y-1}, D2D1_ANTIALIAS_MODE_ALIASED);
        c.DrawRoundRect(x-4.1f, y-8.1f, x+4.1f, y+4, 4.1f, ink, 1.6f);
        c.target->PopAxisAlignedClip();
        c.DrawRoundRect(x-6, y-1.4f, x+6, y+7.5f, 2.1f, ink, 1.6f);
        break;
    case Role::Create:
        ring(8); line(-4, 0, 4, 0); line(0, -4, 0, 4); break;
    case Role::Settings:
        ring(2.65f);
        for (int i = 0; i < 8; ++i) {
            const auto point = [&](float fraction, float radius) {
                const float angle = (i + fraction) * .78539816f;
                return D2D1::Point2F(x + radius * std::cos(angle), y + radius * std::sin(angle));
            };
            const D2D1_POINT_2F tooth[]{point(-.5f, 6.6f), point(-.32f, 6.7f), point(-.21f, 8.8f),
                point(.21f, 8.8f), point(.32f, 6.7f), point(.5f, 6.6f)};
            for (int j = 1; j < 6; ++j) {
                c.target->DrawLine(tooth[j-1], tooth[j], c.brush.Get(), 1.35f);
                c.FillEllipse(tooth[j].x, tooth[j].y, .675f, .675f, ink);
            }
        }
        break;
    case Role::Close:
        c.DrawRoundRect(x-5.5f, y-5, x+5.5f, y+8, 1.8f, ink, 1.35f);
        line(-7.5f, -5, 7.5f, -5); line(-2.5f, -7.6f, 2.5f, -7.6f, 1.7f);
        for (float dx : {-2.5f, 0.f, 2.5f}) line(dx, -2.5f, dx, 5.5f, 1.1f);
        break;
    default: break;
    }
}
}
