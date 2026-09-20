#include "TexFont.h"

#include "../core/Error.h"

#include <imgui.h>
#include <imgui_internal.h>

#include <cmath>
#include <string>

namespace sv {
namespace {

void utf8_append(std::string &s, unsigned cp) {
    s.push_back(char(0xE0 | (cp >> 12)));
    s.push_back(char(0x80 | ((cp >> 6) & 0x3F)));
    s.push_back(char(0x80 | (cp & 0x3F)));
}

// The bitmap cache's key: the pixel size in quarter pixels.
int size_key(float px) { return int(std::lround(px * 4.0f)); }

// The formula's codepoint, registered on first sight. The raster at
// the default size is the parse check — the caller's line is still on
// the stack — and is kept, so the atlas does not make it twice.
bool tex_register(impl::TexTable &t, const std::string &formula, unsigned *cp) {
    if (auto it = t.known.find(formula); it != t.known.end())
        return *cp = it->second, true;
    if (!t.acquired) {
        if (!impl::tex_acquire())
            return false;
        t.acquired = true;
    }
    constexpr float probe_px = 16.0f;
    impl::TexBitmap probe;
    if (!impl::tex_raster(formula, probe_px, probe))
        return false;
    const unsigned next =
        impl::kTexFirstCodepoint + unsigned(t.formulas.size());
    if (next > impl::kTexLastCodepoint)
        return set_error("no room for another formula: the private-use "
                         "block holds " +
                         std::to_string(impl::kTexLastCodepoint -
                                        impl::kTexFirstCodepoint + 1)),
               false;
    const unsigned idx = unsigned(t.formulas.size());
    t.formulas.push_back(formula);
    t.known.emplace(formula, next);
    t.baked.emplace(std::make_pair(idx, size_key(probe_px)), std::move(probe));
    *cp = next;
    return true;
}

impl::TexTable *table_of(ImFontConfig *src) {
    return static_cast<impl::TexTable *>(src->FontLoaderData);
}

bool contains(ImFontAtlas *, ImFontConfig *src, ImWchar cp) {
    const impl::TexTable *t = table_of(src);
    return t && cp >= impl::kTexFirstCodepoint &&
           cp < impl::kTexFirstCodepoint + t->formulas.size();
}

bool load_glyph(ImFontAtlas *atlas, ImFontConfig *src, ImFontBaked *baked,
                void *, ImWchar cp, ImFontGlyph *out, float *out_advance) {
    impl::TexTable *t = table_of(src);
    if (!contains(atlas, src, cp))
        return false;
    const unsigned idx = cp - impl::kTexFirstCodepoint;
    const float density = src->RasterizerDensity * baked->RasterizerDensity;
    const float px = baked->Size * density;
    const int key = size_key(px);

    auto it = t->baked.find({idx, key});
    if (it == t->baked.end()) {
        impl::TexBitmap bmp;
        if (!impl::tex_raster(t->formulas[idx], px, bmp))
            return false;
        it = t->baked.emplace(std::make_pair(idx, key), std::move(bmp)).first;
    }
    const impl::TexBitmap &bmp = it->second;
    const float advance = bmp.advance / density;
    if (out_advance) {
        *out_advance = advance;
        return true;
    }

    out->Codepoint = cp;
    out->AdvanceX = advance;
    const ImFontAtlasRectId id = ImFontAtlasPackAddRect(atlas, bmp.w, bmp.h);
    if (id == ImFontAtlasRectId_Invalid)
        return set_error("the font atlas has no room for the formula \"" +
                         t->formulas[idx] + "\""),
               false;
    ImTextureRect *r = ImFontAtlasPackGetRect(atlas, id);
    // The bitmap is padded, so its left edge sits before the pen; the
    // baseline is the font's ascent down from the line's top.
    constexpr float pad = 3.0f;
    const float x0 = -pad / density;
    const float y0 = baked->Ascent - bmp.ascent / density;
    out->X0 = x0;
    out->Y0 = y0;
    out->X1 = x0 + float(bmp.w) / density;
    out->Y1 = y0 + float(bmp.h) / density;
    out->Visible = true;
    out->Colored = false;
    out->PackId = id;
    ImFontAtlasBakedSetFontGlyphBitmap(atlas, baked, src, out, r, bmp.a.data(),
                                       ImTextureFormat_Alpha8, bmp.w);
    return true;
}

} // namespace

namespace impl {

std::string text_intern(TexTable &t, const char *s) {
    std::string out;
    if (!s)
        return out;
    const std::string in(s);
    std::size_t i = 0;
    while (i < in.size()) {
        if (in[i] != '$') {
            out.push_back(in[i++]);
            continue;
        }
        const std::size_t close = in.find('$', i + 1);
        if (close == std::string::npos || close == i + 1) {
            out.push_back(in[i++]);
            continue;
        }
        const std::string formula = in.substr(i, close - i + 1);
        unsigned cp = 0;
        if (tex_register(t, formula, &cp))
            utf8_append(out, cp);
        else
            out += formula;
        i = close + 1;
    }
    return out;
}

void tex_table_release(TexTable &t) {
    t.formulas.clear();
    t.known.clear();
    t.baked.clear();
    if (t.acquired)
        tex_release();
    t.acquired = false;
}

const ImFontLoader *tex_font_loader() {
    static ImFontLoader loader = [] {
        ImFontLoader l;
        l.Name = "simview-tex";
        l.FontSrcContainsGlyph = contains;
        l.FontBakedLoadGlyph = load_glyph;
        return l;
    }();
    return &loader;
}

} // namespace impl
} // namespace sv
