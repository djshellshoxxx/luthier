// Luthier™
// Copyright © 2026 Sheldon Davidson. All rights reserved.
// Proprietary source code. See LICENSE and COPYRIGHT-TRADEMARK.md.
// SPDX-License-Identifier: LicenseRef-Proprietary

#include "PluginEditor.h"
#include "UI/ReferencePedals/BoardLayout.h"
#include "UI/NewFeatureDots.h"
#include "UI/FirstRun.h"
#include "UI/RangesUi.h"
#include "UI/UiPreferences.h"
#include "UI/JamWidgets.h"   // FEAT-JAM
#include "Accessibility/Accessibility.h"
#include "UI/Guitar/StringAnimator.h"   // animated-strings.md 8
#include "UI/NormalizationOptions.h"   // output-normalization.md 5
#include "Support/ConfigRecovery.h"
#include "UI/Search/SearchNavigator.h"   // global-search.md (FEAT-SEARCH)
#include "UI/Search/CommandPalette.h"
#include "UI/Search/RiffSearchProvider.h"   // INTEGRATE-2
#include "UI/ValidatorNotices.h"

namespace luthier
{

LuthierAudioProcessorEditor::LuthierAudioProcessorEditor (LuthierAudioProcessor& p)
    : AudioProcessorEditor (&p),
      processor (p),
      header (p),
      liveStrip (p),
      practicePanel (p),
      referencePedalDrawer (p),
      easyPanel (p),
      advancedPanel (p),
      helpPanel (p),
      debugPanel (p),
      optionsPanel (p),
      exportPanel (p),
      presetBrowser (p),
      saveAsPanel (p),
      chordPanel (p),
      workshopOverlay (p),
      micPlacementOverlay (p),
      secretPanel (p)
{
    setLookAndFeel (&lookAndFeel);

    // onboarding.md 5 (TUNE-HELP-ONBOARDING): the OS-following defaults, once per
    // install, before anything reads the palette.
    if (FirstRun::applyIfFirstRun())
        applyFirstRunPreset();

    shownPalette = Palette::current();
    AccessibilitySettings::get().addChangeListener (this);

    // accessibility.md 4: the UI scale (75-200 %) was stored and offered but
    // never applied; the host is told through the editor's scale factor.
    const auto scaleNotice = applyUiScale();   // shown once the window is built, below

    // gui-integration 20's NEW dots: the first launch of this version starts the week.
    NewFeatureDots::noteLaunch (JucePlugin_VersionString, juce::Time::getCurrentTime());

    addAndMakeVisible (header);
    addChildComponent (liveStrip);
    addAndMakeVisible (practicePanel);

    // practice-tools 9: the drawer changes the space the panels have, so the
    // window relays out when it opens or is dragged taller.
    practicePanel.onHeightChanged = [this] { resized(); };

    // onboarding.md 11: the drawer reopens as it was left.
    practicePanel.setOpen (processor.getUiState().practiceDrawerOpen);
    addChildComponent (easyPanel);
    addChildComponent (advancedPanel);

    // Independent experimental reference pedalboard; legacy racks are untouched.
    addChildComponent (referencePedalDrawer);
    addAndMakeVisible (referencePedalsButton);
    referencePedalsButton.setComponentID ("ref_board_toggle");
    referencePedalsButton.setTooltip ("Show/hide pedalboard (Ctrl+Shift+B)");
    referencePedalsButton.setClickingTogglesState (true);
    referencePedalsButton.onClick = [this] { toggleReferenceBoard(); };
    referencePedalDrawer.onHeightChanged = [this] { referencePedalsButton.setToggleState(referencePedalDrawer.isOpen() || (boardWindow && boardWindow->isShowing()),juce::dontSendNotification); resized(); };
    auto& boardRoot = referencePedalDrawer.boardRoot();
    boardRoot.onDock = [this] { dockReferenceBoard(); };
    boardRoot.onPopout = [this] { popoutReferenceBoard(); };
    boardRoot.onToggle = [this] { toggleReferenceBoard(); };
    boardRoot.onReturnFocus = [this] { grabKeyboardFocus(); };

    addAndMakeVisible (chordButton);

    // gui-integration 12: the footer's data stream, one line of the internals.
    addChildComponent (dataStream);
    dataStream.setNumLines (1);
    dataStream.setSource (&processor);
    dataStream.setVisible (DataStreamDisplay::isEnabledByUser());
    chordButton.setTooltip ("Chord library and the live tab display");
    chordButton.onClick = [this] { showOverlay (&chordPanel); };

    // cpu-quality-modes 5: the footer badge, last in the footer's tab order.
    addAndMakeVisible (qualityBadge);
    qualityBadge.setExplicitFocusOrder (100000);
    qualityBadge.onOpen = [this] { openQualityOptions(); };
    qualityLink.onOversamplingNote = [this] (const juce::String& note) { advancedPanel.setOversamplingNote (note); };   // cpu-quality-modes 5

    /*  The notice is in the layout rather than over it, so when it takes itself
        away the window has to give the space back. It goes in before the overlay
        host deliberately: an overlay is the thing in front, and a status strip
        that painted over an open dialog would be a worse bug than the silent
        mode switch it exists to explain. */
    addChildComponent (inlineNotice);
    inlineNotice.onVisibilityChanged = [this] { resized(); };

    // gui-integration 15: same arrangement, at the top of the window instead of
    // the bottom. It reclaims its 32 px the moment the queue empties.
    addChildComponent (notifications);
    notifications.onVisibilityChanged = [this] { resized(); };

    // The overlay host sits on top of everything and is invisible until used.
    addChildComponent (overlayHost);

    // easter-egg: the banjo reveal badge floats above the panels, shown only
    // while the Dueling Banjos voice is active. Clicking it reverts the voice.
    addChildComponent (banjoReveal);
    banjoReveal.onDismiss = [this] { processor.getEngine().setBanjoEgg (false); };

    // global-search.md 6.2 (FEAT-SEARCH): the palette sits above the overlay
    // host and below the MIDI-learn arm layer; the highlight ring above all.
    searchNav = std::make_unique<search::SearchNavigator> (*this, p);
    addChildComponent (searchNav->getPalette());

    addChildComponent (midiLearnArmLayer);
    addChildComponent (searchNav->getHighlighter());

    header.onMidiLearnArmChanged = [this] (bool armed) { setMidiLearnArmed (armed); };
    header.onImportMidi = [this] (const juce::File& file) { importMidiFile (file); };   // midi-export 5 (MODEL-GAPS)

    midiLearnArmLayer.onTargetPicked = [this] (juce::String parameterId)
    {
        const bool claimed = parameterId.isNotEmpty()
                               && processor.getMidiLearn().claimArmedLearn (parameterId);

        /*  A successful claim has already spent the arm and started the learn, so
            the overlay comes down directly. Going through setMidiLearnArmed(false)
            here would cancel the learn that was just started, because disarming
            cancels a learn in flight - which is right for Escape and wrong here.

            Clicking somewhere that is not a control disarms properly instead, so
            the mode can always be left with a click. */
        if (! claimed)
            processor.getMidiLearn().setArmed (false);

        midiLearnArmLayer.setVisible (false);
        header.setMidiLearnArmed (false);
    };

    // ---- header wiring -----------------------------------------------------------
    header.onModeChanged = [this] (bool advanced) { setAdvancedMode (advanced); };
    // global-search.md 4.3 (FEAT-SEARCH): the header's buttons run the same
    // commands as their shortcuts, through performAction.
    header.onOpenHelp = [this] { performAction ("help"); };
    header.onOpenSearch = [this] { performAction ("search"); };

    // gui-integration.md 6: the wrench opens the WORKSHOP tab in Advanced mode
    // and the same bench as an overlay in Easy mode.
    header.onOpenWorkshop = [this] { performAction ("openWorkshop"); };   // FEAT-SEARCH

    workshopOverlay.getPanel().onSaveAsGuitar = [this] { showSaveGuitarDialog(); };

    // gui-techniques-updates.md 2 (TECHNIQUES): a pill's right-click opens its sub-tab in Advanced mode.
    easyPanel.onOpenTechniqueSubTab = [this] (int subTab)
    {
        setAdvancedMode (true);
        header.setAdvancedMode (advancedMode);

        if (advancedMode && advancedPanel.setWorkspaceTabNamed ("TECHNIQUES"))
            if (auto* techniques = advancedPanel.getTechniquesPanel())
                techniques->showSubTab (subTab);
    };

    if (auto* bench = advancedPanel.getWorkshopPanel())
        bench->onSaveAsGuitar = [this] { showSaveGuitarDialog(); };
    header.onOpenOptions = [this] { performAction ("options"); };

    // output-normalization.md 5.1 and 5.3: the badges and the "turned on" banner.
    header.getNormalizationBadge().onOpenOptions = [this] { openNormalizationOptions(); };
    easyPanel.getNormalizationBadge().onOpenOptions = [this] { openNormalizationOptions(); };
    processor.getOutputNormalization().onEnabledByUser = [safeThis = juce::Component::SafePointer<LuthierAudioProcessorEditor> (this)]
    {
        if (auto* editor = safeThis.getComponent())
            NormalizationUi::postEnabledBanner (editor->notifications, [safeThis] { if (auto* e = safeThis.getComponent()) e->openNormalizationOptions(); });
    };

    // gui-integration 16 item 13: a control's "Show in Options -> Shortcuts".
    showShortcutInOptions = [safe = juce::Component::SafePointer<LuthierAudioProcessorEditor> (this)] (const juce::String& action)
    {
        if (safe == nullptr)
            return;

        juce::String description;
        if (const auto* binding = AccessibilitySettings::get().findShortcut (action))
            description = tr (binding->descriptionKey);

        safe->optionsPanel.showShortcutTable (description);
        safe->showOverlay (&safe->optionsPanel);
    };
    header.onOpenRanges = [this] { showOptionsPage ("RANGES"); };
    header.onOpenExport = [this] { performAction ("export"); };
    header.onOpenPresetBrowser = [this] { performAction ("presetBrowser"); };
    header.onSaveAs = [this] { showOverlay (&saveAsPanel); };

    // The overlay and the HELP tab are one HelpTab in two places; both reach
    // the debug tools and the shortcut table the same way.
    auto wireHelp = [this] (HelpTab& help)
    {
        help.onOpenDebug = [this] { showOverlay (&debugPanel); };
        help.onOpenShortcutTable = [this]
        {
            showOverlay (&optionsPanel);
            optionsPanel.showShortcutTable();
        };

        // global-search.md 6.1 (FEAT-SEARCH): the HELP tab's Search field opens
        // the palette on the ? scope.
        help.onOpenSearch = [this] (const juce::String& text) { searchNav->openPalette ("? " + text); };
    };

    wireHelp (helpPanel.getView());

    if (auto* helpTab = advancedPanel.getHelpTab())
        wireHelp (*helpTab);

    // Options -> Diagnostics offers the same window. An overlay cannot show
    // another overlay, so the request comes out to here.
    optionsPanel.onShowDebugWindow = [this] { showOverlay (&debugPanel); };
    presetBrowser.saveAsPanelRequested = [this] { showOverlay (&saveAsPanel); };

    easyPanel.onOpenExport = [this] { showOverlay (&exportPanel); };
    easyPanel.onOpenAssistRhythmTab = [this] { openAssistInRhythmTab(); };   // FEAT-ASSIST

    // mic-placement.md 6.3 (FEAT-MIC): Easy's pad opens the editor as an overlay.
    easyPanel.onOpenMicEditor = [this] { showOverlay (&micPlacementOverlay); };
    micPlacementOverlay.getEditor().onClose = [this] { overlayHost.dismiss(); };

    // ---- window --------------------------------------------------------------------
    auto& ui = processor.getUiState();

    setResizable (true, true);

    // Aspect ratio is preserved, as the brief asks, with sane bounds either side.
    if (auto* constrainer = getConstrainer())
    {
        constrainer->setSizeLimits (minimumWidth, minimumHeight, EditorSize::maximumWidth, EditorSize::maximumHeight);
        constrainer->setFixedAspectRatio ((double) defaultWidth / (double) defaultHeight);
    }

    initialDisplayArea = editorDisplayArea();
    // AudioProcessorEditor::setScaleFactor installs a uniform scale transform.
    initialEditorScale = getTransform().mat00;
    restoreEditorSize (initialDisplayArea);
    restoreAdvancedOnLargerDisplay = ui.advancedMode && ! isAdvancedModeAvailable()
                                      && ui.editorWidth >= AdvancedPanel::minimumUsableWidth;

    /*  setAdvancedMode refuses if the restored size is too narrow for it, and
        header.setAdvancedMode is given what it actually decided rather than what
        was asked for - otherwise the switch reads "Advanced" over an Easy panel. */
    setAdvancedMode (ui.advancedMode);
    header.setAdvancedMode (advancedMode);

    /*  On the way in, the refusal is silent. A window restored below 1000 points
        is a window that was already this size last session, and a notice about a
        mode the user has not touched yet is noise; the disabled toggle in the
        header carries it instead. */
    inlineNotice.dismiss();

    if (scaleNotice.isNotEmpty())   // accessibility.md 4 (A11Y-29): a screen too small for the scale
        inlineNotice.show (scaleNotice, InlineNotice::Level::warning);

    tooltips.setLookAndFeel (&lookAndFeel);

    setWantsKeyboardFocus (true);

    // The processor cannot read UiPreferences, so it is told (advanced-ranges.md 5).
    processor.setRandomiseRespectsStock (RangesUi::randomiseRespectsStock());

    // Controls attached during construction already see the live ranges.
    seenRangeGeneration = RangeState::getGeneration();
    startTimerHz (4);

    buildSearchProviders();   // global-search.md 8 (FEAT-SEARCH)
    // onboarding.md 2-4 (TUNE-HELP-ONBOARDING): banner, tour, first-week hints.
    setupOnboarding();

    /*  gui-integration 15. Last in the constructor, because a banner posting
        itself makes the strip visible and calls resized(), and everything it
        lays out has to exist by then. */
    postStartupNotifications();
    const auto boardUi = reference::BoardUiState::read(processor.getEngine().getReferencePedals().model().getBoardSettings().ui);
    juce::Component::SafePointer<LuthierAudioProcessorEditor> safeEditor(this);
    juce::MessageManager::callAsync([safeEditor,boardUi]
    {
        if (!safeEditor) return;
        if (boardUi.popoutOpen) safeEditor->popoutReferenceBoard();
        else if (boardUi.dockOpen) safeEditor->dockReferenceBoard();
    });
}

LuthierAudioProcessorEditor::~LuthierAudioProcessorEditor()
{
    stopTimer();
    if (boardWindow) { boardWindow->onVisibilityChanged = nullptr; boardWindow.reset(); }
    AccessibilitySettings::get().removeChangeListener (this);
    processor.getOutputNormalization().onEnabledByUser = nullptr;   // output-normalization.md 5.3

    auto& ui = processor.getUiState();
    if (restoredEditorSize != juce::Point<int> (getWidth(), getHeight()))
    {
        ui.editorWidth = getWidth();
        ui.editorHeight = getHeight();
    }
    else if (restoreAdvancedOnLargerDisplay)
    {
        ui.advancedMode = true;
    }
    processor.getUiState().practiceDrawerOpen = practicePanel.isOpen();   // onboarding 11

    tooltips.setLookAndFeel (nullptr);
    setLookAndFeel (nullptr);
}

//==============================================================================
bool LuthierAudioProcessorEditor::isAdvancedModeAvailable() const noexcept
{
    return getWidth() >= AdvancedPanel::minimumUsableWidth;
}

juce::String LuthierAudioProcessorEditor::advancedUnavailableMessage()
{
    return "Advanced Mode needs a window at least "
             + juce::String (AdvancedPanel::minimumUsableWidth)
             + " points wide. Widen the window to use it.";
}

void LuthierAudioProcessorEditor::openAssistInRhythmTab()
{
    // FEAT-ASSIST (auto-articulation.md 7.1): the PLAYING group lives in RHYTHM.
    setAdvancedMode (true);
    header.setAdvancedMode (advancedMode);

    if (advancedMode)
        advancedPanel.setWorkspaceTabNamed ("RHYTHM");
}

void LuthierAudioProcessorEditor::setAdvancedMode (bool advanced)
{
    /*  4.5 again: the toggle forces Easy with an inline notice rather than
        switching to a panel whose four columns cannot fit. Saying why matters -
        a toggle that silently does nothing reads as a broken toggle, and ground
        rule 0.2 is that degradation is never silent. */
    if (advanced && ! isAdvancedModeAvailable())
    {
        inlineNotice.show (advancedUnavailableMessage(), InlineNotice::Level::warning);
        advanced = false;
    }

    advancedMode = advanced;
    processor.getUiState().advancedMode = advanced;

    easyPanel.setVisible (! advanced);
    advancedPanel.setVisible (advanced);

    if (advanced)
        advancedPanel.setSelectedString (processor.getUiState().selectedString);

    resized();
}

void LuthierAudioProcessorEditor::showOverlay (OverlayPanel* panel)
{
    overlayHost.show (panel);
}

void LuthierAudioProcessorEditor::toggleWorkshop()
{
    if (advancedMode)
    {
        if (advancedPanel.isWorkshopShowing())
        {
            advancedPanel.setWorkspaceTab (juce::jmax (1, tabBeforeWorkshop));
        }
        else
        {
            tabBeforeWorkshop = advancedPanel.getWorkspaceTab();
            advancedPanel.setWorkspaceTabNamed ("WORKSHOP");
        }
        return;
    }

    if (overlayHost.getCurrentOverlay() == &workshopOverlay)
        overlayHost.dismiss();
    else
        showOverlay (&workshopOverlay);
}

void LuthierAudioProcessorEditor::showSaveGuitarDialog()
{
    auto* dialog = new juce::AlertWindow (tr ("workshop.saveGuitar.title"),
                                          tr ("workshop.saveGuitar.prompt"),
                                          juce::MessageBoxIconType::NoIcon, this);

    const auto& current = processor.getCurrentGuitar();
    dialog->addTextEditor ("name", current.name, tr ("workshop.saveGuitar.name"));

    // 6: "Bundle parts" is the sharing option, so it is a second way to save.
    dialog->addButton (tr ("workshop.saveGuitar.save"), 1, juce::KeyPress (juce::KeyPress::returnKey));
    dialog->addButton (tr ("workshop.saveGuitar.bundle"), 2);
    dialog->addButton (tr ("common.cancel"), 0, juce::KeyPress (juce::KeyPress::escapeKey));

    dialog->enterModalState (true, juce::ModalCallbackFunction::create (
        [safeThis = juce::Component::SafePointer<LuthierAudioProcessorEditor> (this), dialog] (int result)
        {
            const auto name = dialog->getTextEditorContents ("name").trim();
            const bool bundleParts = result == 2;

            if (safeThis == nullptr || result == 0 || name.isEmpty())
                return;

            safeThis->processor.pushUndoState ("Save As Guitar");
            const auto file = safeThis->processor.saveGuitarAs (name, bundleParts);

            if (file.existsAsFile())
                safeThis->notifications.post ({ "save-guitar", tr ("workshop.saveGuitar.saved", { { "name", name } }),
                                                Notification::Level::info });
            else
                safeThis->notifications.post ({ "save-guitar",
                                                // SPEC-SWEEP ER-44: the reason, when there is one.
                                                safeThis->processor.getLastGuitarSaveError().isNotEmpty()
                                                    ? safeThis->processor.getLastGuitarSaveError()
                                                    : tr ("workshop.saveGuitar.failed"),
                                                Notification::Level::error });
        }), true);
}

//==============================================================================
juce::Rectangle<int> LuthierAudioProcessorEditor::getSecretPixelBounds() const
{
    // The signature notch runs from (6, 18) to (18, 6). The target is the single
    // point at its outer tip, with a couple of pixels of slack so it is findable
    // by someone who is looking but invisible to someone who is not.
    return { 16, 4, 4, 4 };
}

void LuthierAudioProcessorEditor::mouseMove (const juce::MouseEvent& e)
{
    const bool over = getSecretPixelBounds().contains (e.getPosition());

    if (over != secretHovered)
    {
        secretHovered = over;
        repaint (getSecretPixelBounds().expanded (6));
    }
}

void LuthierAudioProcessorEditor::mouseDown (const juce::MouseEvent& e)
{
    if (getSecretPixelBounds().contains (e.getPosition()))
    {
        processor.getUiState().easterEggFound = true;
        showOverlay (&secretPanel);
    }
}

//==============================================================================
void LuthierAudioProcessorEditor::paint (juce::Graphics& g)
{
    auto bounds = getLocalBounds();

    // ---- window shape: rounded, with a cutaway on the right ---------------------
    // The brief asks for a guitar-body cutaway in the window's right edge. Plugin
    // windows are rectangular in every host, so the shape is drawn rather than
    // clipped: the background fills the rectangle and the cutaway is carved out of
    // the panel surface, which reads as the intended silhouette without the
    // host-dependent behaviour of an actually non-rectangular window.
    // Everything up to the notch is static: PaintCache keeps it out of the many
    // small repaints while notes play (no child is opaque, so each one used to
    // re-run this path fill and stroke).
    backgroundCache.draw (g, bounds, 0, [&bounds] (juce::Graphics& g)
    {
        g.fillAll (Palette::backgroundDeep);

        juce::Path shape;
        const float corner = Metrics::windowCorner;
        const float w = (float) bounds.getWidth();
        const float h = (float) bounds.getHeight();

        const float cutawayDepth = juce::jmin (w * 0.055f, 64.0f);
        const float cutawayTop = h * 0.44f;
        const float cutawayBottom = h * 0.86f;

        shape.startNewSubPath (corner, 0.0f);
        shape.lineTo (w - corner, 0.0f);
        shape.quadraticTo (w, 0.0f, w, corner);
        shape.lineTo (w, cutawayTop);

        // The cutaway: a smooth scoop, like the horn of a double-cut body.
        shape.cubicTo (w, cutawayTop + h * 0.06f,
                       w - cutawayDepth, cutawayTop + h * 0.10f,
                       w - cutawayDepth, (cutawayTop + cutawayBottom) * 0.5f);
        shape.cubicTo (w - cutawayDepth, cutawayBottom - h * 0.10f,
                       w, cutawayBottom - h * 0.06f,
                       w, cutawayBottom);

        shape.lineTo (w, h - corner);
        shape.quadraticTo (w, h, w - corner, h);
        shape.lineTo (corner, h);
        shape.quadraticTo (0.0f, h, 0.0f, h - corner);
        shape.lineTo (0.0f, corner);
        shape.quadraticTo (0.0f, 0.0f, corner, 0.0f);
        shape.closeSubPath();

        g.setColour (Palette::background);
        g.fillPath (shape);

        g.setColour (Palette::edge);
        g.strokePath (shape, juce::PathStrokeType (1.0f));

        // ---- signature notch, top-left ------------------------------------------------
        LuthierLookAndFeel::drawSignatureNotch (g, bounds);
    }, true);   // fillAll first: every pixel is covered

    // The hidden target lives at the tip of the notch. Once found it stays faintly
    // marked, so it can be got back to; before that it is invisible.
    if (secretHovered || processor.getUiState().easterEggFound)
    {
        g.setColour (Palette::secondary.withAlpha (secretHovered ? 0.85f : 0.30f));
        g.fillEllipse (getSecretPixelBounds().toFloat().reduced (0.5f));
    }

    // ---- footer ----------------------------------------------------------------------
    auto footer = bounds.removeFromBottom (Metrics::footerHeight);

    g.setColour (Palette::textDisabled);
    g.setFont (Fonts::mono (9.0f));
    g.drawText ("v" JucePlugin_VersionString,
                footer.reduced (Metrics::windowPadding, 0),
                juce::Justification::centredRight, false);

    // cpu-quality-modes 5: the quality badge carries the CPU figure now; the
    // latency follows it.
    g.drawText (tr ("quality.badge.latency", { { "n", juce::String (processor.getLatencySamples()) } }),
                footer.reduced (Metrics::windowPadding, 0).withTrimmedLeft (QualityBadge::preferredWidth + 12),
                juce::Justification::centredLeft, false);

    // action-and-undo.md 12: Options -> Diagnostics "Show undo depth".
    if (UiPreferences::get().getBool (UndoHistory::kShowDepthPreference, false))
        g.drawText (UndoHistory::describeDepth (processor.getNumUndoSteps(), processor.getNumRedoSteps()),
                    footer.reduced (Metrics::windowPadding, 0).withTrimmedRight (70),
                    juce::Justification::centredRight, false);
}

void LuthierAudioProcessorEditor::applyTooltipPreference()
{
    // Tooltips are a user preference, so the window is created or torn down to
    // match rather than the tips being silently empty.
    // SPEC-SWEEP: LP-39 / GI-76 - Live Mode suppresses tooltips too: a tip
    // popping over the snapshot strip mid-song is noise.
    tooltipDelayMs = processor.getUiState().tooltipsEnabled && ! processor.isLiveMode()
                         ? Metrics::tooltipDelayMs : 0x7fffffff;
    tooltips.setMillisecondsBeforeTipAppears (tooltipDelayMs);
}

juce::String LuthierAudioProcessorEditor::getFooterText() const
{
    // SPEC-SWEEP (UM-60 / TS-16) over cpu-quality-modes 5: the window paints
    // only the latency (the QualityBadge carries the CPU figure); this is the
    // whole footer as a player reads it, badge included.
    return "CPU " + juce::String (processor.getEngine().getCpuEstimate(), 1) + "%    "
           + tr ("quality.badge.latency", { { "n", juce::String (processor.getLatencySamples()) } });
}

void LuthierAudioProcessorEditor::resized()
{
    if (restoredEditorSize.x > 0 && restoredEditorSize != juce::Point<int> (getWidth(), getHeight()))
    {
        // A later host/user resize now owns the dimensions saved on close.
        restoredEditorSize = {};
        restoreAdvancedOnLargerDisplay = false;
    }
    auto bounds = getLocalBounds();

    /*  4.5: a window dragged below the Advanced minimum forces Easy.

        The flags are set here rather than by calling setAdvancedMode, which ends
        in resized() and would re-enter this function. The layout below is the
        same pass, so the panels land in the right place without a second one. */
    const bool advancedAvailable = isAdvancedModeAvailable();

    header.setAdvancedModeAvailable (advancedAvailable);

    if (advancedMode && ! advancedAvailable)
    {
        advancedMode = false;
        processor.getUiState().advancedMode = false;

        easyPanel.setVisible (true);
        advancedPanel.setVisible (false);
        header.setAdvancedMode (false);

        inlineNotice.show (advancedUnavailableMessage(), InlineNotice::Level::warning);
    }

    header.setBounds (bounds.removeFromTop (Metrics::headerHeight));

    /*  gui-integration 15: "under the header strip", and above the live strip.
        A banner that pushed the live controls down every time one arrived would
        move the buttons under a player's hand in the middle of a set. */
    if (notifications.isVisible())
        notifications.setBounds (bounds.removeFromTop (NotificationCentre::preferredHeight)
                                   .reduced (Metrics::windowPadding, 2));

    // onboarding.md 2: the welcome banner, also under the header.
    if (welcomeBanner.isVisible())
        welcomeBanner.setBounds (bounds.removeFromTop (WelcomeBanner::preferredHeight)
                                   .reduced (Metrics::windowPadding, 2));

    // live-performance 10: the live strip attaches under the header when Live
    // Mode is on, and takes no space at all when it is off.
    if (liveStrip.isVisible())
        liveStrip.setBounds (bounds.removeFromTop (LiveStrip::preferredHeight));

    auto footer = bounds.removeFromBottom (Metrics::footerHeight);
    chordButton.setBounds (footer.withSizeKeepingCentre (110, Metrics::footerHeight - 2));
    referencePedalsButton.setBounds (footer.removeFromRight (118).reduced (3));
    qualityBadge.setBounds (footer.reduced (Metrics::windowPadding, 1).removeFromLeft (QualityBadge::preferredWidth));   // cpu-quality-modes

    // 12: the data stream runs between the CPU readout and the chords button.
    // cpu-quality-modes 5: after the quality badge and its latency text.
    dataStream.setBounds (footer.withTrimmedLeft (Metrics::windowPadding + QualityBadge::preferredWidth + 12 + 96)
                                .withRight (chordButton.getX() - Metrics::grid));

    // practice-tools 9: the drawer sits above the footer.
    int practiceHeight = practicePanel.preferredHeight();
    if (referencePedalDrawer.isOpen())
    {
        const int notice = inlineNotice.isVisible() ? InlineNotice::preferredHeight : 0;
        const int space = bounds.getHeight() - notice - reference::BoardLayout::minimumDrawerHeight;
        practiceHeight = juce::jmin (practiceHeight, juce::jmax (PracticePanel::collapsedHeight, space));
    }
    practicePanel.setBounds (bounds.removeFromBottom (practiceHeight));

    // The notice takes space from the panel rather than floating over it, so it
    // never covers a control the user is reaching for.
    if (inlineNotice.isVisible())
        inlineNotice.setBounds (bounds.removeFromBottom (InlineNotice::preferredHeight)
                                  .reduced (Metrics::windowPadding, 2));

    const auto dock = reference::BoardLayout::dock (bounds, referencePedalDrawer.getPreferredHeight(),
                                                 getHeight(), minimumHeight);
    referencePedalDrawer.setBounds (dock.drawer);
    easyPanel.setBounds (dock.instrument);
    advancedPanel.setBounds (dock.instrument);

    overlayHost.setBounds (getLocalBounds());
    midiLearnArmLayer.setBounds (getLocalBounds());

    if (searchNav != nullptr)   // FEAT-SEARCH
        searchNav->layout (getLocalBounds(), Metrics::headerHeight);
    discovery.setBounds (getLocalBounds());
    tour.setBounds (getLocalBounds());

    // easter-egg: the banjo badge is positioned absolutely, just under the
    // header at the right, so it floats over the panels without ever taking
    // space from the main layout (it is invisible unless the voice is active).
    {
        const int w = 280, h = 52, margin = 12;
        banjoReveal.setBounds (getWidth() - w - margin,
                               Metrics::headerHeight + margin,
                               w, h);
    }
}

//==============================================================================
void LuthierAudioProcessorEditor::setMidiLearnArmed (bool armed)
{
    processor.getMidiLearn().setArmed (armed);

    midiLearnArmLayer.setVisible (armed);

    if (armed)
        midiLearnArmLayer.toFront (false);

    header.setMidiLearnArmed (armed);
}

void LuthierAudioProcessorEditor::updateLiveStripVisibility()
{
    const bool live = processor.isLiveMode();

    if (live == liveModeShown)
        return;

    liveModeShown = live;
    liveStrip.setVisible (live);

    // SPEC-SWEEP: LP-39 / GI-76 - tooltips follow Live Mode at once, not a
    // timer tick later.
    applyTooltipPreference();

    /*  The header carries the state as well as setting it. Live Mode can be
        turned on from the shortcut as well as from the pill, and this used to
        leave the pill dark and the Advanced toggle unlocked - the mode was on and
        the header said it was off. */
    header.setLiveMode (live);

    // live-performance 10: Live Mode locks the Advanced toggle, so that a
    // mis-hit on stage cannot swap the whole window out from under the player.
    if (live && advancedMode)
    {
        setAdvancedMode (false);
        header.setAdvancedMode (false);
    }

    resized();
}

//==============================================================================
juce::Rectangle<int> LuthierAudioProcessorEditor::editorDisplayArea() const
{
    const auto& displays = juce::Desktop::getInstance().getDisplays();
    if (getPeer() != nullptr)
    {
        const auto corner = localPointToGlobal (juce::Point<int>());
        if (const auto* display = displays.getDisplayForPoint (corner))
            return EditorSize::availableFrom (display->userArea, corner);
    }
    if (const auto* display = displays.getPrimaryDisplay())
        return display->userArea;
    return {};
}

void LuthierAudioProcessorEditor::restoreEditorSize (juce::Rectangle<int> userArea)
{
    const auto& ui = processor.getUiState();
    restoredEditorSize = EditorSize::fit (ui.editorWidth, ui.editorHeight, userArea,
                                          getTransform().mat00);
    setSize (restoredEditorSize.x, restoredEditorSize.y);
}

juce::String LuthierAudioProcessorEditor::applyUiScale()
{
    const double wanted = AccessibilitySettings::get().getUiScale();

    // No display (headless tests, some hosts before the window exists): trust the setting.
    const double scale = AccessibilitySettings::largestScaleThatFits (wanted, editorDisplayArea(),
                                                                      minimumWidth, minimumHeight);

    juce::String notice;

    if (scale < wanted - 1.0e-6)
    {
        static std::atomic<bool> warned { false };

        if (! warned.exchange (true))
            notice = "The window is scaled to " + juce::String (juce::roundToInt (scale * 100.0))
                     + "% so it fits this screen (you asked for "
                     + juce::String (juce::roundToInt (wanted * 100.0)) + "%).";
    }

    if (std::abs (getTransform().mat00 - (float) scale) > 1.0e-3f)
        setScaleFactor ((float) scale);

    return notice;
}

//==============================================================================
void LuthierAudioProcessorEditor::changeListenerCallback (juce::ChangeBroadcaster*)
{
    auto& settings = AccessibilitySettings::get();
    const auto& wanted = settings.getColours();

    Palette::apply (wanted, settings.getPalette() != PaletteId::highContrast);
    Palette::remap (*this, shownPalette, wanted);
    shownPalette = wanted;

    if (const auto scaleNotice = applyUiScale(); scaleNotice.isNotEmpty())   // accessibility.md 4
        inlineNotice.show (scaleNotice, InlineNotice::Level::warning);

    lookAndFeel.refreshColours();
    sendLookAndFeelChange();
    repaint();
}

void LuthierAudioProcessorEditor::updateBanjoRevealVisibility()
{
    // easter-egg: the engine raises this flag from the audio thread when the
    // Dueling Banjos motif is recognised; the badge follows at the next tick.
    const bool revealed = processor.getEngine().isBanjoRevealed();

    if (revealed == banjoRevealShown)
        return;

    banjoRevealShown = revealed;
    banjoReveal.setVisible (revealed);

    if (revealed)
    {
        banjoReveal.toFront (false);
        processor.getUiState().easterEggFound = true;   // the discovery is recorded
    }
}

void LuthierAudioProcessorEditor::timerCallback()
{
    // Plug-in wrappers attach their native peer after createEditor returns.
    // Refit once on its actual monitor, unless the host already chose a size.
    if (checkAttachedDisplay && isShowing() && getPeer() != nullptr)
    {
        checkAttachedDisplay = false;
        const auto area = editorDisplayArea();
        if (restoredEditorSize == juce::Point<int> (getWidth(), getHeight())
            && (area != initialDisplayArea || ! juce::approximatelyEqual (getTransform().mat00, initialEditorScale)))
        {
            if (juce::approximatelyEqual (getTransform().mat00, initialEditorScale))
            {
                const auto notice = applyUiScale();
                if (notice.isNotEmpty())
                    inlineNotice.show (notice, InlineNotice::Level::warning);
            }
            const bool requestedAdvanced = advancedMode || restoreAdvancedOnLargerDisplay;
            restoreEditorSize (area);
            restoreAdvancedOnLargerDisplay = requestedAdvanced && ! isAdvancedModeAvailable();
            if (requestedAdvanced && ! advancedMode && isAdvancedModeAvailable())
            {
                setAdvancedMode (true);
                header.setAdvancedMode (advancedMode);
            }
        }
    }
    updateLiveStripVisibility();
    updateBanjoRevealVisibility();   // easter-egg: Dueling Banjos
    if (advancedMode)
        advancedPanel.syncSectionLayout();
    pollForNotifications();

    // gui-integration 20: mark this version's new entry points, once the window is built.
    if (! newDotsApplied)
    {
        newDotsApplied = true;
        NewFeatureDots::apply (*this, JucePlugin_VersionString, juce::Time::getCurrentTime());
    }

    // visual-polish.md 5: "Follow the guitar" takes the accent from the finish.
    AccessibilitySettings::get().setGuitarAccentSource (
        juce::Colour::fromString ("ff" + processor.getCurrentGuitar().finish.colourA.trimCharactersAtStart ("#")));

    // practice-tools 11.2: the PRACTICE tab's START opens the drawer on the
    // routine's first tool.
    if (const int tool = processor.takePracticeDrawerRequest(); tool >= 0)
    {
        practicePanel.setOpen (true);
        practicePanel.showTool ((PracticeTool) tool);
    }

    if (const auto generation = RangeState::getGeneration(); generation != seenRangeGeneration)
    {
        seenRangeGeneration = generation;
        RangesUi::resyncControls (*this);
    }

    applyTooltipPreference();

    repaint (getLocalBounds().removeFromBottom (Metrics::footerHeight));
}

//==============================================================================
bool LuthierAudioProcessorEditor::keyPressed (const juce::KeyPress& key)
{
    if (key.getModifiers().isCommandDown() && key.getModifiers().isShiftDown()
        && (key.getKeyCode() == 'B' || key.getKeyCode() == 'b'))
    { toggleReferenceBoard(); return true; }
    /*  Every binding is looked up in AccessibilitySettings rather than compared
        against a key code here.

        gui-integration.md section 17 says all shortcuts are rebindable, and
        accessibility.md section 2 puts a rebind table in Options. Both were true
        of the table and false of the plugin: this function used to hard-code its
        keys, so rebinding a shortcut changed the row in the table and nothing
        else. Going through the registry is what connects them.

        global-search.md 4.3 (FEAT-SEARCH): the commands themselves are in
        performAction, so the search palette and the header's buttons run the
        same code as the keys. What stays here is what is not a command: Escape
        and the digits.
    */
    auto& shortcuts = AccessibilitySettings::get();

    // Escape always closes whatever is open, and is deliberately not rebindable:
    // accessibility 2 makes it the way out of a dialog, so it cannot be lost to a
    // clumsy rebind. An overlay handles it when focused; this is the backstop.
    if (key == juce::KeyPress::escapeKey)
    {
        if (searchNav != nullptr && searchNav->isPaletteOpen())   // FEAT-SEARCH
        {
            searchNav->closePalette();
            return true;
        }

        // onboarding 3: "Escape ends the tour."
        if (tour.isRunning())
        {
            tour.skip();
            return true;
        }

        if (processor.getMidiLearn().isArmed())
        {
            setMidiLearnArmed (false);
            return true;
        }

        if (overlayHost.isShowingOverlay())
        {
            overlayHost.dismiss();
            return true;
        }

        return false;
    }

    // FEAT-JAM: jam-mode 8.2. Its keys do nothing while a text field has focus.
    if (JamShortcuts::handle (processor, key))
        return true;

    if (const auto actionId = shortcuts.findAction (key); actionId.isNotEmpty() && ! actionId.startsWith ("jam") && performAction (actionId))
        return true;

    /*  live-performance 2: digits recall snapshots directly, shifted for the
        second bank of nine.

        These are not in the rebind registry. Eighteen rows for eighteen digits
        would bury the table section 17 wants a user to be able to read, and the
        binding is positional rather than nominal - digit n recalls snapshot n, so
        there is nothing meaningful to rebind it to. GAPS.md records the
        deviation. */
    // SPEC-SWEEP (KS-10): the digit comes from the key code, because Shift+1
    // types '!' (and something else again on a non-US layout); the text
    // character is the fallback for a key code outside '1'..'9'.
    const int keyCode = key.getKeyCode();
    const auto character = (keyCode >= '1' && keyCode <= '9') ? (juce::juce_wchar) keyCode
                                                               : key.getTextCharacter();

    if (character >= '1' && character <= '9'
          && ! key.getModifiers().isCommandDown() && ! key.getModifiers().isAltDown())
    {
        const int index = (int) (character - '1')
                            + (key.getModifiers().isShiftDown() ? 9 : 0);

        if (index < processor.getSnapshots().getNumSnapshots())
        {
            processor.recallSnapshot (index);
            return true;
        }
    }

    return false;
}


//==============================================================================
/*  global-search.md 8 (FEAT-SEARCH): the built-in providers, then any a
    feature registers. Add a feature's provider after initialise():

        searchNav->getIndex().addProvider (std::make_unique<RiffProvider> (...));

    docs/SEARCH_INTEGRATION.md has the contract. */
void LuthierAudioProcessorEditor::buildSearchProviders()
{
    searchNav->initialise();

    // riff-library (FEAT-RIFFS, INTEGRATE-2): every riff is a riff: item that
    // opens the RIFFS tab at it.
    searchNav->getIndex().addProvider (std::make_unique<search::RiffSearchProvider> (processor.getRiffLibrary(),
                                                                                    [this] { return advancedPanel.getRiffsPanel(); }));
}

//==============================================================================
bool LuthierAudioProcessorEditor::performAction (const juce::String& actionId)
{
    // global-search.md 4.3 (FEAT-SEARCH): keyPressed's chain, moved as-is.
    auto is = [&actionId] (const char* id) { return actionId == id; };

    if (is ("help"))            { openHelp (getHelpContext());  return true; }
    if (is ("cycleCpuQuality")) { qualityLink.cycleQuality();   return true; }   // cpu-quality-modes 5
    if (is ("options"))         { showOverlay (&optionsPanel);  return true; }
    if (is ("presetBrowser"))   { showOverlay (&presetBrowser); return true; }
    if (is ("export"))          { showOverlay (&exportPanel);   return true; }
    if (is ("newTune"))         { openNewTune();                return true; }   // tune-builder 2 (TUNE-HELP-ONBOARDING)
    if (is ("debugPanel"))      { showOverlay (&debugPanel);    return true; }

    /*  Section 17's "New preset": load Init, which is the factory preset whose own
        description calls it the place to start when building your own. Undoable,
        because losing an unsaved sound to a mistyped Ctrl+N would be the worst
        thing a shortcut in this window can do. */
    if (is ("newPreset"))
    {
        processor.pushUndoBoundary ("New preset");   // action-and-undo.md 5

        auto& presets = processor.getPresetManager();
        const int init = presets.indexOfPreset ("Init");

        if (init >= 0)
            presets.loadPreset (init);

        processor.getParameterBridge().applyAllNow();
        return true;
    }

    /*  Section 17's "Reveal preset file". A factory preset has a file too, so this
        works for both; a session that has not loaded one has nothing to show and
        says so rather than opening the wrong folder. */
    if (is ("revealPreset"))
    {
        const auto file = processor.getPresetManager().getCurrentPresetFile();

        if (file.existsAsFile())
            file.revealToUser();
        else
            notifications.post ({ "reveal-preset",
                                  "This sound has not been saved yet, so there is no file to show.",
                                  Notification::Level::info });

        return true;
    }

    if (is ("saveGuitarAs"))
    {
        showSaveGuitarDialog();
        return true;
    }

    if (is ("revealGuitar"))
    {
        // A factory guitar is a file too; an edited one is not until it is saved.
        const auto file = processor.getGuitarFile();

        if (file.existsAsFile() && ! processor.isGuitarEdited())
            file.revealToUser();
        else
            notifications.post ({ "reveal-guitar", tr ("workshop.revealGuitar.none"),
                                  Notification::Level::info });

        return true;
    }

    if (is ("showShortcuts"))
    {
        // accessibility 2's "show all shortcuts" surface is the rebind table
        // itself, so this opens Options on the page that holds it.
        showOverlay (&optionsPanel);
        optionsPanel.showShortcutTable();
        return true;
    }

    if (is ("audition"))
    {
        if (processor.isAuditioning())
            processor.stopAudition();
        else
            processor.startAudition (processor.getUiState().auditionType);

        return true;
    }

    // riff-library 7.1: R selects the RIFFS tab in Advanced and toggles the
    // Riff drawer in Easy.
    if (is ("riffs"))
    {
        if (advancedMode)
            advancedPanel.setWorkspaceTabNamed ("RIFFS");
        else
            easyPanel.setRiffDrawerOpen (! easyPanel.isRiffDrawerOpen());

        return true;
    }

    if (is ("toggleAdvanced"))
    {
        // SPEC-SWEEP (USER_MANUAL UM-13 / PROGRESS PR-40): the mode switch is
        // locked while Live Mode is on, from the keyboard as from the header.
        if (processor.isLiveMode())
        {
            inlineNotice.show ("Easy / Advanced is locked while Live Mode is on", InlineNotice::Level::info);
            return true;
        }

        setAdvancedMode (! advancedMode);
        header.setAdvancedMode (advancedMode);
        return true;
    }

    /*  Section 17's Column 4 tab steps, which were blocked until the workspace
        had tabs to step. They are answered only in Advanced Mode: in Easy there
        is no column 4, and swallowing the key there would make Ctrl+] look
        broken rather than inapplicable. */
    if (is ("previousWorkspaceTab") || is ("nextWorkspaceTab"))
    {
        if (! advancedMode)
            return false;

        advancedPanel.stepWorkspaceTab (is ("nextWorkspaceTab") ? 1 : -1);
        return true;
    }

    if (is ("toggleNormalization"))   // output-normalization.md 9
    {
        NormalizationUi::toggleFromCommand (processor);
        return true;
    }

    // gui-integration 17: W toggles the Workshop - the WORKSHOP tab in
    // Advanced, the bench overlay in Easy (VISUAL-WORKSHOP-QA).
    if (is ("toggleWorkshop"))
    {
        toggleWorkshop();
        return true;
    }

    // auto-articulation.md 7.5 (FEAT-ASSIST): A toggles Performance Assist.
    if (is ("toggleAssist"))
    {
        AssistUi::toggle (processor);
        return true;
    }

    if (is ("toggleSlideMode"))
    {
        HeaderBar::toggleSlideMode (processor);
        return true;
    }

    if (is ("toggleLiveMode"))
    {
        processor.setLiveMode (! processor.isLiveMode());
        updateLiveStripVisibility();
        return true;
    }

    if (is ("togglePractice"))
    {
        practicePanel.setOpen (! practicePanel.isOpen());
        resized();
        processor.getUiState().practiceDrawerOpen = practicePanel.isOpen();
        return true;
    }

    if (is ("midiLearnArm"))
    {
        setMidiLearnArmed (! processor.getMidiLearn().isArmed());
        return true;
    }

    if (is ("panic"))     { processor.panic();       return true; }

    // animated-strings.md 8: the rebindable, unbound-by-default toggle.
    if (is ("toggleStringAnimation"))
    {
        StringAnimationSettings::setEnabled (! StringAnimationSettings::isEnabled());
        return true;
    }
    // FEAT-JAM: jam-mode 8.2 (keyPressed keeps the text-field guard).
    if (is ("jamStartStop")) { processor.jamStartStop(); return true; }
    if (is ("jamFill"))      { processor.jamFill();      return true; }
    if (is ("jamArm"))       { processor.jamArmToggle(); return true; }
    if (is ("tapTempo"))  { processor.tapTempoNow(); return true; }

    if (is ("killSwitch"))
    {
        // live-performance 6: a keyboard cannot express "held", so from the
        // keyboard this toggles. The on-screen pill and a MIDI footswitch are the
        // momentary routes.
        auto& kill = processor.getKillSwitch();
        kill.setActive (! kill.isActive());
        return true;
    }

    /*  live-performance 2 asks for [ and ] to step snapshots, and the plugin
        already used them to step presets.

        Live Mode decides which. Off, they keep doing what they always did; on,
        they step snapshots, which is what a player with a preset open and eight
        snapshots inside it means by "next". */
    if (is ("previousItem") || is ("nextItem"))
    {
        const bool forward = is ("nextItem");

        if (processor.isLiveMode() && processor.getSnapshots().getNumSnapshots() > 0)
        {
            if (forward) processor.nextSnapshot();
            else         processor.previousSnapshot();

            return true;
        }

        processor.stepPresetAsUserAction (forward);   // action-and-undo.md 3.8
        return true;
    }

    if (is ("setlistPrevious") || is ("setlistNext"))
    {
        const bool forward = is ("setlistNext");

        if (forward ? processor.getSetlist().next() : processor.getSetlist().previous())
        {
            processor.applyCurrentSetlistEntry();
            return true;
        }

        return false;
    }

    if (is ("undo"))
    {
        // action-and-undo.md 5: plain undo stops at a boundary and says how to cross it.
        if (processor.isUndoStoppedAtBoundary())
            notifications.post ({ "undo-boundary",
                                  "Undo stopped at a preset or guitar load. Ctrl+Alt+Z goes further back.",
                                  Notification::Level::info });
        else
            processor.undo();

        return true;
    }

    if (is ("undoAcrossBoundary"))
    {
        // action-and-undo.md 9: crossing a boundary asks first, in a banner.
        if (! processor.isUndoStoppedAtBoundary())
        {
            processor.undo();
            return true;
        }

        Notification n;
        n.id = "undo-boundary";
        n.message = "Undo past the load, back to \"" + processor.getUndoHistory (1)[0].description + "\"?";
        n.level = Notification::Level::warning;
        n.actionText = "Undo";
        n.action = [safeThis = juce::Component::SafePointer<LuthierAudioProcessorEditor> (this)]
        {
            if (safeThis != nullptr)
                safeThis->processor.undoAcrossBoundary();
        };
        notifications.post (n);
        return true;
    }

    if (is ("redo") || is ("redoAlt")) { processor.redo(); return true; }   // action-and-undo.md 9

    if (is ("save"))
    {
        if (! processor.getPresetManager().saveCurrent())
            showOverlay (&saveAsPanel);

        return true;
    }

    if (is ("saveAs")) { showOverlay (&saveAsPanel); return true; }

    if (is ("randomise")) { processor.randomiseParameters(); return true; }

    if (is ("resetAll"))
    {
        // action-and-undo.md 0.1: resetEverything pushes its own entry.
        processor.resetEverything();
        return true;
    }

    if (is ("abCompare"))
    {
        processor.setSlotBActive (! processor.isSlotBActive());
        return true;
    }

    // Commands with no key, and the palette itself (global-search.md 4.3).
    // Snapshot digit recall lives in keyPressed (it needs the KeyPress).
    return searchNav != nullptr && searchNav->performExtendedAction (actionId);
}

//==============================================================================
void LuthierAudioProcessorEditor::openNormalizationOptions()
{
    if (showOptionsPage ("AUDIO"))
        NormalizationUi::focusSwitchIn (optionsPanel);
}

void LuthierAudioProcessorEditor::openQualityOptions()
{
    if (! showOptionsPage ("AUDIO"))
        return;

    // Focus into the CPU quality group.
    std::function<QualityOptions* (juce::Component&)> find = [&find] (juce::Component& c) -> QualityOptions*
    {
        if (auto* q = dynamic_cast<QualityOptions*> (&c))
            return q;

        for (auto* child : c.getChildren())
            if (auto* q = find (*child))
                return q;

        return nullptr;
    };

    if (auto* q = find (optionsPanel))
        if (q->isShowing())
            q->focusGroup();
}

bool LuthierAudioProcessorEditor::showOptionsPage (const juce::String& tabName)
{
    if (! optionsPanel.showPageNamed (tabName))
        return false;

    showOverlay (&optionsPanel);
    return true;
}

//==============================================================================
/*  gui-integration 15's triggers, as far as the build can raise them.

    Section 15 lists nine. Four of them are things the plugin discovers about
    itself with no network and no user action, and those are checked here, once,
    when the window opens:

      - Crash on last session       Telemetry::hasPendingCrashReport
      - License grace countdown     License::State::grace
      - Managed by policy           Telemetry::isManagedByPolicy
      - Update available            only when the user has opted in, below

    The other five are not skipped, they are unreachable. "Preset load error",
    "missing IR", "missing guitar" and "missing part" need the loader to report
    what it fell back to, and it currently swallows that. "Advanced-range clamped
    on save" needs advanced ranges, which advanced-ranges.md has not specified.
    "Sample-rate change" is the one that is merely awkward: prepareToPlay knows,
    but it runs on the audio thread and the editor may not exist at the time, so
    it needs somewhere to leave the message. GAPS.md has all five.

    Ordered deliberately. A crash report is the only one of the four with
    something to do about it, so it is posted last and therefore shown first -
    the queue is first-in-first-out and the actionable banner is the one that
    should not be behind a countdown the user has to clear.
*/
void LuthierAudioProcessorEditor::postStartupNotifications()
{
    auto& telemetry = processor.getTelemetry();
   #if LUTHIER_PRO
    auto& license = processor.getLicense();
   #endif

    // ---- managed by policy ---------------------------------------------------
    if (telemetry.isManagedByPolicy())
    {
        Notification n;
        n.id = "policy";
        n.message = "Some settings are managed by your organisation's policy file.";
        n.level = Notification::Level::info;

        notifications.post (std::move (n));
    }

    // ---- licence grace period ------------------------------------------------
   #if LUTHIER_PRO
    if (license.getState() == License::State::grace)
    {
        const int days = license.getDaysUntilRevalidation();

        Notification n;
        n.id = "licence-grace";
        n.level = Notification::Level::warning;

        /*  The wording changes at one day because "1 days" is the kind of thing
            that makes a user distrust everything else the plugin tells them, and
            at zero because a countdown that reads "0 days left" is worse than
            saying what actually happens next. */
        n.message = days <= 0
                      ? "Licence revalidation is due. Luthier keeps working; connect to "
                        "revalidate."
                      : "Licence revalidates in " + juce::String (days)
                          + (days == 1 ? " day." : " days.");

        notifications.post (std::move (n));
    }
   #endif

    // ---- an update, if the user asked us to look ------------------------------
    /*  updates-telemetry 1: the check is opt-in and off by default, and a policy
        can switch it off but never on. Checking here without that opt-in would
        make opening the window a network call the user declined.

        checkForUpdate is throttled to once every 24 hours, so this is at most one
        request a day however many times the window is opened. It blocks on the
        network, which is why it goes to a background thread and posts back.
    */
    if (telemetry.isUpdateCheckEnabled())
    {
        const auto running = Version::parse (JucePlugin_VersionString);

        /*  Same shape as UpdatesPage::checkForUpdate - launch, then back to the
            message thread to touch the UI. Deliberately the same: a second
            threading idiom for the same job, in the same file set, would be a
            worse thing to maintain than the one this codebase already uses.

            Unthrottled here, unlike the Options page's button, which forces. If
            the 24-hour window has not elapsed this returns without a request. */
        // SPEC-SWEEP: UT-4 - Telemetry::checkForUpdateAsync; a SafePointer, so
        // an editor closed before the answer arrives is not touched.
        juce::Component::SafePointer<LuthierAudioProcessorEditor> safe (this);

        processor.getTelemetry().checkForUpdateAsync (running, false, [safe] (const Telemetry::UpdateResult& result)
        {
            if (safe == nullptr || ! result.updateAvailable)
                return;

            auto* self = safe.getComponent();
            {
                Notification n;
                n.id = "update";
                n.message = "Luthier " + result.available.toString() + " is available.";
                n.level = Notification::Level::info;
                n.actionText = "Details";
                n.action = [safe] { if (safe != nullptr) safe->showOptionsPage ("UPDATES"); };

                self->notifications.post (std::move (n));
            }
        });
    }

    // ---- a crash dump from last time -----------------------------------------
    if (telemetry.hasPendingCrashReport())
    {
        Notification n;
        n.id = "crash";
        n.message = "Luthier did not shut down cleanly last time.";
        n.level = Notification::Level::warning;
        n.actionText = "Review";

        /*  Review rather than Send. updates-telemetry 4 asks for a diff viewer
            showing exactly what would be uploaded, and the Privacy page is where
            that lives - so the button opens it rather than uploading on one
            click. A crash dump is the most sensitive thing this plugin ever
            offers to transmit, and a single button that sent it would be the
            opt-in equivalent of a dark pattern. */
        n.action = [this] { showOptionsPage ("PRIVACY"); };

        notifications.post (std::move (n));
    }
}


//==============================================================================
/*  gui-integration 15's two triggers that can arrive at any moment.

    Both are conditions rather than events - a string that is set or is not - so
    this reads them on the timer and posts when the message *changes*. Posting on
    every tick would be harmless to the queue, because a repeated id replaces
    itself rather than stacking, but it would make the banner undismissable: the
    user clicks the cross and it is back a quarter of a second later.

    The IR case was anticipated by the code it reads. IrSlot::fromVar falls back
    to the built-in model when a preset names an IR that is no longer on disk, and
    leaves lastError set with a comment saying it is there "so the header can show
    the banner the spec asks for". The banner did not exist at the time. It does
    now, and this is the thing that reads it.
*/
void LuthierAudioProcessorEditor::pollForNotifications()
{
    // output-normalization.md 12: one warning per session when measuring failed.
    if (const auto s = processor.getNormalizationStatus();
        s.enabled && (s.flags & (LoudnessNormalizer::flagFailed | LoudnessNormalizer::flagEstimate)) != 0)
        NormalizationUi::postFailureBanner (notifications);

    /*  ---- the host moved the sample rate --------------------------------------

        Claimed rather than compared, because the claim is what clears it: this is
        an event that happened once, not a condition that is still true, so the
        "post only when the message changes" rule the other two use does not
        apply. Asking twice must not say it twice. */
    if (const double changedTo = processor.claimSampleRateChange(); changedTo > 0.0)
    {
        Notification n;
        n.id = "sample-rate";
        n.level = Notification::Level::info;

        /*  Section 15's own wording, and the second half of it is the part that
            matters: the user needs to know the IRs and filters were rebuilt, not
            merely that a number changed, because that is what explains the gap in
            the audio they just heard. */
        /*  One decimal, with a trailing ".0" dropped: 44.1 and 88.2 need it, 48
            and 96 read wrong with it. */
        auto khz = juce::String (changedTo / 1000.0, 1);

        if (khz.endsWith (".0"))
            khz = khz.dropLastCharacters (2);

        n.message = "Sample rate changed to " + khz
                      + " kHz. IRs and circuit filters re-resampled.";

        notifications.post (std::move (n));
    }

    // ---- SPEC-SWEEP: SP-111 / SP-114 - a tension that had to be corrected, or every pickup off ----
    for (auto& n : validatorNotices.poll (processor.getEngine().getValidator(), juce::Time::getMillisecondCounter()))
        notifications.post (std::move (n));

    // The CPU limit banner (performance-budget.md 8, relief 7) is now E3's,
    // posted by QualityEditorLink (cpu-quality-modes 7).

    // ---- a part a guitar asked for and could not have (gui-integration 15) -----
    for (const auto& message : processor.takeGuitarNotices())
    {
        Notification n;
        n.id = "missing-part";
        n.message = message;
        n.level = Notification::Level::warning;
        notifications.post (std::move (n));
    }

    // ---- SPEC-SWEEP: ER-38 - an arm nobody answered --------------------------
    if (processor.getMidiLearn().expireIfIdle (juce::Time::getMillisecondCounter()))
    {
        Notification n;
        n.id = "midi-learn-timeout";
        n.message = "MIDI Learn cancelled (no MIDI received).";
        n.level = Notification::Level::info;
        notifications.post (std::move (n));
    }

    // ---- SPEC-SWEEP: ER-65 - preferences that could not be read -------------
    if (UiPreferences::get().takeCorruptionNotice())
    {
        Notification n;
        n.id = "preferences-reset";
        n.message = "Preferences reset (previous file corrupted, backed up).";
        n.level = Notification::Level::warning;
        notifications.post (std::move (n));
    }

    // SPEC-SWEEP ER-65: the same for every other settings file.
    if (const auto files = ConfigRecovery::takeRecoveredFiles(); ! files.isEmpty())
    {
        Notification n;
        n.id = "settings-reset";
        n.message = "Settings reset (" + files.joinIntoString (", ") + " was corrupted, backed up).";
        n.level = Notification::Level::warning;
        notifications.post (std::move (n));
    }

    // ---- SPEC-SWEEP: FF-35/SM-31 - a setlist that would not load whole -----
    for (const auto& message : processor.takeStateWarnings())
    {
        Notification n;
        n.id = "setlist-load";
        n.message = message;
        n.level = Notification::Level::warning;
        notifications.post (std::move (n));
    }

    // ---- SPEC-SWEEP HI-37: an MPE controller while MPE is off ----------------
    if (processor.getEngine().getMidiInterpreter().takeMpeTrafficDetected())
    {
        Notification n;
        n.id = "mpe-detected";
        n.message = "This controller is sending MPE. Turn on MPE in the controller settings "
                    "so each note gets its own bend and slide.";
        n.level = Notification::Level::info;
        notifications.post (std::move (n));
    }

    // ---- SPEC-SWEEP: SM-46 - what a load did to the layers around it --------
    for (const auto& message : processor.takeStateNotices())
    {
        Notification n;
        n.id = "state-model";
        n.message = message;
        n.level = Notification::Level::info;
        notifications.post (std::move (n));
    }

    // ---- a preset that would not load ----------------------------------------
    const auto presetError = processor.getPresetManager().getLastLoadError();

    if (presetError != reportedPresetError)
    {
        reportedPresetError = presetError;

        if (presetError.isNotEmpty())
        {
            Notification n;
            n.id = "preset-load";
            n.message = presetError;
            n.level = Notification::Level::warning;

            notifications.post (std::move (n));
        }
    }

    // ---- SPEC-SWEEP: ER-19/20/21 - a save that did not land ------------------
    const auto saveError = processor.getPresetManager().getLastSaveError();

    if (saveError != reportedPresetSaveError)
    {
        reportedPresetSaveError = saveError;

        if (saveError.isNotEmpty())
        {
            Notification n;
            n.id = "preset-save";
            n.message = saveError;
            n.level = Notification::Level::error;   // SPEC-SWEEP ER-81: the user's work did not land
            notifications.post (std::move (n));
        }
    }

    // ---- SPEC-SWEEP: ER-22 - a save that overwrote another instance's ------------
    if (const auto notice = processor.getPresetManager().takeSaveNotice(); notice.isNotEmpty())
    {
        Notification n;
        n.id = "preset-save-concurrent";
        n.message = notice;
        n.level = Notification::Level::warning;
        notifications.post (std::move (n));
    }

    // ---- installer.md 8: a load that migrated an old file ----------------------
    /*  "A subtle info banner on the first affected load": one per window, not
        one per migrated preset, however many old presets are browsed. */
    if (const auto generation = processor.getPresetManager().getMigrationGeneration();
        generation != seenMigrationGeneration)
    {
        seenMigrationGeneration = generation;

        if (! migrationBannerShown)
        {
            migrationBannerShown = true;

            Notification n;
            n.id = "migrated";
            n.message = "This preset was made with an older version of Luthier and has been "
                        "updated (" + processor.getPresetManager().getLastMigration()
                        + "). Saving it keeps the original in Presets/Backup.";
            n.level = Notification::Level::info;
            notifications.post (std::move (n));
        }
    }

    // ---- an IR the preset asked for and could not have ------------------------
    /*  Three slots, one banner. A preset that names three missing IRs has one
        thing wrong with it - the folder moved - and three banners saying so in
        turn would be three dismissals for one problem. The first slot with
        something to say speaks for all of them; the error log has the detail. */
    juce::String irError = processor.getBodyIrSlot().getLastError();

    for (int slot = 0; slot < 2 && irError.isEmpty(); ++slot)
        irError = processor.getCabIrSlot (slot).getLastError();

    if (irError != reportedIrError)
    {
        reportedIrError = irError;

        if (irError.isNotEmpty())
        {
            Notification n;
            n.id = "ir-missing";
            n.message = irError;
            n.level = Notification::Level::warning;
            n.actionText = "Tone Match";

            /*  Somewhere to fix it. The IR slots live on the TONE MATCH tab of
                column 4, which only exists in Advanced Mode - so this switches
                mode on the way, and does nothing at all if the window is too
                narrow for Advanced, which setAdvancedMode already refuses with
                its own notice rather than laying out columns that do not fit. */
            n.action = [this]
            {
                setAdvancedMode (true);
                header.setAdvancedMode (advancedMode);

                if (advancedMode)
                    advancedPanel.setWorkspaceTabNamed ("TONE MATCH");
            };

            notifications.post (std::move (n));
        }
    }
}

//==============================================================================
juce::String LuthierAudioProcessorEditor::getHelpContext() const
{
    return advancedMode ? advancedPanel.getHelpContextFor (juce::Component::getCurrentlyFocusedComponent())
                        : juce::String();
}

void LuthierAudioProcessorEditor::openHelp (const juce::String& topic)
{
    // Advanced: the HELP tab, with any overlay out of the way (it would sit on
    // top of the tab). Easy: the same help as an overlay.
    if (advancedMode)
    {
        if (overlayHost.isShowingOverlay())
            overlayHost.dismiss();

        advancedPanel.showHelp (topic);
        return;
    }

    helpPanel.showTopicFor (topic);
    showOverlay (&helpPanel);
}

//==============================================================================
// midi-export 5 (MODEL-GAPS): MIDI import by menu or by drop, then the target.
bool LuthierAudioProcessorEditor::isInterestedInFileDrag (const juce::StringArray& files)
{
    for (const auto& f : files)
        if (MidiImportTargets::isMidiFile (juce::File (f))
            || FileOpenRouter::route (f) != FileOpenRouter::Target::unknown)
            return true;

    return false;
}

void LuthierAudioProcessorEditor::filesDropped (const juce::StringArray& files, int, int)
{
    for (const auto& f : files)
        if (MidiImportTargets::isMidiFile (juce::File (f)))
        {
            importMidiFile (juce::File (f));
            return;
        }

    // Glue: every other Luthier file type goes through the router the
    // standalone's double-click uses.
    for (const auto& f : files)
    {
        if (FileOpenRouter::route (f) == FileOpenRouter::Target::unknown)
            continue;

        juce::String error;
        const bool ok = FileOpenRouter::open (processor, juce::File (f), error);

        Notification n;
        n.id = "file-drop";
        n.message = ok ? "Opened " + juce::File (f).getFileName() : error;
        n.level = ok ? Notification::Level::info : Notification::Level::warning;
        notifications.post (std::move (n));
        return;
    }
}

void LuthierAudioProcessorEditor::importMidiFile (const juce::File& file, std::optional<MidiImportTarget> target)
{
    auto run = [safe = juce::Component::SafePointer<LuthierAudioProcessorEditor> (this), file] (MidiImportTarget chosen)
    {
        if (safe == nullptr)
            return;

        safe->lastMidiImport = MidiImportTargets::importFile (safe->processor, file, chosen);

        Notification n;
        n.id = "midi-import";
        n.message = safe->lastMidiImport.message;
        n.level = safe->lastMidiImport.ok ? Notification::Level::info : Notification::Level::warning;
        safe->notifications.post (std::move (n));
    };

    if (target.has_value())
    {
        run (*target);
        return;
    }

    juce::PopupMenu menu;
    menu.addSectionHeader ("Import " + file.getFileName() + " into");

    for (int t = 0; t < (int) MidiImportTarget::numTargets; ++t)
        menu.addItem (t + 1, getMidiImportTargetName ((MidiImportTarget) t));

    menu.showMenuAsync (juce::PopupMenu::Options().withTargetComponent (&header),
                        [run] (int result)
    {
        if (result > 0)
            run ((MidiImportTarget) (result - 1));
    });
}

} // namespace luthier

