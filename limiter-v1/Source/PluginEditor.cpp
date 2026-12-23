/*
    PluginEditor.cpp
*/

#include "PluginEditor.h"

LimiterAudioProcessorEditor::LimiterAudioProcessorEditor (LimiterAudioProcessor& p)
    : AudioProcessorEditor (&p), processor (p)
{
    setupSlider (inputGainSlider, inputGainLabel, "Input Gain");
    setupSlider (ceilingSlider,   ceilingLabel,   "Ceiling (dBTP)");
    setupSlider (releaseSlider,   releaseLabel,   "Release");

    auto& state = processor.apvts;

    inputGainAttachment = std::make_unique<SliderAttachment> (state, "inputGain", inputGainSlider);
    ceilingAttachment   = std::make_unique<SliderAttachment> (state, "ceiling",   ceilingSlider);
    releaseAttachment   = std::make_unique<SliderAttachment> (state, "release",   releaseSlider);

    addAndMakeVisible (truePeakButton);
    truePeakAttachment = std::make_unique<ButtonAttachment> (state, "truePeak", truePeakButton);

    addAndMakeVisible (lufsAutoResetButton);
    lufsAutoResetAttachment = std::make_unique<ButtonAttachment> (state, "lufsAutoReset", lufsAutoResetButton);

    addAndMakeVisible (resetLufsButton);
    resetLufsButton.onClick = [this] { processor.resetIntegratedLoudness(); };

    setSize (680, 280);
    startTimerHz (30);
}

LimiterAudioProcessorEditor::~LimiterAudioProcessorEditor()
{
    stopTimer();
}

void LimiterAudioProcessorEditor::setupSlider (juce::Slider& slider, juce::Label& label,
                                                const juce::String& name)
{
    slider.setSliderStyle (juce::Slider::RotaryHorizontalVerticalDrag);
    slider.setTextBoxStyle (juce::Slider::TextBoxBelow, false, 70, 18);
    addAndMakeVisible (slider);

    label.setText (name, juce::dontSendNotification);
    label.setJustificationType (juce::Justification::centred);
    addAndMakeVisible (label);
}

//==============================================================================
// Meter layout (shared by paint() and mouseDown())
//==============================================================================
juce::Rectangle<int> LimiterAudioProcessorEditor::getMeterColumnBounds() const
{
    auto area = getLocalBounds().reduced (10);
    area.removeFromTop (28); // title
    area.removeFromRight (lufsPanelWidth + 10); // LUFS panel + gap
    return area.removeFromRight (100);
}

juce::Rectangle<int> LimiterAudioProcessorEditor::getGrMeterBounds() const
{
    auto column = getMeterColumnBounds();
    column.removeFromTop (18);   // caption
    column.removeFromBottom (22); // numeric readout space (kept equal for both meters)
    return column.removeFromLeft (36);
}

juce::Rectangle<int> LimiterAudioProcessorEditor::getTruePeakMeterBounds() const
{
    auto column = getMeterColumnBounds();
    column.removeFromTop (18);
    column.removeFromBottom (22);
    return column.removeFromRight (36);
}

// LUFS panel = far right. Layout (top to bottom): caption | bars | value | Reset button
juce::Rectangle<int> LimiterAudioProcessorEditor::getLufsPanelBounds() const
{
    auto area = getLocalBounds().reduced (10);
    area.removeFromTop (28); // title
    return area.removeFromRight (lufsPanelWidth);
}

juce::Rectangle<int> LimiterAudioProcessorEditor::getLufsBarsBounds() const
{
    auto panel = getLufsPanelBounds();
    panel.removeFromTop (18);      // caption row
    panel.removeFromBottom (44);   // value row (18) + gap (4) + Reset button (22)
    return panel;
}

