#include "platform/windows/music_desktop_controls.h"
#include "platform/windows/widget_ui/vinyl_record.h"
#include "platform/windows/widget_ui/media_timeline_labels.h"
#include "platform/windows/widget_ui/window_layer_policy.h"
#include "platform/windows/widget_ui/LumeWidgetMenu.h"
#ifndef LUME_SYSTEM_MEDIA_ONLY
#include "platform/windows/music_metadata.h"
#include "platform/windows/music_provider_http.h"
#endif
#include "platform/windows/widget_ui/direct_write_tooltip.h"
#include "platform/windows/lume_window_ids.h"

#include <windowsx.h>
#include <shellapi.h>
#ifdef __MINGW32__
// WIDL 11.5 emits both BYTE and boolean as IReference<unsigned char>.
// SMTC uses neither boxed type; suppress only the unused BYTE specialization.
#define ____FIReference_1_BYTE_INTERFACE_DEFINED__
#endif
#include <windows.media.h>
#include <systemmediatransportcontrolsinterop.h>
#include <roapi.h>
#include <winstring.h>
#include <wrl/client.h>
#include <wincodec.h>
#include <wincrypt.h>
#include <shcore.h>
#include <commctrl.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <utility>

namespace lume::platform::windows {
namespace music_desktop_detail {
namespace Media = ABI::Windows::Media;
namespace Foundation = ABI::Windows::Foundation;
namespace Streams = ABI::Windows::Storage::Streams;
using Microsoft::WRL::ComPtr;
using Action = ui::MusicAction;
constexpr UINT kDrain = WM_APP + 0x6d1;
constexpr UINT kCustomCenterChooseCommand = LumeWidgetMenu::PanelActionCommand;
constexpr UINT kCustomCenterClearCommand = LumeWidgetMenu::PanelActionCommand + 1;
constexpr wchar_t kMediaOwner[] = L"LumeMusicSMTCOwner";
constexpr std::size_t kArtworkLimit = 2800000;
constexpr std::uint64_t kMaxCustomImageBytes = 20ull * 1024 * 1024;
constexpr std::uint64_t kMaxCustomImagePixels = 64ull * 1024 * 1024;
constexpr std::size_t kMaxPending = 32;

std::wstring Wide(const std::string& input, std::size_t max = 1024) {
    if (input.empty() || input.size() > max || input.find('\0') != std::string::npos) return {};
    const int count = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, input.data(),
        static_cast<int>(input.size()), nullptr, 0);
    if (!count) return {};
    std::wstring result(static_cast<std::size_t>(count), L'\0');
    MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, input.data(),
        static_cast<int>(input.size()), result.data(), count);
    for (auto& ch : result) if (ch < L' ' || ch == 0x7f) ch = L' ';
    return result;
}

struct HString {
    HSTRING value = nullptr;
    explicit HString(const std::wstring& text) {
        const auto hr = WindowsCreateString(text.data(), static_cast<UINT32>(text.size()), &value);
        if (FAILED(hr)) throw hr;
    }
    ~HString() { WindowsDeleteString(value); }
    HString(const HString&) = delete;
    HString& operator=(const HString&) = delete;
};

void Check(HRESULT hr) { if (FAILED(hr)) throw hr; }

struct Layout {
    WidgetRect artwork, title, artist, lyric, elapsed, remaining, seek, buttons[3];
    float titleSize, artistSize, timeSize;
};

Layout Arrange(float w, float h, int style = 1) {
    if(style>=2&&style<=4) {
        const float design=style==2?190.f:400.f,designHeight=190.f;
        const float k=std::min(w/design,h/designHeight);
        const float ox=(w-design*k)/2,oy=(h-designHeight*k)/2;
        auto r=[&](float x,float y,float width,float height){return WidgetRect{ox+x*k,oy+y*k,width*k,height*k};};
        if(style==2)return {r(34,33,122,122),r(17,158,156,18),r(17,176,156,12),
            {},r(46,14,98,16),{},r(46,14,98,16),
            {r(50,82,30,30),r(80,82,30,30),r(110,82,30,30)},11*k,9*k,11*k};
        return {r(16,23,148,148),r(184,40,198,25),r(184,67,198,20),r(184,94,198,20),
            {},{}, {},
            {r(190,123,38,38),r(244,119,44,44),r(304,123,38,38)},16*k,11*k,10*k};
    }
    const int tier = w >= 560 && h >= 280 ? 2 : w >= 400 && h >= 220 ? 1 : 0;
    const float px[] = {18, 26, 36}, py[] = {14, 22, 30}, pb[] = {10, 16, 24};
    const float cover[] = {48, 64, 88}, gap[] = {6, 12, 16};
    const float row[] = {24, 28, 32}, button[] = {40, 48, 64}, spacing[] = {28, 38, 54};
    const float metaGap[] = {12, 16, 20};
    const float titleSize[] = {16, 20, 25}, artistSize[] = {13, 15, 19}, timeSize[] = {11, 12, 14};
    const float x = px[tier], y = py[tier], b = button[tier], content = w - 2*x;
    const float by = h - pb[tier] - b, sy = by - gap[tier] - row[tier];
    const float cy = y + (sy - gap[tier] - y - cover[tier]) / 2;
    const float tx = x + cover[tier] + metaGap[tier], tw = w - x - tx - 16;
    const float timeWidth = tier == 2 ? 64.f : 54.f;
    Layout result{{x, cy, cover[tier], cover[tier]}, {tx, cy, tw, cover[tier]/2},
        {tx, cy+cover[tier]/2, tw, cover[tier]/2}, {},
        {x, sy, timeWidth, row[tier]}, {w-x-timeWidth, sy, timeWidth, row[tier]},
        {x+timeWidth+9, sy, content-2*timeWidth-18, row[tier]}, {},
        titleSize[tier], artistSize[tier], timeSize[tier]};
    for (int i = 0; i < 3; ++i)
        result.buttons[i] = {w/2-b/2+(i-1)*(b+spacing[tier]), by, b, b};
    return result;
}

bool Contains(WidgetRect r, float x, float y) {
    return x >= r.x && y >= r.y && x < r.x+r.width && y < r.y+r.height;
}

std::optional<Action> AppCommandAction(LPARAM value) {
    switch (GET_APPCOMMAND_LPARAM(value)) {
    case APPCOMMAND_MEDIA_PLAY_PAUSE: return Action::Toggle;
    case APPCOMMAND_MEDIA_PLAY: return Action::Play;
    case APPCOMMAND_MEDIA_PAUSE: return Action::Pause;
    case APPCOMMAND_MEDIA_PREVIOUSTRACK: return Action::Previous;
    case APPCOMMAND_MEDIA_NEXTTRACK: return Action::Next;
    default: return {};
    }
}

void Ellipsis(WidgetCanvas& canvas, const std::wstring& text, WidgetRect rect,
              float size, float alpha, bool bold = false, WidgetTextAlign align=WidgetTextAlign::Left) {
    auto value = text;
    if (canvas.MeasureText(value, size, bold) > rect.width) {
        std::size_t low = 0, high = value.size();
        while (low < high) {
            const auto mid = (low+high+1)/2;
            if (canvas.MeasureText(value.substr(0, mid)+L"\u2026", size, bold) <= rect.width) low = mid;
            else high = mid-1;
        }
        if (low && value[low-1] >= 0xd800 && value[low-1] <= 0xdbff) --low;
        value = value.substr(0, low)+L"\u2026";
    }
    canvas.Text(value, rect, size, 0xffffff, alpha, bold,align);
}

void EllipsisGradient(WidgetCanvas& canvas, const std::wstring& text, WidgetRect rect,
                      float size, std::uint32_t startRgb, std::uint32_t midRgb, std::uint32_t endRgb,
                      float alpha, WidgetTextWeight weight = WidgetTextWeight::Normal,
                      WidgetTextAlign align = WidgetTextAlign::Left, float shadowAlpha = .22f) {
    auto value = text;
    if (canvas.MeasureText(value, size, weight) > rect.width) {
        std::size_t low = 0, high = value.size();
        while (low < high) {
            const auto mid = (low + high + 1) / 2;
            if (canvas.MeasureText(value.substr(0, mid) + L"\u2026", size, weight) <= rect.width) low = mid;
            else high = mid - 1;
        }
        if (low && value[low - 1] >= 0xd800 && value[low - 1] <= 0xdbff) --low;
        value = value.substr(0, low) + L"\u2026";
    }
    canvas.ColorGradientText(value, rect, size, startRgb, midRgb, endRgb, alpha, weight, align, shadowAlpha);
}

void Triangle(WidgetCanvas& canvas, float cx, float cy, float width, float height,
              bool left, float alpha) {
    const float w = width-2, h = height-2;
    const float tip = cx+(left ? -w/2 : w/2), base = cx+(left ? w/2 : -w/2);
    canvas.Polygon({base, cy-h/2, tip, cy, base, cy+h/2}, 0xffffff, alpha, 2);
}

void DrawTransportIcon(WidgetCanvas& canvas, WidgetRect r,
                       int index, bool playing, bool enabled) {
    const float alpha = enabled ? 1.f : .3f;
    const float cx = r.x+r.width/2, cy = r.y+r.height/2, scale = r.width/40.f;
    if (index == 1 && playing) {
        canvas.Rounded({cx-7*scale, cy-10*scale, 5*scale, 20*scale}, 2*scale, 0xffffff, alpha);
        canvas.Rounded({cx+2*scale, cy-10*scale, 5*scale, 20*scale}, 2*scale, 0xffffff, alpha);
    } else if (index == 1) {
        Triangle(canvas, cx+scale, cy, 18*scale, 22*scale, false, alpha);
    } else {
        const bool left = index == 0;
        Triangle(canvas, cx-(left ? 6.f : -6.f)*scale, cy, 10*scale, 15*scale, left, alpha);
        Triangle(canvas, cx+(left ? 6.f : -6.f)*scale, cy, 10*scale, 15*scale, left, alpha);
    }
}