namespace luthier
{
void LuthierAudioProcessorEditor::toggleReferenceBoard()
{
    if (boardWindow && boardWindow->isShowing()) { boardWindow->hideWindow(); return; }
    if (referencePedalDrawer.isOpen()) { referencePedalDrawer.setOpen(false); referencePedalsButton.setToggleState(false,juce::dontSendNotification); return; }
    const auto ui=reference::BoardUiState::read(processor.getEngine().getReferencePedals().model().getBoardSettings().ui);
    if(ui.windowMode=="drawer")dockReferenceBoard();else popoutReferenceBoard();
}
void LuthierAudioProcessorEditor::popoutReferenceBoard()
{
    referencePedalDrawer.setOpen(false);
    if (!boardWindow)
    {
        boardWindow=std::make_unique<reference::BoardWindow>(processor.getEngine().getReferencePedals().model(),processor,this);
        boardWindow->onVisibilityChanged=[this](bool shown){referencePedalsButton.setToggleState(shown,juce::dontSendNotification);};
    }
    boardWindow->setBoardContent(referencePedalDrawer.boardRoot());
    boardWindow->showWindow();
    if (!boardWindow->isOnDesktop() || boardWindow->getPeer()==nullptr)
    {
        boardWindow->hideWindow();boardWindow->clearContentComponent();
        referencePedalDrawer.attachBoard();referencePedalDrawer.setOpen(true);
        inlineNotice.show("Pedalboard docked: host does not allow floating windows",InlineNotice::Level::warning);
    }
    resized();
}
void LuthierAudioProcessorEditor::dockReferenceBoard()
{
    if (boardWindow) { boardWindow->hideWindow();boardWindow->clearContentComponent(); }
    referencePedalDrawer.attachBoard();referencePedalDrawer.setOpen(true);
    referencePedalsButton.setToggleState(true,juce::dontSendNotification);resized();
}
}