//==============================================================================
void LimiterAudioProcessorEditor::timerCallback()
{
    // The ceiling is a true-peak ceiling (dBTP) only while true-peak limiting is ON.
    const bool truePeakOn = processor.apvts.getRawParameterValue ("truePeak")->load() > 0.5f;
    ceilingLabel.setText (truePeakOn ? "Ceiling (dBTP)" : "Ceiling (dBFS)", juce::dontSendNotification);

    // Gain reduction: display-only smoothing so the bar is readable.
    const float grDb = processor.getCurrentGainReductionDb();
    displayedGrDb += 0.3f * (grDb - displayedGrDb);

    // True peak: the processor returns the MAXIMUM since our previous call, so
    // no peak that happened between two timer ticks is lost.
    const float peakLinear = processor.consumeOutputTruePeak();
    const float peakDb = juce::Decibels::gainToDecibels (peakLinear, -100.0f);

    // Instant rise, fixed fall rate of 20 dB per second (30 Hz timer).
    truePeakBarDb = juce::jmax (peakDb, truePeakBarDb - 20.0f / 30.0f);
    truePeakHoldDb = juce::jmax (truePeakHoldDb, peakDb);

    // LUFS
    integratedLufs = processor.getIntegratedLufs();
    shortTermLufs  = processor.getShortTermLufs();
    momentaryLufs  = processor.getMomentaryLufs();

    repaint();
}

void LimiterAudioProcessorEditor::mouseDown (const juce::MouseEvent& e)
{
    if (getTruePeakMeterBounds().expanded (6).contains (e.getPosition()))
    {
        truePeakHoldDb = -100.0f;
        truePeakBarDb = -100.0f;
        repaint();
    }
}