// Only in-memory PNG/JPEG data is accepted. No source-path, URL or account I/O.
std::vector<BYTE> ArtworkBytes(const std::string& value) {
    const std::string png = "data:image/png;base64,", jpeg = "data:image/jpeg;base64,";
    const auto prefix = value.compare(0, png.size(), png) == 0 ? png.size() :
        value.compare(0, jpeg.size(), jpeg) == 0 ? jpeg.size() : 0;
    if (!prefix || value.size() > kArtworkLimit || value.size() <= prefix) return {};
    if (value.find_first_not_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/=", prefix)
        != std::string::npos) return {};
    DWORD length = 0;
    const auto count = static_cast<DWORD>(value.size()-prefix);
    if (!CryptStringToBinaryA(value.data()+prefix, count, CRYPT_STRING_BASE64 | CRYPT_STRING_STRICT,
        nullptr, &length, nullptr, nullptr) || !length || length > 2*1024*1024) return {};
    std::vector<BYTE> bytes(length);
    if (!CryptStringToBinaryA(value.data()+prefix, count, CRYPT_STRING_BASE64 | CRYPT_STRING_STRICT,
        bytes.data(), &length, nullptr, nullptr)) return {};
    bytes.resize(length);
    return bytes;
}

// The system media session already supplies artwork as in-memory image data.
// URL and local file lookups belong to the original built-in player only.
#ifndef LUME_SYSTEM_MEDIA_ONLY
std::vector<BYTE> FetchCover(const music::Track& track, const music::auth::Cancelled& cancelled,
                             const music::auth::Exchange& exchange = music::auth::SendHttp) {
    if (cancelled && cancelled()) return {};
    const auto& url = track.artwork;
    if (url == "music-artwork:" + track.id && !track.source.empty() &&
        track.source.size() <= 1024) {
        const auto png = music::ReadMusicMetadata(Wide(track.source)).artworkPng;
        return {png.begin(), png.end()};
    }
    if (!music::auth::PublicImageUrl(url) || url.empty()) return {};
    music::auth::Provider provider;
    const auto hostEnd = url.find_first_of("/?", 8);
    const std::string_view host(url.data() + 8, hostEnd == url.npos ? url.size() - 8 : hostEnd - 8);
    if (host == "p1.music.126.net" || host == "p2.music.126.net" ||
        host == "p3.music.126.net" || host == "p4.music.126.net")
        provider = music::auth::Provider::Netease;
    else if (host == "y.gtimg.cn") provider = music::auth::Provider::QQ;
    else if (host == "imge.kugou.com" || host == "imgessl.kugou.com")
        provider = music::auth::Provider::Kugou;
    else return {};
    music::auth::HttpRequest request{provider, "GET", url, {}, {}, 1024 * 1024};
    if (!music::auth::ValidHttpRequest(request)) return {};
    try {
        const auto response = exchange(request, cancelled);
        if (response.status != 200 || response.body.size() > request.maxResponse ||
            (response.contentType.compare(0, 9, "image/png") != 0 &&
             response.contentType.compare(0, 10, "image/jpeg") != 0)) return {};
        return {response.body.begin(), response.body.end()};
    } catch (...) { return {}; }
}

class CoverWorker {
public:
    explicit CoverWorker(std::function<void()> wake) : wake_(std::move(wake)) {}
    ~CoverWorker() { Stop(); }
    void Request(const music::Track& track) {
        std::lock_guard lock(mutex_);
        if (stopping_ || track.artwork.empty()) return;
        const auto key = track.artwork + '\0' + track.source;
        if (key == key_) return;
        if (!thread_.joinable()) thread_ = std::thread([this] { Run(); });
        key_ = key;
        ++revision_;
        pending_ = track;
        result_.reset();
        ready_.notify_one();
    }
    void Cancel() {
        std::lock_guard lock(mutex_);
        ++revision_;
        key_.clear(); pending_.reset(); result_.reset();
    }
    std::optional<std::vector<BYTE>> Take(const music::Track& track) {
        std::lock_guard lock(mutex_);
        if (!result_ || result_->first != track.artwork + '\0' + track.source) return {};
        auto bytes = std::move(result_->second);
        result_.reset();
        return bytes;
    }
    void Stop() {
        {
            std::lock_guard lock(mutex_);
            if (stopping_) return;
            stopping_ = true; ++revision_;
            pending_.reset(); result_.reset();
        }
        ready_.notify_one();
        if (thread_.joinable()) thread_.join();
    }
private:
    void Run() {
        for (;;) {
            music::Track track;
            std::string key;
            std::uint64_t revision = 0;
            {
                std::unique_lock lock(mutex_);
                ready_.wait(lock, [this] { return stopping_ || pending_.has_value(); });
                if (stopping_) return;
                track = std::move(*pending_);
                pending_.reset();
                key = key_;
                revision = revision_.load();
            }
            auto bytes = FetchCover(track, [this, revision] {
                return stopping_.load() || revision_.load() != revision;
            });
            {
                std::lock_guard lock(mutex_);
                if (stopping_ || revision_ != revision) continue;
                result_ = std::make_pair(std::move(key), std::move(bytes));
            }
            if (wake_) wake_();
        }
    }
    std::function<void()> wake_;
    std::mutex mutex_;
    std::condition_variable ready_;
    std::thread thread_;
    std::optional<music::Track> pending_;
    std::optional<std::pair<std::string, std::vector<BYTE>>> result_;
    std::string key_;
    std::atomic<bool> stopping_{false};
    std::atomic<std::uint64_t> revision_{0};
};
#endif

std::shared_ptr<const WidgetBitmap> DecodeCover(const std::vector<BYTE>& bytes) {
    if (bytes.empty()) return {};
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICBitmapClipper> clip;
    ComPtr<IWICBitmapScaler> scale;
    ComPtr<IWICFormatConverter> convert;
    UINT w = 0, h = 0;
    GUID format{};
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(factory.GetAddressOf()))) ||
        FAILED(factory->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromMemory(const_cast<BYTE*>(bytes.data()), static_cast<DWORD>(bytes.size()))) ||
        FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetContainerFormat(&format)) ||
        (format != GUID_ContainerFormatPng && format != GUID_ContainerFormatJpeg) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&w, &h)) ||
        !w || !h || w > 2048 || h > 2048) return {};
    const auto side = std::min(w, h);
    WICRect crop{static_cast<INT>((w-side)/2), static_cast<INT>((h-side)/2),
                 static_cast<INT>(side), static_cast<INT>(side)};
    const auto output = std::min(256u, side);
    if (FAILED(factory->CreateBitmapClipper(&clip)) || FAILED(clip->Initialize(frame.Get(), &crop)) ||
        FAILED(factory->CreateBitmapScaler(&scale)) ||
        FAILED(scale->Initialize(clip.Get(), output, output, WICBitmapInterpolationModeFant)) ||
        FAILED(factory->CreateFormatConverter(&convert)) ||
        FAILED(convert->Initialize(scale.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
            nullptr, 0, WICBitmapPaletteTypeCustom))) return {};
    auto bitmap = std::make_shared<WidgetBitmap>();
    bitmap->width = bitmap->height = output;
    bitmap->pixels.resize(static_cast<std::size_t>(output)*output);
    if (FAILED(convert->CopyPixels(nullptr, output*4, output*output*4,
        reinterpret_cast<BYTE*>(bitmap->pixels.data())))) return {};
    return bitmap;
}

std::shared_ptr<const WidgetBitmap> DecodeCoverFile(const std::wstring& path) {
    if (path.empty() || path.size() > 32767 || path.find(L'\0') != std::wstring::npos) return {};
    const HANDLE file = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr, OPEN_EXISTING,
        FILE_ATTRIBUTE_NORMAL | FILE_FLAG_SEQUENTIAL_SCAN, nullptr);
    if (file == INVALID_HANDLE_VALUE) return {};
    LARGE_INTEGER size{};
    std::vector<BYTE> bytes;
    bool ok = GetFileSizeEx(file, &size) && size.QuadPart > 0 &&
        static_cast<std::uint64_t>(size.QuadPart) <= kMaxCustomImageBytes;
    if (ok) {
        bytes.resize(static_cast<std::size_t>(size.QuadPart));
        std::size_t offset = 0;
        while (offset < bytes.size()) {
            const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(bytes.size() - offset, 1u << 20));
            DWORD read = 0;
            if (!ReadFile(file, bytes.data() + offset, chunk, &read, nullptr) || !read) {
                ok = false;
                break;
            }
            offset += read;
        }
    }
    CloseHandle(file);
    if (!ok || bytes.empty()) return {};
    ComPtr<IWICImagingFactory> factory;
    ComPtr<IWICStream> stream;
    ComPtr<IWICBitmapDecoder> decoder;
    ComPtr<IWICBitmapFrameDecode> frame;
    ComPtr<IWICBitmapClipper> clip;
    ComPtr<IWICBitmapScaler> scale;
    ComPtr<IWICFormatConverter> convert;
    UINT w = 0, h = 0;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER,
        IID_PPV_ARGS(factory.GetAddressOf()))) ||
        FAILED(factory->CreateStream(&stream)) ||
        FAILED(stream->InitializeFromMemory(bytes.data(), static_cast<DWORD>(bytes.size()))) ||
        FAILED(factory->CreateDecoderFromStream(stream.Get(), nullptr, WICDecodeMetadataCacheOnDemand, &decoder)) ||
        FAILED(decoder->GetFrame(0, &frame)) || FAILED(frame->GetSize(&w, &h)) ||
        !w || !h || w > 16384 || h > 16384 ||
        static_cast<std::uint64_t>(w) * h > kMaxCustomImagePixels) return {};
    const auto side = std::min(w, h);
    WICRect crop{static_cast<INT>((w-side)/2), static_cast<INT>((h-side)/2),
                 static_cast<INT>(side), static_cast<INT>(side)};
    const auto output = std::min(256u, side);
    if (FAILED(factory->CreateBitmapClipper(&clip)) || FAILED(clip->Initialize(frame.Get(), &crop)) ||
        FAILED(factory->CreateBitmapScaler(&scale)) ||
        FAILED(scale->Initialize(clip.Get(), output, output, WICBitmapInterpolationModeFant)) ||
        FAILED(factory->CreateFormatConverter(&convert)) ||
        FAILED(convert->Initialize(scale.Get(), GUID_WICPixelFormat32bppPBGRA, WICBitmapDitherTypeNone,
            nullptr, 0, WICBitmapPaletteTypeCustom))) return {};
    auto bitmap = std::make_shared<WidgetBitmap>();
    bitmap->width = bitmap->height = output;
    bitmap->pixels.resize(static_cast<std::size_t>(output)*output);
    if (FAILED(convert->CopyPixels(nullptr, output*4, output*output*4,
        reinterpret_cast<BYTE*>(bitmap->pixels.data())))) return {};
    return bitmap;
}

