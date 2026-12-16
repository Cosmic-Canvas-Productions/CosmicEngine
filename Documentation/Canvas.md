# Game UI in C++

Use `Cosmic::Canvas` and `<UI/Canvas.hpp>` to lay out a head-up display on the CPU. The `Cosmic::Renderer` target links this library. A camera with a canvas draws panels, arcs and text at output resolution after the scene and camera insets. A camera without one keeps the ordinary scene path.

## Attach a counter

Keep a canvas per rendering owner so the text cache survives. The presentation, commands, text and optional transfer counters are borrowed for one camera submission. This example accepts an existing renderer, view and scene. It leaves the caller's view untouched.

```cpp
#include <Renderer/Renderer.hpp>
#include <UI/Canvas.hpp>
#include <array>

bool score(cosmic::Renderer& renderer, cosmic::View camera,
           cosmic::RenderScene& scene, cosmic::ui::Canvas& canvas)
{
    namespace ui = cosmic::ui;
    std::array<ui::Command,2> lines{};
    auto& box = lines[0];
    box.area = {-24,24,164,64};
    box.anchor = ui::Anchor::TopRight;
    box.top = 0x182338f2;
    box.bottom = 0x0c1423f2;
    box.radius = 14;
    auto& digits = lines[1];
    digits.area = {-40,24,132,64};
    digits.anchor = box.anchor;
    digits.kind = ui::Kind::Counter;
    digits.flags = uint32_t(ui::Face::Mono);
    digits.align = ui::Align::Right;
    digits.value = 30;
    digits.count = 5;
    ui::Transfer transfer{};
    ui::Presentation overlay{canvas,{},lines,u"03/12",&transfer};
    camera.canvas = &overlay;
    return renderer.render(camera,scene);
}
```

Use stable references until the call returns. Only one thread may update the same canvas. Separate canvases may use different designs or fonts.

## Position and input

The default design is 1280 by 720 with zero inset. The scale is the smaller ratio between output pixels and design units on each axis. A corner anchor aligns that corner on the control with the same corner on the safe rectangle, then applies the signed offset. A center anchor aligns centers. A wide display keeps the two side anchors near its actual edges.

Use `ui::Layout(width,height,design).place(command.area,command.anchor)` on the displayed frame. Convert pointer coordinates to pixels relative to the displayed image first. Reject the bars around a letterboxed image. `Rect::contains` includes the left and top edges and excludes the right and bottom edges. Intersect enclosing clip rectangles and check controls from front to back. Gameplay owns the action mapping and lifetime of the displayed snapshot.

## Draw commands

Each command occupies 64 bytes. Colors are straight sRGB `0xRRGGBBAA`. Set both fill colors for a solid panel. `stroke` sets the width of the inside border and `edge` supplies its color. An arc needs a positive stroke and a fraction in `[0,1]`. Clip rectangles nest up to 16 levels. Close each one with `Kind::EndClip`.

A label addresses UTF-16 code units using `first` and `count`. Supply a size from 1 to 512 design units in `value`. Use `Face::Regular`, `Medium`, `Bold` or `Mono` and optionally combine the numeric face with `wrapText` or `rightToLeft`. Set alignment separately. A label accepts up to 4,096 units. Windows uses Segoe UI or Consolas, [DirectWrite text layout](https://learn.microsoft.com/en-us/windows/win32/api/dwrite/nf-dwrite-idwritetextlayout-draw) and [glyph coverage](https://learn.microsoft.com/en-us/windows/win32/api/dwrite_2/nf-dwrite_2-idwritefactory2-createglyphrunanalysis). Installed fonts and fallback affect pixels. Supply a `TextEngine` to customize rasterization. A null text engine supports shapes only.

Use `Kind::Counter` for scores, countdowns and other fast numeric displays. Supply `Face::Mono` with no extra flags. Supported symbols are `0123456789-+.,:/%°` and space. A counter has 1 to 64 cells. Each cell counts against the command budget even if blank. The first use of a size builds a reusable digit strip. A new string of digits reuses the strip. Use labels for general text and language shaping.

## Bounds and measurements

The defaults allow 2,048 expanded commands and 32,768 UTF-16 units. Both the whole text span and the sum of all referenced lengths must fit. One text layout can cover up to 4,194,304 pixels, at most 8,192 per axis and 1,024 pixels per em. Check the largest supported display or design smaller text regions. The cache defaults to 512 entries and 8 MiB for text and coverage. The per-frame coverage limit is 8 MiB. These limits exclude container overhead, draw records, previous lists, rasterizer scratch and GPU staging.

`Canvas::prepare` validates and builds a list without a GPU. Failed preparation leaves the previous published list intact. Its cache can still change. The list is borrowed until the next successful build or destruction. `stats()` reports cache activity and coverage. `clearCache()` drops reusable entries. Submitted lists keep their needed coverage alive.

Inspect `Transfer` after a render to see the draw record count, uploaded bytes and buffer capacities. GPU frame slots warm independently. Unchanged coverage can skip uploading only when both the mask identity and its destination range match. A new output scale, font size or layout can rebuild text. Reserve space in the game budget for the largest intended frame.