void LimiterAudioProcessorEditor::paint (juce::Graphics& g)
{
    g.fillAll (getLookAndFeel().findColour (juce::ResizableWindow::backgroundColourId));

    g.setColour (juce::Colours::white);
    g.setFont (18.0f);
    g.drawFittedText ("True Peak Limiter", getLocalBounds().removeFromTop (28),
                       juce::Justification::centred, 1);

    auto column = getMeterColumnBounds();
    g.setFont (12.0f);

    //--------------------------------------------------------------------------
    // Gain reduction meter: empty = 0 dB, full = 18 dB or more (fills downward)
    //--------------------------------------------------------------------------
    auto grArea = getGrMeterBounds();
    g.setColour (juce::Colours::white);
    g.drawFittedText ("GR", grArea.withY (column.getY()).withHeight (18),
                       juce::Justification::centred, 1);

    g.setColour (juce::Colours::black);
    g.fillRect (grArea);

    const float maxGrDb = 18.0f;
    const float grFraction = juce::jlimit (0.0f, 1.0f, -displayedGrDb / maxGrDb);
    auto grFilled = grArea.removeFromTop (juce::roundToInt (grArea.getHeight() * grFraction));
    g.setColour (juce::Colours::orange);
    g.fillRect (grFilled);

    g.setColour (juce::Colours::white);
    g.drawFittedText (juce::String (displayedGrDb, 1),
                       getGrMeterBounds().withY (getGrMeterBounds().getBottom() + 2).withHeight (18),
                       juce::Justification::centred, 1);

    //--------------------------------------------------------------------------
    // True peak meter (dBTP): -30 .. +3 dBTP, fills upward
    //--------------------------------------------------------------------------
    auto tpArea = getTruePeakMeterBounds();
    g.setColour (juce::Colours::white);
    g.drawFittedText ("dBTP", tpArea.withY (column.getY()).withHeight (18).expanded (8, 0),
                       juce::Justification::centred, 1);

    g.setColour (juce::Colours::black);
    g.fillRect (tpArea);

    auto dbToY = [&] (float db)
    {
        const float f = juce::jlimit (0.0f, 1.0f, (db - tpMeterMinDb) / (tpMeterMaxDb - tpMeterMinDb));
        return tpArea.getBottom() - juce::roundToInt (f * (float) tpArea.getHeight());
    };

    const float ceilingDb = processor.apvts.getRawParameterValue ("ceiling")->load();
    const bool overCeiling = truePeakBarDb > ceilingDb + 0.1f;

    // Bar
    g.setColour (overCeiling ? juce::Colours::red : juce::Colours::limegreen);
    g.fillRect (tpArea.getX(), dbToY (truePeakBarDb), tpArea.getWidth(),
                tpArea.getBottom() - dbToY (truePeakBarDb));

    // Ceiling marker (yellow) and hold marker (white)
    g.setColour (juce::Colours::yellow);
    g.drawHorizontalLine (dbToY (ceilingDb), (float) tpArea.getX() - 3.0f, (float) tpArea.getRight() + 3.0f);

    if (truePeakHoldDb > tpMeterMinDb)
    {
        g.setColour (juce::Colours::white);
        g.drawHorizontalLine (dbToY (truePeakHoldDb), (float) tpArea.getX(), (float) tpArea.getRight());
    }

    // Numeric hold readout; red when the hold value exceeds the ceiling.
    const bool holdOver = truePeakHoldDb > ceilingDb + 0.1f;
    g.setColour (holdOver ? juce::Colours::red : juce::Colours::white);
    const juce::String holdText = (truePeakHoldDb <= -99.0f) ? juce::String ("-inf")
                                                              : juce::String (truePeakHoldDb, 1);
    g.drawFittedText (holdText,
                       tpArea.withY (tpArea.getBottom() + 2).withHeight (18).expanded (8, 0),
                       juce::Justification::centred, 1);

    //--------------------------------------------------------------------------
    // LUFS panel: Integrated | Short-term | Momentary, -50 .. 0 LUFS, fills upward
    //--------------------------------------------------------------------------
    {
        const auto panel = getLufsPanelBounds();
        const auto bars = getLufsBarsBounds();
        const char* captions[3] = { "Int", "Short", "Mom" };
        const float values[3] = { integratedLufs, shortTermLufs, momentaryLufs };
        constexpr int barWidth = 36;
        constexpr int barGap = 6;

        for (int i = 0; i < 3; ++i)
        {
            auto bar = juce::Rectangle<int> (panel.getX() + i * (barWidth + barGap), bars.getY(), barWidth, bars.getHeight());

            g.setColour (juce::Colours::white);
            g.drawFittedText (captions[i], bar.withY (panel.getY()).withHeight (18), juce::Justification::centred, 1);

            g.setColour (juce::Colours::black);
            g.fillRect (bar);

            const bool hasSignal = values[i] > LoudnessMeter::silenceLufs + 0.5f;
            const float fraction = juce::jlimit (0.0f, 1.0f, (values[i] - lufsMeterMin) / (lufsMeterMax - lufsMeterMin));
            const int fillHeight = hasSignal ? juce::roundToInt (fraction * (float) bar.getHeight()) : 0;
            g.setColour (juce::Colours::deepskyblue);
            g.fillRect (bar.getX(), bar.getBottom() - fillHeight, bar.getWidth(), fillHeight);

            // faint scale line every 10 LU
            g.setColour (juce::Colours::grey.withAlpha (0.6f));
            for (float tick = lufsMeterMin + 10.0f; tick < lufsMeterMax; tick += 10.0f)
            {
                const float f = (tick - lufsMeterMin) / (lufsMeterMax - lufsMeterMin);
                g.drawHorizontalLine (bar.getBottom() - juce::roundToInt (f * (float) bar.getHeight()),
                                       (float) bar.getX(), (float) bar.getRight());
            }

            g.setColour (juce::Colours::white);
            g.drawFittedText (hasSignal ? juce::String (values[i], 1) : juce::String ("-inf"),
                               bar.withY (bar.getBottom() + 2).withHeight (18).expanded (3, 0),
                               juce::Justification::centred, 1);
        }
    }
}

void LimiterAudioProcessorEditor::resized()
{
    auto area = getLocalBounds().reduced (10);
    area.removeFromTop (28);    // title
    area.removeFromRight (110 + lufsPanelWidth + 10); // meter column + LUFS panel + gaps

    resetLufsButton.setBounds (getLufsPanelBounds().removeFromBottom (22));

    auto bottomRow = area.removeFromBottom (24);
    truePeakButton.setBounds (bottomRow.removeFromLeft (170));
    lufsAutoResetButton.setBounds (bottomRow.removeFromLeft (200));

    const int knobWidth = area.getWidth() / 3;

    auto layoutKnob = [&] (juce::Slider& s, juce::Label& l)
    {
        auto column = area.removeFromLeft (knobWidth);
        l.setBounds (column.removeFromTop (18));
        s.setBounds (column);
    };

    layoutKnob (inputGainSlider, inputGainLabel);
    layoutKnob (ceilingSlider,   ceilingLabel);
    layoutKnob (releaseSlider,   releaseLabel);
}