struct PendingCommand { Action action; double position; std::uint64_t generation; };
struct MediaInbox {
    std::mutex mutex;
    HWND dispatcher = nullptr;
    bool active = false;
    std::uint64_t generation = 0;
    std::deque<PendingCommand> pending;
    void Push(Action action, double position = 0) {
        std::lock_guard lock(mutex);
        if (!active || !dispatcher || pending.size() >= kMaxPending) return;
        const bool wake = pending.empty();
        pending.push_back({action, position, generation});
        if (wake && !PostMessageW(dispatcher, kDrain, 0, 0)) pending.clear();
    }
};

// The handlers own only a refcounted mailbox, never this adapter or its callback.
// In-flight WinRT calls are safe after unsubscription and destruction.
template<class Interface> class MediaHandler : public Interface {
public:
    explicit MediaHandler(std::shared_ptr<MediaInbox> inbox) : inbox_(std::move(inbox)) {}
    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID iid, void** out) override {
        if (!out) return E_POINTER;
        *out = nullptr;
        if (iid == __uuidof(IUnknown) || iid == __uuidof(Interface) || iid == __uuidof(IAgileObject)) {
            *out = static_cast<Interface*>(this); AddRef(); return S_OK;
        }
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return ++references_; }
    ULONG STDMETHODCALLTYPE Release() override {
        const auto count = --references_;
        if (!count) delete this;
        return count;
    }
protected:
    virtual ~MediaHandler() = default;
    std::shared_ptr<MediaInbox> inbox_;
private:
    std::atomic<ULONG> references_{1};
};
using ButtonInterface = Foundation::ITypedEventHandler<Media::SystemMediaTransportControls*,
    Media::SystemMediaTransportControlsButtonPressedEventArgs*>;
class ButtonHandler final : public MediaHandler<ButtonInterface> {
public:
    using MediaHandler::MediaHandler;
    HRESULT STDMETHODCALLTYPE Invoke(Media::ISystemMediaTransportControls*,
        Media::ISystemMediaTransportControlsButtonPressedEventArgs* args) override {
        if (!args) return E_POINTER;
        Media::SystemMediaTransportControlsButton button{};
        const auto hr = args->get_Button(&button);
        if (FAILED(hr)) return hr;
        try {
            switch (button) {
            case Media::SystemMediaTransportControlsButton_Play: inbox_->Push(Action::Play); break;
            case Media::SystemMediaTransportControlsButton_Pause: inbox_->Push(Action::Pause); break;
            case Media::SystemMediaTransportControlsButton_Previous: inbox_->Push(Action::Previous); break;
            case Media::SystemMediaTransportControlsButton_Next: inbox_->Push(Action::Next); break;
            default: break;
            }
        } catch (...) { return E_OUTOFMEMORY; }
        return S_OK;
    }
};
using SeekInterface = Foundation::ITypedEventHandler<Media::SystemMediaTransportControls*,
    Media::PlaybackPositionChangeRequestedEventArgs*>;
class SeekHandler final : public MediaHandler<SeekInterface> {
public:
    using MediaHandler::MediaHandler;
    HRESULT STDMETHODCALLTYPE Invoke(Media::ISystemMediaTransportControls*,
        Media::IPlaybackPositionChangeRequestedEventArgs* args) override {
        if (!args) return E_POINTER;
        Foundation::TimeSpan value{};
        const auto hr = args->get_RequestedPlaybackPosition(&value);
        if (FAILED(hr)) return hr;
        try { inbox_->Push(Action::Seek, static_cast<double>(value.Duration)/10000000.0); }
        catch (...) { return E_OUTOFMEMORY; }
        return S_OK;
    }
};
} // namespace music_desktop_detail
using namespace music_desktop_detail;

MusicDesktopState ProjectMusicDesktopState(const music::MusicSnapshot& snapshot) {
    MusicDesktopState state;
    state.session = snapshot.session;
    state.status = snapshot.status;
    const bool valid = snapshot.session != 0 && snapshot.current &&
        !snapshot.current->id.empty() && snapshot.current->id.size() <= 128 &&
        snapshot.current->id.find('\0') == std::string::npos;
    const bool ready = snapshot.status == music::PlaybackStatus::Ready ||
        snapshot.status == music::PlaybackStatus::Playing || snapshot.status == music::PlaybackStatus::Paused;
    if (valid) {
        const auto& track = *snapshot.current;
        state.trackId = track.id;
        state.title = Wide(track.title);
        state.artist = Wide(track.artist);
        state.album = Wide(track.album);
        state.duration = std::isfinite(track.duration) && track.duration > 0 && track.duration <= 1e9 ?
            track.duration : 0;
        state.positionKnown = ready && std::isfinite(snapshot.position) && snapshot.position >= 0;
        if (state.positionKnown)
            state.position = std::min(snapshot.position, state.duration > 0 ? state.duration : 1e9);
    }
    state.hasTrack = valid && ready;
    state.canToggle = state.hasTrack;
    state.canPrevious = state.canNext = state.hasTrack && !snapshot.queue.empty();
    state.canSeek = state.positionKnown && state.duration > 0;
    state.playing = state.hasTrack && snapshot.playing;
    if (!ready || !valid) state.title = snapshot.status == music::PlaybackStatus::Error ?
        L"\u97f3\u4e50\u4fe1\u606f\u6682\u4e0d\u53ef\u7528" : L"\u6682\u65e0\u64ad\u653e";
    else if (state.title.empty()) state.title = L"\u672a\u77e5\u6b4c\u66f2";
    return state;
}

std::optional<ui::MusicPageCommand> MusicDesktopCommand(
    const MusicDesktopState& state, Action action, double position) {
    if (!state.hasTrack || !state.session || state.trackId.empty()) return {};
    switch (action) {
    case Action::Play: if (!state.canToggle || state.playing) return {}; break;
    case Action::Pause: if (!state.canToggle || !state.playing) return {}; break;
    case Action::Toggle: if (!state.canToggle) return {}; break;
    case Action::Previous: if (!state.canPrevious) return {}; break;
    case Action::Next: if (!state.canNext) return {}; break;
    case Action::Seek:
        if (!state.canSeek || !std::isfinite(position) || position < 0) return {};
        break;
    default: return {};
    }
    ui::MusicPageCommand command;
    command.action = action; command.session = state.session; command.id = state.trackId;
    if (action == Action::Seek) command.position = std::min(position, state.duration);
    return command;
}

