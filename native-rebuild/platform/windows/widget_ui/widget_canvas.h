#pragma once
#include <array>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace lume::platform::windows {
class LayeredSurface;
struct WidgetRect { float x=0,y=0,width=0,height=0; };
struct WidgetBitmap { unsigned width=0,height=0;std::vector<std::uint32_t> pixels; };
enum class WidgetTextAlign { Left,Center,Right };
enum class WidgetTextWeight { Light=300,Normal=400,Medium=500,Semibold=600,Bold=700 };
// Transparent foreground only. Glass is owned by WidgetMaterialRuntime.
// A live canvas retains its bitmap/brush and bounded text formats between draws;
// factories are weakly shared and released with the last canvas.
class WidgetCanvas final {
public:
    WidgetCanvas();
    // Optional text face for the lifetime of this canvas. The same face is
    // used for measurement and drawing; CJK text keeps its native fallback.
    explicit WidgetCanvas(std::wstring latinFamily);
    ~WidgetCanvas();
    WidgetCanvas(const WidgetCanvas&)=delete;
    WidgetCanvas& operator=(const WidgetCanvas&)=delete;
    bool Begin(float width,float height,unsigned dpi);
    bool Finish(WidgetBitmap&);
    bool Finish(LayeredSurface&);
    void Text(const std::wstring&,WidgetRect,float size,std::uint32_t rgb=0xffffff,
              float alpha=1,bool semibold=false,WidgetTextAlign align=WidgetTextAlign::Left);
    void Text(const std::wstring&,WidgetRect,float size,std::uint32_t rgb,
              float alpha,WidgetTextWeight,WidgetTextAlign align=WidgetTextAlign::Left);
    void GradientText(const std::wstring&,WidgetRect,float size,std::uint32_t rgb,
                      float topAlpha,float bottomAlpha,WidgetTextWeight,
                      WidgetTextAlign align=WidgetTextAlign::Center);
    void ColorGradientText(const std::wstring&,WidgetRect,float size,
                           std::uint32_t startRgb,std::uint32_t midRgb,std::uint32_t endRgb,
                           float alpha=1.f,WidgetTextWeight weight=WidgetTextWeight::Normal,
                           WidgetTextAlign align=WidgetTextAlign::Left,
                           float shadowAlpha=.22f);
    // An explicit print face for paper-style widgets; ordinary UI text keeps
    // the existing font policy and format/measurement caches.
    void SerifText(const std::wstring&,WidgetRect,float size,std::uint32_t rgb,
                   float alpha=1,WidgetTextWeight=WidgetTextWeight::Normal,
                   WidgetTextAlign align=WidgetTextAlign::Center);
    float MeasureText(const std::wstring&,float size,bool semibold=false);
    float MeasureText(const std::wstring&,float size,WidgetTextWeight);
    // Folds a text face around a horizontal hinge; restores the caller's transform.
    void FoldText(const std::wstring&,WidgetRect,float size,float hingeY,float verticalScale,
                  std::uint32_t rgb,float alpha,WidgetTextWeight,WidgetTextAlign align=WidgetTextAlign::Center);
    // Wrapped layouts are bounded and retained independently of the drawing surface.
    float MeasureWrappedText(const std::wstring&,float width,float size,
                             WidgetTextWeight weight=WidgetTextWeight::Normal,
                             WidgetTextAlign align=WidgetTextAlign::Left);
    void WrappedText(const std::wstring&,WidgetRect,float size,std::uint32_t rgb=0xffffff,
                     float alpha=1,WidgetTextWeight weight=WidgetTextWeight::Normal,
                     WidgetTextAlign align=WidgetTextAlign::Left,bool trim=false);
    void ScrollText(const std::wstring&,WidgetRect viewport,float size,float offset,
                    std::uint32_t rgb=0xffffff,float alpha=1);
    // Direct2D clip stack only; no extra surface, buffer or worker.
    bool PushClip(WidgetRect);
    void PopClip();
    // Shifts later drawing by (dx, dy) DIPs until the next Offset or Begin.
    void Offset(float dx,float dy);
    // Uniform local-coordinate scaling, combined with Offset. Reset to 1 after
    // the scoped group; no extra raster surface is created.
    void Scale(float value);
    void Rounded(WidgetRect,float radius,std::uint32_t rgb,float alpha=1);
    void OutlineRounded(WidgetRect,float radius,std::uint32_t rgb,float thickness,float alpha=1);
    // Black underlay with alpha stops at 0, 25, 50, 75 and 100% of the height.
    void VerticalShade(WidgetRect,float radius,const std::array<float,5>& opacity);
    // Flat inset controls share a solid fill and a fine border, without lenses.
    void ControlBackground(WidgetRect,float radius,bool highlighted=false,float opacity=1);
    void DashedRounded(WidgetRect,float radius,std::uint32_t rgb,float alpha=1,float thickness=1);
    // The ellipse inscribed in the rect.
    void Ellipse(WidgetRect,std::uint32_t rgb,float alpha=1);
    // Clockwise degrees from twelve o'clock; a 360-degree sweep draws a ring.
    void AnnularSector(float centerX,float centerY,float innerRadius,float outerRadius,
                       float startDegrees,float sweepDegrees,std::uint32_t rgb,float alpha=1);
    void Line(float x,float y,float endX,float endY,std::uint32_t rgb,float alpha=1,float thickness=1);
    // An open connected stroke with round caps and joins.
    void Polyline(const std::vector<float>& points,std::uint32_t rgb,float alpha=1,float thickness=1);
    // A filled polygon of points {x0,y0,x1,y1,...}; round > 0 softens its
    // corners with a round-joined outline of that width (growing it by round/2).
    void Polygon(const std::vector<float>& points,std::uint32_t rgb,float alpha=1,float round=0);
    // PNG resources are prefiltered to their physical draw size. A canvas
    // retains at most 16 resources and two raster sizes per resource.
    bool ImageResource(unsigned id,WidgetRect,float opacity=1);
    // Immutable premultiplied BGRA pixels prepared by the caller. No file I/O.
    bool ImageBitmap(std::shared_ptr<const WidgetBitmap>, WidgetRect, float opacity = 1, float radius = 0, bool fill = false);
    // Rotates the image about its centre and restores the existing transform.
    bool RotatedImage(std::shared_ptr<const WidgetBitmap>,WidgetRect,float degrees,float radius=0,float opacity=1);
    // Bounded retained UI frames (rather than 256px icons), stretched into bounds.
    bool ImageFrame(std::shared_ptr<const WidgetBitmap>, WidgetRect, float opacity = 1, bool highQuality = false);
    std::size_t CachedImages()const;
    std::size_t CachedImageVariants()const;
    std::size_t CachedBitmaps()const;
    std::uint64_t SurfaceGeneration() const;
private:
    bool EndFrame();
    struct State;
    std::unique_ptr<State> state_;
};
}
