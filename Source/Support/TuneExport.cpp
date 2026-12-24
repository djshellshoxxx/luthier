#include "TuneExport.h"
#include "../Export/MidiFileWriter.h"
#include "AudioFileWriter.h"
#include "../PluginProcessor.h"
#include "../Routing/TapBuffers.h"
#include "../Tune/TuneFile.h"
#include "../Tune/TuneMidi.h"
#include "../Jam/JamMidiExport.h"   // FEAT-JAM
#include "../Edition.h"

namespace luthier
{

//==============================================================================
// 9.1 Audio
//==============================================================================
double TuneExport::getTuneSeconds (const Tune& tune)
{
    return tune.getTotalBeats() * 60.0 / juce::jmax (1.0, tune.meta.tempoBpm);
}

bool TuneExport::renderAudio (const juce::MemoryBlock& pluginState, double sampleRate, int blockSize,
                              double tailSeconds, bool stems, Render& result,
                              const std::function<bool (double)>& progress, bool includeJamBand)
{
    auto instance = LuthierAudioProcessor::createOfflineInstance();
    auto* processor = dynamic_cast<LuthierAudioProcessor*> (instance.get());

    if (processor == nullptr)
        return false;

    processor->setNonRealtime (true);

    if (stems)
        processor->enableAllBuses();

    processor->prepareToPlay (sampleRate, blockSize);
    processor->setStateInformation (pluginState.getData(), (int) pluginState.getSize());

    // FEAT-JAM (jam-mode 9): the band plays in the render unless it is left out;
    // with stems it also goes to Aux 9 and 10 (Main + Separate).
    auto setPlain = [processor] (const char* id, float plain)
    {
        if (auto* p = processor->getState().getParameter (id))
            p->setValueNotifyingHost (p->convertTo0to1 (plain));
    };

    const bool jamOn = includeJamBand && processor->getState().getParameter (ParamIDs::jamEnabled) != nullptr
                       && processor->getState().getParameter (ParamIDs::jamEnabled)->getValue() > 0.5f;

    if (! includeJamBand)
        setPlain (ParamIDs::jamEnabled, 0.0f);
    else if (jamOn && stems)
        setPlain (ParamIDs::jamOutput, 2.0f);

    const auto& tune = processor->getTuneSession().getTune();
    const double seconds = getTuneSeconds (tune);

    if (seconds <= 0.0)
        return false;

    // The tune once through, from the top, on its own clock: no loop, no count-in, no click.
    auto& player = processor->getTunePlayer();
    player.stop();
    player.setLoop (false);
    player.setCountInBars (0);
    player.setMetronome (false);
    processor->serviceTune();
    player.play();

    const auto total = (juce::int64) std::ceil ((seconds + juce::jlimit (0.0, kMaxTailSeconds, tailSeconds)) * sampleRate);

    result.seconds = (double) total / sampleRate;
    result.main.setSize (2, (int) total);
    result.main.clear();
    result.aux.clear();

    // FEAT-JAM: the band's two buses after Aux 1-8, when it plays.
    const int numStems = kNumAuxStems + (jamOn ? 2 : 0);

    if (stems)
        for (int i = 0; i < numStems; ++i)
        {
            result.aux.emplace_back (2, (int) total);
            result.aux.back().clear();
        }

    juce::AudioBuffer<float> block (juce::jmax (2, processor->getTotalNumOutputChannels()), blockSize);

    // Aux 1-7 follow the main out; Aux 8 comes after the per-string buses.
    auto auxBusIndex = [processor] (int aux)
    {
        if (aux >= kNumAuxStems)   // FEAT-JAM: Aux 9 Jam Drums, Aux 10 Jam Bass, by name
        {
            const auto name = getAuxBusName (aux == kNumAuxStems ? kJamDrumsAux : kJamBassAux);

            for (int b = 1; b < processor->getBusCount (false); ++b)
                if (processor->getBus (false, b)->getName() == name)
                    return b;

            return processor->getBusCount (false);
        }

        return aux < kNumAuxBuses ? 1 + aux : 1 + kNumAuxBuses + kNumPerStringBuses;
    };

    for (juce::int64 position = 0; position < total; position += blockSize)
    {
        const int count = (int) juce::jmin ((juce::int64) blockSize, total - position);

        // Every block: the offline render is not waiting on a UI timer.
        processor->serviceTune();
        processor->serviceJam();   // FEAT-JAM

        block.setSize (block.getNumChannels(), count, false, false, true);
        block.clear();
        juce::MidiBuffer midi;
        processor->processBlock (block, midi);

        const auto main = processor->getBusBuffer (block, false, 0);

        for (int ch = 0; ch < 2; ++ch)
            result.main.copyFrom (ch, (int) position, main, juce::jmin (ch, main.getNumChannels() - 1), 0, count);

        if (stems)
        {
            for (int aux = 0; aux < numStems; ++aux)
            {
                const int bus = auxBusIndex (aux);

                if (bus >= processor->getBusCount (false) || ! processor->getBus (false, bus)->isEnabled())
                    continue;

                const auto buffer = processor->getBusBuffer (block, false, bus);

                for (int ch = 0; ch < 2 && buffer.getNumChannels() > 0; ++ch)
                    result.aux[(size_t) aux].copyFrom (ch, (int) position, buffer,
                                                       juce::jmin (ch, buffer.getNumChannels() - 1), 0, count);
            }
        }

        if (progress != nullptr && ! progress ((double) (position + count) / (double) total))
            return false;
    }

    processor->releaseResources();
    return true;
}

juce::Array<juce::File> TuneExport::exportAudio (const juce::MemoryBlock& pluginState, const AudioOptions& options,
                                                 juce::String& error, const std::function<bool (double)>& progress)
{
    juce::Array<juce::File> written;
    Render render;

    if (! renderAudio (pluginState, options.sampleRate, 512, options.tailSeconds, options.stems, render, progress,
                       options.includeJamBand))
    {
        error = "The tune could not be rendered (it may be empty, or the render was cancelled).";
        return written;
    }

    const auto folder = options.folder != juce::File() ? options.folder : PresetManager::getRenderFolder();

    const auto extension = AudioExporter::getExtension (options.format);
    auto write = [&] (const juce::AudioBuffer<float>& buffer, const juce::String& name) -> bool
    {
        const auto file = folder.getChildFile (juce::File::createLegalFileName (name) + extension);

        std::unique_ptr<juce::AudioFormat> format;

        switch (options.format)
        {
            case AudioExporter::Format::Wav:  format = std::make_unique<juce::WavAudioFormat>(); break;
            case AudioExporter::Format::Aiff: format = std::make_unique<juce::AiffAudioFormat>(); break;
            case AudioExporter::Format::Flac: format = std::make_unique<juce::FlacAudioFormat>(); break;
        }

        auto bits = options.bitDepth;

        if (! format->getPossibleBitDepths().contains (bits))
            bits = format->getPossibleBitDepths().contains (24) ? 24 : format->getPossibleBitDepths().getLast();

        const auto settings = juce::AudioFormatWriterOptions {}
                                  .withSampleRate (options.sampleRate)
                                  .withNumChannels (2)
                                  .withBitsPerSample (bits);
        const auto result = writeAudioFile (file, *format, settings, buffer, buffer.getNumSamples());
        if (result == AudioFileWriteResult::unsupportedFormat)
        {
            error = "The " + AudioExporter::getFormatName (options.format) + " writer refused "
                      + juce::String (bits) + "-bit audio.";
            return false;
        }

        if (result != AudioFileWriteResult::success)
        {
            error = "Could not write " + file.getFullPathName();
            return false;
        }

        written.add (file);
        return true;
    };

    if (! write (render.main, options.baseName))
        return written;

    for (size_t aux = 0; aux < render.aux.size(); ++aux)
    {
        // FEAT-JAM: stems 9 and 10 are the band's buses.
        const int auxIndex = (int) aux < kNumAuxStems ? (int) aux : ((int) aux == kNumAuxStems ? kJamDrumsAux : kJamBassAux);

        if (! write (render.aux[aux], options.baseName + " - Aux " + juce::String ((int) aux + 1) + " "
                                        + getAuxBusName (auxIndex)))
            return written;
    }

    return written;
}

//==============================================================================
// 9.2 MIDI, through midi-export's profiles (C-53)
//==============================================================================
MidiPerformance TuneExport::buildPerformance (const Tune& tune, double sampleRate, bool includeRealism)
{
    TuneMidiFileOptions fileOptions;
    fileOptions.split = TuneMidiFileOptions::TrackSplit::perInstrument;
    fileOptions.midi.includeRealism = includeRealism;
    fileOptions.midi.includeMarkers = false;   // sections go as section events below

    const auto file = buildTuneMidiFile (tune, fileOptions);
    const double ticks = juce::jmax (1, (int) file.getTimeFormat());

    MidiPerformance performance (sampleRate);
    performance.setTempo (tune.meta.tempoBpm);
    performance.setTimeSignature (tune.meta.timeSigNumerator, tune.meta.timeSigDenominator);

    auto& meta = performance.getMeta();
    meta.title = tune.meta.title;
    meta.partNames = { "Guitar", "Bass" };

    // Track 0 is the conductor track; the instrument tracks follow, guitar
    // first. The bass is its own part so "per instrument" splits it out.
    const int bassChannel = fileOptions.midi.bassChannel;

    for (int t = 1; t < file.getNumTracks(); ++t)
    {
        for (const auto* event : *file.getTrack (t))
        {
            const auto& message = event->message;

            if (! MidiPerformance::isChannelVoiceMessage (message))
                continue;

            const auto sample = (juce::int64) std::llround (performance.beatToSample (message.getTimeStamp() / ticks));
            performance.addMessage (sample, message, message.getChannel() == bassChannel ? 1 : 0);
        }
    }

    // Section starts, which the per-section split needs.
    for (const auto& span : tune.getPlayOrder())
    {
        auto event = LuthierEvent::make (LuthierEventClass::section,
                                         (juce::int64) std::llround (performance.beatToSample (span.startBeat)));
        event.set ("edge", "start");
        event.set ("name", tune.arrangement.sections[(size_t) span.sectionIndex].name);
        performance.addEvent (event);
    }

    return performance;
}

bool TuneExport::exportMidi (const Tune& tune, const juce::File& destination, const MidiOptions& options, juce::String& error)
{
    const auto performance = buildPerformance (tune, 48000.0, options.includeRealism);

    if (performance.getMessages().empty())
    {
        error = "The tune has no notes to export.";
        return false;
    }

    return MidiProfiles::exportToFile (performance, options.profile, destination, &error);
}

//==============================================================================
// FEAT-JAM (jam-mode 9): the band's two tracks in the tune's MIDI export
//==============================================================================
namespace
{
enum class JamTrackResult { added, unavailable, ioError };

/*  Moves each run of the band from its own clock onto the tune's beats, from
    where its first event sounded in the render. */
void alignToTune (std::vector<JamCaptureEvent>& events,
                  const std::vector<std::pair<juce::int64, double>>& tuneAt, int latency, double sampleRate)
{
    if (tuneAt.empty())
        return;

    double offset = 0.0, previous = 0.0;
    bool newRun = true;

    for (auto& e : events)
    {
        newRun = newRun || e.ppq < previous - 4.0 * juce::jmax (1, e.barLengthQuarters);
        previous = e.ppq;

        if (newRun)
        {
            const auto sample = juce::jmax ((juce::int64) 0, (juce::int64) e.sample - latency);
            auto after = std::upper_bound (tuneAt.begin(), tuneAt.end(), sample,
                                           [] (juce::int64 s, const auto& at) { return s < at.first; });
            const auto& at = after == tuneAt.begin() ? *after : *std::prev (after);
            const double samplesPerBeat = 60.0 * sampleRate / juce::jmax (1.0, e.bpm);
            offset = at.second + (double) (sample - at.first) / samplesPerBeat - e.ppq;

            // On the tune's clock the two agree; keep the grid exact.
            if (std::abs (offset) < 0.05)
                offset = 0.0;

            newRun = false;
        }

        e.ppq += offset;
    }
}

JamTrackResult appendJamTracksToFile (const juce::MemoryBlock& pluginState, const juce::File& midiFile,
                                      juce::String& error, double sampleRate)
{
    // editions.md 2.3 / 6: Jam MIDI out and export are Pro. Free keeps the
    // band in the audio render (it plays on main) but adds no tracks here.
    if (! edition::has (edition::Feature::midiExport))
    {
        error = "Jam MIDI export is a Luthier Pro feature.";
        return JamTrackResult::unavailable;
    }

    juce::MidiFile file;

    {
        juce::FileInputStream in (midiFile);

        if (! in.openedOk() || ! file.readFrom (in))
        {
            error = "Could not read " + midiFile.getFullPathName();
            return JamTrackResult::ioError;
        }
    }

    auto instance = LuthierAudioProcessor::createOfflineInstance();
    auto* processor = dynamic_cast<LuthierAudioProcessor*> (instance.get());

    if (processor == nullptr)
    {
        error = "Could not create the offline Jam renderer.";
        return JamTrackResult::unavailable;
    }

    constexpr int blockSize = 512;
    processor->setNonRealtime (true);
    processor->prepareToPlay (sampleRate, blockSize);
    processor->setStateInformation (pluginState.getData(), (int) pluginState.getSize());

    auto* enabled = processor->getState().getParameter (ParamIDs::jamEnabled);

    if (enabled == nullptr || enabled->getValue() < 0.5f)
    {
        error = "The Jam band is not enabled.";
        return JamTrackResult::unavailable;
    }

    const double seconds = TuneExport::getTuneSeconds (processor->getTuneSession().getTune());

    if (seconds <= 0.0)
    {
        error = "The tune is empty.";
        return JamTrackResult::unavailable;
    }

    auto& player = processor->getTunePlayer();
    player.stop();
    player.setLoop (false);
    player.setCountInBars (0);
    player.setMetronome (false);
    processor->serviceTune();
    player.play();

    juce::AudioBuffer<float> block (juce::jmax (2, processor->getTotalNumOutputChannels()), blockSize);
    const auto total = (juce::int64) std::ceil ((seconds + 2.0) * sampleRate);   // room for the ending

    // The ring holds far less than a long tune, so it is drained as it fills.
    auto& capture = processor->getJam().getCapture();
    std::vector<JamCaptureEvent> events;
    uint64_t drained = capture.getNumWritten();

    // Where the tune was at each block's start: the band may run its own clock.
    std::vector<std::pair<juce::int64, double>> tuneAt;

    for (juce::int64 position = 0; position < total; position += blockSize)
    {
        processor->serviceTune();
        processor->serviceJam();

        if (player.isPlaying())
            tuneAt.emplace_back (position, player.getPositionPpq());

        block.clear();
        juce::MidiBuffer midi;
        processor->processBlock (block, midi);

        if (capture.getNumWritten() - drained >= JamCapture::kCapacity / 2)
            drained = capture.appendSince (drained, events);
    }

    capture.appendSince (drained, events);
    alignToTune (events, tuneAt, processor->getLatencySamples(), sampleRate);
    processor->releaseResources();

    JamMidiExportOptions options;
    options.bars = 0;
    options.keepPosition = true;
    options.ticksPerQuarter = juce::jmax (1, (int) file.getTimeFormat());
    const auto cfg = processor->getRouting().getMidiOutConfig();
    options.drumChannel = cfg.jamDrumChannel;
    options.bassChannel = cfg.jamBassChannel;

    const auto jam = JamMidiExport::build (events, options);
    int notes = 0;

    for (int t = 0; t < jam.getNumTracks(); ++t)
    {
        // The tune's file keeps its own tempo map and meter.
        juce::MidiMessageSequence track;

        for (const auto* e : *jam.getTrack (t))
            if (! (e->message.isTempoMetaEvent() || e->message.isTimeSignatureMetaEvent()))
            {
                track.addEvent (e->message);
                notes += e->message.isNoteOn() ? 1 : 0;
            }

        track.updateMatchedPairs();
        file.addTrack (track);
    }

    if (notes == 0)
    {
        error = "The Jam band played nothing in the tune.";
        return JamTrackResult::unavailable;
    }

    if (! MidiFileWriter::write (midiFile, file))
    {
        error = "Could not write " + midiFile.getFullPathName();
        return JamTrackResult::ioError;
    }

    return JamTrackResult::added;
}
} // namespace

bool TuneExport::appendJamTracks (const juce::MemoryBlock& pluginState, const juce::File& midiFile, juce::String& error,
                                  double sampleRate)
{
    return appendJamTracksToFile (pluginState, midiFile, error, sampleRate) == JamTrackResult::added;
}

bool TuneExport::exportMidiWithJam (const Tune& tune, const juce::MemoryBlock& pluginState,
                                    const juce::File& destination, const MidiOptions& options,
                                    juce::String& error, juce::String& omittedBandReason)
{
    omittedBandReason.clear();
    if (destination == juce::File() || destination.isDirectory())
    {
        error = "Could not write " + destination.getFullPathName();
        return false;
    }
    const juce::TemporaryFile staging (destination);
    const auto& draft = staging.getFile();
    if (! exportMidi (tune, draft, options, error))
    {
        error = error.replace (draft.getFullPathName(), destination.getFullPathName());
        return false;
    }
    if (options.includeJamBand)
    {
        juce::String reason;
        const auto result = appendJamTracksToFile (pluginState, draft, reason, 48000.0);
        if (result == JamTrackResult::ioError)
        {
            error = reason.replace (draft.getFullPathName(), destination.getFullPathName());
            return false;
        }
        if (result == JamTrackResult::unavailable)
            omittedBandReason = reason;
    }
    if (! staging.overwriteTargetFileWithTemporary())
    {
        error = "Could not write " + destination.getFullPathName();
        return false;
    }
    return true;
}

//==============================================================================
// 9.3 Notation
//==============================================================================
bool TuneExport::exportNotation (const Tune& tune, NotationFormat format, const juce::File& destination,
                                 const NotationExportOptions& options, juce::String& error)
{
    PerformanceScore score;
    TuneScoreOptions scoreOptions;
    scoreOptions.includeChordSymbols = options.chordSymbols;
    buildTuneScore (tune, score, scoreOptions);

    NotationExporter exporter;

    if (exporter.write (score, format, destination, options))
        return true;

    error = exporter.getLastError();
    return false;
}

//==============================================================================
// 9.4 Project
//==============================================================================
bool TuneExport::exportProject (const Tune& tune, const juce::File& destination, bool bundle,
                                const juce::var& presetState, const juce::var& guitarState, juce::String& error)
{
    auto copy = tune;
    copy.extra.remove ("bundle");

    if (bundle)
    {
        auto* object = new juce::DynamicObject();
        object->setProperty ("preset", presetState);
        object->setProperty ("guitar", guitarState);
        copy.extra.set ("bundle", juce::var (object));
    }

    return TuneFile::save (copy, destination, error, false);
}

juce::var TuneExport::getBundledPreset (const Tune& tune)
{
    return tune.extra.getWithDefault ("bundle", {}).getProperty ("preset", {});
}

juce::var TuneExport::getBundledGuitar (const Tune& tune)
{
    return tune.extra.getWithDefault ("bundle", {}).getProperty ("guitar", {});
}

} // namespace luthier