struct MusicDesktopControls::Impl {
    Impl(HINSTANCE instance, CommandHandler handler, WidgetHandler widgetHandler, [[maybe_unused]] WakeHandler wake)
        : instance(instance), handler(std::move(handler)), widgetHandler(std::move(widgetHandler))
#ifndef LUME_SYSTEM_MEDIA_ONLY
        , coverWorker(std::move(wake))
#endif
    {
        WidgetWindowPorts ports;
        ports.glassScope = lume::platform::windows::glass_scope::Music;
        ports.supportsNoMaterial = true;
        ports.createLabel = L"新建音乐";  // Sends WidgetAction::Create.
        ports.draw = [this](WidgetCanvas& canvas, float w, float h) { Draw(canvas, w, h); };
        ports.interactiveAt = [this](float x, float y) { return Hit(x, y) >= 0; };
        ports.event = [this](HWND hwnd, UINT msg, WPARAM w, LPARAM l) { return Input(hwnd, msg, w, l); };
        ports.contentVisibilityChanged = [this](bool) { UpdateVinylTimer(); };
        ports.menu = [this](HWND hwnd,POINT at,const widget::Preferences& value) {
            std::vector<LumeWidgetMenu::PanelEntry> actions;
            if (prefs.style == 4) {
                actions.push_back({L"更换唱片图片…", LumeWidgetMenu::PanelIcon::None, kCustomCenterChooseCommand});
                if (!customCoverPath.empty())
                    actions.push_back({L"恢复默认封面", LumeWidgetMenu::PanelIcon::Reset, kCustomCenterClearCommand});
            }
            return LumeWidgetMenu::ShowPanel(hwnd,at,actions,
                L"音乐样式",{L"标准",L"黑胶唱片",L"横版唱片",L"自定义唱片"},prefs.style,
                value.frosted,value.locked,L"新建音乐",value.transparent,true,value.acrylic);
        };
        ports.command = [this](UINT command,const widget::Preferences&) {
            if (command == kCustomCenterChooseCommand) {
                if (const auto choose = customCenterChoose) {
                    try { choose(window->Handle()); } catch (...) {}
                }
                return;
            }
            if (command == kCustomCenterClearCommand) {
                if (const auto clear = customCenterClear) {
                    try { clear(); } catch (...) {}
                }
                return;
            }
            if(command<LumeWidgetMenu::PanelStyleCommand||command>LumeWidgetMenu::PanelStyleCommand+3)return;
            const auto style=static_cast<int>(command-LumeWidgetMenu::PanelStyleCommand)+1;
            if(const auto select=styleHandler){select(style);return;}
            auto next=prefs;
            const int scale=std::clamp(widget::ScalePercent(next,MusicDesktopControls::StyleWidth(next.style),
                MusicDesktopControls::StyleHeight(next.style)),80,180);
            next.style=style;
            next=widget::Scaled(next,scale,MusicDesktopControls::StyleWidth(next.style),
                MusicDesktopControls::StyleHeight(next.style),MusicDesktopControls::Limits);
            if(const auto callback=this->widgetHandler)callback(WidgetAction::Bounds,next);
        };
        ports.action = [this](WidgetAction action, const widget::Preferences& bounds) {
            const auto request = materialHandler;
            if (request && (action == WidgetAction::Liquid || action == WidgetAction::Frosted ||
                            action == WidgetAction::Acrylic || action == WidgetAction::Transparent)) {
                try { request(action, window->Handle()); } catch (...) {}
                return;
            }
            prefs = bounds;
            switch (action) {
            case WidgetAction::Close: Hide(); break;
            case WidgetAction::Lock: prefs.locked = !prefs.locked; window->Configure(prefs); break;
            case WidgetAction::Liquid: case WidgetAction::Frosted: case WidgetAction::Acrylic: case WidgetAction::Transparent:
                prefs.transparent = action == WidgetAction::Transparent;
                prefs.frosted = action == WidgetAction::Frosted;
                prefs.acrylic = action == WidgetAction::Acrylic;
                window->Configure(prefs);
                break;
            case WidgetAction::Reset:
                {const int style=prefs.style;
                prefs = widget::Defaults(MusicDesktopControls::Limits);prefs.style=style;
                prefs.width=MusicDesktopControls::StyleWidth(style);}
                prefs.enabled = true; window->Configure(prefs); break;
            default: break;
            }
            const auto callback = this->widgetHandler;
            if (callback) {
                try { callback(action, prefs); } catch (...) {}
            }
        };
        window = std::make_unique<NativeWidgetWindow>(instance, L"Lume Music",
            MusicDesktopControls::Limits, std::move(ports));
    }
    ~Impl() { Shutdown(); }

