#pragma once
#include "isoduo/appearance.hpp"
#include "render.hpp"
#include "isoduo/layout.hpp"
#include "isoduo/diagnostics.hpp"
#include "isoduo/fonts.hpp"
#include <map>
#include <cstdint>
#include <memory>
#include <string_view>
#include <type_traits>
#include <vector>
#include <functional>
#include <optional>
#include "font_files.hpp"
namespace isoduo::detail {
// A glyph drawn rotated 90 degrees clockwise and/or scaled (vertical writing). The outline is transformed
// before rasterizing, so the atlas stores the transformed bitmap and both render paths stay identical.
struct GlyphTransform {
    bool rotated = false; float scaleX = 1.f, scaleY = 1.f;
    bool identity() const { return !rotated && scaleX == 1.f && scaleY == 1.f; }
    unsigned key() const;  // 0 for the identity; distinguishes atlas entries otherwise
};
// slot: which face of the font family was used (bit 0 bold, bit 1 italic; 0 is the regular face); synth: the looks the
// face lacks and the rasterizer therefore draws itself (1 emboldened, 2 sheared). faceId, synth and the transform key the glyph cache.
struct Glyph { unsigned font, id, cluster; float x, dx, dy, advance; std::uint64_t faceId = 0; GlyphTransform transform = {}; unsigned char slot = 0, synth = 0; };
// Convert a FreeType bitmap row into single-channel coverage. Returns false for
// unsupported pixel modes; the caller paints a missing-glyph box in that case.
bool bitmapCoverage(unsigned mode, const unsigned char* row, unsigned width,
                     std::vector<unsigned char>& coverage);
struct TextLayout {
    std::vector<Glyph> glyphs;
    std::map<unsigned,float> carets;
    float width=0;
    unsigned missing=0;
    int size=18;

    TextLayout() = default;
    TextLayout(const TextLayout&) = default;
    TextLayout& operator=(const TextLayout&) = default;
    // MSVC's map move can allocate a sentinel.
    TextLayout(TextLayout&&) noexcept(std::is_nothrow_move_constructible_v<decltype(carets)>) = default;
    TextLayout& operator=(TextLayout&&) = default;

    float at(unsigned offset) const;
    unsigned hit(float x) const;
};
class Canvas {
public:
    int width, height;
    std::vector<unsigned char> pixels;
    Rect clip;
    bool countInk = false;
    std::uint64_t ink = 0; // nontransparent samples accepted by the current clip
    Canvas(int width,int height,Color background);
    void fill(Rect rect,Color color,unsigned alpha=255);
    void rounded(Rect rect,int radius,Color color,unsigned alpha=255);
    void blend(int x,int y,Color color,unsigned alpha);
};
class Text {
public:
    Text();
    Text(std::function<FontFile(std::u16string_view)> lookup,
         std::function<void(std::string_view)> diagnostic);
    Text(std::function<FontFile(std::u16string_view)> lookup,
         std::function<void(const RenderDiagnostic&)> diagnostic);
    ~Text();
    Text(const Text&)=delete;
    Text& operator=(const Text&)=delete;
    void clearAtlas();
    void configureAtlas(int pageSize, int maxPages);
    unsigned atlasClears() const;
    unsigned atlasBatches() const;
    unsigned atlasPeakPages() const;
    unsigned rasterizations() const;
    bool hasFont();
    std::vector<const AtlasPage*> atlasPages() const;
    TextLayout shape(std::u16string_view text,int pixels);
    // Bold and/or italic text: the family's real Bold / Italic file when it has one, else the regular face with the
    // look synthesized (heavier outlines, sheared outlines). Advances are those of the face actually used.
    TextLayout shape(std::u16string_view text,int pixels,FontStyle style);
    // The same with optional ligatures (liga, clig) switched off, for letters that are drawn apart (per-character justification).
    TextLayout shapeApart(std::u16string_view text,int pixels,FontStyle style);
    // The files that are looked up for bold / italic faces; without one every bold or italic look is synthesized.
    void setStyledLookup(std::function<FontFile(std::u16string_view,bool bold,bool italic)> lookup);
    void draw(Canvas& canvas,const TextLayout& layout,int x,int baseline,Color color,unsigned char opacity=255);
    void draw(RecordingCanvas& canvas,const TextLayout& layout,int x,int baseline,Color color,unsigned char opacity=255);
    // One piece of vertical text in its cell (see VerticalForm): the glyphs are positioned in canvas coordinates,
    // rotated, squeezed or centered as the form asks. Both draw targets produce the same pixels.
    TextLayout shapeVertical(std::u16string_view value,VerticalForm form,int pixels,Rect cell);
    void drawVertical(Canvas& canvas,std::u16string_view value,VerticalForm form,int pixels,Rect cell,Color color);
    void drawVertical(RecordingCanvas& canvas,std::u16string_view value,VerticalForm form,int pixels,Rect cell,Color color);
    void label(Canvas& canvas,std::u16string_view value,Rect rect,int size,Color color);
    void testBitmapMode(int mode); // -1 uses the rasterizer's pixel mode
    void setPrimaryFamily(std::u16string family, bool newGeneration = false);
    void setFontResolution(const FontResolution&, std::u16string_view emojiFamily);
    std::optional<float> testAxisCoordinate(unsigned font, std::uint32_t dwriteTag);
private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};
// Layout measurement from the same HarfBuzz shaping that draws, so caret stops, wrapping and
// painted glyphs agree. Fonts: Segoe UI with Microsoft JhengHei fallback (see Text).
class ShapedMeasure final : public TextMeasure {
public:
    explicit ShapedMeasure(Text& text) : TextMeasure(true), text_(text) {}
    TextRun measureText(std::u16string_view text, int pixels) override;
    TextRun measureStyledText(std::u16string_view text, int pixels, FontStyle style) override;
    TextRun measureTextApart(std::u16string_view text, int pixels, FontStyle style) override;
    int measureLineHeight(int pixels) override { return (pixels * 3 + 1) / 2; }
    static int baseline(int pixels) { return pixels * 23 / 20; }  // from the top of a line box
private:
    Text& text_;
};
}
