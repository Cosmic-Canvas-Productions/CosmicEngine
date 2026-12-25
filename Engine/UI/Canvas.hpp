#pragma once

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

namespace cosmic::ui {

struct Rect {
    float x{},y{},width{},height{};
    bool contains(float px,float py) const noexcept {
        return px>=x && px<x+width && py>=y && py<y+height;
    }
    bool operator==(const Rect&) const = default;
};

// Coordinates are in design units. The same point on the child and safe
// area coincides at zero offset, e.g. TopRight {-20,20,240,64}.
enum class Anchor : uint32_t {
    TopLeft,Top,TopRight,Left,Center,Right,BottomLeft,Bottom,BottomRight
};
struct Design {
    float width=1280,height=720,inset=0;
};
class Layout {
public:
    Layout(uint32_t width,uint32_t height,Design={});
    Rect place(Rect,Anchor) const;
    float scale() const noexcept { return factor; }
    Rect area() const noexcept { return safe; }
private:
    float factor{};
    Rect safe{};
};

enum class Kind : uint32_t { Panel,Arc,Label,Clip,EndClip,Counter };
enum class Align : uint32_t { Left,Center,Right };
enum class Face : uint32_t { Regular,Medium,Bold,Mono };
inline constexpr uint32_t wrapText=4, rightToLeft=8;
// Counter runs are single-line, fixed-pitch cells. A space advances one
// cell. All other characters must appear here. Use Label for shaped text.
inline constexpr std::u16string_view counterSymbols=u"0123456789-+.,:/%\u00b0";

// A command has no pointers or platform fields. All colors are 0xRRGGBBAA
// in sRGB with straight alpha. Text addresses UTF-16 code units in a
// separate immutable span, with flags containing Face | wrapText | rightToLeft.
struct Command {
    Rect area{};
    Kind kind{};
    Anchor anchor{};
    uint32_t top=0xffffffffu,bottom=0xffffffffu,edge{};
    float radius{},stroke{},value{}; // Arc fraction or font size in design units
    uint32_t first{},count{},flags{};
    Align align{};
};
static_assert(sizeof(Command)==64 && offsetof(Command,first)==48);

struct TextStyle {
    uint32_t width{},height{};  // layout bounds in pixels
    float size{};               // em size in pixels
    uint32_t flags{};
    Align align{};
    bool operator==(const TextStyle&) const = default;
};
struct Coverage {
    uint32_t x{},y{},width{},height{};      // Tight bounds within the label
    std::vector<uint8_t> alpha;            // Row-major, padded to four bytes per row
    uint32_t stride() const noexcept { return (width+3u)&~3u; }
};
// Half-open pixel coordinates in the original layout. Shaping and line
// breaks always use the complete TextStyle even when only a sliver is seen.
struct TextClip {
    uint32_t left{},top{},right{},bottom{};
    bool operator==(const TextClip&) const = default;
};
class TextEngine {
public:
    virtual ~TextEngine()=default;
    // Return a tightly cropped, grayscale coverage bitmap. Empty labels
    // (including visible whitespace) may return an empty bitmap.
    virtual Coverage paint(std::u16string_view text,TextStyle)=0;
    // Providers supporting large layouts can measure first and rasterize
    // visible ink only. The default protects existing bitmap providers.
    virtual Coverage paintVisible(std::u16string_view,TextStyle,TextClip,uint32_t maskBytes);
    virtual bool clipsInk() const noexcept { return false; }
};

// On Windows this uses DirectWrite. Other hosts can supply a TextEngine
// or create a shape-only canvas with a null text engine.
std::unique_ptr<TextEngine> systemText();

struct Limits {
    // Each counter character consumes one place, including blanks.
    uint32_t commands=2048;
    uint32_t codeUnits=32768;
    uint32_t cacheEntries=512;
    uint32_t cacheBytes=8u<<20;
    uint32_t frameBytes=8u<<20;
};
struct Stats {
    uint64_t hits{},misses{},evictions{};
    uint32_t entries{},cachedBytes{},frameBytes{},draws{};
};

// Prepared quad data uses output pixels. The coverage table is packed into
// a word-aligned byte buffer. Offset is in bytes. Zero stride denotes shape.
struct Quad {
    Rect bounds{},clip{};
    uint32_t top{},bottom{},edge{};
    Kind kind{};
    float radius{},stroke{},value{};
    uint32_t offset{},stride{},reserved[3]{};
};
static_assert(sizeof(Quad)==80 && offsetof(Quad,offset)==60);
struct Mask {
    // Stable across frames and canvases. Skip a copy only when the token
    // and destination region both match the previous upload to this buffer.
    uint64_t token{};
    std::span<const uint8_t> bytes{};
};
class DrawList final {
public:
    DrawList(const DrawList&)=delete;
    DrawList& operator=(const DrawList&)=delete;
    std::span<const Quad> quads() const noexcept { return items; }
    std::span<const Mask> masks() const noexcept { return slices; }
    uint32_t maskBytes() const noexcept { return total; }
    uint32_t width() const noexcept { return w; }
    uint32_t height() const noexcept { return h; }
private:
    friend class Canvas;
    DrawList()=default;
    std::vector<Quad> items;
    std::vector<Mask> slices;
    std::vector<std::shared_ptr<const Coverage>> owners;
    uint32_t w{},h{},total{};
};

class Canvas final {
public:
    explicit Canvas(std::unique_ptr<TextEngine> text=systemText(),Limits={});
    ~Canvas();
    Canvas(const Canvas&)=delete;
    Canvas& operator=(const Canvas&)=delete;

    // One writer. A failed prepare preserves the last published draw list.
    // Success replaces it. Pass a borrowed list to the renderer only until
    // the next successful build or destruction of this canvas.
    const DrawList& prepare(uint32_t width,uint32_t height,Design,
                            std::span<const Command>,std::u16string_view text={});
    const DrawList& current() const noexcept;
    Stats stats() const noexcept;
    void clearCache() noexcept;
private:
    struct Impl;
    std::unique_ptr<Impl> owner;
};

struct Transfer {
    uint32_t draws{},quadBytes{},uploadedMaskBytes{},quadCapacity{},maskCapacity{};
    double prepareMs{-1.0},previousGpuMs{-1.0};
};

// Borrowed for a single camera submission. Layout uses the actual output
// extent, independent of dynamic scene resolution or swapchain resizing.
struct Presentation {
    Canvas& canvas;
    Design design;
    std::span<const Command> commands;
    std::u16string_view text{};
    Transfer* transfer{};
};

} // namespace cosmic::ui