    static LRESULT CALLBACK DispatchProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
        auto* self = reinterpret_cast<Impl*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (msg == WM_NCCREATE) {
            self = static_cast<Impl*>(reinterpret_cast<CREATESTRUCTW*>(l)->lpCreateParams);
            SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
        }
        if (self && msg == kDrain) { self->Drain(); return 0; }
        if (msg == WM_NCDESTROY) SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        return DefWindowProcW(hwnd, msg, w, l);
    }
    static LRESULT CALLBACK WidgetProc(HWND hwnd, UINT msg, WPARAM w, LPARAM l,
                                      UINT_PTR id, DWORD_PTR context) {
        auto* self = reinterpret_cast<Impl*>(context);
        if (msg == WM_NCDESTROY) RemoveWindowSubclass(hwnd, WidgetProc, id);
        if (msg == WM_CANCELMODE) { self->CancelGesture(); self->window->Paint(); }
        if (msg == WM_APPCOMMAND && !self->controls) {
            const auto action = AppCommandAction(l);
            if (action && self->Dispatch(*action)) return TRUE;
        }
        return DefSubclassProc(hwnd, msg, w, l);
    }
    bool Dispatcher() {
        if (dispatcher) return true;
        WNDCLASSW wc{};
        wc.hInstance = instance; wc.lpfnWndProc = DispatchProc; wc.lpszClassName = L"LumeMusicMediaDispatch";
        if (!RegisterClassW(&wc) && GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        // SMTC GetForWindow requires a top-level HWND, not HWND_MESSAGE.
        // No WS_VISIBLE, owner, taskbar entry, activation or desktop material.
        dispatcher = CreateWindowExW(WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE,
            wc.lpszClassName, L"Lume Music Media", WS_POPUP, 0, 0, 1, 1,
            nullptr, nullptr, instance, this);
        return dispatcher != nullptr;
    }
    void Drain() {
        const auto source = inbox;
        std::deque<PendingCommand> pending;
        {
            std::lock_guard lock(inbox->mutex);
            pending.swap(inbox->pending);
        }
        // One batch is bounded; callbacks may update the snapshot or shut down.
        const auto life = alive;
        for (const auto& item : pending) {
            if (!*life) return;
            if (stopped || !controls || inbox != source) return;
            if (item.generation != generation) continue;
            Dispatch(item.action, item.position);
        }
    }
    bool Dispatch(Action action, double position = 0) {
        const auto command = MusicDesktopCommand(state, action, position);
        if (stopped || !command || !handler) return false;
        const auto callback = handler;
        try { callback(*command); }
        catch (...) { return false; }
        return true;
    }
    bool external = false;
    MusicDesktopCapabilities capabilities;
    static constexpr UINT_PTR VinylTimer=0x74b1;
    void AdvanceVinyl() {
        const auto now=GetTickCount64();
        if(vinylTick)vinylDegrees=std::fmod(vinylDegrees+static_cast<float>(now-vinylTick)*.012f,360.f);
        vinylTick=now;
    }
    void UpdateVinylTimer() {
        if(!window)return;
        const bool active=!stopped&&prefs.style>=2&&state.playing&&window->ContentVisible()&&motion;
        if(active&&!vinylTimer) {
            vinylTick=GetTickCount64();
            vinylTimer=SetTimer(window->Handle(),VinylTimer,33,nullptr)!=0;
            if(!vinylTimer)vinylTick=0;
        } else if(!active&&vinylTimer) {
            AdvanceVinyl();vinylTick=0;
            KillTimer(window->Handle(),VinylTimer);vinylTimer=false;
        }
    }
    void UpdateDropTarget() {
        if (!window) return;
        const HWND hwnd = window->Handle();
        if (!hwnd) return;
        const bool accept = !stopped && prefs.style == 4;
        DragAcceptFiles(hwnd, accept ? TRUE : FALSE);
        if (accept) SetPropW(hwnd, lume::window_ids::FileDropProp, reinterpret_cast<HANDLE>(1));
        else RemovePropW(hwnd, lume::window_ids::FileDropProp);
    }
    bool Configure(const widget::Preferences& next) {
        if(stopped||!widget::Valid(next,MusicDesktopControls::Limits))return false;
        const auto old=prefs;prefs=next;
        if(old.style!=next.style)CancelGesture();
        if(!window->Configure(next)){prefs=old;return false;}
        BOOL enabled=TRUE;SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&enabled,0);motion=enabled!=FALSE;
        UpdateVinylTimer();UpdateDropTarget();UpdateTooltips();return true;
    }
    void Update(const music::MusicSnapshot& snapshot, std::wstring lyric) {
        if (stopped) return;
        auto next = ProjectMusicDesktopState(snapshot);
        if (external) {
            next.percentage = capabilities.percentage;
            next.positionKnown = next.positionKnown && capabilities.positionKnown;
            if (next.percentage && (next.duration != 100 || snapshot.position > 100)) next.positionKnown = false;
            if (!next.positionKnown) next.position = 0;
            next.canSeek = next.canSeek && next.positionKnown && capabilities.canSeek;
            next.canToggle = next.hasTrack && capabilities.canToggle;
            next.canPrevious = next.hasTrack && capabilities.canPrevious;
            next.canNext = next.hasTrack && capabilities.canNext;
        }
        next.lyric = std::move(lyric);
        const bool transportChanged = next.canToggle != state.canToggle || next.canSeek != state.canSeek ||
            next.canPrevious != state.canPrevious || next.canNext != state.canNext;
        const bool newTarget = next.session != state.session || next.trackId != state.trackId;
        const bool unitsChanged = next.percentage != state.percentage;
        const bool changedState=newTarget||unitsChanged||
            next.title!=state.title||next.artist!=state.artist||next.album!=state.album||
            next.status!=state.status||next.duration!=state.duration||next.position!=state.position||
            next.playing!=state.playing||next.positionKnown!=state.positionKnown||
            next.lyric!=state.lyric||transportChanged;
        const bool changedTooltip=next.title!=state.title||next.artist!=state.artist||next.album!=state.album||
            next.playing!=state.playing||transportChanged;
        bool changedCover=false;
        // UIA clocks may round to seconds while SMTC supplies fractions. Keep
        // an active scrub through that change or an unrelated button update.
        const bool timelineChanged = unitsChanged || (seeking && std::abs(next.duration - seekDuration) > 1.);
        if (newTarget || transportChanged || timelineChanged) {
            ++generation;
            if (seeking && !newTarget && !timelineChanged && next.canSeek) gestureGeneration = generation;
            else CancelGesture();
            std::lock_guard lock(inbox->mutex);
            inbox->generation = generation;
            inbox->pending.clear();
        }
        if(newTarget){vinylDegrees=0;if(vinylTick)vinylTick=GetTickCount64();}
        const bool changedTrack = newTarget ||
            (snapshot.current && currentTrack &&
                (snapshot.current->artwork != currentTrack->artwork ||
                 snapshot.current->source != currentTrack->source));
        state = std::move(next);
        UpdateVinylTimer();
        if (!Enabled(focus)) focus = -1;
        currentTrack = snapshot.current;
        if (changedTrack) {
            changedCover=true;
            coverBytes.clear();
            cover.reset();
            coverAttempted = false;
            metadataDirty = true;
        }
        if (seeking) preview = std::clamp(preview, 0.0, state.duration);
        const std::string* artwork = snapshot.current && state.hasTrack ? &snapshot.current->artwork : nullptr;
        const bool accepted = artwork && artwork->size() <= kArtworkLimit &&
            (artwork->compare(0, 22, "data:image/png;base64,") == 0 ||
             artwork->compare(0, 23, "data:image/jpeg;base64,") == 0);
        const std::string_view nextArtwork = accepted ? std::string_view(*artwork) : std::string_view{};
        if (nextArtwork != artworkData) {
            changedCover=true;
            artworkData = nextArtwork;
            cover.reset(); coverAttempted = false; metadataDirty = true;
        }
#ifndef LUME_SYSTEM_MEDIA_ONLY
        if (snapshot.current && state.hasTrack && !accepted && window->Handle()) {
            coverWorker.Request(*snapshot.current);
            if (auto bytes = coverWorker.Take(*snapshot.current)) {
                changedCover=true;
                coverBytes = std::move(*bytes);
                cover = DecodeCover(coverBytes);
                coverAttempted = true;
                metadataDirty = true;
            }
        } else if (!snapshot.current || !state.hasTrack || accepted) {
            coverWorker.Cancel();
            coverBytes.clear();
        }
#endif
        if (state.title != published.title || state.artist != published.artist ||
            state.album != published.album || state.trackId != published.trackId) metadataDirty = true;
        if (controls&&(changedState||metadataDirty)) Publish();
        if (window->ContentVisible()) {
            if(changedTooltip)UpdateTooltips();
            if(changedState||changedCover)window->Paint();
        }
    }
    bool Show() {
        if (stopped) return false;
        prefs.enabled = true;
        if (!window->Configure(prefs) || !window->Start()) { prefs.enabled = false; return false; }
        if (!SetWindowSubclass(window->Handle(), WidgetProc, 1, reinterpret_cast<DWORD_PTR>(this))) {
            Hide(); return false;
        }
        if (!tooltip) {
            INITCOMMONCONTROLSEX common{sizeof(common), ICC_WIN95_CLASSES};
            InitCommonControlsEx(&common);
            tooltip = CreateWindowExW(WS_EX_TOPMOST | WS_EX_NOACTIVATE, TOOLTIPS_CLASSW, nullptr,
                WS_POPUP | TTS_ALWAYSTIP | TTS_NOPREFIX, 0, 0, 0, 0, window->Handle(), nullptr, instance, nullptr);
            if (tooltip && !direct_write_tooltip::Attach(tooltip)) { DestroyWindow(tooltip); tooltip = nullptr; }
            if (tooltip) {
                window_layer::Register(tooltip,window_layer::Kind::Popup,window->Handle());
                SendMessageW(tooltip, TTM_SETMAXTIPWIDTH, 0, 420);
                for (UINT_PTR id = 1; id <= 5; ++id) {
                    TOOLINFOW tool{}; tool.cbSize = sizeof(tool); tool.hwnd = window->Handle();
                    tool.uId = id; tool.uFlags = TTF_SUBCLASS; tool.lpszText = const_cast<wchar_t*>(L"");
                    SendMessageW(tooltip, TTM_ADDTOOLW, 0, reinterpret_cast<LPARAM>(&tool));
                }
            }
        }
        UpdateDropTarget();
        UpdateTooltips();
#ifndef LUME_SYSTEM_MEDIA_ONLY
        if (state.hasTrack && artworkData.empty()) {
            // Update is called by the shell on a worker completion; Show starts
            // the current cover even when no playback notification follows.
            if (currentTrack) coverWorker.Request(*currentTrack);
        }
#endif
        return true;
    }
    void UpdateTooltips() {
        if (!tooltip || !window->Handle()) return;
        const auto layout = Geometry();
        const auto dpi = GetDpiForWindow(window->Handle());
        tooltipText = {
            L"\u4e0a\u4e00\u9996", state.playing ? L"\u6682\u505c" : L"\u64ad\u653e",
            L"\u4e0b\u4e00\u9996", L"\u64ad\u653e\u8fdb\u5ea6",
            state.title + L"\n" + state.artist + L"\n" + state.album};
        SetWindowTextW(window->Handle(), (L"Lume Music: "+state.title).c_str());
        for (UINT_PTR id = 1; id <= 5; ++id) {
            if (id <= 4 && !Enabled(static_cast<int>(id)-1)) tooltipText[id-1].clear();
            const auto r = id <= 3 ? layout.buttons[id-1] : id == 4 ? layout.seek :
                WidgetRect{layout.title.x, layout.title.y, layout.title.width,
                    layout.title.height+layout.artist.height};
            TOOLINFOW tool{}; tool.cbSize = sizeof(tool); tool.hwnd = window->Handle(); tool.uId = id;
            tool.rect = {static_cast<LONG>(r.x*dpi/96), static_cast<LONG>(r.y*dpi/96),
                static_cast<LONG>((r.x+r.width)*dpi/96), static_cast<LONG>((r.y+r.height)*dpi/96)};
            tool.lpszText = tooltipText[id-1].data();
            SendMessageW(tooltip, TTM_NEWTOOLRECTW, 0, reinterpret_cast<LPARAM>(&tool));
            SendMessageW(tooltip, TTM_UPDATETIPTEXTW, 0, reinterpret_cast<LPARAM>(&tool));
        }
    }
    void CancelGesture() {
        const bool held = pressed >= 0;
        pressed = -1; seeking = false;
        if (held && window && window->Handle() && GetCapture() == window->Handle()) ReleaseCapture();
    }
    void Hide() {
        if(vinylTimer) {
            AdvanceVinyl();vinylTick=0;
            if(window->Handle())KillTimer(window->Handle(),VinylTimer);
            vinylTimer=false;
        }
        CancelGesture();
        if (window->Handle()) prefs = window->PreferredBounds();
        prefs.enabled = false;
        if (tooltip) { DestroyWindow(tooltip); tooltip = nullptr; }
        if (window->Handle()) {
            DragAcceptFiles(window->Handle(), FALSE);
            RemovePropW(window->Handle(), lume::window_ids::FileDropProp);
            RemoveWindowSubclass(window->Handle(), WidgetProc, 1);
        }
        window->Stop();
#ifndef LUME_SYSTEM_MEDIA_ONLY
        coverWorker.Cancel();
#endif
        coverBytes.clear();
        cover.reset(); coverAttempted = false;
        customCover.reset(); customCoverAttempted = false;
        focus = -1; hover = -1;
    }
    void Disable() {
        {
            std::lock_guard lock(inbox->mutex);
            inbox->active = false; inbox->dispatcher = nullptr; inbox->pending.clear();
        }
        if (controls) {
            controls->put_IsEnabled(false);
            controls->put_PlaybackStatus(Media::MediaPlaybackStatus_Closed);
            if (buttonRegistered) controls->remove_ButtonPressed(buttonToken);
            if (seekRegistered && controls2) controls2->remove_PlaybackPositionChangeRequested(seekToken);
            if (updater) { updater->ClearAll(); updater->Update(); }
        }
        buttonRegistered = seekRegistered = false;
        timeline.Reset(); properties.Reset(); updater.Reset(); controls2.Reset(); controls.Reset();
        if (owner && GetPropW(owner, kMediaOwner) == reinterpret_cast<HANDLE>(this))
            RemovePropW(owner, kMediaOwner);
        if (dispatcher) { DestroyWindow(dispatcher); dispatcher = nullptr; }
        if (roInitialized) { RoUninitialize(); roInitialized = false; }
        owner = nullptr; ownsOwner = false;
    }
    HRESULT Enable(HWND nextOwner, bool internal = false) {
        if (stopped) return result = HRESULT_FROM_WIN32(ERROR_INVALID_STATE);
        DWORD process = 0;
        if (!internal && (!nextOwner || GetWindowThreadProcessId(nextOwner, &process) != GetCurrentThreadId() ||
            process != GetCurrentProcessId() || GetAncestor(nextOwner, GA_ROOT) != nextOwner ||
            GetParent(nextOwner) == HWND_MESSAGE)) return result = E_INVALIDARG;
        if (!internal && GetPropW(nextOwner, kMediaOwner) &&
            GetPropW(nextOwner, kMediaOwner) != reinterpret_cast<HANDLE>(this))
            return result = HRESULT_FROM_WIN32(ERROR_ALREADY_EXISTS);
        if (controls && ((internal && ownsOwner) || (!internal && owner == nextOwner))) return result;
        Disable();
        inbox = std::make_shared<MediaInbox>();
        try {
            const auto hr = RoInitialize(RO_INIT_SINGLETHREADED);
            Check(hr); roInitialized = true;
            if (!Dispatcher()) {
                const auto error = GetLastError();
                Check(error ? HRESULT_FROM_WIN32(error) : E_FAIL);
            }
            if (internal) nextOwner = dispatcher;
            if (!SetPropW(nextOwner, kMediaOwner, reinterpret_cast<HANDLE>(this))) {
                const auto error = GetLastError();
                Check(error ? HRESULT_FROM_WIN32(error) : E_FAIL);
            }
            owner = nextOwner; ownsOwner = internal;
            ComPtr<ISystemMediaTransportControlsInterop> factory;
            HString name(L"Windows.Media.SystemMediaTransportControls");
            Check(RoGetActivationFactory(name.value, IID_PPV_ARGS(factory.GetAddressOf())));
            Check(factory->GetForWindow(nextOwner, IID_PPV_ARGS(controls.GetAddressOf())));
            Check(controls->put_IsEnabled(false));
            Check(controls.As(&controls2));
            Check(controls->get_DisplayUpdater(&updater));
            ComPtr<IInspectable> object;
            HString timelineName(L"Windows.Media.SystemMediaTransportControlsTimelineProperties");
            Check(RoActivateInstance(timelineName.value, &object));
            Check(object.As(&timeline));
            ComPtr<ButtonInterface> buttons; buttons.Attach(new ButtonHandler(inbox));
            ComPtr<SeekInterface> seek; seek.Attach(new SeekHandler(inbox));
            Check(controls->add_ButtonPressed(buttons.Get(), &buttonToken)); buttonRegistered = true;
            Check(controls2->add_PlaybackPositionChangeRequested(seek.Get(), &seekToken)); seekRegistered = true;
            Check(controls->put_IsStopEnabled(false));
            Check(controls->put_IsRecordEnabled(false));
            Check(controls->put_IsFastForwardEnabled(false));
            Check(controls->put_IsRewindEnabled(false));
            Check(controls->put_IsChannelUpEnabled(false));
            Check(controls->put_IsChannelDownEnabled(false));
            {
                std::lock_guard lock(inbox->mutex);
                inbox->dispatcher = dispatcher; inbox->generation = generation; inbox->active = true;
            }
            metadataDirty = true; Publish();
            return result;
        } catch (HRESULT hr) { result = hr; }
          catch (...) { result = E_FAIL; }
        Disable();
        return result;
    }
    void Thumbnail() {
        Check(updater->put_Thumbnail(nullptr));
        const auto bytes = artworkData.empty() ? coverBytes : ArtworkBytes(artworkData);
        // Decode once to reject oversized/malformed images before handing to Windows.
        if (!DecodeCover(bytes)) return;
        ComPtr<IStream> stream;
        Check(CreateStreamOnHGlobal(nullptr, TRUE, &stream));
        ULONG written = 0;
        Check(stream->Write(bytes.data(), static_cast<ULONG>(bytes.size()), &written));
        if (written != bytes.size()) return;
        LARGE_INTEGER zero{}; Check(stream->Seek(zero, STREAM_SEEK_SET, nullptr));
        ComPtr<Streams::IRandomAccessStream> random;
        Check(CreateRandomAccessStreamOverStream(stream.Get(), BSOS_DEFAULT,
            IID_PPV_ARGS(random.GetAddressOf())));
        ComPtr<Streams::IRandomAccessStreamReferenceStatics> factory;
        HString name(L"Windows.Storage.Streams.RandomAccessStreamReference");
        Check(RoGetActivationFactory(name.value, IID_PPV_ARGS(factory.GetAddressOf())));
        ComPtr<Streams::IRandomAccessStreamReference> reference;
        Check(factory->CreateFromStream(random.Get(), &reference));
        Check(updater->put_Thumbnail(reference.Get()));
    }
    void Publish() {
        if (!owner || GetPropW(owner, kMediaOwner) != reinterpret_cast<HANDLE>(this)) {
            result = HRESULT_FROM_WIN32(ERROR_INVALID_WINDOW_HANDLE); Disable(); return;
        }
        try {
            if (external) {
                // Another program's music: Lume has nothing of its own to announce.
                Check(controls->put_PlaybackStatus(Media::MediaPlaybackStatus_Closed));
                Check(controls->put_IsEnabled(false));
                Check(updater->ClearAll()); Check(updater->Update()); metadataDirty = true;
                return;
            }
            Check(controls->put_IsPlayEnabled(state.canToggle));
            Check(controls->put_IsPauseEnabled(state.canToggle));
            Check(controls->put_IsNextEnabled(state.canNext));
            Check(controls->put_IsPreviousEnabled(state.canPrevious));
            const auto status = !state.canToggle ? Media::MediaPlaybackStatus_Closed :
                state.playing ? Media::MediaPlaybackStatus_Playing :
                state.status == music::PlaybackStatus::Paused ? Media::MediaPlaybackStatus_Paused :
                Media::MediaPlaybackStatus_Stopped;
            Check(controls->put_PlaybackStatus(status));
            if (!state.canToggle) {
                Check(controls->put_IsEnabled(false));
                Check(updater->ClearAll()); Check(updater->Update()); metadataDirty = true;
            } else {
                if (metadataDirty) {
                    Check(updater->put_Type(Media::MediaPlaybackType_Music));
                    properties.Reset();
                    Check(updater->get_MusicProperties(&properties));
                    HString title(state.title), artist(state.artist), id(Wide(state.trackId, 128));
                    Check(properties->put_Title(title.value)); Check(properties->put_Artist(artist.value));
                    Check(updater->put_AppMediaId(id.value));
                    ComPtr<Media::IMusicDisplayProperties2> album;
                    if (SUCCEEDED(properties.As(&album))) {
                        HString text(state.album); Check(album->put_AlbumTitle(text.value));
                    }
                    Thumbnail();
                    Check(updater->Update()); published = state; metadataDirty = false;
                }
                Check(controls->put_IsEnabled(true));
            }
            const Foundation::TimeSpan zero{0};
            const Foundation::TimeSpan end{static_cast<INT64>(state.duration*10000000)};
            Check(timeline->put_StartTime(zero)); Check(timeline->put_MinSeekTime(zero));
            Check(timeline->put_EndTime(end)); Check(timeline->put_MaxSeekTime(state.canSeek ? end : zero));
            Check(timeline->put_Position({static_cast<INT64>(state.position*10000000)}));
            Check(controls2->UpdateTimelineProperties(timeline.Get()));
            result = S_OK;
        } catch (HRESULT hr) { result = hr; Disable(); }
          catch (...) { result = E_FAIL; Disable(); }
    }
    void Shutdown() {
        if (stopped) return;
        stopped = true; *alive = false;
#ifndef LUME_SYSTEM_MEDIA_ONLY
        coverWorker.Stop();
#endif
        Disable(); Hide();
        artworkData.clear(); handler = {}; widgetHandler = {}; state = {};
    }
    Layout Geometry() const {
        RECT rect{}; const auto hwnd = window->Handle();
        GetClientRect(hwnd, &rect);
        const auto dpi = hwnd ? GetDpiForWindow(hwnd) : 96;
        return Arrange(static_cast<float>(rect.right)*96/std::max(1u, dpi),
            static_cast<float>(rect.bottom)*96/std::max(1u, dpi),prefs.style);
    }
    bool Enabled(int control) const {
        switch (control) {
        case 0: return state.canPrevious;
        case 1: return state.canToggle;
        case 2: return state.canNext;
        case 3: return prefs.style<3&&state.canSeek;
        default: return false;
        }
    }
    int Hit(float x, float y) const {
        const auto layout = Geometry();
        for (int i = 0; i < 3; ++i) if (Contains(layout.buttons[i], x, y)) return i;
        if (prefs.style == 2 && OverRecord(layout, x, y)) return 1;
        // The thumb extends beyond both ends. Consume this area even for
        // read-only tracks so a scrub cannot start a native window move.
        auto band = layout.seek;
        band.x -= 8;
        band.width += 16;
        return Contains(band, x, y) ? 3 : -1;
    }
    static bool OverRecord(const Layout& layout, float x, float y) {
        const float rx=layout.artwork.width/2, ry=layout.artwork.height/2;
        if(rx<=0||ry<=0)return false;
        const float dx=(x-layout.artwork.x-rx)/rx,dy=(y-layout.artwork.y-ry)/ry;
        return dx*dx+dy*dy<=1;
    }
    void SeekAt(float x) {
        const auto rect = Geometry().seek;
        preview = std::clamp(static_cast<double>((x-rect.x)/rect.width), 0.0, 1.0)*state.duration;
    }
    void Activate(int control) {
        if (control == 3) Dispatch(Action::Seek, preview);
        else if (control >= 0 && control < 3) Dispatch(control == 0 ? Action::Previous :
            control == 1 ? Action::Toggle : Action::Next);
    }
    std::optional<LRESULT> Input(HWND hwnd, UINT msg, WPARAM w, LPARAM l) {
        if(msg==WM_TIMER&&w==VinylTimer) {
            UpdateVinylTimer();
            if(vinylTimer){AdvanceVinyl();window->Paint();}
            return 0;
        }
        if(msg==WM_SETTINGCHANGE) {
            BOOL enabled=TRUE;SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION,0,&enabled,0);
            motion=enabled!=FALSE;UpdateVinylTimer();return {};
        }
        if (msg == WM_DROPFILES) {
            if (prefs.style == 4 && customCenterDrop) {
                const auto drop = reinterpret_cast<HDROP>(w);
                const UINT length = DragQueryFileW(drop, 0, nullptr, 0);
                std::wstring path;
                if (length > 0 && length < 32767) {
                    path.resize(length);
                    const UINT copied = DragQueryFileW(drop, 0, path.data(), length + 1);
                    if (copied != length) path.clear();
                }
                DragFinish(drop);
                if (!path.empty()) {
                    const auto callback = customCenterDrop;
                    try { callback(path); } catch (...) {}
                }
                return 0;
            }
            return {};
        }
        if (msg == WM_SIZE || msg == WM_DPICHANGED) { UpdateTooltips(); return {}; }
        const auto dpi = std::max(1u, GetDpiForWindow(hwnd));
        const float x = static_cast<float>(GET_X_LPARAM(l))*96/dpi;
        const float y = static_cast<float>(GET_Y_LPARAM(l))*96/dpi;
        if (msg == WM_LBUTTONDOWN || msg == WM_LBUTTONDBLCLK) {
            const auto hit = Hit(x, y);
            if (hit < 0) return {};
            if (!Enabled(hit)) return 0;
            const auto before = generation;
            SetFocus(hwnd);
            if (before != generation || !Enabled(hit) || hwnd != window->Handle()) return 0;
            keyboardFocus = false;
            focus = pressed = hit; gestureGeneration = generation;
            SetCapture(hwnd);
            if (GetCapture() != hwnd || pressed != hit || gestureGeneration != generation) {
                CancelGesture(); return 0;
            }
            seeking = hit == 3;
            if (seeking) { seekDuration = state.duration; SeekAt(x); }
            window->Paint(); return 0;
        }
        if (msg == WM_MOUSEMOVE) {
            const int hit = Hit(x, y);
            if (seeking) {
                if (!(w & MK_LBUTTON) || GetCapture() != hwnd) CancelGesture();
                else { SetCursor(LoadCursorW(nullptr, IDC_HAND)); SeekAt(x); }
                window->Paint(); return 0;
            }
            if (Enabled(hit)) SetCursor(LoadCursorW(nullptr, IDC_HAND));
            if (hover != hit) { hover = hit; window->Paint(); }
            return {};
        }
        if (msg == WM_MOUSELEAVE) { hover = -1; window->Paint(); return {}; }
        if (msg == WM_LBUTTONUP && pressed >= 0) {
            const int control = pressed;
            const auto before = gestureGeneration;
            const bool accept = GetCapture() == hwnd && before == generation && Enabled(control) &&
                (seeking || Hit(x, y) == control);
            if (seeking) SeekAt(x);
            CancelGesture(); window->Paint();
            if (accept && before == generation && Enabled(control)) Activate(control);
            return 0;
        }
        if (msg == WM_CAPTURECHANGED || msg == WM_KILLFOCUS) {
            CancelGesture();
            if (msg == WM_KILLFOCUS) focus = -1;
            window->Paint(); return {};
        }
        if (msg == WM_KEYDOWN) {
            if (w == VK_ESCAPE) { CancelGesture(); window->Paint(); return 0; }
            if (pressed >= 0) return 0;
            if (w == VK_TAB) {
                keyboardFocus = true;
                const int step = GetKeyState(VK_SHIFT) < 0 ? -1 : 1;
                if (focus < 0 && step < 0) focus = 0;
                for (int i = 0; i < 4; ++i) {
                    focus = (focus+step+4)%4;
                    if (Enabled(focus)) break;
                }
                if (!Enabled(focus)) focus = -1;
                window->Paint(); return 0;
            }
            if ((l & (1LL << 30)) != 0) return 0;
            if ((w == VK_SPACE || w == VK_RETURN) && focus != 3) {
                Activate(focus < 0 ? 1 : focus); return 0;
            }
            if (focus == 3 && state.canSeek) {
                if (w == VK_LEFT || w == VK_RIGHT || w == VK_HOME || w == VK_END) {
                    const double step = state.percentage ? 1. : 5.;
                    const double position = w == VK_HOME ? 0 : w == VK_END ? state.duration :
                        std::clamp(state.position+(w == VK_LEFT ? -step : step), 0.0, state.duration);
                    Dispatch(Action::Seek, position); return 0;
                }
            }
        }
        return {};
    }
    void Draw(WidgetCanvas& canvas, float w, float h) {
        if (stopped || !std::isfinite(w) || !std::isfinite(h) || w < 152 || h < 152) return;
        const auto layout = Arrange(w, h,prefs.style);
        if (!coverAttempted) {
            cover = DecodeCover(artworkData.empty() ? coverBytes : ArtworkBytes(artworkData));
            coverAttempted = true;
        }
        if(prefs.style>=2&&prefs.style<=4){
            if(prefs.style==4&&!customCoverAttempted){
                customCover=customCoverPath.empty()?nullptr:DecodeCoverFile(customCoverPath);
                customCoverAttempted=true;
            }
            DrawVinyl(canvas,w,h,layout);
            return;
        }
        const auto art = layout.artwork;
        canvas.Rounded(art, 6, 0xffffff, .08f);
        if (cover) canvas.ImageBitmap(cover, art);
        else {
            const float x = art.x+art.width*.45f, y = art.y+art.height*.28f;
            canvas.Line(x, y, x, y+art.height*.4f, 0xffffff, .5f, 2);
            canvas.Line(x, y, x+art.width*.22f, y+art.height*.1f, 0xffffff, .5f, 2);
            canvas.Rounded({x-8, y+art.height*.35f, 9, 6}, 3, 0xffffff, .5f);
        }
        Ellipsis(canvas, state.title.empty() ? L"\u6682\u65e0\u64ad\u653e" : state.title,
            layout.title, layout.titleSize, 1, true);
        Ellipsis(canvas, state.hasTrack ? (state.artist.empty() ? state.album : state.artist) : L"",
            layout.artist, layout.artistSize, .7f);
        const bool hasTimeline = state.positionKnown && state.duration > 0;
        const auto position = seeking ? preview : state.position;
        const auto [elapsed, remaining] = TimelineLabels(state.percentage, state.positionKnown, position, state.duration);
        const auto textWidth = std::max(canvas.MeasureText(elapsed, layout.timeSize),
            canvas.MeasureText(remaining, layout.timeSize));
        const float timeSize = layout.timeSize*std::min(1.f, layout.elapsed.width/std::max(1.f, textWidth));
        canvas.Text(elapsed, layout.elapsed, timeSize, 0xffffff, .72f);
        canvas.Text(remaining, layout.remaining, timeSize, 0xffffff, .72f, false, WidgetTextAlign::Right);
        const auto seek = layout.seek;
        const float progress = hasTimeline ? static_cast<float>(position/state.duration) : 0;
        if (hasTimeline) canvas.Rounded({seek.x, seek.y+seek.height/2-3, seek.width, 6}, 3, 0xffffff, .34f);
        if (progress > 0) canvas.Rounded({seek.x, seek.y+seek.height/2-3, seek.width*progress, 6}, 3, 0xffffff);
        if (state.canSeek) {
            const float cx = seek.x+seek.width*progress, cy = seek.y+seek.height/2;
            if (keyboardFocus && focus == 3) canvas.Rounded({cx-8, cy-8, 16, 16}, 8, 0xffffff, .2f);
            canvas.Rounded({cx-5, cy-5, 10, 10}, 5, 0xffffff);
        }
        for (int i = 0; i < 3; ++i) {
            const auto& button = layout.buttons[i];
            if (Enabled(i) && (hover == i || pressed == i || focus == i)) {
                const float highlight = pressed == i ? .18f : .11f;
                canvas.Rounded({button.x+2, button.y+2, button.width-4, button.height-4},
                    (button.height-4)/2, 0xffffff, highlight);
            }
            DrawTransportIcon(canvas, layout.buttons[i], i, state.playing, Enabled(i));
        }
    }
    void DrawVinyl(WidgetCanvas& c,float w,float h,const Layout& layout) {
        const bool square=prefs.style==2;
        const float k=std::min(w/(square?190.f:400.f),h/190.f);
        const auto art=layout.artwork;
        const float cx=art.x+art.width/2,cy=art.y+art.height/2;
        const double position=seeking?preview:state.position;
        const float progress=state.positionKnown&&state.duration>0 ?
            static_cast<float>(std::clamp(position/state.duration,0.0,1.0)) : 0.f;
        const bool useCustomCenter=prefs.style==4&&(!state.hasTrack||state.playing);
        const auto& discCover=(useCustomCenter&&customCover)?customCover:cover;
        DrawVinylRecord(c,art,k,{discCover,progress,vinylDegrees,square,state.hasTrack,state.playing});
        if(prefs.style==4) {
            EllipsisGradient(c,state.title.empty()?L"暂无播放":state.title,layout.title,layout.titleSize,
                0x1a6bff,0x8e3cf7,0xff2e55,1.f,WidgetTextWeight::Medium,WidgetTextAlign::Left,.24f);
            EllipsisGradient(c,state.hasTrack?(state.artist.empty()?state.album:state.artist):L"",
                layout.artist,layout.artistSize,0x2b62cc,0x8242b8,0xdc3d5e,.86f,
                WidgetTextWeight::Normal,WidgetTextAlign::Left,.15f);
            EllipsisGradient(c,state.hasTrack?(state.lyric.empty()?L"暂无歌词":state.lyric):L"",
                layout.lyric,11*k,0x2575ff,0x9b3eeb,0xff3b5c,.94f,
                WidgetTextWeight::Normal,WidgetTextAlign::Left,.18f);
        } else {
            Ellipsis(c,state.title.empty()?L"暂无播放":state.title,layout.title,layout.titleSize,1,false,
                square?WidgetTextAlign::Center:WidgetTextAlign::Left);
            Ellipsis(c,state.hasTrack?(square&&!state.lyric.empty()?state.lyric:
                (state.artist.empty()?state.album:state.artist)):L"",layout.artist,layout.artistSize,.72f,false,
                square?WidgetTextAlign::Center:WidgetTextAlign::Left);
            if(!square)
                Ellipsis(c,state.hasTrack?(state.lyric.empty()?L"暂无歌词":state.lyric):L"",
                    layout.lyric,11*k,.83f,false);
        }
        const auto labels=TimelineLabels(state.percentage,state.positionKnown,position,state.duration);
        const auto total=TimelineLabels(state.percentage,false,0,state.duration).remaining;
        if(square) {
            c.Text(L"音乐",{w/2-35*k,(h-190*k)/2+3*k,70*k,14*k},10*k,0xffffff,.5f,true,WidgetTextAlign::Center);
            const auto value=state.percentage?labels.elapsed:labels.elapsed+L" / "+total;
            c.Text(value,layout.elapsed,layout.timeSize,0xffffff,.88f,false,WidgetTextAlign::Center);
            if(hover==3||focus==3)c.Rounded(layout.seek,4*k,0xffffff,.08f);
        }
        const bool vinylControlsVisible=square&&
            ((hover>=0&&hover<3)||(pressed>=0&&pressed<3)||(keyboardFocus&&focus>=0&&focus<3));
        if(vinylControlsVisible)c.Ellipse({cx-43*k,cy-15*k,86*k,30*k},0x090b0e,.76f);
        for(int i=0;i<3;++i) {
            const bool highlighted=hover==i||pressed==i||(keyboardFocus&&focus==i);
            if(square&&!vinylControlsVisible)continue;
            const auto button=layout.buttons[i];
            if(highlighted)c.Rounded(button,button.height/2,0xffffff,pressed==i?.24f:.17f);
            DrawTransportIcon(c,button,i,state.playing,Enabled(i));
        }
    }

    HINSTANCE instance;
    CommandHandler handler;
    WidgetHandler widgetHandler;
    MaterialHandler materialHandler;
    std::function<void(int)> styleHandler;
    std::function<void(HWND)> customCenterChoose;
    std::function<void()> customCenterClear;
    std::function<void(const std::wstring&)> customCenterDrop;
    std::unique_ptr<NativeWidgetWindow> window;
    widget::Preferences prefs = widget::Defaults(MusicDesktopControls::Limits);
    MusicDesktopState state, published;
    std::string artworkData;
    std::optional<music::Track> currentTrack;
