#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

namespace theme
{
    inline const juce::Colour bg         { 0xFF121418 };
    inline const juce::Colour bgDeep     { 0xFF0E1013 };
    inline const juce::Colour panel      { 0xFF1A1D22 };
    inline const juce::Colour panelHi    { 0xFF22262D };
    inline const juce::Colour stroke     { 0xFF2E343D };
    inline const juce::Colour strokeSoft { 0xFF242931 };
    inline const juce::Colour text       { 0xFFE8EAED };
    inline const juce::Colour textDim    { 0xFF8D95A1 };
    inline const juce::Colour textFaint  { 0xFF5C6470 };
    inline const juce::Colour accent     { 0xFFFF9F43 };
    inline const juce::Colour accentDark { 0xFF1A1308 };
    inline const juce::Colour knobBody   { 0xFF262B32 };
    inline const juce::Colour knobBodyHi { 0xFF3A414B };
    inline const juce::Colour track      { 0xFF2A3038 };
    inline const juce::Colour danger     { 0xFFFF6B6B };

    inline juce::Font font (float size, bool bold = false)
    {
        return juce::Font (juce::FontOptions ("Segoe UI", size, bold ? juce::Font::bold : juce::Font::plain));
    }

    inline juce::Colour fromArgb (uint32_t argb) { return juce::Colour (argb); }

    /** juce::String(const char*) assumes ASCII: wrap UTF-8 literals containing accents with this. */
    inline juce::String u8 (const char* s) { return juce::String::fromUTF8 (s); }

    /** Width helper (used only for a couple of layouts). */
    inline float textWidth (const juce::String& s, float size, bool bold = false)
    {
        return juce::GlyphArrangement::getStringWidth (font (size, bold), s);
    }
}
