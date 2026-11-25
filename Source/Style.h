#pragma once

#include <juce_gui_basics/juce_gui_basics.h>

// Estilo común de Nazari Software (misma paleta que GainDuck)
namespace pfui
{
namespace colours
{
    const juce::Colour background  { 0xff12141b };
    const juce::Colour panel       { 0xff1a1d27 };
    const juce::Colour panelLight  { 0xff242836 };
    const juce::Colour outline     { 0xff2e3344 };
    const juce::Colour teal        { 0xff2fa39a };
    const juce::Colour blue        { 0xff3d4f9e };
    const juce::Colour purple      { 0xff8b5cb4 };
    const juce::Colour text        { 0xffe8eaf2 };
    const juce::Colour textDim     { 0xff8a90a6 };
    const juce::Colour record      { 0xffe0505a };
}

inline juce::Font makeFont (float size, bool bold = false)
{
   #if JUCE_MAJOR_VERSION >= 8
    return juce::Font (juce::FontOptions (size, bold ? juce::Font::bold : juce::Font::plain));
   #else
    return juce::Font (size, bold ? juce::Font::bold : juce::Font::plain);
   #endif
}

inline juce::ColourGradient brandGradient (juce::Rectangle<float> r, float alpha = 1.0f)
{
    juce::ColourGradient g (colours::teal.withAlpha (alpha), r.getX(), r.getY(),
                            colours::purple.withAlpha (alpha), r.getRight(), r.getBottom(), false);
    g.addColour (0.5, colours::blue.withAlpha (alpha));
    return g;
}
} // namespace pfui