#ifndef LUME_SYSTEM_MEDIA_ONLY
    CoverWorker coverWorker;
#endif
    std::vector<BYTE> coverBytes;
    std::shared_ptr<const WidgetBitmap> cover, customCover;
    std::wstring customCoverPath;
    std::array<std::wstring, 5> tooltipText;
    bool coverAttempted = false, customCoverAttempted = false, metadataDirty = true, stopped = false;
    bool seeking = false, keyboardFocus = false;
    bool vinylTimer=false,motion=true;
    float vinylDegrees=0;
    ULONGLONG vinylTick=0;
    double seekDuration = 0;
    int pressed = -1, hover = -1, focus = -1;
    double preview = 0;
    std::uint64_t generation = 0, gestureGeneration = 0;
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
    std::shared_ptr<MediaInbox> inbox = std::make_shared<MediaInbox>();
    HWND owner = nullptr, dispatcher = nullptr, tooltip = nullptr;
    ComPtr<Media::ISystemMediaTransportControls> controls;
    ComPtr<Media::ISystemMediaTransportControls2> controls2;
    ComPtr<Media::ISystemMediaTransportControlsDisplayUpdater> updater;
    ComPtr<Media::IMusicDisplayProperties> properties;
    ComPtr<Media::ISystemMediaTransportControlsTimelineProperties> timeline;
    EventRegistrationToken buttonToken{}, seekToken{};
    bool buttonRegistered = false, seekRegistered = false, roInitialized = false;
    bool ownsOwner = false;
    HRESULT result = S_FALSE;
};

#ifndef LUME_SYSTEM_MEDIA_ONLY
struct MusicCoverResolver::Impl {
    explicit Impl(std::function<void()> wake) : worker(std::move(wake)) {}
    CoverWorker worker;
    std::string key, url;
};
MusicCoverResolver::MusicCoverResolver(std::function<void()> wake) : impl_(std::make_unique<Impl>(std::move(wake))) {}
MusicCoverResolver::~MusicCoverResolver() { impl_->worker.Stop(); }
std::string MusicCoverResolver::Resolve(const music::Track& track) {
    if (track.artwork.rfind("data:image/", 0) == 0) return track.artwork;
    if (track.artwork.empty()) return {};
    const auto key = track.artwork + '\0' + track.source;
    if (key == impl_->key) return impl_->url;
    impl_->worker.Request(track);
    const auto bytes = impl_->worker.Take(track);
    if (!bytes) return {};
    impl_->key = key;
    impl_->url.clear();
    DWORD length = 0;
    if (!bytes->empty() && bytes->size() <= 2 * 1024 * 1024 &&
        CryptBinaryToStringA(bytes->data(), static_cast<DWORD>(bytes->size()), CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF,
                             nullptr, &length)) {
        std::string text(length, '\0');
        if (CryptBinaryToStringA(bytes->data(), static_cast<DWORD>(bytes->size()),
                                 CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, text.data(), &length)) {
            text.resize(length);
            const bool png = bytes->size() > 4 && (*bytes)[0] == 0x89 && (*bytes)[1] == 'P';
            impl_->url = std::string(png ? "data:image/png;base64," : "data:image/jpeg;base64,") + text;
        }
    }
    return impl_->url;
}
#endif

MusicDesktopControls::MusicDesktopControls(HINSTANCE instance, CommandHandler callback,
                                            WidgetHandler widgetCallback, WakeHandler wake)
    : impl_(std::make_unique<Impl>(instance, std::move(callback), std::move(widgetCallback), std::move(wake))) {}
MusicDesktopControls::~MusicDesktopControls() = default;
void MusicDesktopControls::Update(const music::MusicSnapshot& snapshot, std::wstring lyric) {
    impl_->Update(snapshot, std::move(lyric));
}
void MusicDesktopControls::SetExternal(bool external, MusicDesktopCapabilities capabilities) {
    impl_->capabilities = capabilities;
    if (impl_->external == external) return;
    impl_->CancelGesture();
    impl_->external = external; impl_->metadataDirty = true;
}
bool MusicDesktopControls::Configure(const widget::Preferences& prefs) {
    return impl_->Configure(prefs);
}
bool MusicDesktopControls::IsValidCustomCenterImage(const std::wstring& path) {
    return DecodeCoverFile(path) != nullptr;
}
void MusicDesktopControls::SetMaterialSelectionHandler(MaterialHandler handler) { impl_->materialHandler = std::move(handler); }
void MusicDesktopControls::SetStyleSelectionHandler(std::function<void(int)> handler) { impl_->styleHandler = std::move(handler); }
void MusicDesktopControls::SetCustomCenterImage(std::wstring path) {
    if (impl_->stopped) return;
    impl_->customCoverPath = std::move(path);
    impl_->customCover.reset();
    impl_->customCoverAttempted = false;
    if (impl_->window && impl_->window->ContentVisible() && impl_->prefs.style == 4)
        impl_->window->Paint();
}
void MusicDesktopControls::SetCustomCenterHandlers(std::function<void(HWND)> choose,
        std::function<void()> clear, std::function<void(const std::wstring&)> drop) {
    impl_->customCenterChoose = std::move(choose);
    impl_->customCenterClear = std::move(clear);
    impl_->customCenterDrop = std::move(drop);
}
void MusicDesktopControls::SetGlassScope(std::uint32_t scope) { impl_->window->SetGlassScope(scope); }
bool MusicDesktopControls::Show() { return impl_->Show(); }
void MusicDesktopControls::Hide() { impl_->Hide(); }
bool MusicDesktopControls::Visible() const { return impl_->window->Handle() != nullptr; }
HWND MusicDesktopControls::Handle() const { return impl_->window->Handle(); }
widget::Preferences MusicDesktopControls::Bounds() const {
    return Handle() ? impl_->window->Bounds() : impl_->prefs;
}
widget::Preferences MusicDesktopControls::PreferredBounds() const {
    return Handle() ? impl_->window->PreferredBounds() : impl_->prefs;
}
const MusicDesktopState& MusicDesktopControls::State() const { return impl_->state; }
HRESULT MusicDesktopControls::EnableSystemMediaControls(HWND owner) { return impl_->Enable(owner); }
HRESULT MusicDesktopControls::EnableSystemMediaControls() { return impl_->Enable(nullptr, true); }
void MusicDesktopControls::DisableSystemMediaControls() { impl_->Disable(); }
bool MusicDesktopControls::SystemMediaControlsEnabled() const { return impl_->controls != nullptr; }
HRESULT MusicDesktopControls::SystemMediaResult() const { return impl_->result; }
void MusicDesktopControls::Shutdown() { impl_->Shutdown(); }
void MusicDesktopControls::Draw(WidgetCanvas& canvas, float w, float h) { impl_->Draw(canvas, w, h); }
bool MusicDesktopControls::PreTranslateMessage(const MSG& msg) {
    if (!Handle() || msg.hwnd != Handle() || msg.message != WM_KEYDOWN || msg.wParam != VK_TAB) return false;
    return impl_->Input(msg.hwnd, msg.message, msg.wParam, msg.lParam).has_value();
}
std::optional<LRESULT> MusicDesktopControls::ProcessMessage(HWND hwnd, UINT msg, WPARAM, LPARAM l) {
    if (msg == WM_NCDESTROY && hwnd == impl_->owner) { impl_->Disable(); return {}; }
    if (impl_->stopped || msg != WM_APPCOMMAND || impl_->controls) return {};
    DWORD process = 0;
    if (!hwnd || GetWindowThreadProcessId(hwnd, &process) != GetCurrentThreadId() ||
        process != GetCurrentProcessId()) return {};
    const auto action = AppCommandAction(l);
    return action && impl_->Dispatch(*action) ? std::optional<LRESULT>(TRUE) : std::nullopt;
}

} // namespace lume::platform::windows
